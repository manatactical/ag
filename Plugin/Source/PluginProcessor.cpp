/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#include "PluginProcessor.hpp"
#include "PluginEditor.hpp"
#include "Logger.hpp"
#include "Metrics.hpp"
#include "ServiceReceiver.hpp"
#include "Version.hpp"
#include "Signals.hpp"
#include "Sentry.hpp"
#include "AudioStreamer.hpp"
#include "WindowPositions.hpp"

#if !defined(JUCE_WINDOWS)
#include <signal.h>
#endif

namespace e47 {

PluginProcessor::PluginProcessor(AudioProcessor::WrapperType wt)
    : AudioProcessor(createBusesProperties(wt)),
      m_channelMapper(this),
      m_processingDurationGlobal(TimeStatistic::getDuration("audio_process")) {
    initAsyncFunctors();

    Defaults::initPluginTheme();

#if JucePlugin_IsSynth
    m_mode = "Instrument";
#elif JucePlugin_IsMidiEffect
    m_mode = "Midi";
#else
    m_mode = "FX";
#endif

    String appName = m_mode;
    String logName = "AudioGridderPlugin_";

#ifndef AG_UNIT_TESTS
    Logger::initialize(appName, logName, Defaults::getConfigFileName(Defaults::ConfigPlugin));
#endif

    m_client = std::make_unique<Client>(this);
    setLogTagSource(m_client.get());
    logln(m_mode << " plugin loaded, " << getWrapperTypeDescription(wrapperType)
                 << " (version: " << AUDIOGRIDDER_VERSION << ", build date: " << AUDIOGRIDDER_BUILD_DATE << ")");

#ifndef AG_UNIT_TESTS
    Tracer::initialize(appName, logName);
    Signals::initialize();
    WindowPositions::initialize();
#endif

    Metrics::initialize();

    traceScope();

#ifndef AG_UNIT_TESTS
    ServiceReceiver::initialize(m_instId.hash(), [this] {
        traceScope();
        runOnMsgThreadAsync([this] {
            traceScope();
            auto* editor = getActiveEditor();
            if (editor != nullptr) {
                dynamic_cast<PluginEditor*>(editor)->setConnected(m_client->isReadyLockFree());
            }
        });
    });

    loadConfig();

    updateCrashReporting();
#endif

    m_unusedParam.name = "(unassigned)";
    m_unusedDummyPlugin.name = "(unused)";
    m_unusedDummyPlugin.bypassed = false;
    m_unusedDummyPlugin.ok = true;
    m_unusedDummyPlugin.params.resize(1);
    m_unusedDummyPlugin.params[0].push_back(m_unusedParam);

    for (int i = 0; i < m_numberOfAutomationSlots; i++) {
        auto pparam = new Parameter(*this, i);
        pparam->addListener(this);
        addParameter(pparam);
    }

#if JucePlugin_IsSynth
    // activate main outs per default, or all of them if configured
    for (int c = 0; c < (m_allOutputsActive ? getTotalNumOutputChannels() : getMainBusNumOutputChannels()); c++) {
        m_activeChannels.setOutputActive(c);
    }
#elif !JucePlugin_IsMidiEffect
    // activate all input/output channels per default
    m_activeChannels.setRangeActive();
#endif

    m_channelMapper.setLogTagSource(this);

    // load plugins on reconnect
    m_client->setOnConnectCallback(safeLambda([this] {
        traceScope();
        logln("connected");
        AutomationParams automationParams;
        int idx = 0;
        {
            std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
            bool resetLoadTimeouts = m_resetLoadTimeouts.exchange(false);
            for (auto& p : m_loadedPlugins) {
                // the plugin is being removed, loading the rest would block the host
                if (m_client->threadShouldExit()) {
                    return;
                }
                if (resetLoadTimeouts) {
                    p.loadTimeouts = 0;
                }
                addLoadedPlugin(idx++, p, automationParams);
            }
            // before m_loadedPluginsOk: an offline render continues right after it and must not lose automation values
            for (auto& ap : automationParams) {
                enableParamAutomationNoLock(std::get<0>(ap), std::get<1>(ap), std::get<2>(ap), std::get<3>(ap));
            }
            // failed slots stay in the chain (the server passes audio through them), so the chain is loaded
            m_loadedPluginsOk = true;
        }
        m_client->setLoadedPluginsString(getLoadedPluginsString());

        // the new stream can have a different number of buffers than the last one
        updateLatency();

        runOnMsgThreadAsync([this, updateHost = !automationParams.empty()] {
            traceScope();

            if (updateHost) {
                updateHostDisplay();
            }

            auto* editor = getActiveEditor();
            if (editor != nullptr) {
                dynamic_cast<PluginEditor*>(editor)->setConnected(true);
            }
        });
    }));

    // handle connection close
    m_client->setOnCloseCallback(safeLambda([this] {
        traceScope();
        logln("disconnected");
        m_loadedPluginsOk = false;
        runOnMsgThreadAsync([this] {
            traceScope();
            auto* editor = getActiveEditor();
            if (editor != nullptr) {
                dynamic_cast<PluginEditor*>(editor)->setConnected(false);
            }
        });
    }));

    if (m_activeServerFromCfg.isNotEmpty()) {
        m_client->setServer(m_activeServerFromCfg);
    } else if (m_activeServerLegacyFromCfg > -1 && m_activeServerLegacyFromCfg < getServers().size()) {
        m_client->setServer(getServers()[m_activeServerLegacyFromCfg]);
    }

#if !JucePlugin_IsSynth && !JucePlugin_IsMidiEffect
    if (m_defaultPreset.isNotEmpty()) {
        File preset(m_defaultPreset);
        if (preset.existsAsFile()) {
            loadPreset(preset);
        }
    }
#endif

    if (!m_disableTray) {
        m_tray = std::make_unique<TrayConnection>(this);
    }

    memset(m_activeMidiNotes, 0, sizeof(m_activeMidiNotes));

    auto localTimeStat = Metrics::getStatistic<TimeStatistic>(String("audio_process.") + String(getTagId()),
                                                              (size_t)10, 2.0, false);
    localTimeStat->setShowLog(false);
    m_processingDurationLocal.setTimeStatistic(localTimeStat);

    startTimer(10);
}

PluginProcessor::~PluginProcessor() {
    traceScope();
    // first, so that a running load loop stops and stopAsyncFunctors() does not wait for the whole chain
    m_client->signalThreadShouldExit();
    stopAsyncFunctors();
    runOnMsgThreadSync([this] {
        stopTimer();
        if (auto* e = (PluginEditor*)getActiveEditor()) {
            e->setShouldExit();
        }
    });
    m_tray.reset();
    logln("plugin shutdown: terminating client");
    m_client->close();
    waitForThreadAndLog(m_client.get(), m_client.get());
    // no streamer gets created anymore. Removed while the client still lives, its address is the tag id, which the
    // next instance could otherwise get.
    Metrics::removeStatistic("audio_stream." + String(getTagId()));
    Metrics::removeStatistic("audio_process." + String(getTagId()));
    m_client.reset();
    if (Client::count == 0) {
        StatisticsWindow::hide();
    }
    logln("plugin shutdown: cleaning up");
    WindowPositions::cleanup();
    Metrics::cleanup();
    ServiceReceiver::cleanup(m_instId.hash());
    logln("plugin unloaded");
#ifndef AG_UNIT_TESTS
    Tracer::cleanup();
    Logger::cleanup();
    if (m_sentryHeld) {
        Sentry::cleanup();
    }
#endif
}

void PluginProcessor::setCrashReporting(bool b) {
    m_crashReporting = b;
    updateCrashReporting();
}

void PluginProcessor::updateCrashReporting() {
    // sentry counts its users, every instance holds at most one reference
    std::lock_guard<std::mutex> lock(m_sentryMtx);
    bool wanted = supportsCrashReporting() && m_crashReporting;
    if (wanted != m_sentryHeld) {
        m_sentryHeld = wanted;
        if (wanted) {
            Sentry::initialize();
        } else {
            Sentry::cleanup();
        }
    }
}

void PluginProcessor::loadConfig() {
    traceScope();
    auto cfg = configParseFile(Defaults::getConfigFileName(Defaults::ConfigPlugin));
    if (cfg.size() > 0) {
        loadConfig(cfg);
    }
}

void PluginProcessor::loadConfig(const json& j, bool isUpdate) {
    traceScope();

    Tracer::setEnabled(jsonGetValue(j, "Tracer", Tracer::isEnabled()));
    Logger::setEnabled(jsonGetValue(j, "Logger", Logger::isEnabled()));

    m_scale = jsonGetValue(j, "ZoomFactor", m_scale);

    m_bufferSizeByPlugin = jsonGetValue(j, "BufferSettingByPlugin", m_bufferSizeByPlugin);
    m_numberOfBuffersDefault = jsonGetValue(j, "NumberOfBuffersDefault", m_client->NUM_OF_BUFFERS.load());
    // older versions read the default back from "CustomBlockSize"
    m_customBlockSizeDefault =
        jsonGetValue(j, "CustomBlockSizeDefault", jsonGetValue(j, "CustomBlockSize", m_customBlockSize));
    m_fixedOutboundBufferDefault =
        jsonGetValue(j, "FixedOutboundBufferDefault", m_client->FIXED_OUTBOUND_BUFFER.load());

    {
        // updates come from other instances, which might have added or removed a server
        std::lock_guard<std::mutex> lock(m_serversMtx);
        m_servers = mergeServers(j, m_servers);
    }

    if (!isUpdate) {
        m_activeServerFromCfg = jsonGetValue(j, "LastServer", m_activeServerFromCfg);
        m_activeServerLegacyFromCfg = jsonGetValue(j, "Last", m_activeServerLegacyFromCfg);
        m_client->NUM_OF_BUFFERS = m_bufferSizeByPlugin
                                       ? m_numberOfBuffersDefault
                                       : jsonGetValue(j, "NumberOfBuffers", m_client->NUM_OF_BUFFERS.load());
        m_client->FIXED_OUTBOUND_BUFFER =
            m_bufferSizeByPlugin ? m_fixedOutboundBufferDefault
                                 : jsonGetValue(j, "FixedOutboundBuffer", m_client->FIXED_OUTBOUND_BUFFER.load());
        m_client->LOAD_PLUGIN_TIMEOUT = jsonGetValue(j, "LoadPluginTimeoutMS", m_client->LOAD_PLUGIN_TIMEOUT.load());

        if (m_scale != Desktop::getInstance().getGlobalScaleFactor()) {
            Desktop::getInstance().setGlobalScaleFactor(m_scale);
        }
    }

    m_numberOfAutomationSlots = jsonGetValue(j, "NumberOfAutomationSlots", m_numberOfAutomationSlots);
    m_menuShowType = jsonGetValue(j, "MenuShowType", m_menuShowType);
    m_menuShowCategory = jsonGetValue(j, "MenuShowCategory", m_menuShowCategory);
    m_menuShowCompany = jsonGetValue(j, "MenuShowCompany", m_menuShowCompany);
    m_genericEditor = jsonGetValue(j, "GenericEditor", m_genericEditor);
    m_confirmDelete = jsonGetValue(j, "ConfirmDelete", m_confirmDelete);
    if (jsonHasValue(j, "TransferWhenPlayingOnly")) {
        bool transferWhenPlayingOnly = jsonGetValue(j, "TransferWhenPlayingOnly", false);
        setTransferMode(transferWhenPlayingOnly ? TM_WHEN_PLAYING : TM_ALWAYS);
    } else {
        m_transferModeFx = (TransferMode)jsonGetValue(j, "TransferModeFx", m_transferModeFx.load());
        m_transferModeMidi = (TransferMode)jsonGetValue(j, "TransferModeMidi", m_transferModeMidi.load());
    }
    m_syncRemote = jsonGetValue(j, "SyncRemoteMode", m_syncRemote);
    m_presetsDir = jsonGetValue(j, "PresetsDir", Defaults::PRESETS_DIR);
    m_defaultPreset = jsonGetValue(j, "DefaultPreset", m_defaultPreset);
    m_editAlways = jsonGetValue(j, "EditAlways", m_editAlways);
    auto noSrvPluginListFilter = jsonGetValue(j, "NoSrvPluginListFilter", m_noSrvPluginListFilter);
    if (noSrvPluginListFilter != m_noSrvPluginListFilter) {
        m_noSrvPluginListFilter = noSrvPluginListFilter;
        m_client->reconnect();
    }
    m_crashReporting = jsonGetValue(j, "CrashReporting", m_crashReporting.load());
    if (isUpdate) {
        updateCrashReporting();
    }
    m_showSidechainDisabledInfo = jsonGetValue(j, "ShowSidechainDisabledInfo", m_showSidechainDisabledInfo);
    m_disableTray = jsonGetValue(j, "DisableTray", m_disableTray);
    m_disableRecents = jsonGetValue(j, "DisableRecents", m_disableRecents);
    m_keepEditorOpen = jsonGetValue(j, "KeepEditorOpen", m_keepEditorOpen);
    m_allOutputsActive = jsonGetValue(j, "AllOutputsActive", m_allOutputsActive);
    m_bypassWhenNotConnected = jsonGetValue(j, "BypassWhenNotConnected", m_bypassWhenNotConnected.load());
    m_client->FIXED_OUTBOUND_BUFFER = jsonGetValue(j, "FixedOutboundBuffer", m_client->FIXED_OUTBOUND_BUFFER.load());
    m_processingTraceTresholdMs = jsonGetValue(j, "ProcessingTraceTresholdMs", m_processingTraceTresholdMs);
    m_client->LIVE_MODE = jsonGetValue(j, "LiveMode", m_client->LIVE_MODE.load());

    int newBlockSize = m_customBlockSize;
    if (!m_bufferSizeByPlugin) {
        newBlockSize = jsonGetValue(j, "CustomBlockSize", m_customBlockSize);
    } else if (!isUpdate) {
        newBlockSize = m_customBlockSizeDefault;
    }
    if (newBlockSize != m_customBlockSize) {
        m_customBlockSize = newBlockSize;
        if (isUpdate) {
            m_client->reconnect();
        }
    }
}

StringArray PluginProcessor::mergeServers(const json& cfg, const StringArray& fallback, const String& add,
                                          const String& remove) {
    StringArray servers;
    auto it = cfg.is_object() ? cfg.find("Servers") : cfg.end();
    if (it != cfg.end() && it->is_array()) {
        for (auto& srv : *it) {
            if (srv.is_string()) {
                servers.addIfNotAlreadyThere(String(srv.get<std::string>()));
            }
        }
    } else {
        servers = fallback;
    }
    if (add.isNotEmpty()) {
        servers.addIfNotAlreadyThere(add);
    }
    if (remove.isNotEmpty()) {
        servers.removeString(remove);
    }
    return servers;
}

void PluginProcessor::saveConfig(int numOfBuffers, bool saveBufferDefaults, const String& addedServer,
                                 const String& removedServer) {
    traceScope();

    // All instances share the file, so its server list is the current one. Only an explicit add or remove changes it.
    std::lock_guard<std::mutex> lock(m_serversMtx);
    m_servers = mergeServers(configParseFile(Defaults::getConfigFileName(Defaults::ConfigPlugin)), m_servers,
                             addedServer, removedServer);

    auto jservers = json::array();
    for (auto& srv : m_servers) {
        jservers.push_back(srv.toStdString());
    }

    if (numOfBuffers < 0) {
        numOfBuffers = m_client->NUM_OF_BUFFERS;
    }

    json jcfg;
    jcfg["_comment_"] = "PLEASE DO NOT CHANGE THIS FILE WHILE YOUR DAW IS RUNNING AND HAS AUDIOGRIDDER PLUGINS LOADED";
    jcfg["Servers"] = jservers;
    jcfg["LastServer"] = m_client->getServer().serialize().toStdString();
    jcfg["NumberOfAutomationSlots"] = m_numberOfAutomationSlots;
    jcfg["LoadPluginTimeoutMS"] = m_client->LOAD_PLUGIN_TIMEOUT.load();
    jcfg["MenuShowType"] = m_menuShowType;
    jcfg["MenuShowCategory"] = m_menuShowCategory;
    jcfg["MenuShowCompany"] = m_menuShowCompany;
    jcfg["GenericEditor"] = m_genericEditor;
    jcfg["ConfirmDelete"] = m_confirmDelete;
    jcfg["TransferModeFx"] = m_transferModeFx.load();
    jcfg["TransferModeMidi"] = m_transferModeMidi.load();
    jcfg["Tracer"] = Tracer::isEnabled();
    jcfg["Logger"] = Logger::isEnabled();
    jcfg["SyncRemoteMode"] = m_syncRemote;
    jcfg["NoSrvPluginListFilter"] = m_noSrvPluginListFilter;
    jcfg["ZoomFactor"] = m_scale;
    jcfg["PresetsDir"] = m_presetsDir.toStdString();
    jcfg["DefaultPreset"] = m_defaultPreset.toStdString();
    jcfg["EditAlways"] = m_editAlways;
    jcfg["CrashReporting"] = m_crashReporting.load();
    jcfg["ShowSidechainDisabledInfo"] = m_showSidechainDisabledInfo;
    jcfg["DisableTray"] = m_disableTray;
    jcfg["DisableRecents"] = m_disableRecents;
    jcfg["KeepEditorOpen"] = m_keepEditorOpen;
    jcfg["AllOutputsActive"] = m_allOutputsActive;
    jcfg["BypassWhenNotConnected"] = m_bypassWhenNotConnected.load();
    jcfg["BufferSettingByPlugin"] = m_bufferSizeByPlugin;
    jcfg["ProcessingTraceTresholdMs"] = m_processingTraceTresholdMs;
    jcfg["LiveMode"] = m_client->LIVE_MODE.load();

    if (!m_bufferSizeByPlugin) {
        jcfg["NumberOfBuffers"] = numOfBuffers;
        jcfg["FixedOutboundBuffer"] = m_client->FIXED_OUTBOUND_BUFFER.load();
        jcfg["CustomBlockSize"] = m_customBlockSize;
    } else {
        jcfg["NumberOfBuffers"] = Defaults::DEFAULT_NUM_OF_BUFFERS;
    }

    if (saveBufferDefaults) {
        m_numberOfBuffersDefault = numOfBuffers;
        m_fixedOutboundBufferDefault = m_client->FIXED_OUTBOUND_BUFFER.load();
        m_customBlockSizeDefault = m_customBlockSize;
    }

    jcfg["NumberOfBuffersDefault"] = m_numberOfBuffersDefault;
    jcfg["FixedOutboundBufferDefault"] = m_fixedOutboundBufferDefault;
    jcfg["CustomBlockSizeDefault"] = m_customBlockSizeDefault;

    configWriteFile(Defaults::getConfigFileName(Defaults::ConfigPlugin), jcfg);
}

void PluginProcessor::setFixedOutboundBuffer(bool b) {
    m_client->FIXED_OUTBOUND_BUFFER = b;
    if (!m_bufferSizeByPlugin) {
        saveConfig();
    }
    m_client->reconnect();
}

void PluginProcessor::setNumBuffers(int n) {
    if (m_bufferSizeByPlugin) {
        m_client->NUM_OF_BUFFERS = n;
        m_client->reconnect();
    } else {
        saveConfig(n);
    }
}

bool PluginProcessor::storePreset(const File& file) {
    logln("storing preset " << file.getFullPathName());
    if (!writePreset(file, getState(false))) {
        logln("failed to store preset " << file.getFullPathName());
        return false;
    }
    return true;
}

bool PluginProcessor::writePreset(const File& file, const json& j) {
    // not File::replaceWithText: it ignores write errors and would move a truncated file over the preset
    TemporaryFile tmp(file);
    try {
        FileOutputStream fos(tmp.getFile());
        if (!fos.openedOk() || !fos.writeText(j.dump(4), false, false, "\n")) {
            return false;
        }
        fos.flush();
        if (fos.getStatus().failed()) {
            return false;
        }
    } catch (const json::exception& e) {
        setLogTagStatic("plugin");
        logln("failed to serialize preset: " << e.what());
        return false;
    }
    return tmp.overwriteTargetFileWithTemporary();
}

bool PluginProcessor::loadPreset(const File& file) {
    String err;
    auto j = configParseFile(file.getFullPathName(), &err);
    if (err.isEmpty() && !setState(j)) {
        String mode = jsonGetValue(j, "Mode", String());
        if (mode != m_mode) {
            err << "Can't load " << mode << " presets into " << m_mode << " plugins!";
        } else {
            err = "Error in the preset file. Check the plugin log for more info.";
        }
    }
    if (err.isNotEmpty()) {
        AlertWindow::showMessageBoxAsync(AlertWindow::WarningIcon, "Error",
                                         "Failed to load preset " + file.getFullPathName() + "!\n\nError: " + err,
                                         "OK");
        return false;
    }
    return true;
}

bool PluginProcessor::storePresetDefault() {
    File d(m_presetsDir);
    if (!d.exists()) {
        d.createDirectory();
    }
    // the user has confirmed to replace a configured default, any other existing file has to stay
    File preset = hasDefaultPreset() ? File(m_defaultPreset) : getNewDefaultPresetFile(d);
    if (!storePreset(preset)) {
        return false;
    }
    m_defaultPreset = preset.getFullPathName();
    saveConfig();
    return true;
}

void PluginProcessor::resetPresetDefault() {
    File preset(m_defaultPreset);
    if (preset.existsAsFile()) {
        preset.deleteFile();
    }
    m_defaultPreset = "";
    saveConfig();
}

const String PluginProcessor::getName() const {
    auto pluginStr = getLoadedPluginsString();
    if (pluginStr.isNotEmpty()) {
        return "AG: " + pluginStr;
    } else {
        return JucePlugin_Name;
    }
}

bool PluginProcessor::acceptsMidi() const { return true; }

bool PluginProcessor::producesMidi() const { return true; }

bool PluginProcessor::isMidiEffect() const {
#if JucePlugin_IsMidiEffect
    return true;
#else
    return false;
#endif
}

double PluginProcessor::getTailLengthSeconds() const { return 0.0; }

bool PluginProcessor::supportsDoublePrecisionProcessing() const { return true; }

int PluginProcessor::getNumPrograms() { return 1; }

int PluginProcessor::getCurrentProgram() { return 0; }

void PluginProcessor::setCurrentProgram(int /* index */) {}

const String PluginProcessor::getProgramName(int /* index */) { return {}; }

void PluginProcessor::changeProgramName(int /* index */, const String& /* newName */) {}

void PluginProcessor::prepareToPlay(double sampleRate, int blckSize) {
    traceScope();

    int clientBlockSize = blckSize;

    if (m_customBlockSize > blckSize) {
        clientBlockSize = (int)std::ceil((float)m_customBlockSize / blckSize) * blckSize;
    }

    logln(
        "prepareToPlay: sampleRate = " << sampleRate << ", blockSize = " << clientBlockSize
                                       << (clientBlockSize != blckSize ? ", dawBlockSize = " + String(blckSize) : ""));
    logln("I/O layout: " << describeLayout(getBusesLayout()));

    if (!m_client->isThreadRunning()) {
        m_client->startThread();
    }

#ifndef AG_UNIT_TESTS
    if (!m_disableTray && m_tray != nullptr && !m_tray->isThreadRunning()) {
        m_tray->startThread();
    }
#endif

    int channelsIn = 0;
    int channelsSC = 0;
    int channelsOut = 0;

    for (int i = 0; i < getBusCount(true); i++) {
        auto* bus = getBus(true, i);
        if (bus->isEnabled()) {
            if (bus->getName() != "Sidechain") {
                channelsIn += bus->getNumberOfChannels();
            } else {
                channelsSC += bus->getNumberOfChannels();
            }
        }
    }

    for (int i = 0; i < getBusCount(false); i++) {
        auto* bus = getBus(false, i);
        if (bus->isEnabled()) {
            channelsOut += bus->getNumberOfChannels();
        }
    }

    logln("uncapped channel config: " << channelsIn << ":" << channelsOut << "+" << channelsSC);

    channelsIn = jmin(channelsIn, Defaults::PLUGIN_CHANNELS_IN);
    channelsSC = jmin(channelsSC, Defaults::PLUGIN_CHANNELS_SC);
    channelsOut = jmin(channelsOut, Defaults::PLUGIN_CHANNELS_OUT);
    m_activeChannels.setNumChannels(channelsIn + channelsSC, channelsOut);
    // the host does not process while preparing, updateChannelMapping() would end a suspension of the caller
    m_channelMapper.createPluginMapping(m_activeChannels);
    m_channelMapper.print();

    m_client->init(channelsIn, channelsOut, channelsSC, sampleRate, clientBlockSize, isUsingDoublePrecision());

    m_prepared = true;

    updateLatency();
}

void PluginProcessor::releaseResources() {
    traceScope();
    logln("releaseResources");
    m_prepared = false;
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    int numInputs = getLayoutNumChannels(layouts, true);
    int numOutputs = getLayoutNumChannels(layouts, false);
    int maxInputs = Defaults::PLUGIN_CHANNELS_IN + Defaults::PLUGIN_CHANNELS_SC;
    int maxOutputs = Defaults::PLUGIN_CHANNELS_OUT;

#if !JucePlugin_IsSynth && !JucePlugin_IsMidiEffect
    return numInputs <= maxInputs && numOutputs <= maxOutputs;
#elif JucePlugin_IsSynth
    ignoreUnused(numInputs);
    ignoreUnused(maxInputs);
    for (auto& outbus : layouts.outputBuses) {
        for (auto ct : outbus.getChannelTypes()) {
            // make sure JuceAU::busIgnoresLayout returns false (see juce_AU_Wrapper.mm)
            if (ct > 255) {
                return false;
            }
        }
    }
    return numOutputs <= maxOutputs;
#else
    ignoreUnused(numInputs);
    ignoreUnused(numOutputs);
    ignoreUnused(maxInputs);
    ignoreUnused(maxOutputs);
    return true;
#endif
}

Array<std::pair<short, short>> PluginProcessor::getAUChannelInfo() const {
#if JucePlugin_IsSynth
    Array<std::pair<short, short>> info;
    info.add({(short)Defaults::PLUGIN_CHANNELS_IN, (short)-Defaults::PLUGIN_CHANNELS_OUT});
    return info;
#else
    return {};
#endif
}

void PluginProcessor::numChannelsChanged() {
    traceScope();
#if JucePlugin_IsSynth
    // activate main outs per default, or all of them if configured
    m_activeChannels.setOutputRangeActive(false);
    for (int c = 0; c < (m_allOutputsActive ? getTotalNumOutputChannels() : getMainBusNumOutputChannels()); c++) {
        m_activeChannels.setOutputActive(c);
    }
#elif !JucePlugin_IsMidiEffect
    // activate all input/output channels per default
    m_activeChannels.setRangeActive();
#endif
}

int PluginProcessor::getCustomBlockSize() const {
    int blckSize = getBlockSize();
    if (m_customBlockSize > blckSize) {
        blckSize = (int)std::ceil((float)m_customBlockSize / blckSize) * blckSize;
    }
    return blckSize;
}

void PluginProcessor::setCustomBlockSize(int b) {
    m_customBlockSize = b;
    if (!m_bufferSizeByPlugin) {
        saveConfig();
    }
    suspendProcessing(true);
    prepareToPlay(getSampleRate(), getCustomBlockSize());
    suspendProcessing(false);
}

template <typename T>
void PluginProcessor::processBlockInternal(AudioBuffer<T>& buffer, MidiBuffer& midiMessages) {
    traceScope();

    auto traceCtx = TimeTrace::createTraceContext();
    m_processingDurationGlobal.reset();
    m_processingDurationLocal.reset();

    traceln("  proc: m_bypassWhenNotConnected=" << (int)m_bypassWhenNotConnected.load()
                                                << ", clientOk=" << (int)m_client->isReadyLockFree()
                                                << ", pluginsOk=" << (int)m_loadedPluginsOk);

    m_client->NON_REALTIME = isNonRealtime();
    if (isNonRealtime()) {
        waitForChain();
    }

    if (m_bypassWhenNotConnected &&
        (!m_client->isReadyLockFree() || !m_loadedPluginsOk || getNumOfLoadedPlugins() == 0)) {
        processBlockBypassed(buffer, midiMessages);
        return;
    }

    m_inBypass = false;

    traceCtx->add("pb_bypass_chk");

    ScopedNoDenormals noDenormals;
    auto totalNumInputChannels = getTotalNumInputChannels();
    auto totalNumOutputChannels = getTotalNumOutputChannels();

    if (totalNumInputChannels > buffer.getNumChannels()) {
        logln("error in processBlock: buffer has less channels than main input channels");
        totalNumInputChannels = buffer.getNumChannels();
    }
    if (totalNumOutputChannels > buffer.getNumChannels()) {
        logln("error in processBlock: buffer has less channels than main output channels");
        totalNumOutputChannels = buffer.getNumChannels();
    }

    AudioPlayHead::PositionInfo posInfo;

    if (auto* phead = getPlayHead()) {
        if (auto optPosInfo = phead->getPosition()) {
            posInfo = *optPosInfo;
        }
    }

    // buffer to be send
    int sendBufChannels = m_activeChannels.getNumActiveChannelsCombined();
    AudioBuffer<T>* sendBuffer;

    if (sendBufChannels != buffer.getNumChannels()) {
        // member buffer only grows, so no allocation on the audio thread once warmed up
        auto& tmpBuffer = [&]() -> AudioBuffer<T>& {
            if constexpr (std::is_same_v<T, float>) {
                return m_sendTmpBufferF;
            } else {
                return m_sendTmpBufferD;
            }
        }();
        tmpBuffer.setSize(sendBufChannels, buffer.getNumSamples(), false, false, true);
        sendBuffer = &tmpBuffer;
    } else {
        sendBuffer = &buffer;
    }

    auto transferMode = getTransferMode();
    bool transfer = transferMode == TM_ALWAYS;
    transfer |= transferMode == TM_WHEN_PLAYING && (posInfo.getIsPlaying() || posInfo.getIsRecording());

#if JucePlugin_IsSynth || JucePlugin_IsMidiEffect
    buffer.clear();

    bool midiIsCurrentlyPlaying = false;

    if (transferMode == TM_WITH_MIDI) {
        if (updateActiveMidiNotes(midiMessages, m_activeMidiNotes)) {
            m_midiIsPlaying = true;
            midiIsCurrentlyPlaying = true;
        }

        transfer |= m_midiIsPlaying;

        // keep transferring while the plugin UI is open
        transfer |= getActiveEditor() != nullptr;
    }
#else
    ignoreUnused(m_midiIsPlaying);
    ignoreUnused(m_blocksWithoutMidi);
#endif

    if (Tracer::isEnabled()) {
        auto timeInSamples = posInfo.getTimeInSamples();
        auto timeInSeconds = posInfo.getTimeInSeconds();

        traceln("  position: sample=" << (timeInSamples.hasValue() ? *timeInSamples : 0)
                                      << ", time=" << (timeInSeconds.hasValue() ? *timeInSeconds : 0) << "s, ply="
                                      << (int)posInfo.getIsPlaying() << ", rec=" << (int)posInfo.getIsRecording());
        traceln("  in/out buffer: channels=" << buffer.getNumChannels() << ", samples=" << buffer.getNumSamples()
                                             << ", addr=0x" << String::toHexString((uint64)&buffer));
        traceln("  send buffer: channels=" << sendBuffer->getNumChannels()
                                           << ", samples=" << sendBuffer->getNumSamples() << ", addr=0x"
                                           << String::toHexString((uint64)sendBuffer));
#if JucePlugin_IsSynth || JucePlugin_IsMidiEffect
        traceln("  midi buffer: num events=" << midiMessages.getNumEvents() << ", ply=" << (int)m_midiIsPlaying
                                             << ", crntly ply=" << (int)midiIsCurrentlyPlaying);
#endif
        traceln("  transfer: " << (transfer ? "YES" : "NO"));
    }

    traceCtx->add("pb_prep");

    int readTimeoutMs = 0;

    if (transfer) {
        if ((buffer.getNumChannels() > 0 && buffer.getNumSamples() > 0) || midiMessages.getNumEvents() > 0) {
            if (m_client->isReadyLockFree()) {
                auto streamer = m_client->getStreamer<T>();

                traceCtx->add("pb_get_streamer");

                if (nullptr != streamer && m_loadedPluginsOk) {
                    readTimeoutMs = streamer->getReadTimeoutMs();

                    m_channelMapper.map(&buffer, sendBuffer);

                    traceCtx->add("pb_ch_map");
                    traceCtx->startGroup();

                    if (m_streamStale.exchange(false)) {
                        streamer->muteBuffered();
                    }

                    // offline the values have to be on their way before the block they belong to
                    if (isNonRealtime() && m_paramsPending) {
                        flushParameterValues();
                    }

                    bool sendOk = streamer->send(*sendBuffer, midiMessages, posInfo);

                    traceCtx->finishGroup("pb_send");
                    traceCtx->startGroup();

                    if (sendOk) {
                        streamer->read(*sendBuffer, midiMessages);
                    }

                    traceCtx->finishGroup("pb_read");

                    m_channelMapper.mapReverse(sendBuffer, &buffer);

#if !JucePlugin_IsSynth && !JucePlugin_IsMidiEffect
                    // clear inactive outputs if we need no mapping, as the mapper takes care otherwise. Only now, the
                    // same channels can be active inputs
                    if (sendBuffer == &buffer) {
                        for (int ch = 0; ch < buffer.getNumChannels(); ch++) {
                            if (!m_activeChannels.isOutputActive(ch)) {
                                buffer.clear(ch, 0, buffer.getNumSamples());
                            }
                        }
                    }
#endif

                    traceCtx->add("pb_ch_map_reverse");

                    if (m_client->getLatencySamples() != getLatencySamples()) {
                        if (!m_latencyUpdatePending.exchange(true)) {
                            runOnMsgThreadAsync([this] { updateLatency(); });
                        }
                        traceCtx->add("pb_update_latency");
                    }
                } else {
                    traceln("no streamer");
                    buffer.clear();
                }
            } else {
                traceln("client not ready");
                buffer.clear();
            }
        }
#if JucePlugin_IsSynth || JucePlugin_IsMidiEffect
        if (transferMode == TM_WITH_MIDI) {
            if (midiIsCurrentlyPlaying) {
                m_blocksWithoutMidi = 0;
            } else {
                m_blocksWithoutMidi++;
            }

            if (!midiIsCurrentlyPlaying && m_blocksWithoutMidi > m_client->NUM_OF_BUFFERS && m_midiIsPlaying) {
                bool isSilence = true;

                for (int ch = 0; ch < buffer.getNumChannels(); ch++) {
                    auto mm = buffer.findMinMax(ch, 0, buffer.getNumSamples());
                    if (mm.getStart() != 0.0 || mm.getEnd() != 0.0) {
                        isSilence = false;
                        break;
                    }
                }

                if (isSilence) {
                    m_midiIsPlaying = false;
                }
            }
            traceCtx->add("pb_update_midi_state");
        }
#endif
    } else {
        m_streamStale = true;
        buffer.clear();
    }

    traceCtx->add("pb_finish");

    if (readTimeoutMs > 0) {
        traceCtx->summary(getLogTagSource(), "process block",
                          m_processingTraceTresholdMs > 0.0 ? m_processingTraceTresholdMs : readTimeoutMs);
    }

    m_processingDurationGlobal.update();
    m_processingDurationLocal.update();
}

bool PluginProcessor::updateActiveMidiNotes(const MidiBuffer& midi, bool (&activeNotes)[128]) {
    bool hasEvents = false;
    for (auto ev : midi) {
        hasEvents = true;
        auto msg = ev.getMessage();
        auto note = jlimit(0, 127, msg.getNoteNumber());
        if (msg.isNoteOn()) {
            activeNotes[note] = true;
        } else if (msg.isNoteOff()) {
            activeNotes[note] = false;
        } else if (msg.isAllNotesOff()) {
            memset(activeNotes, 0, sizeof(activeNotes));
        }
    }
    return hasEvents || std::any_of(std::begin(activeNotes), std::end(activeNotes), [](bool active) { return active; });
}

template <typename T>
void PluginProcessor::processBlockBypassedInternal(AudioBuffer<T>& buffer, AudioRingBuffer<T>& bypassBuffer) {
    traceScope();

    m_streamStale = true;

    if (getLatencySamples() == 0) {
        return;
    }

    ScopedNoDenormals noDenormals;
    auto totalNumInputChannels = getTotalNumInputChannels();
    auto totalNumOutputChannels = getTotalNumOutputChannels();

    if (totalNumInputChannels > buffer.getNumChannels()) {
        logln("buffer has less channels than main input channels");
        totalNumInputChannels = buffer.getNumChannels();
    }
    if (totalNumOutputChannels > buffer.getNumChannels()) {
        logln("buffer has less channels than main output channels");
        totalNumOutputChannels = buffer.getNumChannels();
    }

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i) {
        buffer.clear(i, 0, buffer.getNumSamples());
    }

