/*
 * Copyright (c) 2022 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#include "Processor.hpp"
#include "ProcessorChain.hpp"
#include "App.hpp"
#include "Server.hpp"

namespace e47 {

#define callBackendWithReturn(method)    \
    do {                                 \
        if (m_isClient) {                \
            if (auto c = getClient()) {  \
                return c->method();      \
            }                            \
        } else {                         \
            if (auto p = getPlugin(0)) { \
                return p->method();      \
            }                            \
        }                                \
    } while (0)

#define callBackendWithArgs1Return(method, arg1) \
    do {                                         \
        if (m_isClient) {                        \
            if (auto c = getClient()) {          \
                return c->method(arg1);          \
            }                                    \
        } else {                                 \
            if (auto p = getPlugin(0)) {         \
                return p->method(arg1);          \
            }                                    \
        }                                        \
    } while (0)

std::atomic_uint32_t Processor::loadedCount{0};

Processor::Processor(ProcessorChain& chain, const String& id, double sampleRate, int blockSize, bool isClient)
    : LogTagDelegate(chain.getLogTagSource()),
      m_chain(chain),
      m_id(id),
      m_sampleRate(sampleRate),
      m_blockSize(blockSize),
      m_isClient(isClient),
      m_fmt(id.startsWith("VST3")  ? VST3
            : id.startsWith("VST") ? VST
            : id.startsWith("LV2") ? LV2
                                   : AU) {
    initAsyncFunctors();

    if (auto app = getApp()) {
        if (auto srv = app->getServer()) {
            m_isClient =
                srv->getSandboxMode() == Server::SANDBOX_PLUGIN && srv->getSandboxModeRuntime() == Server::SANDBOX_NONE;
        }
    }
}

Processor::~Processor() {
    unload();
    stopAsyncFunctors();
}

String Processor::createPluginID(const PluginDescription& d) {
    return d.pluginFormatName + "-" + String::toHexString(d.uniqueId);
}

String Processor::createPluginIDWithName(const PluginDescription& d) {
    return d.pluginFormatName + (d.name.isNotEmpty() ? "-" + d.name : "") + "-" + String::toHexString(d.uniqueId);
}

String Processor::createPluginIDDeprecated(const PluginDescription& d) {
    return d.pluginFormatName + (d.name.isNotEmpty() ? "-" + d.name : "") + "-" + String::toHexString(d.deprecatedUid);
}

String Processor::convertJUCEtoAGPluginID(const String& id) {
    // JUCE uses the fromat: <AU|VST|VST3>-<Name>-<File Name Hash>-<Plugin ID>
    int pos = -1;
    String format, name, fileHash, pluginId;

    int numberOfMinuses = 0;
    while ((pos = id.indexOfChar(pos + 1, '-')) > -1) {
        numberOfMinuses++;
    }

    if (numberOfMinuses != 3) {
        return {};
    }

    if ((pos = id.indexOfChar(0, '-')) > -1) {
        format = id.substring(0, pos);
        if (format != "AudioUnit" && format != "VST" && format != "VST3" && format != "LV2") {
            return {};
        }
        name = id.substring(pos + 1);
    } else {
        return {};
    }
    if ((pos = name.lastIndexOfChar('-')) > -1) {
        pluginId = name.substring(pos + 1);
        name = name.substring(0, pos);
    } else {
        return {};
    }
    if ((pos = name.lastIndexOfChar('-')) > -1) {
        fileHash = name.substring(pos + 1).toLowerCase();
        name = name.substring(0, pos);
    } else {
        return {};
    }

    for (auto c : fileHash) {
        // only hex chars allowed
        if (c < '0' || (c > '9' && c < 'a') || c > 'f') {
            return {};
        }
    }

    auto convertedId = format + "-" + name + "-" + pluginId;

    setLogTagStatic("processor");
    logln("successfully converted JUCE ID " << id << " to AG ID " << convertedId);

    return convertedId;
}

std::unique_ptr<PluginDescription> Processor::findPluginDescription(const String& id, String* idNormalized) {
    return findPluginDescription(id, getApp()->getPluginList(), idNormalized);
}

std::unique_ptr<PluginDescription> Processor::findPluginDescription(const String& id, const KnownPluginList& pluglist,
                                                                    String* idNormalized) {
    std::unique_ptr<PluginDescription> plugdesc;
    setLogTagStatic("processor");
    traceScope();
    // the passed ID could be a JUCE ID, lets try to convert it to an AG ID
    auto convertedId = convertJUCEtoAGPluginID(id);
    for (auto& desc : pluglist.getTypes()) {
        auto descId = createPluginID(desc);
        auto descIdWithName = createPluginIDWithName(desc);
        auto descIdDeprecated = createPluginIDDeprecated(desc);
        if (descId == id || descIdWithName == id || descIdWithName == convertedId || descIdDeprecated == id ||
            descIdDeprecated == convertedId) {
            plugdesc = std::make_unique<PluginDescription>(desc);
            if (nullptr != idNormalized) {
                *idNormalized = descId;
            }
        }
    }
    // fallback with filename
    if (nullptr == plugdesc) {
        plugdesc = pluglist.getTypeForFile(id);
        if (nullptr != idNormalized) {
            *idNormalized = id;
        }
    }
    return plugdesc;
}

Array<AudioProcessor::BusesLayout> Processor::findSupportedLayouts(std::shared_ptr<AudioPluginInstance> proc) {
    setLogTagStatic("processor");

    int busesIn = proc->getBusCount(true);
    int busesOut = proc->getBusCount(false);
    int channelsIn = busesIn > 0 ? Defaults::PLUGIN_FX_CHANNELS_IN + Defaults::PLUGIN_FX_CHANNELS_SC
                                 : Defaults::PLUGIN_INST_CHANNELS_IN;
    int channelsOut = busesIn > 0 ? Defaults::PLUGIN_FX_CHANNELS_OUT : Defaults::PLUGIN_INST_CHANNELS_OUT;

    logln("the processor has " << busesIn << " input and " << busesOut << " output buses");
    logln("testing with " << channelsIn << " input and " << channelsOut << " output channels");

    Array<AudioProcessor::BusesLayout> layouts;

    layouts.add(proc->getBusesLayout());

    auto addChannelSets = [](Array<AudioChannelSet>& channelSets, int numStereo, int numMono) {
        channelSets.clear();
        for (int ch = 0; ch < numStereo; ch++) {
            channelSets.add(AudioChannelSet::stereo());
        }
        for (int ch = 0; ch < numMono; ch++) {
            channelSets.add(AudioChannelSet::mono());
        }
    };

    auto addLayouts = [&](int chOut, int chInMax) {
        if (busesOut == 1 && chOut > 2) {
            // try layouts with one bus with the exact number of channels
            for (auto channelSet : AudioChannelSet::channelSetsWithNumberOfChannels(chOut)) {
                AudioProcessor::BusesLayout tmp;

                tmp.outputBuses.add(channelSet);

                if (busesIn == 0) {
                    // no inputs
                    layouts.addIfNotAlreadyThere(tmp);
                } else if (busesIn == 1) {
                    // matching inputs & outputs
                    tmp.inputBuses.add(channelSet);
                    layouts.addIfNotAlreadyThere(tmp);
                } else if (busesIn == 2) {
                    // stereo sidechain
                    tmp.inputBuses.add(AudioChannelSet::stereo());
                    layouts.addIfNotAlreadyThere(tmp);
                    tmp.inputBuses.remove(1);

                    // mono sidechain
                    tmp.inputBuses.add(AudioChannelSet::mono());
                    layouts.addIfNotAlreadyThere(tmp);
                }

                if (busesIn == 1) {
                    // try to add layouts with less inputs
                    for (int chIn = chInMax; chIn > 0; chIn--) {
                        if (chIn == chOut) {
                            continue;
                        }
                        for (auto channelSet2 : AudioChannelSet::channelSetsWithNumberOfChannels(chIn)) {
                            tmp.inputBuses.clear();
                            tmp.inputBuses.add(channelSet2);
                            layouts.addIfNotAlreadyThere(tmp);
                        }
                    }
                }
            }
        }

        // try layouts with different combinations of stereo and mono buses
        int numStereoOut = chOut / 2;

        while (numStereoOut >= 0) {
            AudioProcessor::BusesLayout tmp;

            int numMonoOut = chOut - numStereoOut * 2;

            if (busesOut == numStereoOut + numMonoOut) {
                addChannelSets(tmp.outputBuses, numStereoOut, numMonoOut);

                if (busesIn == 0) {
                    // no inputs
                    layouts.addIfNotAlreadyThere(tmp);
                }

                for (int chIn = chInMax; chIn > 0; chIn--) {
                    int numStereoIn = chIn / 2;

                    while (numStereoIn >= 0) {
                        int numMonoIn = chIn - numStereoIn * 2;

                        if (busesIn == numStereoIn + numMonoIn) {
                            addChannelSets(tmp.inputBuses, numStereoIn, numMonoIn);
                            layouts.addIfNotAlreadyThere(tmp);
                        }

                        numStereoIn--;
                    }
                }
            }

            numStereoOut--;
        }
    };

    Array<AudioProcessor::BusesLayout> ret;

    for (int channelsOutWorking = channelsOut; channelsOutWorking > 0; channelsOutWorking--) {
        addLayouts(channelsOutWorking, channelsIn);
    }

    logln("trying " << layouts.size() << " layouts...");

    for (auto& l : layouts) {
        if (proc->checkBusesLayoutSupported(l)) {
            logln("  " << describeLayout(l) << ": OK");
            ret.add(l);
        }
    }

    return ret;
}

Array<AudioProcessor::BusesLayout> Processor::findSupportedLayouts(Processor* proc) {
    if (auto p = proc->getPlugin(0)) {
        return findSupportedLayouts(p);
    }
    return {};
}

const Array<AudioProcessor::BusesLayout>& Processor::getSupportedBusLayouts() const {
#ifndef AG_UNIT_TESTS
    if (auto srv = getApp()->getServer()) {
        return srv->getPluginLayouts(m_idNormalized);
    }
#endif
    static Array<AudioProcessor::BusesLayout> ret;
    return ret;
}

std::shared_ptr<AudioPluginInstance> Processor::loadPlugin(const PluginDescription& plugdesc, double sampleRate,
                                                           int blockSize, String& err) {
    setLogTagStatic("processor");
    traceScope();
    String err2;
    AudioPluginFormatManager plugmgr;
    addDefaultFormatsToManager(plugmgr);
    std::shared_ptr<AudioPluginInstance> inst;
    runOnMsgThreadSync([&] {
        traceScope();
        inst = std::shared_ptr<AudioPluginInstance>(
            plugmgr.createPluginInstance(plugdesc, sampleRate, blockSize, err2).release(),
            [](AudioPluginInstance* p) { MessageManager::callAsync([p] { delete p; }); });
    });
    if (nullptr == inst) {
        err = "failed loading plugin ";
        err << plugdesc.fileOrIdentifier << ": " << err2;
        logln(err);
    }
    return inst;
}

std::shared_ptr<AudioPluginInstance> Processor::loadPlugin(const String& id, double sampleRate, int blockSize,
                                                           String& err, String* idNormalized) {
    setLogTagStatic("processor");
    traceScope();
    auto plugdesc = findPluginDescription(id, idNormalized);
    if (nullptr != plugdesc) {
        return loadPlugin(*plugdesc, sampleRate, blockSize, err);
    } else {
        err = "Plugin with ID " + id + " not found";
        logln(err);
    }
    return nullptr;
}

void Processor::setCallbacks(ParamValueChangeCallback valueChangeFn, ParamGestureChangeCallback gestureChangeFn,
                             KeysFromSandboxCallback keysFn, StatusChangeFromSandbox statusChangeFn) {
    onParamValueChange = valueChangeFn;
    onParamGestureChange = gestureChangeFn;
    onKeysFromSandbox = keysFn;
    onStatusChangeFromSandbox = statusChangeFn;

    if (!m_isClient) {
        m_paramFlushTimer.startTimerHz(30);
    }

    if (auto c = getClient()) {
        c->onParamValueChange = [this](int channel, int paramIdx, float value) {
            onParamValueChange(m_chainIdx, channel, paramIdx, value);
        };
        c->onParamGestureChange = [this](int channel, int paramIdx, bool value) {
            onParamGestureChange(m_chainIdx, channel, paramIdx, value);
        };
        c->onKeysFromSandbox = [this](Message<Key>& msg) { onKeysFromSandbox(msg); };
        c->onStatusChange = [this](bool ok, const String& err) { onStatusChangeFromSandbox(m_chainIdx, ok, err); };
        c->onErrorFromSandbox = [this](const String& err) {
            runOnMsgThreadAsync([this, err] {
                auto srv = getApp()->getServer();
                auto window = getEditorWindow();
                // without a fake display this process checks the window as well and reports the same error
                if (nullptr == srv || srv->getFakeDisplay().isEmpty() || nullptr == window) {
                    return;
                }
                if (auto onErr = getApp()->getWorkerErrorCallback(window->getTid())) {
                    onErr(err);
                }
            });
        };
        c->onScreenBoundsFromSandbox = [this] {
            runOnMsgThreadAsync([this] {
                auto srv = getApp()->getServer();
                auto window = getEditorWindow();
                // the capture area has to follow at once on the fake display, another window can take the old spot
                if (nullptr != srv && srv->getFakeDisplay().isNotEmpty() && nullptr != window &&
                    window->isShowingPlugin()) {
                    window->updateScreenCaptureArea();
                }
            });
        };
        c->onHideFromSandbox = [this] {
            runOnMsgThreadAsync([this] {
                auto window = getEditorWindow();
                if (nullptr != window && window->isShowingPlugin()) {
                    window->closeButtonPressed();
                }
            });
        };
    }
}

void Processor::paramValueChanged(Listener& listener, int paramIdx, float value) {
    auto* slot = isPositiveAndBelow(paramIdx, (int)listener.slots.size()) ? &listener.slots[(size_t)paramIdx] : nullptr;
    if (!MessageManager::existsAndIsCurrentThread()) {
        if (nullptr != slot) {
            slot->value = value;
            slot->valueChanged = true;
            m_paramChangesPending = true;
        }
        return;
    }
    // changes made in the plugin UI reach the DAW right away, a parked value is outdated now
    if (nullptr != slot) {
        slot->valueChanged = false;
    }
    if (onParamValueChange) {
        onParamValueChange(m_chainIdx, listener.channel, paramIdx, value);
    }
}

void Processor::paramGestureChanged(Listener& listener, int paramIdx, bool gestureIsStarting) {
    bool isValidIdx = isPositiveAndBelow(paramIdx, (int)listener.slots.size());
    if (!MessageManager::existsAndIsCurrentThread()) {
        if (isValidIdx) {
            auto& slot = listener.slots[(size_t)paramIdx];
            // shortcut: an end followed by a new start within one flush interval is sent as start, value, end
            (gestureIsStarting ? slot.gestureStarted : slot.gestureEnded) = true;
            m_paramChangesPending = true;
        }
        return;
    }
    // keep the order of parked changes and this gesture
    if (isValidIdx) {
        sendParamChange(takeParamChange(listener, paramIdx));
    }
    if (onParamGestureChange) {
        onParamGestureChange(m_chainIdx, listener.channel, paramIdx, gestureIsStarting);
    }
}

Processor::ParamChange Processor::takeParamChange(Listener& listener, int paramIdx) {
    auto& slot = listener.slots[(size_t)paramIdx];
    ParamChange change;
    change.channel = listener.channel;
    change.paramIdx = paramIdx;
    change.gestureStarted = slot.gestureStarted.exchange(false);
    change.valueChanged = slot.valueChanged.exchange(false);
    change.gestureEnded = slot.gestureEnded.exchange(false);
    change.value = slot.value;
    return change;
}

void Processor::sendParamChange(const ParamChange& change) {
    if (change.gestureStarted && onParamGestureChange) {
        onParamGestureChange(m_chainIdx, change.channel, change.paramIdx, true);
    }
    if (change.valueChanged && onParamValueChange) {
        onParamValueChange(m_chainIdx, change.channel, change.paramIdx, change.value);
    }
    if (change.gestureEnded && onParamGestureChange) {
        onParamGestureChange(m_chainIdx, change.channel, change.paramIdx, false);
    }
}

void Processor::flushParamChanges() {
    if (!m_paramChangesPending.exchange(false)) {
        return;
    }
    // collect first and send without the lock, the audio thread needs m_pluginMtx
    std::vector<ParamChange> changes;
    {
        std::lock_guard<std::mutex> lock(m_pluginMtx);
        for (auto& listener : m_listners) {
            if (nullptr == listener) {
                continue;
            }
            for (int i = 0; i < (int)listener->slots.size(); i++) {
                auto change = takeParamChange(*listener, i);
                if (change.gestureStarted || change.valueChanged || change.gestureEnded) {
                    changes.push_back(change);
                }
            }
        }
    }
    for (auto& change : changes) {
        sendParamChange(change);
    }
}

bool Processor::load(const String& settings, const String& layout, uint64 monoChannels, String& err,
                     const PluginDescription* plugdesc) {
    traceScope();

    traceln("m_isClient = " << (int)m_isClient);

    if (isLoaded()) {
        return false;
    }

    bool loaded = false;

    if (m_isClient) {
#ifndef AG_UNIT_TESTS
        bool found = nullptr != findPluginDescription(m_id, &m_idNormalized);
#else
        bool found = true;
        m_idNormalized = m_id;
#endif
        if (found) {
            std::shared_ptr<ProcessorClient> client;

            {
                client = std::make_shared<ProcessorClient>(m_idNormalized, m_chain.getConfig());
                std::lock_guard<std::mutex> lock(m_pluginMtx);
                m_client = client;
            }

            // also needed for a failed slot, the window accessors index it unconditionally
            m_windows.resize(1);

            if (client->init()) {
                loaded = client->load(settings, layout, monoChannels, err);
                if (loaded) {
                    client->startThread();
                    loadedCount++;
                    m_name = client->getName();
                    m_traceName = "chain_process: " + m_name;
                }
            } else {
                err = "failed to initialize sandbox";
                if (client->getError().isNotEmpty()) {
                    err << ": " << client->getError();
                }
            }

            if (!loaded) {
                // A failed slot stays in the chain, but must not talk to a dead sandbox: drop the client, so audio
                // passes through and all per-slot commands become no-ops.
                {
                    std::lock_guard<std::mutex> lock(m_pluginMtx);
                    m_client.reset();
                }
                client->shutdown();
            }
        } else {
            err = "Plugin with ID " + m_id + " not found";
        }
    } else {
        StringArray settingsByChannel;

        if (layout == "Multi-Mono") {
            m_channels = m_chain.getTotalNumOutputChannels();
            m_monoChannels.setNumChannels(0, m_chain.getTotalNumOutputChannels(), 0);
            if (monoChannels > 0) {
                m_monoChannels = monoChannels;
            } else {
                m_monoChannels.setOutputRangeActive();
            }

            settingsByChannel = StringArray::fromTokens(settings, "|", "");
            for (int i = settingsByChannel.size(); i < m_channels; i++) {
                settingsByChannel.add("");
            }

            logln("creating " << m_channels << " plugin instances for multi-mono layout");
        }

        m_plugins.resize((size_t)m_channels);
        m_windows.resize((size_t)m_channels);
        m_listners.resize((size_t)m_channels);

        std::shared_ptr<AudioPluginInstance> p;

        bool loadErr = false;
        for (size_t ch = 0; ch < (size_t)m_channels && !loadErr; ch++) {
            if (nullptr != plugdesc) {
                p = loadPlugin(*plugdesc, m_sampleRate, m_blockSize, err);
            } else {
                p = loadPlugin(m_id, m_sampleRate, m_blockSize, err, &m_idNormalized);
            }
            if (nullptr != p) {
                std::lock_guard<std::mutex> lock(m_pluginMtx);
                m_plugins[ch] = p;
                m_listners[ch] = std::make_unique<Listener>(this, (int)ch, p->getParameters().size());
                if (m_name.isEmpty()) {
                    m_name = p->getName();
                    m_traceName = "chain_process: " + m_name;
                }
            } else {
                loadErr = true;
            }
        }

        if (!loadErr && m_chain.initPluginInstance(this, m_channels > 1 ? "Mono" : layout, err)) {
            loaded = true;
            loadedCount++;

            for (size_t ch = 0; ch < (size_t)m_channels; ch++) {
                for (auto* param : m_plugins[ch]->getParameters()) {
                    param->addListener(m_listners[ch].get());
                }

                auto& settingsRef = m_channels > 1 ? settingsByChannel.getReference((int)ch) : settings;

                if (settingsRef.isNotEmpty()) {
                    MemoryBlock block;
                    block.fromBase64Encoding(settingsRef);
                    runOnMsgThreadSync(
                        [&] { m_plugins[ch]->setStateInformation(block.getData(), (int)(block.getSize())); });
                }
            }
        } else {
            std::lock_guard<std::mutex> lock(m_pluginMtx);
            m_plugins.clear();
            loaded = false;
        }
    }

    if (loaded) {
        m_layout = layout;
    }

    return loaded;
}

void Processor::unload() {
    traceScope();

    // the timer has to be stopped on its thread, so no flush is running once this returns
    if (m_paramFlushTimer.isTimerRunning()) {
        runOnMsgThreadSync([&] { m_paramFlushTimer.stopTimer(); });
    }

    // a client whose sandbox crashed or restarts is not "loaded", but its thread still has to be stopped
    if (!m_isClient && !isLoaded()) {
        return;
    }

    for (auto& w : m_windows) {
        if (nullptr != w) {
            runOnMsgThreadSync([&] { w.reset(); });
        }
    }

    if (m_isClient) {
        std::shared_ptr<ProcessorClient> client;
        {
            std::lock_guard<std::mutex> lock(m_pluginMtx);
            client = std::move(m_client);
        }
        if (nullptr != client) {
            // stop the recovery thread from starting a new sandbox
            client->signalThreadShouldExit();
            client->unload();
            client->shutdown();
            client->waitForThreadToExit(-1);
            client.reset();
            loadedCount--;
        }
    } else {
        std::shared_ptr<AudioPluginInstance> plugin;
        std::unique_ptr<Listener> listener;
        for (size_t ch = 0; ch < (size_t)m_channels; ch++) {
            {
                std::lock_guard<std::mutex> lock(m_pluginMtx);
                plugin = std::move(m_plugins[ch]);
                listener = std::move(m_listners[ch]);
            }
            if (m_prepared) {
                if (m_fmt == VST3) {
                    runOnMsgThreadSync([&] { plugin->releaseResources(); });
                } else {
                    plugin->releaseResources();
                }
            }
            for (auto* param : plugin->getParameters()) {
                param->removeListener(listener.get());
            }
            plugin.reset();
            listener.reset();
        }
        loadedCount--;
        m_channels = 1;
    }
    m_name.clear();
    m_traceName.clear();
}

bool Processor::isLoadedNonBlocking() {
    if (m_isClient) {
        auto c = getClient();
        return nullptr != c && c->isLoaded();
    }
    return isLoaded();
}

bool Processor::isLoaded() {
    if (m_isClient) {
        if (auto c = getClient()) {
            return c->isOk() && c->isLoaded();
        } else {
            return false;
        }
    } else {
        for (int ch = 0; ch < m_channels; ch++) {
            auto p = getPlugin(ch);
            if (p == nullptr) {
                return false;
            }
        }
        return true;
    }
}

static const String& getProcessTraceName(int ch, bool bypassed) {
    static const auto names = [] {
        std::array<std::array<String, 2>, Defaults::PLUGIN_CHANNELS_MAX> n;
        for (int i = 0; i < Defaults::PLUGIN_CHANNELS_MAX; i++) {
            n[(size_t)i][0] = "proc_process_" + String(i);
            n[(size_t)i][1] = "proc_process_bp_" + String(i);
        }
        return n;
    }();
    return names[(size_t)jlimit(0, Defaults::PLUGIN_CHANNELS_MAX - 1, ch)][bypassed ? 1 : 0];
}

template <typename T>
bool Processor::processBlockInternal(AudioBuffer<T>& buffer, MidiBuffer& midiMessages, int& latencySamples) {
    traceScope();

    traceln("  processor: isClient=" << (int)m_isClient << ", multiMono=" << (int)(m_channels > 1)
                                     << ", latency=" << m_lastKnownLatency);
    traceln("  buffer: channels=" << buffer.getNumChannels() << ", samples=" << buffer.getNumSamples());

    auto fn = [&](auto p, int ch, bool isPlugin) {
        TimeTrace::addTracePoint("proc_got_backend");
        traceln("  processing ch " << ch << ": suspended=" << (int)p->isSuspended());
        if (ch == 0) {
            latencySamples = p->getLatencySamples();
            updateLatencyBuffers(latencySamples);
        }
        auto& rings = getBypassBuffers<T>();
        if (!p->isSuspended()) {
            if (m_lastKnownLatency > 0) {
                bool multiMono = isPlugin && m_channels > 1;
                int first = multiMono ? ch : 0;
                int end = jmin(multiMono ? ch + 1 : buffer.getNumChannels(), buffer.getNumChannels(), (int)rings.size());
                for (int i = first; i < end; i++) {
                    feedDelay(*rings[(size_t)i], buffer.getWritePointer(i), buffer.getNumSamples());
                }
            }
            if (isPlugin && m_channels > 1) {
                // multi-mono
                ScopedNoDenormals noDenormals;
                AudioBuffer<T> chBuffer(buffer.getArrayOfWritePointers() + ch, 1, buffer.getNumSamples());
                p->processBlock(chBuffer, midiMessages);
            } else {
                ScopedNoDenormals noDenormals;
                p->processBlock(buffer, midiMessages);
            }
            TimeTrace::addTracePoint(getProcessTraceName(ch, false));
        } else {
            if (m_lastKnownLatency > 0) {
                if (isPlugin && m_channels > 1) {
                    // multi-mono
                    if (ch < jmin(buffer.getNumChannels(), (int)rings.size())) {
                        delayChannel(*rings[(size_t)ch], buffer.getWritePointer(ch), buffer.getNumSamples());
                    }
                } else {
                    processBlockBypassedInternal(buffer);
                }
                TimeTrace::addTracePoint(getProcessTraceName(ch, true));
            }
        }
    };

    if (m_isClient) {
        if (auto c = getClient()) {
            fn(c, 0, false);
        } else {
            TimeTrace::addTracePoint("proc_no_client");
            return false;
        }
    } else {
        for (int ch = 0; ch < m_channels; ch++) {
            if (auto p = getPlugin(ch)) {
                // hold the callback lock so suspendProcessing()/releaseResources() can't run mid-block
                const ScopedLock sl(p->getCallbackLock());
                fn(p, ch, true);
            } else {
                TimeTrace::addTracePoint("proc_no_plugin");
                return false;
            }
        }
    }

    return true;
}

bool Processor::processBlock(AudioBuffer<float>& buffer, MidiBuffer& midiMessages, int& latencySamples) {
    return processBlockInternal(buffer, midiMessages, latencySamples);
}

bool Processor::processBlock(AudioBuffer<double>& buffer, MidiBuffer& midiMessages, int& latencySamples) {
    return processBlockInternal(buffer, midiMessages, latencySamples);
}

template <typename T>
std::vector<std::unique_ptr<AudioRingBuffer<T>>>& Processor::getBypassBuffers() {
    if constexpr (std::is_same_v<T, float>) {
        return m_bypassBuffersF;
    } else {
        return m_bypassBuffersD;
    }
}

template <typename T>
void Processor::processBlockBypassedInternal(AudioBuffer<T>& buffer) {
    traceScope();

    auto totalNumInputChannels = m_chain.getTotalNumInputChannels();
    auto totalNumOutputChannels = m_chain.getTotalNumOutputChannels();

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

    auto& rings = getBypassBuffers<T>();
    for (int ch = 0; ch < jmin((int)rings.size(), buffer.getNumChannels()); ch++) {
        delayChannel(*rings[(size_t)ch], buffer.getWritePointer(ch), buffer.getNumSamples());
    }
}

void Processor::prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock) {
    traceScope();
    if (isLoaded()) {
        if (!m_isClient) {
            ChannelSet cs;
            {
                std::lock_guard<std::mutex> lock(m_monoChannelsMtx);
                cs = m_monoChannels;
            }
            for (int ch = 0; ch < m_channels; ch++) {
                if (m_channels == 1 || cs.isOutputActive(ch)) {
                    logln("preparing '" << getName() << "' (channel=" << ch << ") for audio processing...");
                    if (m_fmt == VST3) {
                        runOnMsgThreadSync([&] {
                            if (auto p = getPlugin(ch)) {
                                p->prepareToPlay(sampleRate, maximumExpectedSamplesPerBlock);
                            }
                        });
                    } else {
                        if (auto p = getPlugin(ch)) {
                            p->prepareToPlay(sampleRate, maximumExpectedSamplesPerBlock);
                        }
                    }
                } else {
                    logln("suspending '" << getName() << "' (channel=" << ch << ")...");
                    if (auto p = getPlugin(ch)) {
                        p->suspendProcessing(true);
                    }
                }
            }
        }
        m_prepared = true;
    }
}

void Processor::releaseResources() {
    traceScope();
    if (isLoaded()) {
        if (!m_isClient) {
            for (int ch = 0; ch < m_channels; ch++) {
                if (auto p = getPlugin(ch)) {
                    if (m_fmt == VST3) {
                        runOnMsgThreadSync([&] { p->releaseResources(); });
                    } else {
                        p->releaseResources();
                    }
                }
            }
        }
        m_prepared = false;
    }
}

void Processor::suspendProcessing(const bool shouldBeSuspended) {
    traceScope();
    m_userBypassed = shouldBeSuspended;
    if (isLoaded()) {
        if (shouldBeSuspended) {
            if (m_isClient) {
                if (auto c = getClient()) {
                    c->suspendProcessing(true);
                }
            } else {
                for (int ch = 0; ch < m_channels; ch++) {
                    if (auto p = getPlugin(ch)) {
                        if (!p->isSuspended()) {
                            logln("suspending '" << getName() << "' (channel=" << ch << ")...");
                            p->suspendProcessing(true);
                            if (m_fmt == VST3) {
                                runOnMsgThreadSync([&] { p->releaseResources(); });
                            } else {
                                p->releaseResources();
                            }
                        }
                    }
                }
            }
        } else {
            if (m_isClient) {
                if (auto c = getClient()) {
                    c->suspendProcessing(false);
                }
            } else {
                for (int ch = 0; ch < m_channels; ch++) {
                    if (m_channels == 1 || m_monoChannels.isOutputActive(ch)) {
                        if (auto p = getPlugin(ch)) {
                            logln("preparing '" << getName() << "' (channel=" << ch << ") for audio processing...");
                            if (m_fmt == VST3) {
                                runOnMsgThreadSync(
                                    [&] { p->prepareToPlay(m_chain.getSampleRate(), m_chain.getBlockSize()); });
                            } else {
                                p->prepareToPlay(m_chain.getSampleRate(), m_chain.getBlockSize());
                            }
                            p->suspendProcessing(false);
                        }
                    }
                }
            }
        }
    }
}

void Processor::updateLatencyBuffers(int newLatency) {
    traceScope();
    if (m_lastKnownLatency != newLatency) {
        m_lastKnownLatency = newLatency;

        int channels = jmax(getTotalNumOutputChannels(), m_channels);
        logln("updating latency buffers of " << getName() << " to " << m_lastKnownLatency << " samples and " << channels
                                             << " channels");
        auto update = [&](auto& rings) {
            rings.resize((size_t)channels);
            for (auto& ring : rings) {
                if (nullptr == ring) {
                    ring = std::make_unique<typename std::decay_t<decltype(ring)>::element_type>();
                }
                ring->resize(1, m_lastKnownLatency * 2);
                ring->clear();
                ring->setReadOffset(m_lastKnownLatency);
            }
        };
        update(m_bypassBuffersF);
        update(m_bypassBuffersD);
    }
}

void Processor::enableAllBuses() {
    traceScope();
    if (isLoaded()) {
        for (int ch = 0; ch < m_channels; ch++) {
            if (auto p = getPlugin(ch)) {
                if (m_fmt == VST3) {
                    runOnMsgThreadSync([&] { p->enableAllBuses(); });
                } else {
                    p->enableAllBuses();
                }
            }
        }
    }
}

void Processor::setMonoChannels(uint64 channels) {
    if (isLoaded()) {
        if (m_isClient) {
            if (auto c = getClient()) {
                c->setMonoChannels(channels);
            }
        } else {
            bool changed = false;
            {
                std::lock_guard<std::mutex> lock(m_monoChannelsMtx);
                if (m_monoChannels.toInt() != channels) {
                    m_monoChannels = channels;
                    changed = true;
                }
            }
            if (changed) {
                ChannelSet cs(channels, 0, m_channels);
                logln("setting mono channels to: " << cs.toString());
                for (int ch = 0; ch < m_channels; ch++) {
                    if (auto p = getPlugin(ch)) {
                        if (cs.isOutputActive(ch)) {
                            if (p->isSuspended() && !m_userBypassed) {
                                if (m_fmt == VST3) {
                                    runOnMsgThreadSync(
                                        [&] { p->prepareToPlay(m_chain.getSampleRate(), m_chain.getBlockSize()); });
                                } else {
                                    p->prepareToPlay(m_chain.getSampleRate(), m_chain.getBlockSize());
                                }
                                p->suspendProcessing(false);
                            }
                        } else {
                            if (!p->isSuspended()) {
                                p->suspendProcessing(true);
                                if (m_fmt == VST3) {
                                    runOnMsgThreadSync([&] { p->releaseResources(); });
                                } else {
                                    p->releaseResources();
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

bool Processor::isMonoChannelActive(int ch) {
    std::lock_guard<std::mutex> lock(m_monoChannelsMtx);
    return m_monoChannels.isOutputActive(ch);
}

void Processor::setProcessingPrecision(AudioProcessor::ProcessingPrecision prec) {
    traceScope();
    if (isLoaded()) {
        for (int ch = 0; ch < m_channels; ch++) {
            if (auto p = getPlugin(ch)) {
                p->setProcessingPrecision(prec);
            }
        }
    }
}

AudioProcessorEditor* Processor::createEditorIfNeeded() {
    traceScope();
    if (auto p = getPlugin(m_activeWindowChannel)) {
        return p->createEditorIfNeeded();
    }
    return nullptr;
}

AudioProcessorEditor* Processor::getActiveEditor() {
    traceScope();
    if (auto p = getPlugin(m_activeWindowChannel)) {
        return p->getActiveEditor();
    }
    return nullptr;
}

std::shared_ptr<ProcessorWindow> Processor::getOrCreateEditorWindow(Thread::ThreadID tid,
                                                                    ProcessorWindow::CaptureCallbackFFmpeg func,
                                                                    std::function<void()> onHide, int x, int y) {
    return getOrCreateEditorWindowInternal(tid, func, onHide, x, y);
}

std::shared_ptr<ProcessorWindow> Processor::getOrCreateEditorWindow(Thread::ThreadID tid,
                                                                    ProcessorWindow::CaptureCallbackNative func,
                                                                    std::function<void()> onHide, int x, int y) {
    return getOrCreateEditorWindowInternal(tid, func, onHide, x, y);
}

template <typename T>
std::shared_ptr<ProcessorWindow> Processor::getOrCreateEditorWindowInternal(Thread::ThreadID tid, T func,
                                                                            std::function<void()> onHide, int x,
                                                                            int y) {
    traceScope();

    if (auto& w = m_windows[getWindowIndex()]) {
        return w;
    }

    auto w = std::make_shared<ProcessorWindow>(shared_from_this(), tid, func, onHide, x, y);
    m_windows[getWindowIndex()] = w;

    return w;
}

std::shared_ptr<ProcessorWindow> Processor::recreateEditorWindow() {
    traceScope();

    if (auto& w = m_windows[getWindowIndex()]) {
        auto pos = w->getPosition();
        auto tid = w->getTid();
        auto onHide = w->getOnHide();
        if (auto func = w->getCaptureCallbackFFmpeg()) {
            w.reset();
            return getOrCreateEditorWindowInternal(tid, func, onHide, pos.x, pos.y);
        }
        if (auto func = w->getCaptureCallbackNative()) {
            w.reset();
            return getOrCreateEditorWindowInternal(tid, func, onHide, pos.x, pos.y);
        }
    }

    logln("error: can't recreate editor as no window exists");

    return nullptr;
}

void Processor::showEditor(int x, int y) {
    traceScope();
    if (auto c = getClient()) {
        c->showEditor(m_activeWindowChannel, x, y);
    }
}

void Processor::hideEditor() {
    traceScope();
    if (auto c = getClient()) {
        c->hideEditor();
    }
}

void Processor::updateScreenCaptureArea(int val) {
    traceScope();
    if (val == Defaults::SCAREA_FULLSCREEN) {
        m_fullscreen = !m_fullscreen;
    } else {
        m_additionalScreenSpace = m_additionalScreenSpace + val > 0 ? m_additionalScreenSpace + val : 0;
    }
}

int Processor::getAdditionalScreenCapturingSpace() {
    traceScope();
    return m_additionalScreenSpace;
}

bool Processor::isFullscreen() {
    traceScope();
    return m_fullscreen;
}

juce::Rectangle<int> Processor::getScreenBounds() {
    traceScope();
    if (m_isClient) {
        if (auto c = getClient()) {
            return c->getScreenBounds();
        }
    } else {
        juce::Rectangle<int> ret;
        runOnMsgThreadSync([&] {
            if (auto p = getPlugin(m_activeWindowChannel)) {
                if (auto* e = p->getActiveEditor()) {
                    ret = e->getScreenBounds();
                }
            }
        });
        return ret;
    }
    return {};
}

int Processor::getLatencySamples() {
    traceScope();
    auto getLatency = [this] {
        callBackendWithReturn(getLatencySamples);
        return 0;
    };
    return getLatency();
}

void Processor::setExtraChannels(int in, int out) {
    m_extraInChannels = in;
    m_extraOutChannels = out;
}

json Processor::getParameters() {
    traceScope();
    if (m_isClient) {
        if (auto c = getClient()) {
            return c->getParameters();
        }
    } else {
        json jparams = json::array();
        runOnMsgThreadSync([this, &jparams] {
            // just loading the parameters of the first instance, as all instances have the same params
            if (auto p = getPlugin(0)) {
                for (auto* param : p->getParameters()) {
                    json jparam = {{"idx", param->getParameterIndex()},
                                   {"name", param->getName(32).toStdString()},
                                   {"defaultValue", param->getDefaultValue()},
                                   {"currentValue", param->getValue()},
                                   {"category", param->getCategory()},
                                   {"label", param->getLabel().toStdString()},
                                   {"numSteps", param->getNumSteps()},
                                   {"isBoolean", param->isBoolean()},
                                   {"isDiscrete", param->isDiscrete()},
                                   {"isMeta", param->isMetaParameter()},
                                   {"isOrientInv", param->isOrientationInverted()},
                                   {"minValue", param->getText(0.0f, 20).toStdString()},
                                   {"maxValue", param->getText(1.0f, 20).toStdString()}};
                    jparam["allValues"] = json::array();
                    for (auto& val : param->getAllValueStrings()) {
                        jparam["allValues"].push_back(val.toStdString());
                    }
                    if (jparam["allValues"].size() == 0 && param->isDiscrete() && param->getNumSteps() > 1 &&
                        param->getNumSteps() < 64) {
                        // try filling values manually
                        float step = 1.0f / (param->getNumSteps() - 1);
                        for (int i = 0; i < param->getNumSteps(); i++) {
                            auto val = param->getText(step * i, 32);
                            if (val.isEmpty()) {
                                break;
                            }
                            jparam["allValues"].push_back(val.toStdString());
                        }
                    }
                    jparams.push_back(jparam);
                }
            }
        });
        return jparams;
    }
    return {};
}

void Processor::setParameterValue(int channel, int paramIdx, float value) {
    traceScope();
    if (m_isClient) {
        if (auto c = getClient()) {
            c->setParameterValue(channel, paramIdx, value);
        }
    } else {
        if (auto p = getPlugin(channel)) {
            if (auto* param = p->getParameters()[paramIdx]) {
                param->setValue(value);
            }
        }
    }
}

float Processor::getParameterValue(int channel, int paramIdx) {
    traceScope();
    if (m_isClient) {
        if (auto c = getClient()) {
            return c->getParameterValue(channel, paramIdx);
        }
    } else {
        if (auto p = getPlugin(channel)) {
            for (auto& param : p->getParameters()) {
                if (paramIdx == param->getParameterIndex()) {
                    return param->getValue();
                }
            }
        }
    }
    return 0.0f;
}

std::vector<Srv::ParameterValue> Processor::getAllParamaterValues() {
    traceScope();
    if (m_isClient) {
        if (auto c = getClient()) {
            return c->getAllParameterValues();
        }
    } else {
        std::vector<Srv::ParameterValue> ret;
        for (int ch = 0; ch < m_channels; ch++) {
            if (auto p = getPlugin(ch)) {
                for (auto* param : p->getParameters()) {
                    ret.push_back({param->getParameterIndex(), param->getValue(), ch});
                }
            }
        }
        return ret;
    }
    return {};
}

const String Processor::getName() { return m_name; }

bool Processor::hasEditor() {
    if (m_isClient) {
        if (auto c = getClient()) {
            return c->hasEditor();
        }
    } else {
        bool ret;
        runOnMsgThreadSync([&] {
            if (auto p = getPlugin(0)) {
                ret = p->hasEditor();
            } else {
                ret = false;
            }
        });
        return ret;
    }
    return false;
}

bool Processor::supportsDoublePrecisionProcessing() {
    callBackendWithReturn(supportsDoublePrecisionProcessing);
    return false;
}

bool Processor::isSuspended() {
    callBackendWithReturn(isSuspended);
    return true;
}

double Processor::getTailLengthSeconds() {
    if (m_isClient) {
        if (auto c = getClient()) {
            return c->getTailLengthSeconds();
        }
    } else {
        double ret = 0.0;
        for (int ch = 0; ch < m_channels; ch++) {
            if (auto p = getPlugin(ch)) {
                ret = jmax(ret, p->getTailLengthSeconds());
            }
        }
        return ret;
    }
    return 0.0;
}

void Processor::getStateInformation(String& settings) {
    traceScope();
    if (m_isClient) {
        if (auto c = getClient()) {
            c->getStateInformation(settings);
        }
    } else {
        // no value for a channel without a plugin, as an empty block does not encode to an empty string
        std::vector<std::optional<MemoryBlock>> blocks;
        runOnMsgThreadSync([&] {
            for (int ch = 0; ch < m_channels; ch++) {
                auto& block = blocks.emplace_back();
                if (auto p = getPlugin(ch)) {
                    p->getStateInformation(block.emplace());
                }
            }
        });
        // encoding can take a while for large states, keep it off the message thread
        StringArray saSettings;
        for (auto& block : blocks) {
            saSettings.add(block ? block->toBase64Encoding() : String());
        }
        settings = saSettings.joinIntoString("|");
    }
}

void Processor::setStateInformation(const String& settings) {
    traceScope();
    if (m_isClient) {
        if (auto c = getClient()) {
            c->setStateInformation(settings);
        }
    } else {
        auto saSettings = StringArray::fromTokens(settings, "|", "");
        // settings stored with another channel layout can have less parts
        int channels = jmin(m_channels, saSettings.size());
        std::vector<MemoryBlock> blocks((size_t)channels);
        for (int ch = 0; ch < channels; ch++) {
            blocks[(size_t)ch].fromBase64Encoding(saSettings.getReference(ch));
        }
        runOnMsgThreadSync([&] {
            for (int ch = 0; ch < channels; ch++) {
                if (auto p = getPlugin(ch)) {
                    p->setStateInformation(blocks[(size_t)ch].getData(), (int)blocks[(size_t)ch].getSize());
                }
            }
        });
    }
}

bool Processor::checkBusesLayoutSupported(const AudioProcessor::BusesLayout& layout) {
    if (!m_isClient) {
        if (auto p = getPlugin(0)) {
            return p->checkBusesLayoutSupported(layout);
        }
    }
    return true;
}

bool Processor::setBusesLayout(const AudioProcessor::BusesLayout& layout) {
    if (!m_isClient) {
        for (int ch = 0; ch < m_channels; ch++) {
            if (auto p = getPlugin(ch)) {
                if (!p->setBusesLayout(layout)) {
                    return false;
                }
            }
        }
    }
    return true;
}

AudioProcessor::BusesLayout Processor::getBusesLayout() {
    if (!m_isClient) {
        if (auto p = getPlugin(0)) {
            return p->getBusesLayout();
        }
    }
    return {};
}

int Processor::getBusCount(bool isInput) {
    if (!m_isClient) {
        if (auto p = getPlugin(0)) {
            return p->getBusCount(isInput);
        }
    }
    return 0;
}

bool Processor::canAddBus(bool isInput) {
    if (!m_isClient) {
        if (auto p = getPlugin(0)) {
            return p->canAddBus(isInput);
        }
    }
    return false;
}

bool Processor::canRemoveBus(bool isInput) {
    if (!m_isClient) {
        if (auto p = getPlugin(0)) {
            return p->canRemoveBus(isInput);
        }
    }
    return false;
}

bool Processor::addBus(bool isInput) {
    if (!m_isClient) {
        if (auto p = getPlugin(0)) {
            return p->addBus(isInput);
        }
    }
    return false;
}

bool Processor::removeBus(bool isInput) {
    if (!m_isClient) {
        if (auto p = getPlugin(0)) {
            return p->removeBus(isInput);
        }
    }
    return false;
}

void Processor::setPlayHead(AudioPlayHead* phead) {
    if (m_isClient) {
        if (auto c = getClient()) {
            c->setPlayHead(phead);
        }
    } else {
        for (int ch = 0; ch < m_channels; ch++) {
            if (auto p = getPlugin(ch)) {
                p->setPlayHead(phead);
            }
        }
    }
}

int Processor::getNumPrograms() {
    callBackendWithReturn(getNumPrograms);
    return 1;
}

const String Processor::getProgramName(int idx) {
    callBackendWithArgs1Return(getProgramName, idx);
    return {};
}

void Processor::setCurrentProgram(int idx, int channel) {
    if (m_isClient) {
        if (auto c = getClient()) {
            c->setCurrentProgram(idx, channel);
        }
    } else {
        if (auto p = getPlugin(channel)) {
            p->setCurrentProgram(idx);
        }
    }
}

int Processor::getTotalNumOutputChannels() {
    if (m_isClient) {
        if (auto c = getClient()) {
            return c->getTotalNumOutputChannels();
        }
    } else {
        if (m_channels > 1) {
            return m_channels;
        } else {
            if (auto p = getPlugin(0)) {
                return p->getTotalNumOutputChannels();
            }
        }
    }
    return 0;
}

int Processor::getChannelInstances() {
    if (m_isClient) {
        if (auto c = getClient()) {
            return c->getChannelInstances();
        }
    } else {
        return m_channels;
    }
    return 0;
}

}  // namespace e47