    std::lock_guard<std::mutex> lock(m_bypassBufferMtx);

    if (bypassBuffer.getNumChannels() < totalNumOutputChannels) {
        logln("bypass buffer has less channels than needed");
        for (auto i = 0; i < totalNumOutputChannels; ++i) {
            buffer.clear(i, 0, buffer.getNumSamples());
        }
        return;
    }

    if (!std::exchange(m_inBypass, true)) {
        // what is left from the last bypass is old audio, the delay stays the same
        bypassBuffer.clear();
    }

    bypassBuffer.process(buffer.getArrayOfWritePointers(), buffer.getNumSamples());
}

void PluginProcessor::updateLatency() {
    traceScope();
    m_latencyUpdatePending = false;
    if (!m_prepared) {
        return;
    }

    int samples = jmax(0, m_client->getLatencySamples());
    logln("updating latency samples to " << samples);
    int channels = getTotalNumOutputChannels();

    // size the bypass delay before the host learns about the new latency
    {
        std::lock_guard<std::mutex> lock(m_bypassBufferMtx);
        m_bypassBufferF.resize(channels, samples * 2);
        m_bypassBufferF.clear();
        m_bypassBufferF.setReadOffset(samples);
        m_bypassBufferD.resize(channels, samples * 2);
        m_bypassBufferD.clear();
        m_bypassBufferD.setReadOffset(samples);
    }

    setLatencySamples(samples);
}

bool PluginProcessor::hasEditor() const { return true; }

AudioProcessorEditor* PluginProcessor::createEditor() { return new PluginEditor(*this); }

void PluginProcessor::getStateInformation(MemoryBlock& destData) {
    traceScope();
    auto j = getState(true);
    auto dump = j.dump();
    destData.append(dump.data(), dump.length());
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes) {
    traceScope();

    std::string dump(static_cast<const char*>(data), (size_t)sizeInBytes);
    try {
        json j = json::parse(dump);
        setState(j);
    } catch (json::parse_error& e) {
        logln("parsing state info failed: " << e.what());
    }
}

bool PluginProcessor::addLoadedPlugin(int idx, LoadedPlugin& p, AutomationParams& automationParams) {
    logln("loading " << p.name << " (" << p.id << ")... ");
    p.scApplied = false;  // a freshly loaded server plugin starts with no extra capture area
    bool scDisabled;
    bool wasReady = m_client->isReadyLockFree();
    // a plugin that takes down the connection twice would make the reload repeat forever. Loading it with an empty id
    // fails right away and still keeps its slot in the server chain.
    bool skip = p.loadTimeouts >= 2;
    p.ok = m_client->addPlugin(skip ? String() : p.id, p.presets, p.params, p.hasEditor, scDisabled, p.settings,
                               p.layout, p.monoChannels.toInt(), p.error);
    if (skip && !p.ok) {
        p.error = "not loaded: the server did not answer twice while loading this plugin";
    } else if (!p.ok && wasReady && !m_client->isReadyLockFree()) {
        p.loadTimeouts++;
    }
    if (p.ok) {
        logln("...ok");
        p.loadTimeouts = 0;
        if (p.bypassed) {
            logln("bypassing plugin " << idx);
            m_client->bypassPlugin(idx);
        }
        for (size_t ch = 0; ch < p.params.size(); ch++) {
            for (auto& param : p.params[ch]) {
                if (param.automationSlot > -1) {
                    if (param.automationSlot < m_numberOfAutomationSlots) {
                        automationParams.push_back({idx, (int)ch, param.idx, param.automationSlot});
                    } else {
                        param.automationSlot = -1;
                    }
                }
            }
        }
    } else {
        logln("...failed: " << p.error);
    }
    return p.ok;
}

json PluginProcessor::getState(bool withActiveServer) {
    traceScope();
    json j;
    j["version"] = 6;
    j["Mode"] = m_mode.toStdString();

    if (withActiveServer) {
        j["activeServerStr"] = m_client->getServer().serialize().toStdString();
    }

    j["ActiveChannels"] = m_activeChannels.toInt();
    j["NumberOfBuffers"] = getNumBuffers();
    j["LatencySamplesManual"] = m_client->getLatencySamplesManual();

    if (m_customBlockSize > 0) {
        j["CustomBlockSize"] = m_customBlockSize;
    }

    auto jplugs = json::array();
    {
        std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
        for (int i = 0; i < (int)m_loadedPlugins.size(); i++) {
            auto& plug = m_loadedPlugins[(size_t)i];
            // a failed slot has no plugin on the server, keep its saved settings for a server that has it
            if (m_loadedPluginsOk && plug.ok && m_client->isReadyLockFree()) {
                auto settings = m_client->getPluginSettings(i);
                if (!m_client->isReadyLockFree()) {
                    logln("error in getState: getPluginSettings for " << plug.name << " (" << plug.id << ") failed");
                }
                if (settings.length() > 0) {
                    plug.settings = std::move(settings);
                }
            }
            jplugs.push_back(plug.toJson());
        }
    }
    j["loadedPlugins"] = jplugs;

    return j;
}

bool PluginProcessor::setState(const json& j) {
    traceScope();

    int version = jsonGetValue(j, "version", 0);

    if (jsonHasValue(j, "Mode")) {
        String mode = jsonGetValue(j, "Mode", String());
        if (m_mode != mode) {
            logln("error: mode mismatch, not setting state: cannot load  mode " << mode << " into " << m_mode
                                                                                << " plugin");
            return false;
        }
    }

    String activeServerStr = jsonGetValue(j, "activeServerStr", String());
    int activeServer = jsonGetValue(j, "activeServer", -1);

    // the server reads the channel mask only at the handshake
    bool channelsChanged = false;

    if (jsonHasValue(j, "ActiveChannels")) {
        auto oldChannels = m_activeChannels.toInt();
        suspendProcessing(true);
        m_activeChannels = jsonGetValue(j, "ActiveChannels", (uint64)3);
        m_channelMapper.createPluginMapping(m_activeChannels);
        suspendProcessing(false);
        channelsChanged = m_activeChannels.toInt() != oldChannels;
    }

    if (jsonHasValue(j, "NumberOfBuffers") && m_bufferSizeByPlugin) {
        int numBuffers = jsonGetValue(j, "NumberOfBuffers", Defaults::DEFAULT_NUM_OF_BUFFERS);
        // setNumBuffers reconnects, which is needless when nothing changes
        if (numBuffers != getNumBuffers()) {
            setNumBuffers(numBuffers);
        }
    }

    if (jsonHasValue(j, "LatencySamplesManual")) {
        m_client->setLatencySamplesManual(jsonGetValue(j, "LatencySamplesManual", m_client->getLatencySamplesManual()));
        updateLatency();
    }

    if (m_bufferSizeByPlugin) {
        // only saved if set, the default for new instances must not change the latency of an existing session
        m_customBlockSize = jsonGetValue(j, "CustomBlockSize", 0);
    }

    String requestedServer = activeServerStr;
    auto servers = getServers();
    if (requestedServer.isEmpty() && activeServer > -1 && activeServer < servers.size()) {
        requestedServer = servers[activeServer];
    }

    if (m_loadedPluginsOk && m_client->isReadyLockFree() && !m_client->isReconnectPending() &&
        !channelsChanged && (requestedServer.isEmpty() || isActiveServer(ServerInfo(requestedServer)))) {
        std::vector<LoadedPlugin> next;
        if (jsonHasValue(j, "loadedPlugins")) {
            for (auto& plug : j["loadedPlugins"]) {
                next.emplace_back(plug, version);
            }
        }
        reloadChangedPlugins(next);
    } else {
        {
            std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
            m_loadedPluginsCount = 0;
            m_loadedPlugins.clear();
            m_loadedPluginsOk = false;
            m_activePlugin = -1;
            if (jsonHasValue(j, "loadedPlugins")) {
                for (auto& plug : j["loadedPlugins"]) {
                    m_loadedPlugins.emplace_back(plug, version);
                    m_loadedPluginsCount++;
                }
            }
            // the slots of the old chain are gone, onConnect assigns the ones of the new chain
            for (auto* p : getParameters()) {
                if (auto* param = dynamic_cast<Parameter*>(p)) {
                    param->reset();
                }
            }
        }
        updateHostDisplay();

        if (requestedServer.isNotEmpty()) {
            m_client->setServer(requestedServer);
            m_client->reconnect();
        } else if (channelsChanged || m_client->isReadyLockFree()) {
            m_client->reconnect();
        }
    }

    runOnMsgThreadAsync([this] {
        if (auto* e = dynamic_cast<PluginEditor*>(getActiveEditor())) {
            e->updateState();
        }
    });

    return true;
}

bool PluginProcessor::isActiveServer(const ServerInfo& srv) {
    // ServerInfo::matches falls back to name and ID, which can be equal for unnamed servers on different hosts
    auto active = m_client->getServer();
    if (srv.getUUID() != Uuid::null() && active.getUUID() != Uuid::null()) {
        return srv.getUUID() == active.getUUID();
    }
    return srv.getHostAndID() == active.getHostAndID();
}

void PluginProcessor::reloadChangedPlugins(std::vector<LoadedPlugin>& next) {
    traceScope();

    // shortcut: only the common prefix of the chain is kept, a plugin inserted or removed in the middle reloads
    // everything after it; upgrade to a real diff if users reorder chains through presets
    struct Kept {
        int idx;
        String settings;
        bool bypassed;
    };
    std::vector<Kept> kept;
    std::vector<std::tuple<int, int, int>> toDisable;
    AutomationParams automationParams;
    int oldCount;
    size_t keep;
    {
        std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
        keep = getReusablePrefix(m_loadedPlugins, next);
        oldCount = (int)m_loadedPlugins.size();
        for (size_t i = 0; i < keep; i++) {
            auto& cur = m_loadedPlugins[i];
            auto& nxt = next[i];
            kept.push_back({(int)i, nxt.settings, nxt.bypassed});
            if (nxt.settings.isNotEmpty()) {
                cur.settings = nxt.settings;
            }
            for (size_t ch = 0; ch < cur.params.size(); ch++) {
                for (auto& p : cur.params[ch]) {
                    if (p.automationSlot > -1) {
                        toDisable.push_back({(int)i, (int)ch, p.idx});
                    }
                }
                if (ch < nxt.params.size()) {
                    for (auto& p : nxt.params[ch]) {
                        if (p.automationSlot > -1 && p.automationSlot < m_numberOfAutomationSlots && p.idx > -1 &&
                            p.idx < (int)cur.params[ch].size()) {
                            automationParams.push_back({(int)i, (int)ch, p.idx, p.automationSlot});
                        }
                    }
                }
            }
        }
    }

    for (auto& d : toDisable) {
        disableParamAutomation(std::get<0>(d), std::get<1>(d), std::get<2>(d));
    }

    for (auto& k : kept) {
        if (k.settings.isNotEmpty()) {
            m_client->setPluginSettings(k.idx, k.settings);
        }
        if (k.bypassed != isBypassed(k.idx)) {
            if (k.bypassed) {
                bypassPlugin(k.idx);
            } else {
                unbypassPlugin(k.idx);
            }
        }
    }

    for (int i = oldCount - 1; i >= (int)keep; i--) {
        unloadPlugin(i);
    }

    bool updLatency = false;
    for (size_t i = keep; i < next.size(); i++) {
        // suspend before taking the mutex, like loadPlugin does, to not wait on the audio thread while holding it
        suspendProcessing(true);
        {
            std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
            m_loadedPlugins.push_back(std::move(next[i]));
            m_loadedPluginsCount++;
            if (addLoadedPlugin((int)m_loadedPlugins.size() - 1, m_loadedPlugins.back(), automationParams)) {
                updLatency = true;
            }
        }
        suspendProcessing(false);
    }
    m_client->setLoadedPluginsString(getLoadedPluginsString());
    if (updLatency) {
        updateLatency();
    }

    runOnMsgThreadAsync([this, automationParams] {
        traceScope();
        for (auto& ap : automationParams) {
            enableParamAutomation(std::get<0>(ap), std::get<1>(ap), std::get<2>(ap), std::get<3>(ap));
        }
    });
}

void PluginProcessor::sync() {
    traceScope();
    traceln("sync mode is " << m_syncRemote);
    if ((m_syncRemote == SYNC_ALWAYS || (m_syncRemote == SYNC_WITH_EDITOR && nullptr != getActiveEditor()))) {
        // called every 10s. Fetching a state is costly for the server, the plugins nobody edits are only fetched about
        // once a minute.
        fetchPluginSettings(m_syncCount++ % 6 == 0);
    }
}

void PluginProcessor::fetchPluginSettings(bool all) {
    traceScope();
    // held across the requests: the chain must not be reordered in between
    std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
    if (!m_loadedPluginsOk) {
        return;
    }
    for (int i = 0; i < (int)m_loadedPlugins.size(); i++) {
        auto& plug = m_loadedPlugins[(size_t)i];
        if (plug.ok && (all || i == m_activePlugin || plug.needsFetch || plug.settings.isEmpty())) {
            auto settings = m_client->getPluginSettings(i);
            if (settings.length() > 0) {
                plug.settings = std::move(settings);
                // the active one gets fetched once more after it lost the focus
                plug.needsFetch = i == m_activePlugin;
            }
        }
    }
}

void PluginProcessor::autoRetry() {
    traceScope();
    if (m_loadedPluginsOk) {
        // retry if the sandbox failed to initialize, as when a session loads many plugins, we might see timeouts
        // occasionally
        if (m_autoReconnects < 3) {
            bool reconnect = false;

            {
                std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);

                for (int i = 0; i < (int)m_loadedPlugins.size(); i++) {
                    auto& plug = m_loadedPlugins[(size_t)i];
                    if (!plug.ok) {
                        if (plug.error.startsWith("failed to initialize sandbox") ||
                            plug.error.startsWith("failed loading plugin") ||
                            plug.error.startsWith("failed to finish load: timeout before") ||
                            plug.error.startsWith("seems like the plugin") ||
                            plug.error == "failed to get result: E_TIMEOUT") {
                            reconnect = true;
                        } else {
                            reconnect = false;
                            break;
                        }
                    }
                }
            }

            if (reconnect) {
                m_autoReconnects++;
                logln("auto retry, " << (3 - m_autoReconnects) << " attempts left");
                m_client->reconnect();
            }
        }
    }
}

std::vector<ServerPlugin> PluginProcessor::getPlugins(const String& type) const {
    traceScope();
    std::vector<ServerPlugin> ret;
    for (auto& plugin : getPlugins()) {
        if (!plugin.getType().compare(type)) {
            ret.push_back(plugin);
        }
    }
    return ret;
}

std::set<String> PluginProcessor::getPluginTypes() const {
    traceScope();
    std::set<String> ret;
    for (auto& plugin : m_client->getPlugins()) {
        ret.insert(plugin.getType());
    }
    return ret;
}

bool PluginProcessor::loadPlugin(const ServerPlugin& plugin, const String& layout, uint64 monoChannels, String& err) {
    traceScope();

    StringArray presets;
    Client::ParameterByChannelList params;
    bool hasEditor, scDisabled;

    logln("loading " << plugin.getName() << " (" << plugin.getId() << ")...");

    ChannelSet monoChannelSet(monoChannels, 0, m_client->getChannelsOut());

    if (layout == "Multi-Mono" && monoChannels == 0) {
        monoChannelSet.setOutputRangeActive();
        monoChannels = monoChannelSet.toInt();
    }

    bool wasReady = m_client->isReadyLockFree();
    suspendProcessing(true);
    bool success =
        m_client->addPlugin(plugin.getId(), presets, params, hasEditor, scDisabled, {}, layout, monoChannels, err);
    suspendProcessing(false);

    if (success) {
        logln("...ok");
    } else {
        logln("...error: " << err);
    }

    {
        std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
        m_loadedPlugins.emplace_back(plugin.getId(), plugin.getIdDeprecated(), plugin.getName(), layout, monoChannelSet,
                                     0, "", presets, params, false, hasEditor, success, err);
        if (!success && wasReady && !m_client->isReadyLockFree()) {
            m_loadedPlugins.back().loadTimeouts = 1;
        }
        m_loadedPluginsCount++;
    }

    if (success) {
        updateLatency();
        updateRecents(plugin);
        if (scDisabled && m_showSidechainDisabledInfo) {
            struct cb : ModalComponentManager::Callback {
                PluginProcessor* p;
                cb(PluginProcessor* p_) : p(p_) {}
                void modalStateFinished(int returnValue) override {
                    if (returnValue == 0) {
                        p->m_showSidechainDisabledInfo = false;
                        p->saveConfig();
                    }
                }
            };
            AlertWindow::showOkCancelBox(AlertWindow::InfoIcon, "Sidechain Disabled",
                                         "The server had to disable the sidechain input of the chain to make >" +
                                             plugin.getName() +
                                             "< load.\n\nPress CANCEL to permanently hide this message.",
                                         "OK", "Cancel", nullptr, new cb(this));
        }
    }
    m_client->setLoadedPluginsString(getLoadedPluginsString());
    return success;
}

void PluginProcessor::unloadPlugin(int idx) {
    traceScope();

    auto& loadedPlug = getLoadedPlugin(idx);

    for (size_t ch = 0; ch < loadedPlug.params.size(); ch++) {
        for (auto& p : loadedPlug.params[ch]) {
            if (p.automationSlot > -1) {
                disableParamAutomation(idx, (int)ch, p.idx);
            }
        }
    }

    // server chain and local list change under one lock, sync() would mix up the slots in between
    suspendProcessing(true);
    {
        std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
        m_client->delPlugin(idx);

        if (idx == m_activePlugin) {
            m_activePlugin = -1;
        } else if (idx < m_activePlugin) {
            m_activePlugin--;
        }

        int i = 0;
        for (auto it = m_loadedPlugins.begin(); it < m_loadedPlugins.end();) {
            if (i++ == idx) {
                it = m_loadedPlugins.erase(it);
                m_loadedPluginsCount--;
            } else {
                it++;
            }
        }

        // the slots behind the removed one moved up, their host automation has to follow
        for (auto* p : getParameters()) {
            if (auto* param = dynamic_cast<Parameter*>(p)) {
                if (param->m_idx > idx) {
                    param->m_idx--;
                }
            }
        }
    }
    suspendProcessing(false);
    updateLatency();

    m_client->setLoadedPluginsString(getLoadedPluginsString());
}

String PluginProcessor::getLoadedPluginsString() const {
    traceScope();
    String ret;
    bool first = true;
    std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
    for (auto& p : m_loadedPlugins) {
        if (first) {
            first = false;
        } else {
            ret << " > ";
        }
        ret << p.name;
    }
    return ret;
}

void PluginProcessor::editPlugin(int idx, int channel, int x, int y) {
    traceScope();
    logln("edit plugin " << idx << ": channel=" << channel << ", position=" << x << "x" << y);
    if (!m_genericEditor && getLoadedPlugin(idx).ok) {
        m_client->editPlugin(idx, channel, x, y);
        // the server applies the message to the plugin whose editor was just opened
        auto& plug = getLoadedPlugin(idx);
        if (!plug.scApplied) {
            plug.scApplied = true;
            if (plug.scArea > 0) {
                m_client->updateScreenCaptureArea(plug.scArea);
            }
            if (plug.scFullscreen) {
                m_client->updateScreenCaptureArea(Defaults::SCAREA_FULLSCREEN);
            }
        }
    }
    std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
    auto& plug = getLoadedPluginNoLock(idx);
    plug.activeChannel = channel;
    plug.needsFetch = true;
    m_activePlugin = idx;
}

void PluginProcessor::hidePlugin(bool updateServer) {
    traceScope();
    if (m_activePlugin < 0) {
        return;
    }
    logln("hiding plugin: active plugin " << m_activePlugin.load() << ", "
                                          << (updateServer ? "updating server" : "not updating server"));
    if (updateServer) {
        m_client->hidePlugin();
    }
    m_lastActivePlugin = m_activePlugin;
    m_activePlugin = -1;
    // without an open editor sync() does not run (by default), a reload would restore stale settings
    m_client->requestSettingsFetch();
}

void PluginProcessor::hidePluginFromServer(int idx) {
    if (m_activePlugin == idx) {
        runOnMsgThreadAsync([this, idx] {
            if (auto* e = dynamic_cast<PluginEditor*>(getActiveEditor())) {
                e->hidePluginFromServer(idx);
                m_activePlugin = -1;
            }
        });
    }
}

void PluginProcessor::enableMonoChannel(int idx, int channel) {
    auto& loadedPlug = getLoadedPlugin(idx);
    loadedPlug.monoChannels.setOutputActive(channel);
    m_client->setMonoChannels(idx, loadedPlug.monoChannels.toInt());
}

void PluginProcessor::disableMonoChannel(int idx, int channel) {
    auto& loadedPlug = getLoadedPlugin(idx);
    loadedPlug.monoChannels.setOutputActive(channel, false);
    m_client->setMonoChannels(idx, loadedPlug.monoChannels.toInt());
}

String PluginProcessor::getPluginChannelName(int ch) {
    auto layout = getBusesLayout();
    if (ch > -1 && ch < getLayoutNumChannels(layout, false)) {
        int c = 0;
        int idx = 0;
        int chIdx = -1;
        while (chIdx < 0) {
            if (ch < c + layout.outputBuses[idx].size()) {
                chIdx = ch - c;
            } else {
                c += layout.outputBuses[idx].size();
                idx++;
            }
        }
        auto ct = layout.outputBuses[idx].getTypeOfChannel(chIdx);
        return AudioChannelSet::getAbbreviatedChannelTypeName(ct);
    } else {
        return String(ch);
    }
}

StringArray PluginProcessor::getOutputChannelNames() const {
    StringArray ret;
    auto layout = getBusesLayout();
    for (auto& bus : layout.outputBuses) {
        for (int ch = 0; ch < bus.size(); ch++) {
            ret.add(AudioChannelSet::getAbbreviatedChannelTypeName(bus.getTypeOfChannel(ch)));
        }
    }
    return ret;
}

bool PluginProcessor::isBypassed(int idx) {
    traceScope();
    std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
    if (idx > -1 && idx < (int)m_loadedPlugins.size()) {
        return m_loadedPlugins[(size_t)idx].bypassed;
    }
    return false;
}

void PluginProcessor::bypassPlugin(int idx) {
    traceScope();
    bool updateServer = false;
    {
        std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
        if (idx > -1 && idx < (int)m_loadedPlugins.size()) {
            logln("bypassing plugin " << idx);
            m_loadedPlugins[(size_t)idx].bypassed = true;
            updateServer = true;
        } else {
            logln("failed to bypass plugin " << idx << ": out of range");
        }
    }
    if (updateServer) {
        m_client->bypassPlugin(idx);
    }
}

void PluginProcessor::unbypassPlugin(int idx) {
    traceScope();
    bool updateServer = false;
    {
        std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
        if (idx > -1 && idx < (int)m_loadedPlugins.size()) {
            logln("unbypassing plugin " << idx);
            m_loadedPlugins[(size_t)idx].bypassed = false;
            updateServer = true;
        } else {
            logln("failed to unbypass plugin " << idx << ": out of range");
        }
    }
    if (updateServer) {
        m_client->unbypassPlugin(idx);
    }
}

void PluginProcessor::exchangePlugins(int idxA, int idxB) {
    traceScope();
    bool idxOk = false;
    {
        std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
        idxOk = idxA > -1 && idxA < (int)m_loadedPlugins.size() && idxB > -1 && idxB < (int)m_loadedPlugins.size();
    }
    if (idxOk) {
        logln("exchanging plugins " << idxA << " and " << idxB);
        suspendProcessing(true);
        {
            std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
            m_client->exchangePlugins(idxA, idxB);
            std::swap(m_loadedPlugins[(size_t)idxA], m_loadedPlugins[(size_t)idxB]);
            if (idxA == m_activePlugin) {
                m_activePlugin = idxB;
            } else if (idxB == m_activePlugin) {
                m_activePlugin = idxA;
            }
            for (auto* p : getParameters()) {
                auto* param = dynamic_cast<Parameter*>(p);
                if (param->m_idx == idxA) {
                    param->m_idx = idxB;
                } else if (param->m_idx == idxB) {
                    param->m_idx = idxA;
                }
            }
        }
        suspendProcessing(false);
    } else {
        logln("failed to exchange plugins " << idxA << " and " << idxB << ": out of range");
    }
}

bool PluginProcessor::enableParamAutomation(int idx, int channel, int paramIdx, int slot) {
    traceScope();
    {
        std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
        if (!enableParamAutomationNoLock(idx, channel, paramIdx, slot)) {
            return false;
        }
    }
    updateHostDisplay();
    return true;
}

bool PluginProcessor::enableParamAutomationNoLock(int idx, int channel, int paramIdx, int slot) {
    traceScope();
    logln("enabling automation for plugin idx=" << idx << ", channel=" << channel << ", param index=" << paramIdx
                                                << ", slot=" << slot);
    // can run async after the assignment was collected, the chain might have changed since
    auto* param = findParameterNoLock(idx, channel, paramIdx);
    if (nullptr == param) {
        logln("failed to enable automation: no such parameter");
        return false;
    }
    // the configured number of slots can grow at runtime, the parameters are only created once
    int numSlots = jmin(m_numberOfAutomationSlots, getParameters().size());
    Parameter* pparam = nullptr;
    if (slot == -1) {
        for (slot = 0; slot < numSlots; slot++) {
            pparam = dynamic_cast<Parameter*>(getParameters()[slot]);
            if (pparam->m_idx == -1) {
                logln("  using slot " << slot);
                break;
            }
        }
    } else {
        pparam = dynamic_cast<Parameter*>(getParameters()[slot]);
    }
    if (nullptr != pparam && slot >= 0 && slot < numSlots) {
        pparam->m_idx = idx;
        pparam->m_channel = channel;
        pparam->m_paramIdx = paramIdx;
        pparam->m_value = param->currentValue;
        param->automationSlot = slot;
        return true;
    }
    logln("failed to enable automation: no slot available, "
          << "you can increase the value for NumberOfAutomationSlots in the config");
    return false;
}

void PluginProcessor::disableParamAutomation(int idx, int channel, int paramIdx) {
    traceScope();
    logln("disabling automation for plugin idx=" << idx << ", channel=" << channel << ", param index=" << paramIdx);
    {
        std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
        // the params of a failed slot come from the saved state, so nothing here is guaranteed to exist
        if (idx < 0 || idx >= (int)m_loadedPlugins.size()) {
            return;
        }
        auto& params = m_loadedPlugins[(size_t)idx].params;
        if (channel < 0 || channel >= (int)params.size() || paramIdx < 0 ||
            paramIdx >= (int)params[(size_t)channel].size()) {
            return;
        }
        auto& param = params[(size_t)channel][(size_t)paramIdx];
        if (param.automationSlot > -1 && param.automationSlot < getParameters().size()) {
            auto* pparam = dynamic_cast<Parameter*>(getParameters()[param.automationSlot]);
            if (pparam != nullptr && pparam->m_idx == idx && pparam->m_channel == channel &&
                pparam->m_paramIdx == paramIdx) {
                pparam->reset();
            }
        }
        param.automationSlot = -1;
    }
    updateHostDisplay();
}

void PluginProcessor::getAllParameterValues(int idx) {
    traceScope();
    logln("reading all parameter values for plugin " << idx);
    std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
    if (idx > -1 && idx < (int)m_loadedPlugins.size()) {
        auto& params = m_loadedPlugins[(size_t)idx].params;
        // a failed slot sends no values, waiting for them would break the connection
        bool ok = m_loadedPlugins[(size_t)idx].ok;
        int count = ok && params.size() > 0 ? (int)(params.size() * params[0].size()) : 0;
        for (auto& res : m_client->getAllParameterValues(idx, count)) {
            if (res.channel > -1 && res.channel < (int)params.size() && res.idx > -1 &&
                res.idx < (int)params[(size_t)res.channel].size()) {
                auto& param = params[(size_t)res.channel][(size_t)res.idx];
                if (param.idx == res.idx) {
                    param.currentValue = (float)res.value;
                } else {
                    logln("getAllParameterValues error: index mismatch in getAllParameterValues");
                }
            }
        }
    } else {
        logln("getAllParameterValues failed: idx " << idx << " out of range");
    }
}

void PluginProcessor::updateParameterValue(int idx, int channel, int paramIdx, float val, bool updateServer) {
    traceScope();
    runOnMsgThreadAsync([this, idx, channel, paramIdx, val, updateServer] {
        traceScope();

        int slot = -1;
        bool changed = false;

        {
            std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
            if (idx < 0 || idx >= (int)m_loadedPlugins.size()) {
                logln("updateParameterValue failed: idx " << idx << " out of range");
                return;
            }
            if (channel < 0 || channel >= (int)m_loadedPlugins[(size_t)idx].params.size()) {
                logln("updateParameterValue failed: channel " << channel << " out of range");
                return;
            }
            if (paramIdx < 0 || paramIdx >= (int)m_loadedPlugins[(size_t)idx].params[(size_t)channel].size()) {
                logln("updateParameterValue failed: paramIdx " << paramIdx << " out of range");
                return;
            }
            auto& param = m_loadedPlugins[(size_t)idx].params[(size_t)channel][(size_t)paramIdx];
            if (param.currentValue != val) {
                param.currentValue = val;
                changed = true;
            }
            slot = param.automationSlot;
        }

        if (changed) {
            logln("parameter update (slot=" << slot << ", index=" << idx << ", channel=" << channel
                                            << ", param index=" << paramIdx << ") new value is " << val << " ["
                                            << (updateServer && slot < 0 ? "" : "NOT ") << "updating server]");
        }

        if (slot > -1) {
            auto* pparam = dynamic_cast<Parameter*>(getParameters()[slot]);
            if (nullptr != pparam) {
                // this will trigger the server update as well, need to call this on the message thread or automation
                // recording does not work for VST3
                pparam->setValueNotifyingHost(val);
                return;
            }
        } else {
            if (changed) {
                logln("parameter update ignored: unassigned parameter");
                // no host parameter changed, so tell the host the session is dirty (#1313)
                updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
            }
        }

        if (updateServer) {
            m_client->setParameterValue(idx, channel, paramIdx, val);
        }
    });
}

void PluginProcessor::updateParameterGestureTracking(int idx, int channel, int paramIdx, bool starting) {
    traceScope();
    runOnMsgThreadAsync([this, idx, channel, paramIdx, starting] {
        traceScope();

        int slot = -1;

        {
            std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
            if (idx < 0 || idx >= (int)m_loadedPlugins.size()) {
                logln("updateParameterGestureTracking failed: idx " << idx << " out of range");
                return;
            }
            if (channel < 0 || channel >= (int)m_loadedPlugins[(size_t)idx].params.size()) {
                logln("updateParameterGestureTracking failed: channel " << channel << " out of range");
                return;
            }
            if (paramIdx < 0 || paramIdx >= (int)m_loadedPlugins[(size_t)idx].params[(size_t)channel].size()) {
                logln("updateParameterGestureTracking failed: paramIdx " << paramIdx << " out of range");
                return;
            }
            auto& param = m_loadedPlugins[(size_t)idx].params[(size_t)channel][(size_t)paramIdx];
            slot = param.automationSlot;
        }

        if (slot > -1) {
            auto* pparam = dynamic_cast<Parameter*>(getParameters()[slot]);
            if (nullptr != pparam) {
                logln("parameter (slot=" << pparam->m_slotId << ", index=" << pparam->m_idx
                                         << ", channel=" << pparam->m_channel << ", param index=" << pparam->m_paramIdx
                                         << ") " << (starting ? "begin" : "end") << " gesture");
                // need to call this on the message thread or automation recording does not work for VST3
                if (starting) {
                    pparam->beginChangeGesture();
                } else {
                    pparam->endChangeGesture();
                }
            }
        }
    });
}

void PluginProcessor::updatePluginStatus(int idx, bool ok, const String& err) {
    {
        std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);

        if (idx < 0 || idx >= (int)m_loadedPlugins.size()) {
            logln("updatePluginStatus failed: idx out of range");
            return;
        }

        auto& plug = m_loadedPlugins[(size_t)idx];
        plug.ok = ok;
        plug.error = err;
    }

    runOnMsgThreadAsync([this, idx, ok, err] {
        if (auto* e = dynamic_cast<PluginEditor*>(getActiveEditor())) {
            e->updatePluginStatus(idx, ok, err);
        }
    });
}

void PluginProcessor::parameterValueChanged(int parameterIndex, float /* newValue */) {
    traceScope();
    // hosts call this on the audio thread, the generic editor is updated from the timer
    if (auto* pparam = dynamic_cast<Parameter*>(getParameters()[parameterIndex])) {
        pparam->m_editorDirty = true;
        m_anyEditorDirty = true;  // after the flag of the parameter, the timer reads them the other way round
    }
}

void PluginProcessor::timerCallback() {
    if (m_paramsPending) {
        flushParameterValues();
    }

    if (!m_anyEditorDirty.exchange(false)) {
        return;
    }

    auto* e = dynamic_cast<PluginEditor*>(getActiveEditor());
    for (auto* p : getParameters()) {
        auto* pparam = dynamic_cast<Parameter*>(p);
        if (nullptr == pparam || !pparam->m_editorDirty.exchange(false) || nullptr == e) {
            continue;
        }
        bool updated = false;
        {
            std::lock_guard<std::mutex> lock(m_loadedPluginsSyncMtx);
            auto& plugin = getLoadedPluginNoLock(m_activePlugin);
            if (m_activePlugin == pparam->m_idx && plugin.activeChannel == pparam->m_channel) {
                if (auto* param = pparam->findParam()) {
                    param->currentValue = pparam->m_value;
                    updated = true;
                }
            }
        }
        if (updated) {
            e->updateParamValue(pparam->m_paramIdx);
        }
    }
}

void PluginProcessor::flushParameterValues() {
    traceScope();
    std::lock_guard<std::mutex> lock(m_paramFlushMtx);
    // not connected: the values stay pending and are sent once the chain is back
    if (!m_client->isReadyLockFree() || !m_loadedPluginsOk) {
        return;
    }
    m_paramsPending = false;
    for (auto* p : getParameters()) {
        if (auto* param = dynamic_cast<Parameter*>(p)) {
            float value = param->m_pending.exchange(-1.0f);
            if (value >= 0.0f) {
                m_client->setParameterValue(param->m_idx, param->m_channel, param->m_paramIdx, value);
            }
        }
    }
}

void PluginProcessor::waitForChain() {
    auto isLoaded = [this] {
        return m_client->isReadyLockFree() && !m_client->isReconnectPending() && m_loadedPluginsOk;
    };

    if (isLoaded()) {
        m_offlineWaitFailed = false;
        return;
    }

    // after one timeout don't stall every following block
    if (m_offlineWaitFailed || !m_prepared || !m_client->getServer().isValid()) {
        return;
    }

    logln("offline rendering: waiting for the plugin chain");
    auto timeout = (uint32)m_client->LOAD_PLUGIN_TIMEOUT * (uint32)(1 + getNumOfLoadedPlugins());
    auto start = Time::getMillisecondCounter();
    while (!isLoaded() && Time::getMillisecondCounter() - start < timeout) {
        Thread::sleep(10);
    }

    m_offlineWaitFailed = !isLoaded();
    if (m_offlineWaitFailed) {
        logln("error: offline rendering: the plugin chain did not load in time");
    }
}

void PluginProcessor::delServer(const String& s) {
    traceScope();
    logln("deleting server " << s);
    saveConfig(-1, false, {}, s);
}

void PluginProcessor::increaseSCArea() {
    traceScope();
    logln("increasing screen capturing area by +" << Defaults::SCAREA_STEPS << "px");
    m_client->updateScreenCaptureArea(Defaults::SCAREA_STEPS);
    getLoadedPlugin(m_activePlugin).scArea += Defaults::SCAREA_STEPS;
}

void PluginProcessor::decreaseSCArea() {
    traceScope();
    logln("decreasing screen capturing area by -" << Defaults::SCAREA_STEPS << "px");
    m_client->updateScreenCaptureArea(-Defaults::SCAREA_STEPS);
    // clamped at 0 like Processor::updateScreenCaptureArea on the server
    auto& plug = getLoadedPlugin(m_activePlugin);
    plug.scArea = jmax(0, plug.scArea - Defaults::SCAREA_STEPS);
}

void PluginProcessor::toggleFullscreenSCArea() {
    traceScope();
    logln("toggle fullscreen for screen capturing area");
    m_client->updateScreenCaptureArea(Defaults::SCAREA_FULLSCREEN);
    auto& plug = getLoadedPlugin(m_activePlugin);
    plug.scFullscreen = !plug.scFullscreen;
}

void PluginProcessor::storeSettingsA() {
    traceScope();
    if (m_activePlugin < 0 || !m_client->isReadyLockFree()) {
        return;
    }
    auto settings = m_client->getPluginSettings(m_activePlugin);
    if (!m_client->isReadyLockFree()) {
        logln("error in storeSettingsA: getPluginSettings for idx " << m_activePlugin << " failed");
    }
    if (settings.length() > 0) {
        m_settingsA = std::move(settings);
    } else {
        logln("warning: empty settings A");
    }
}

void PluginProcessor::storeSettingsB() {
    traceScope();
    if (m_activePlugin < 0 || !m_client->isReadyLockFree()) {
        return;
    }
    auto settings = m_client->getPluginSettings(m_activePlugin);
    if (!m_client->isReadyLockFree()) {
        logln("error in storeSettingsB: getPluginSettings for idx " << m_activePlugin << " failed");
    }
    if (settings.length() > 0) {
        m_settingsB = std::move(settings);
    } else {
        logln("warning: empty settings B");
    }
}

void PluginProcessor::restoreSettingsA() {
    traceScope();
    if (m_activePlugin < 0) {
        return;
    }
    m_client->setPluginSettings(m_activePlugin, m_settingsA);
}

void PluginProcessor::restoreSettingsB() {
    traceScope();
    if (m_activePlugin < 0) {
        return;
    }
    m_client->setPluginSettings(m_activePlugin, m_settingsB);
}

void PluginProcessor::resetSettingsAB() {
    traceScope();
    m_settingsA = "";
    m_settingsB = "";
}

Array<ServerPlugin> PluginProcessor::getRecents() {
    if (!m_disableRecents) {
        if (m_tray != nullptr && m_tray->connected) {
            return m_tray->getRecents();
        } else {
            return m_client->getRecents();
        }
    }
    return {};
}

void PluginProcessor::updateRecents(const ServerPlugin& plugin) {
    if (!m_disableRecents && m_tray != nullptr && m_tray->connected) {
        m_tray->sendMessage(
            PluginTrayMessage(PluginTrayMessage::UPDATE_RECENTS, {{"plugin", plugin.toString().toStdString()}}));
    }
}

void PluginProcessor::setActiveServer(const ServerInfo& s) {
    traceScope();
    m_resetLoadTimeouts = true;
    m_client->setServer(s);
    m_autoReconnects = 0;
}

void PluginProcessor::reconnectByUser() {
    traceScope();
    // a flag, the plugin list is locked while a chain loads
    m_resetLoadTimeouts = true;
    m_client->reconnect();
}

String PluginProcessor::getActiveServerName() const {
    traceScope();
    auto srvInfo = m_client->getServer();
    String ret = ServiceReceiver::hostToName(srvInfo.getHost());
    if (srvInfo.getID() > 0) {
        ret << ":" << srvInfo.getID();
    }
    return ret;
}

Array<ServerInfo> PluginProcessor::getServersMDNS() {
    traceScope();
    return ServiceReceiver::getServers();
}

void PluginProcessor::setCPULoad(float load) {
    traceScope();
    runOnMsgThreadAsync([this, load] {
        traceScope();
        auto* editor = getActiveEditor();
        if (editor != nullptr) {
            dynamic_cast<PluginEditor*>(editor)->setCPULoad(load);
        }
    });
}

float PluginProcessor::Parameter::getValue() const {
    traceScope();
    // cached: hosts call this on the audio thread, a server round trip there causes dropouts (#1148)
    return m_value;
}

void PluginProcessor::Parameter::setValue(float newValue) {
    traceScope();
    m_value = newValue;
    // hosts call this on the audio thread: no network, allocation or message posting here
    if (m_idx > -1 && m_idx < m_proc.getNumOfLoadedPlugins() && m_paramIdx > -1) {
        m_pending = newValue;
        m_proc.m_paramsPending = true;
    }
}

String PluginProcessor::Parameter::getName(int maximumStringLength) const {
    traceScope();
    String name;
    {
        std::lock_guard<std::mutex> lock(m_proc.m_loadedPluginsSyncMtx);
        auto* param = findParam();
        name << m_slotId << ":" << getPlugin().name << ":" << (nullptr != param ? param->name : String());
    }
    if (name.length() <= maximumStringLength) {
        return name;
    } else {
        return name.dropLastCharacters(name.length() - maximumStringLength);
    }
}

void PluginProcessor::setDisableTray(bool b) {
    m_disableTray = b;
    if (m_disableTray) {
        m_tray.reset();
    } else if (nullptr == m_tray) {
        m_tray = std::make_unique<TrayConnection>(this);
        if (m_prepared) {
            m_tray->startThread();
        }
    }
}

void PluginProcessor::TrayConnection::messageReceived(const MemoryBlock& message) {
    PluginTrayMessage msg;
    msg.deserialize(message);
    if (msg.type == PluginTrayMessage::CHANGE_SERVER) {
        auto serverInfo = jsonGetValue(msg.data, "serverInfo", String());
        if (serverInfo.isNotEmpty()) {
            m_processor->setActiveServer(ServerInfo(serverInfo));
        }
    } else if (msg.type == PluginTrayMessage::GET_RECENTS) {
        logln("updating recents from tray");
        Array<ServerPlugin> recents;
        try {
            for (auto& plugin : msg.data["recents"]) {
                recents.add(ServerPlugin::fromString(plugin.get<std::string>()));
            }
        } catch (const json::exception& e) {
            logln("invalid recents from tray: " << e.what());
        }
        std::lock_guard<std::mutex> lock(m_recentsMtx);
        m_recents.swapWith(recents);
    } else if (msg.type == PluginTrayMessage::RELOAD) {
        m_processor->reconnectByUser();
    }
}

void PluginProcessor::TrayConnection::sendStatus() {
    auto& client = m_processor->getClient();
    auto track = m_processor->getTrackProperties();
    String streamStatId = "audio_stream.";
    streamStatId << m_processor->getTagId();
    String processStatId = "audio_process.";
    processStatId << m_processor->getTagId();
    // created with the same arguments as by their owners, in case this runs first
    auto tsStream = Metrics::getStatistic<TimeStatistic>(streamStatId, (size_t)10, 2.0, false);
    auto tsProcess = Metrics::getStatistic<TimeStatistic>(processStatId, (size_t)10, 2.0, false);
    bool isClientReady = client.isReadyLockFree();

    json j;
    j["connected"] = isClientReady;
    j["name"] = track.name.value_or("").toStdString();
    j["channelsIn"] = m_processor->getMainBusNumInputChannels();
    j["channelsOut"] = m_processor->getTotalNumOutputChannels();
    j["channelsSC"] = m_processor->getBusCount(true) > 0 ? m_processor->getChannelCountOfBus(true, 1) : 0;
#if JucePlugin_IsSynth
    j["instrument"] = true;
#else
    j["instrument"] = false;
#endif
    j["colour"] = track.colourARGB.value_or(0);
    j["loadedPlugins"] = m_processor->getLoadedPluginsString().toStdString();
    // the tray shows a warning for a chain with failed slots, even though audio still passes through them
    std::stringstream str;
    bool first = true;
    {
        std::lock_guard<std::mutex> lock(m_processor->m_loadedPluginsSyncMtx);
        for (auto& plug : m_processor->m_loadedPlugins) {
            if (!plug.ok) {
                str << (first ? String() : newLine) << plug.name << ": " << plug.error;
                first = false;
            }
        }
    }
    j["loadedPluginsOk"] = m_processor->m_loadedPluginsOk.load() && first;
    j["perfStream"] = tsStream->getMostRecentAverage();
    j["perfProcess"] = tsProcess->getMostRecentAverage();
    j["blocks"] = client.NUM_OF_BUFFERS.load();
    j["serverNameId"] = m_processor->getActiveServerName().toStdString();
    j["serverHost"] = client.getServer().getHost().toStdString();

    if (!first) {
        j["loadedPluginsErr"] = str.str();
    }

    size_t rqAvg = 0, rqMin = 0, rqMax = 0, rq95th = 0;
    int readTimeout = 0;
    uint64_t readErrors = 0;
    if (isClientReady) {
        if (client.isUsingDoublePrecission()) {
            if (auto streamer = client.getStreamer<double>()) {
                streamer->getReadQueueMeter().aggregate(rqAvg, rqMin, rqMax, rq95th);
                readTimeout = streamer->getReadTimeoutMs();
                readErrors = streamer->getReadErrors();
            }
        } else {
            if (auto streamer = client.getStreamer<float>()) {
                streamer->getReadQueueMeter().aggregate(rqAvg, rqMin, rqMax, rq95th);
                readTimeout = streamer->getReadTimeoutMs();
                readErrors = streamer->getReadErrors();
            }
        }
    }
    j["rqAvg"] = rqAvg;
    j["rq95th"] = rq95th;
    j["readTimeout"] = readTimeout;
    j["readErrors"] = readErrors;

    sendMessage(PluginTrayMessage(PluginTrayMessage::STATUS, j));
}

void PluginProcessor::TrayConnection::sendStop() { sendMessage(PluginTrayMessage(PluginTrayMessage::STOP, {})); }

void PluginProcessor::TrayConnection::showMonitor() {
    sendMessage(PluginTrayMessage(PluginTrayMessage::SHOW_MONITOR, {}));
}

void PluginProcessor::TrayConnection::sendMessage(const PluginTrayMessage& msg) {
    MemoryBlock block;
    msg.serialize(block);
    std::lock_guard<std::mutex> lock(m_sendMtx);
    InterprocessConnection::sendMessage(block);
}

void PluginProcessor::TrayConnection::run() {
    while (!threadShouldExit()) {
        if (!connected) {
            bool success;
            if (Defaults::unixDomainSocketsSupported()) {
                success = connectToSocket(Defaults::getSocketPath(Defaults::PLUGIN_TRAY_SOCK), 500);
            } else {
                success = connectToSocket("localhost", Defaults::PLUGIN_TRAY_PORT, 500);
            }
            if (!success) {
                String path = File::getSpecialLocation(File::globalApplicationsDirectory).getFullPathName();
#ifdef JUCE_MAC
#ifdef DEBUG
                path << "/Debug";
#endif
                path << "/AudioGridderPluginTray.app/Contents/MacOS/AudioGridderPluginTray";
#elif JUCE_WINDOWS
                path << "/AudioGridderPluginTray/AudioGridderPluginTray.exe";
#elif JUCE_LINUX
                path << "/local/share/audiogridder/AudioGridderPluginTray";
#endif
                if (File(path).existsAsFile()) {
                    logln("tray connection failed, trying to run tray app: " << path);
#if JUCE_WINDOWS
                    // ShellExecute: ChildProcess inherits the DAW's handles, so the long-lived tray app
                    // would keep files the DAW has open (e.g. the project file) locked
                    bool started = File(path).startAsProcess();
#else
                    ChildProcess proc;
                    bool started = proc.start(path, 0);
#endif
                    if (!started) {
                        logln("failed to start tray app");
                    }
                } else {
                    logln("no tray app available");
                    static std::once_flag once;
                    std::call_once(once, [] {
                        // async: a sync wait here deadlocks with ~TrayConnection's stopThread on the message thread
                        MessageManager::callAsync([] {
                            AlertWindow::showMessageBoxAsync(
                                AlertWindow::WarningIcon, "Error",
                                "AudioGridder tray application not found! Please reinstall AudioGridder!", "OK");
                        });
                    });
                    return;
                }
                sleepExitAware(2500);
            }
        } else {
            sendStatus();
        }
        sleepExitAware(750);
    }
    sendStop();
    disconnect();
}

}  // namespace e47

AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    e47::WrapperTypeReaderAudioProcessor wr;
    return new e47::PluginProcessor(wr.wrapperType);
}
