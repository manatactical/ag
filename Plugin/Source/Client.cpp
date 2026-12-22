/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#include "Client.hpp"
#include <memory>
#include "PluginProcessor.hpp"
#include "ServiceReceiver.hpp"
#include "AudioStreamer.hpp"
#include "KeyAndMouse.hpp"

#ifdef JUCE_WINDOWS
#include "windows.h"
#else
#include "fcntl.h"
#endif

namespace e47 {

std::atomic_uint32_t Client::count{0};

Client::Client(PluginProcessor* processor)
    : Thread("Client"), LogTag("client"), m_processor(processor), m_msgFactory(this) {
    initAsyncFunctors();
    count++;
}

Client::~Client() {
    traceScope();
    stopAsyncFunctors();
    signalThreadShouldExit();
    close();
    count--;
}

bool Client::configFileChanged(const File& file, std::pair<int64, int64>& stamp) {
    std::pair<int64, int64> current(file.getLastModificationTime().toMilliseconds(), file.getSize());
    // a missing file has no stamp, so it always counts as changed
    bool changed = current != stamp || current == std::pair<int64, int64>();
    stamp = current;
    return changed;
}

void Client::run() {
    traceScope();
    logln("entering client loop");
    uint32 cpuUpdateSeconds = 5;
    uint32 syncSeconds = 10;
    uint32 loops = 0;
    MessageFactory msgFactory(this);
#ifndef AG_UNIT_TESTS
    std::pair<int64, int64> cfgStamp;
    int cfgRetries = 0;
#endif
    while (!threadShouldExit()) {
        purgeRetiredStreamers();
#ifndef AG_UNIT_TESTS
        // Check for config updates from other clients
        File cfgFile(Defaults::getConfigFileName(Defaults::ConfigPlugin));
        if (configFileChanged(cfgFile, cfgStamp)) {
            auto cfg = configParseFile(cfgFile.getFullPathName());
            // the file could be locked or half written, but a broken one stays broken until it changes
            if (cfg.empty() && ++cfgRetries < 5) {
                cfgStamp = {};
            } else {
                cfgRetries = 0;
            }
            int newNum;
            if (!jsonGetValue(cfg, "BufferSettingByPlugin", false)) {
                newNum = jsonGetValue(cfg, "NumberOfBuffers", NUM_OF_BUFFERS.load());
                if (NUM_OF_BUFFERS != newNum) {
                    logln("number of buffers changed from " << NUM_OF_BUFFERS << " to " << newNum);
                    NUM_OF_BUFFERS = newNum;
                    reconnect();
                }
            }
            newNum = jsonGetValue(cfg, "LoadPluginTimeoutMS", LOAD_PLUGIN_TIMEOUT.load());
            if (LOAD_PLUGIN_TIMEOUT != newNum) {
                logln("timeout for leading a plugin changed from " << LOAD_PLUGIN_TIMEOUT << " to " << newNum);
                LOAD_PLUGIN_TIMEOUT = newNum;
            }
            m_processor->loadConfig(cfg, true);
        }
#endif

        // Start/stop tray connection, if the setting changed
        m_processor->setDisableTray(m_processor->getDisableTray());

        auto srvInfo = getServer();
        auto servers = m_processor->getServersMDNS();

        // Try to auto connect to the first available host discovered via mDNS
        if (!srvInfo.isValid()) {
            if (servers.size() > 0) {
                setServer(servers[0]);
                srvInfo = servers[0];
            }
        } else {
            // if a server has multiple IPs we have to make sure that we don't trigger reconnects every time
            bool hostMatchExists = false;
            for (auto& si : servers) {
                if (si.getHostAndID() == srvInfo.getHostAndID()) {
                    hostMatchExists = true;
                    break;
                }
            }
            for (auto& si : servers) {
                bool reconnect = false;
                if (si.matches(srvInfo) && si != srvInfo &&
                    (!hostMatchExists || si.getHostAndID() == srvInfo.getHostAndID())) {
                    // reconnect if the address of the same server has changed
                    reconnect = si.getHostAndID() != srvInfo.getHostAndID();
                    srvInfo = si;
                    std::lock_guard<std::mutex> lock(m_srvMtx);
                    m_srvInfo = si;
                } else if (srvInfo.getUUID() == Uuid::null() && srvInfo.getHostAndID() == si.getHostAndID()) {
                    // reconnect to the MDNS info
                    reconnect = true;
                    srvInfo = si;
                    std::lock_guard<std::mutex> lock(m_srvMtx);
                    m_srvInfo = si;
                }
                if (reconnect) {
                    logln("server info changed, triggering reconnect");
                    std::lock_guard<std::mutex> lock(m_srvMtx);
                    m_needsReconnect = true;
                    break;
                }
            }
        }

        // Health check & reconnect
        if ((!isReady(LOAD_PLUGIN_TIMEOUT + 5000) || m_needsReconnect) && srvInfo.isValid() && !threadShouldExit()) {
            logln("(re)connecting...");
            // planned reconnect: the old server still has the current plugin state, the reload needs it
            if (m_needsReconnect && m_connected && !m_error) {
                m_processor->fetchPluginSettings();
            }
            close();
            init();
            if (m_ready && m_onConnectCallback) {
                m_onConnectCallback();
            }
        }

        // requests of the message thread, which must not wait for the server
        if (isReadyLockFree()) {
            if (m_hideRequested) {
                Message<HidePlugin> msg(this);
                // take the request under the lock, editPlugin() could open an editor in between otherwise
                LockByID lock(*this, HIDEPLUGIN);
                if (m_hideRequested.exchange(false)) {
                    msg.send(m_cmdOut.get());
                }
            }
            if (m_settingsFetchRequested.exchange(false)) {
                m_processor->fetchPluginSettings();
            }
        }

        // CPU load update
        if ((loops % cpuUpdateSeconds == 0) && isReadyLockFree()) {
            updateCPULoad();
        }

        // Trigger sync
        if ((loops % syncSeconds == 0) && isReadyLockFree()) {
            m_processor->sync();
        }

        // Check for auto reconnect
        m_processor->autoRetry();

        if (isReadyLockFree()) {
            TimeStatistic::Timeout timeout(1000);
            while (isReadyLockFree() && timeout.getMillisecondsLeft() > 0 && !threadShouldExit() &&
                   !m_settingsFetchRequested) {
                MessageHelper::Error err;
                auto msg = msgFactory.getNextMessage(m_cmdIn.get(), &err, 100);
                if (nullptr != msg) {
                    switch (msg->getType()) {
                        case Key::Type:
                            if (auto m = Message<Any>::convert<Key>(msg)) {
                                handleMessage(m);
                            }
                            break;
                        case Clipboard::Type:
                            if (auto m = Message<Any>::convert<Clipboard>(msg)) {
                                handleMessage(m);
                            }
                            break;
                        case ParameterValue::Type:
                            if (auto m = Message<Any>::convert<ParameterValue>(msg)) {
                                handleMessage(m);
                            }
                            break;
                        case ParameterGesture::Type:
                            if (auto m = Message<Any>::convert<ParameterGesture>(msg)) {
                                handleMessage(m);
                            }
                            break;
                        case PluginStatus::Type:
                            if (auto m = Message<Any>::convert<PluginStatus>(msg)) {
                                handleMessage(m);
                            }
                            break;
                        case HidePlugin::Type:
                            if (auto m = Message<Any>::convert<HidePlugin>(msg)) {
                                handleMessage(m);
                            }
                            break;
                        case ServerError::Type:
                            if (auto m = Message<Any>::convert<ServerError>(msg)) {
                                handleMessage(m);
                            }
                            break;
                        default:
                            logln("unknown message type " << msg->getType());
                    }
                } else if (err.code != MessageHelper::E_TIMEOUT) {
                    // without this a lost connection spins the loop
                    logln("command receive failed: " << err.toString());
                    m_error = true;
                }
            }
        } else {
            // Relax
            sleepExitAware(1000);
        }

        loops++;
    }
    logln("client loop terminated");
}

void Client::handleMessage(std::shared_ptr<Message<Key>> msg) {
#if defined(JUCE_MAC) || defined(JUCE_WINDOWS)
    traceScope();
    runOnMsgThreadAsync([this, msg] {
        traceScope();
        void* nativeHandle = nullptr;
#ifdef JUCE_WINDOWS
        if (auto* e = m_processor->getActiveEditor()) {
            if (auto* p = e->getPeer()) {
                nativeHandle = p->getNativeHandle();
            }
        }
        if (nullptr == nativeHandle) {
            logln("unable to get native handle");
            return;
        }
#endif
        auto* codes = pPLD(msg).getKeyCodes();
        auto num = pPLD(msg).getKeyCount();
        uint16_t key = 0;
        uint64_t flags = 0;
        if (decodeKeys(codes, num, key, flags)) {
            keyEventDown(key, flags, true, nativeHandle);
            keyEventUp(key, flags, true, nativeHandle);
        }
    });
#else
    ignoreUnused(msg);
#endif
}

void Client::handleMessage(std::shared_ptr<Message<Clipboard>> msg) {
    runOnMsgThreadAsync([str = pPLD(msg).getString()] { SystemClipboard::copyTextToClipboard(str); });
}

void Client::handleMessage(std::shared_ptr<Message<ParameterValue>> msg) {
    m_processor->updateParameterValue(pDATA(msg)->idx, pDATA(msg)->channel, pDATA(msg)->paramIdx, pDATA(msg)->value,
                                      false);
}

void Client::handleMessage(std::shared_ptr<Message<ParameterGesture>> msg) {
    m_processor->updateParameterGestureTracking(pDATA(msg)->idx, pDATA(msg)->channel, pDATA(msg)->paramIdx,
                                                pDATA(msg)->gestureIsStarting);
}

void Client::handleMessage(std::shared_ptr<Message<PluginStatus>> msg) {
    auto jstatus = pPLD(msg).getJson();
    try {
        logln("updating plugin status: " << jstatus.dump());
        m_processor->updatePluginStatus(jstatus["idx"].get<int>(), jstatus["ok"].get<bool>(),
                                        jstatus["err"].get<std::string>());
    } catch (const json::exception& e) {
        logln("failed to update plugin status: " << e.what());
    }
}

void Client::handleMessage(std::shared_ptr<Message<HidePlugin>> msg) {
    m_processor->hidePluginFromServer(pPLD(msg).getNumber());
}

void Client::handleMessage(std::shared_ptr<Message<ServerError>> msg) {
    runOnMsgThreadAsync([chain = getLoadedPluginsString(), err = pPLD(msg).getString()] {
        AlertWindow::showMessageBoxAsync(AlertWindow::WarningIcon, "Server Error",
                                         "The server reported an error for plugin chain '" + chain + "': " + err);
    });
}

void Client::setServer(const ServerInfo& srv) {
    traceScope();

    auto newSrv = srv;

    if (srv.getUUID() == Uuid::null()) {
        auto mdnsInfo = ServiceReceiver::lookupServerInfo(srv.getHostAndID());
        if (mdnsInfo.isValid()) {
            newSrv = mdnsInfo;
        }
    }

    logln("setting server to " << newSrv.toString());

    std::lock_guard<std::mutex> lock(m_srvMtx);
    if (m_srvInfo != newSrv) {
        m_srvInfo = newSrv;
        m_needsReconnect = true;
    }
}

ServerInfo Client::getServer() {
    std::lock_guard<std::mutex> lock(m_srvMtx);
    return m_srvInfo;
}

void Client::setPluginScreenUpdateCallback(ScreenUpdateCallback fn) {
    traceScope();
    std::lock_guard<std::mutex> lock(m_pluginScreenMtx);
    m_pluginScreenUpdateCallback = fn;
}

void Client::setOnConnectCallback(OnConnectCallback fn) {
    traceScope();
    LockByID lock(*this, SETONCONNECTCALLBACK);
    m_onConnectCallback = fn;
}

void Client::setOnCloseCallback(OnCloseCallback fn) {
    traceScope();
    LockByID lock(*this, SETONCLOSECALLBACK);
    m_onCloseCallback = fn;
}

void Client::init(int channelsIn, int channelsOut, int channelsSC, double rate, int samplesPerBlock,
                  bool doublePrecission) {
    traceScope();
    logln("init: channelsIn=" << channelsIn << " channelsOut=" << channelsOut << " channelsSC=" << channelsSC
                              << " rate=" << rate << " samplesPerBlock=" << samplesPerBlock
                              << " doublePrecision=" << (int)doublePrecission);
    LockByID lock(*this, INIT1);
    if (!m_ready || m_channelsIn != channelsIn || m_channelsOut != channelsOut || m_channelsSC != channelsSC ||
        m_sampleRate != rate || m_samplesPerBlock != samplesPerBlock || m_doublePrecission != doublePrecission) {
        m_channelsIn = channelsIn;
        m_channelsOut = channelsOut;
        m_channelsSC = channelsSC;
        m_sampleRate = rate;
        m_samplesPerBlock = samplesPerBlock;
        m_doublePrecission = doublePrecission;
        m_needsReconnect = true;
        m_ready = false;
        m_streamerNumBuffers = -1;
        logln("init: paramater change, requesting reconnect");
    }
}

void Client::init() {
    traceScope();
    LockByID lock(*this, INIT2);

    // cleared before reading the settings: a request coming in while we connect has to survive
    m_needsReconnect = false;

    auto srvInfo = getServer();
    bool useUnixDomain = srvInfo.getLocalMode() && Defaults::unixDomainSocketsSupported();
    int port = Defaults::SERVER_PORT + srvInfo.getID();

#if !JucePlugin_IsMidiEffect
    if (m_channelsOut == 0 || m_sampleRate == 0.0 || m_samplesPerBlock == 0) {
        return;
    }
#endif

    m_error = true;
    m_cmdOut = std::make_unique<StreamingSocket>();

    if (useUnixDomain) {
        auto socketPath = Defaults::getSocketPath(Defaults::SERVER_SOCK, {{"id", String(srvInfo.getID())}});
        logln("connecting server: " << socketPath.getFullPathName());
        if (!m_cmdOut->connect(socketPath, 1000)) {
            logln("local connection to server failed");
            useUnixDomain = false;
        }
    }

    if (!m_cmdOut->isConnected()) {
        logln("connecting server: " << srvInfo.getHostAndID());
        m_cmdOut->connect(srvInfo.getHost(), port, 1000);
    }

    if (m_cmdOut->isConnected()) {
        HandshakeRequest cfg = {AG_PROTOCOL_VERSION,
                                m_channelsIn,
                                m_channelsOut,
                                m_channelsSC,
                                m_sampleRate,
                                m_samplesPerBlock,
                                m_doublePrecission,
                                getTagId(),
                                0,
                                0,
                                m_processor->getActiveChannels().toInt(),
                                0};
        if (m_processor->getNoSrvPluginListFilter()) {
            cfg.setFlag(HandshakeRequest::NO_PLUGINLIST_FILTER);
        }

        if (!send(m_cmdOut.get(), reinterpret_cast<const char*>(&cfg), sizeof(cfg))) {
            m_cmdOut->close();
            return;
        }

        HandshakeResponse resp;
        MessageHelper::Error err;
        if (!read(m_cmdOut.get(), &resp, sizeof(resp), LOAD_PLUGIN_TIMEOUT, &err)) {
            logln("handshake error: " << err.toString());
            m_cmdOut->close();
            return;
        }
        m_cmdOut->close();

        m_srvLocalMode = resp.isFlag(HandshakeResponse::LOCAL_MODE);
        logln("server local mode is " << (int)m_srvLocalMode);

        File workerSocketPath;

        if (useUnixDomain) {
            workerSocketPath = Defaults::getSocketPath(Defaults::WORKER_SOCK,
                                                       {{"id", String(srvInfo.getID())}, {"n", String(resp.port)}});
            logln("connecting worker: " << workerSocketPath.getFullPathName());
            m_cmdOut->connect(workerSocketPath);
        } else {
            logln("connecting worker: " << srvInfo.getHost() << ":" << resp.port);
            m_cmdOut->connect(srvInfo.getHost(), resp.port);
        }

        if (!m_cmdOut->isConnected()) {
            logln("connection to server failed");
            m_cmdOut.reset();
            return;
        }

        m_cmdIn = std::make_unique<StreamingSocket>();
        if (useUnixDomain ? !m_cmdIn->connect(workerSocketPath) : !m_cmdIn->connect(srvInfo.getHost(), resp.port)) {
            logln("failed to setup command receive connection");
            m_cmdIn.reset();
            return;
        }
        logln("command connection established");

        StreamingSocket* audioSock = nullptr;
        audioSock = new StreamingSocket;
        if (useUnixDomain ? !audioSock->connect(workerSocketPath) : !audioSock->connect(srvInfo.getHost(), resp.port)) {
            logln("failed to setup audio connection");
            delete audioSock;
            audioSock = nullptr;
        }

        m_screenSocket = std::make_unique<StreamingSocket>();
        if (useUnixDomain ? !m_screenSocket->connect(workerSocketPath)
                          : !m_screenSocket->connect(srvInfo.getHost(), resp.port)) {
            logln("failed to setup screen connection");
            m_screenSocket.reset();
        }

        if (nullptr != audioSock) {
            logln("audio connection established");
            auto opts = RealtimeOptions().withProcessingTimeMs(jmax(1.0, m_samplesPerBlock / m_sampleRate * 1000 - 1));
            std::lock_guard<std::mutex> audiolck(m_audioMtx);
            if (m_doublePrecission) {
                m_audioStreamerD = std::make_shared<AudioStreamer<double>>(this, audioSock);
                m_streamerNumBuffers = m_audioStreamerD->getNumBuffers();
                m_audioStreamerD->startRealtimeThread(opts);
            } else {
                m_audioStreamerF = std::make_shared<AudioStreamer<float>>(this, audioSock);
                m_streamerNumBuffers = m_audioStreamerF->getNumBuffers();
                m_audioStreamerF->startRealtimeThread(opts);
            }
        } else {
            return;
        }

        if (nullptr != m_screenSocket) {
            logln("screen connection established");
            m_screenWorker = std::make_unique<ScreenReceiver>(this, m_screenSocket.get());
            m_screenWorker->startThread();
        } else {
            return;
        }

        // receive plugin list
        updatePluginList();

        m_ready = true;
        m_error = false;
        m_connected = true;
    } else {
        logln("connection to server failed");
    }
}

bool Client::isReady(int timeout) {
    traceScope();
    int retry = timeout / 10;
    bool locked = false;
    while (retry-- > 0) {
        if ((locked = m_clientMtx.try_lock()) == true) {
            break;
        } else {
            sleep(10);
        }
    }
    if (locked) {
        m_ready = !m_error && !m_needsReconnect && nullptr != m_cmdOut && m_cmdOut->isConnected() &&
                  m_screenWorker->isThreadRunning() && nullptr != m_screenSocket && m_screenSocket->isConnected() &&
                  audioConnectionOk();
        m_clientMtx.unlock();
    } else {
        logln(getLoadedPluginsString() << ": error: isReady can't acquire lock, locked by " << m_clientMtxId.load());
        m_error = true;
    }
    return !m_error && m_ready;
}

bool Client::isReadyLockFree() { return !m_error && m_ready; }

void Client::purgeRetiredStreamers() {
    std::vector<std::shared_ptr<void>> unused;
    {
        std::lock_guard<std::mutex> lock(m_audioMtx);
        for (auto it = m_retiredStreamers.begin(); it != m_retiredStreamers.end();) {
            // nobody can get a new reference to a retired streamer
            if (it->use_count() == 1) {
                unused.push_back(std::move(*it));
                it = m_retiredStreamers.erase(it);
            } else {
                ++it;
            }
        }
    }
    // destroyed here, outside of the lock
}

void Client::close() {
    traceScope();
    // not m_ready: isReady() clears that before the reconnect gets here
    if (m_connected.exchange(false)) {
        logln("closing");
        if (m_onCloseCallback) {
            m_onCloseCallback();
        }
    }
    m_ready = false;
    LockByID lock(*this, CLOSE);
    {
        std::lock_guard<std::mutex> pluginsLock(m_pluginsMtx);
        m_plugins.clear();
    }
    if (nullptr != m_screenSocket && m_screenSocket->isConnected()) {
        m_screenSocket->close();
    }
    if (nullptr != m_screenWorker && m_screenWorker->isThreadRunning()) {
        m_screenWorker->signalThreadShouldExit();
        m_screenWorker->waitForThreadToExit(100);
        m_screenWorker.reset();
        m_screenSocket.reset();
    }
    if (nullptr != m_cmdOut) {
        if (m_cmdOut->isConnected()) {
            m_cmdOut->close();
        }
        m_cmdOut.reset();
    }
    std::shared_ptr<AudioStreamer<double>> streamerD;
    std::shared_ptr<AudioStreamer<float>> streamerF;
    {
        std::lock_guard<std::mutex> audiolck(m_audioMtx);
        streamerD = std::move(m_audioStreamerD);
        streamerF = std::move(m_audioStreamerF);
        m_streamerNumBuffers = -1;
    }
    auto retire = [this](auto&& streamer) {
        if (nullptr != streamer) {
            streamer->stop();
            streamer->waitForThreadToExit(100);
            std::lock_guard<std::mutex> audiolck(m_audioMtx);
            m_retiredStreamers.push_back(std::move(streamer));
        }
    };
    retire(std::move(streamerD));
    retire(std::move(streamerF));
}

Image Client::getPluginScreen() {
    traceScope();
    std::lock_guard<std::mutex> lock(m_pluginScreenMtx);
    return *m_pluginScreen;
}

void Client::setPluginScreen(std::shared_ptr<Image> img, int w, int h) {
    traceScope();
    std::lock_guard<std::mutex> lock(m_pluginScreenMtx);
    m_pluginScreen = img;
    if (m_pluginScreenUpdateCallback) {
        m_pluginScreenUpdateCallback(m_pluginScreen, w, h);
    }
}

void Client::quit() {
    traceScope();
    // called from close which already holds a lock
    Message<Quit> msg(this);
    msg.send(m_cmdOut.get());
}

bool Client::addPlugin(String id, StringArray& presets, ParameterByChannelList& params, bool& hasEditor,
                       bool& scDisabled, const String& settings, const String& layout, uint64 monoChannels,
                       String& err) {
    traceScope();

    if (!isReadyLockFree()) {
        err = "client not ready";
        return false;
    };

    err.clear();
    MessageHelper::Error e;
    Message<AddPlugin> msg(this);
    PLD(msg).setJson({{"id", id.toStdString()},
                      {"settings", settings.toStdString()},
                      {"layout", layout.toStdString()},
                      {"monoChannels", monoChannels}});

    LockByID lock(*this, ADDPLUGIN);

    TimeStatistic::Timeout timeout(LOAD_PLUGIN_TIMEOUT);

    if (msg.send(m_cmdOut.get())) {
        Message<AddPluginResult> msgResult(this);
        if (!msgResult.read(m_cmdOut.get(), &e, timeout.getMillisecondsLeft())) {
            err = "seems like the plugin crashed the server or did not load (" + e.toString() + ")";
            logln("error: " << err);
            m_error = true;
            return false;
        }
        auto jresult = PLD(msgResult).getJson();
        if (!checkAddPluginResult(jresult, err)) {
            logln("load error: " << err);
            // only a plain failure is followed by no further messages, otherwise the stream is out of sync
            if (!jsonHasValue(jresult, "success") || jsonGetValue(jresult, "success", false)) {
                m_error = true;
            }
            return false;
        }

        if (timeout.getMillisecondsLeft() == 0) {
            err = "failed to finish load: timeout before getting presets";
            logln(err);
            m_error = true;
            return false;
        }

        Message<Presets> msgPresets(this);
        if (!msgPresets.read(m_cmdOut.get(), &e, timeout.getMillisecondsLeft())) {
            err = "failed to read presets: " + e.toString();
            logln(err);
            m_error = true;
            return false;
        }
        presets = StringArray::fromTokens(msgPresets.payload.getString(), "|", "");
        if (timeout.getMillisecondsLeft() == 0) {
            err = "failed to finish load: timeout before getting parameters";
            logln(err);
            m_error = true;
            return false;
        }

        // Number Multi-Mono instances
        int pluginChannels = jsonGetValue(jresult, "channelInstances", 0);

        Message<Parameters> msgParams(this);
        if (!msgParams.read(m_cmdOut.get(), &e, timeout.getMillisecondsLeft())) {
            err = "failed to read parameters: " + e.toString();
            logln(err);
            m_error = true;
            return false;
        }
        auto jparams = msgParams.payload.getJson();
        if (!jparams.is_null() && !jparams.is_array()) {
            err = "invalid parameters in the server reply";
            logln(err);
            m_error = true;
            return false;
        }
        ParameterByChannelList paramsBak(std::move(params));
        params.resize((size_t)pluginChannels);
        for (auto& jparam : jparams) {
            auto newParam = Parameter::fromJson(jparam);

            for (size_t ch = 0; ch < (size_t)pluginChannels; ch++) {
                params[ch].push_back(newParam);
                auto& newAddedParam = params[ch].back();

                if (paramsBak.size() == (size_t)pluginChannels) {
                    for (auto& oldParam : paramsBak[ch]) {
                        if (newAddedParam.idx == oldParam.idx) {
                            newAddedParam.automationSlot = oldParam.automationSlot;
                            break;
                        }
                    }
                }
            }
        }

        m_latency = jsonGetValue(jresult, "latency", 0);
        hasEditor = jsonGetValue(jresult, "hasEditor", false);
        scDisabled = jsonGetValue(jresult, "disabledSideChain", false);

        return true;
    }

    m_error = true;
    return false;
}

bool Client::checkAddPluginResult(const json& j, String& err) {
    if (!jsonGetValue(j, "success", false)) {
        err = jsonGetValue(j, "err", String("invalid reply from the server"));
        return false;
    }
    int channelInstances = jsonGetValue(j, "channelInstances", -1);
    if (channelInstances < 0 || channelInstances > Defaults::PLUGIN_CHANNELS_MAX) {
        err = "invalid number of channel instances in the server reply";
        return false;
    }
    return true;
}

void Client::delPlugin(int idx) {
    traceScope();
    if (!isReadyLockFree()) {
        return;
    };
    Message<DelPlugin> msg(this);
    PLD(msg).setNumber(idx);
    LockByID lock(*this, DELPLUGIN);
    msg.send(m_cmdOut.get());
    // the server answers after unloading, which takes a while for a hung sandbox (one attempt waits for 1s)
    auto result = m_msgFactory.getResult(m_cmdOut.get(), jmax(5, LOAD_PLUGIN_TIMEOUT / 1000));
    if (nullptr == result) {
        m_error = true;
    } else if (result->getReturnCode() > -1) {
        m_latency = result->getReturnCode();
    }
}

void Client::editPlugin(int idx, int channel, int x, int y) {
    traceScope();
    if (!isReadyLockFree()) {
        return;
    };
    m_hideRequested = false;  // a pending hide must not close the editor that gets opened now
    Message<EditPlugin> msg(this);
    DATA(msg)->index = idx;
    DATA(msg)->channel = channel;
    DATA(msg)->x = x;
    DATA(msg)->y = y;
    LockByID lock(*this, EDITPLUGIN);
    msg.send(m_cmdOut.get());
}

void Client::hidePlugin() {
    traceScope();
    if (!isReadyLockFree()) {
        return;
    };
    Message<HidePlugin> msg(this);
    // the message thread must not wait for a chain load, the client thread sends it later then
    LockByID lock(*this, HIDEPLUGIN, false);
    if (!lock.locked) {
        m_hideRequested = true;
        return;
    }
    msg.send(m_cmdOut.get());
}

String Client::getPluginSettings(int idx) {
    traceScope();
    // not isReadyLockFree(): the settings are also fetched right before a planned reconnect
    if (!m_connected || m_error) {
        return {};
    };
    Message<GetPluginSettings> msg(this);
    PLD(msg).setNumber(idx);
    LockByID lock(*this, GETPLUGINSETTINGS);
    if (nullptr == m_cmdOut) {
        return {};
    }
    if (!msg.send(m_cmdOut.get())) {
        m_error = true;
    } else {
        Message<PluginSettings> res(this);
        MessageHelper::Error err;
        if (res.read(m_cmdOut.get(), &err, LOAD_PLUGIN_TIMEOUT)) {
            return PLD(res).getString();
        } else {
            logln(getLoadedPluginsString()
                  << ": failed to read PluginSettings message for idx " << idx << ": " << err.toString());
            m_error = true;
        }
    }
    return {};
}

void Client::setPluginSettings(int idx, String settings) {
    traceScope();
    Message<SetPluginSettings> msg(this);
    PLD(msg).setNumber(idx);
    LockByID lock(*this, SETPLUGINSETTINGS);
    if (!msg.send(m_cmdOut.get())) {
        m_error = true;
    } else {
        Message<PluginSettings> msgSettings(this);
        PLD(msgSettings).setString(settings);
        if (!msgSettings.send(m_cmdOut.get())) {
            logln("failed to send settings");
            m_error = true;
        }
    }
}

void Client::bypassPlugin(int idx) {
    traceScope();
    if (!isReadyLockFree()) {
        return;
    };
    Message<BypassPlugin> msg(this);
    PLD(msg).setNumber(idx);
    LockByID lock(*this, BYPASSPLUGIN);
    msg.send(m_cmdOut.get());
}

void Client::unbypassPlugin(int idx) {
    traceScope();
    if (!isReadyLockFree()) {
        return;
    };
    Message<UnbypassPlugin> msg(this);
    PLD(msg).setNumber(idx);
    LockByID lock(*this, UNBYPASSPLUGIN);
    msg.send(m_cmdOut.get());
}

void Client::exchangePlugins(int idxA, int idxB) {
    traceScope();
    if (!isReadyLockFree()) {
        return;
    };
    Message<ExchangePlugins> msg(this);
    DATA(msg)->idxA = idxA;
    DATA(msg)->idxB = idxB;
    LockByID lock(*this, EXCHANGEPLUGINS);
    msg.send(m_cmdOut.get());
}

Array<ServerPlugin> Client::getRecents() {
    traceScope();
    Array<ServerPlugin> recents;
    if (!isReadyLockFree()) {
        return recents;
    };
    Message<RecentsList> msg(this);
    MessageHelper::Error err;
    LockByID lock(*this, GETRECENTS);
    msg.send(m_cmdOut.get());
    if (msg.read(m_cmdOut.get(), &err, 5000)) {
        String listChunk(PLD(msg).str, (size_t)*PLD(msg).size);
        auto list = StringArray::fromLines(listChunk);
        for (auto& line : list) {
            if (!line.isEmpty()) {
                recents.add(ServerPlugin::fromString(line));
            }
        }
    } else {
        logln(getLoadedPluginsString() << ": failed to read RecentsList message: " << err.toString());
        m_error = true;
    }
    return recents;
}

void Client::setPreset(int idx, int channel, int preset) {
    traceScope();
    if (!isReadyLockFree()) {
        return;
    };
    Message<Preset> msg(this);
    DATA(msg)->idx = idx;
    DATA(msg)->channel = channel;
    DATA(msg)->preset = preset;
    LockByID lock(*this, SETPRESET);
    msg.send(m_cmdOut.get());
}

void Client::setMonoChannels(int idx, uint64 channels) {
    traceScope();
    if (!isReadyLockFree()) {
        return;
    };
    logln("updating mono channels for plugin " << idx << ": " << ChannelSet::toString(channels, 0, m_channelsOut));
    Message<SetMonoChannels> msg(this);
    DATA(msg)->idx = idx;
    DATA(msg)->channels = channels;
    LockByID lock(*this, SETMONOCHANNELS);
    msg.send(m_cmdOut.get());
}

float Client::getParameterValue(int idx, int channel, int paramIdx) {
    traceScope();
    if (!isReadyLockFree()) {
        return 0;
    };
    Message<GetParameterValue> msg(this);
    DATA(msg)->idx = idx;
    DATA(msg)->channel = channel;
    DATA(msg)->paramIdx = paramIdx;
    LockByID lock(*this, GETPARAMETERVALUE);
    msg.send(m_cmdOut.get());
    Message<ParameterValue> ret(this);
    MessageHelper::Error err;
    if (ret.read(m_cmdOut.get(), &err)) {
        if (DATA(msg)->idx == DATA(ret)->idx && DATA(msg)->paramIdx == DATA(ret)->paramIdx) {
            return DATA(ret)->value;
        }
    }
    logln(getLoadedPluginsString() << ": failed to read parameter value idx=" << idx << " paramIdx=" << paramIdx << ": "
                                   << err.toString());
    m_error = true;
    return 0;
}

void Client::setParameterValue(int idx, int channel, int paramIdx, float val) {
    traceScope();
    if (!isReadyLockFree()) {
        return;
    };
    Message<ParameterValue> msg(this);
    DATA(msg)->idx = idx;
    DATA(msg)->channel = channel;
    DATA(msg)->paramIdx = paramIdx;
    DATA(msg)->value = val;
    LockByID lock(*this, SETPARAMETERVALUE);
    msg.send(m_cmdOut.get());
}

Array<Client::ParameterResult> Client::getAllParameterValues(int idx, int cnt) {
    traceScope();
    if (cnt <= 0 || !isReadyLockFree()) {
        return {};
    };
    Message<GetAllParameterValues> msg(this);
    PLD(msg).setNumber(idx);
    LockByID lock(*this, GETALLPARAMETERVALUES);
    msg.send(m_cmdOut.get());
    Array<Client::ParameterResult> ret;
    for (int i = 0; i < cnt; i++) {
        Message<ParameterValue> msgVal(this);
        MessageHelper::Error err;
        if (msgVal.read(m_cmdOut.get(), &err)) {
            if (idx == DATA(msgVal)->idx) {
                ret.add({DATA(msgVal)->paramIdx, DATA(msgVal)->channel, DATA(msgVal)->value});
            }
        } else {
            logln("failed to read parameter value: " << err.toString());
            m_error = true;
            break;
        }
    }
    return ret;
}

void Client::ScreenReceiver::run() {
    traceScope();
    Message<ScreenCapture> msg(getLogTagSource());
    MessageHelper::Error err;
    do {
        if (msg.read(m_socket, &err, 200)) {
            if (PLD(msg).hdr->size > 0) {
                auto& hdr = *PLD(msg).hdr;
                auto validDim = [](int d) { return d > 0 && d <= ImageReader::MAX_DIMENSION; };
                if (hdr.scale >= 1.0 && validDim(hdr.width) && validDim(hdr.height)) {
                    if (auto img = m_imgReader.read(DATA(msg), hdr.size)) {
                        m_client->setPluginScreen(img, (int)(hdr.width / hdr.scale), (int)(hdr.height / hdr.scale));
                    }
                } else {
                    logln("ignoring screen frame with invalid header: " << hdr.width << "x" << hdr.height);
                }
            } else {
                m_client->setPluginScreen(nullptr, 0, 0);
            }
        }
    } while (!threadShouldExit() && (err.code == MessageHelper::E_NONE || err.code == MessageHelper::E_TIMEOUT));
    if (!threadShouldExit()) {
        logln("screen receiver failed to read message: " << err.toString());
    }
    m_client->m_error = true;
    logln("screen receiver terminated");
}

void Client::mouseMove(const MouseEvent& event) {
    traceScope();
    sendMouseEvent(MouseEvType::MOVE, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                   event.mods.isAltDown());
}

void Client::mouseEnter(const MouseEvent& event) {
    traceScope();
    sendMouseEvent(MouseEvType::MOVE, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                   event.mods.isAltDown());
}

void Client::mouseDown(const MouseEvent& event) {
    traceScope();
    if (event.mods.isLeftButtonDown()) {
        sendMouseEvent(MouseEvType::LEFT_DOWN, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                       event.mods.isAltDown());
    } else if (event.mods.isRightButtonDown()) {
        sendMouseEvent(MouseEvType::RIGHT_DOWN, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                       event.mods.isAltDown());
    } else if (event.mods.isMiddleButtonDown()) {
        sendMouseEvent(MouseEvType::OTHER_DOWN, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                       event.mods.isAltDown());
    }
}

void Client::mouseDrag(const MouseEvent& event) {
    traceScope();
    if (event.mods.isLeftButtonDown()) {
        sendMouseEvent(MouseEvType::LEFT_DRAG, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                       event.mods.isAltDown());
    } else if (event.mods.isRightButtonDown()) {
        sendMouseEvent(MouseEvType::RIGHT_DRAG, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                       event.mods.isAltDown());
    } else if (event.mods.isMiddleButtonDown()) {
        sendMouseEvent(MouseEvType::OTHER_DRAG, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                       event.mods.isAltDown());
    }
}

void Client::mouseUp(const MouseEvent& event) {
    traceScope();
    if (event.mods.isLeftButtonDown()) {
        sendMouseEvent(MouseEvType::LEFT_UP, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                       event.mods.isAltDown());
    } else if (event.mods.isRightButtonDown()) {
        sendMouseEvent(MouseEvType::RIGHT_UP, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                       event.mods.isAltDown());
    } else if (event.mods.isMiddleButtonDown()) {
        sendMouseEvent(MouseEvType::OTHER_UP, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                       event.mods.isAltDown());
    }
}

void Client::mouseDoubleClick(const MouseEvent& event) {
    traceScope();
    sendMouseEvent(MouseEvType::DBL_CLICK, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                   event.mods.isAltDown());
}

void Client::mouseWheelMove(const MouseEvent& event, const MouseWheelDetails& wheel) {
    traceScope();
    if (!wheel.isInertial) {
        sendMouseEvent(MouseEvType::WHEEL, event.position, event.mods.isShiftDown(), event.mods.isCtrlDown(),
                       event.mods.isAltDown(), &wheel);
    }
}

void Client::sendMouseEvent(MouseEvType ev, Point<float> p, bool isShiftDown, bool isCtrlDown, bool isAltDown,
                            const MouseWheelDetails* wheel) {
    traceScope();
    if (!isReadyLockFree() || m_processor->getActivePlugin() == -1) {
        return;
    };
    Message<Mouse> msg(this);
    DATA(msg)->type = ev;
    DATA(msg)->x = p.x;
    DATA(msg)->y = p.y;
    DATA(msg)->isShiftDown = isShiftDown;
    DATA(msg)->isCtrlDown = isCtrlDown;
    DATA(msg)->isAltDown = isAltDown;
    if (ev == MouseEvType::WHEEL && nullptr != wheel) {
        DATA(msg)->deltaX = wheel->deltaX;
        DATA(msg)->deltaY = wheel->isReversed ? -wheel->deltaY : wheel->deltaY;
        DATA(msg)->isSmooth = wheel->isSmooth;
    } else {
        DATA(msg)->deltaX = 0;
        DATA(msg)->deltaY = 0;
        DATA(msg)->isSmooth = false;
    }
    LockByID lock(*this, SENDMOUSEEVENT);
    msg.send(m_cmdOut.get());
}

bool Client::keyPressed(const KeyPress& kp, Component* /* originatingComponent */) {
    traceScope();
    if (!isReadyLockFree() || m_processor->getActivePlugin() == -1) {
        return false;
    };
    auto modkeys = kp.getModifiers();
    bool consumed = true, isCopy = false, isPaste = false, isCut = false, isSelectAll = false;

#if JUCE_MAC
    isCopy = modkeys.isCommandDown() && kp.isKeyCode('C');
    isPaste = modkeys.isCommandDown() && kp.isKeyCode('V');
    isCut = modkeys.isCommandDown() && kp.isKeyCode('X');
    isSelectAll = modkeys.isCommandDown() && kp.isKeyCode('A');
#else
    isCopy = modkeys.isCtrlDown() && kp.isKeyCode('C');
    isPaste = modkeys.isCtrlDown() && kp.isKeyCode('V');
    isCut = modkeys.isCtrlDown() && kp.isKeyCode('X');
    isSelectAll = modkeys.isCtrlDown() && kp.isKeyCode('A');
#endif

    std::vector<uint16_t> keysToPress;
    if (!isCopy && !isPaste) {
        if (modkeys.isShiftDown()) {
            keysToPress.push_back(getKeyCode("Shift"));
        }
        if (modkeys.isCtrlDown()) {
            keysToPress.push_back(getKeyCode("Control"));
        }
        if (modkeys.isAltDown()) {
            keysToPress.push_back(getKeyCode("Option"));
        }
        if (modkeys.isCommandDown()) {
            keysToPress.push_back(getKeyCode("Command"));
        }
    }
    if (isCopy || isPaste || isCut || isSelectAll) {
        keysToPress.push_back(getKeyCode(isCopy ? "Copy" : isPaste ? "Paste" : isCut ? "Cut" : "SelectAll"));

        if (isPaste) {
            auto cbStr = SystemClipboard::getTextFromClipboard();
            Message<Clipboard> msg(this);
            PLD(msg).setString(cbStr);
            LockByID lock(*this, KEYPRESSED);
            msg.send(m_cmdOut.get());
        }
    } else {
        // compare the key of this event, isKeyCurrentlyDown() would pick an earlier held key on rollover
        static const std::pair<int, const char*> specialKeys[] = {{KeyPress::escapeKey, "Escape"},
                                                                  {KeyPress::spaceKey, "Space"},
                                                                  {KeyPress::returnKey, "Return"},
                                                                  {KeyPress::tabKey, "Tab"},
                                                                  {KeyPress::deleteKey, "Delete"},
                                                                  {KeyPress::backspaceKey, "Backspace"},
                                                                  {KeyPress::upKey, "UpArrow"},
                                                                  {KeyPress::downKey, "DownArrow"},
                                                                  {KeyPress::leftKey, "LeftArrow"},
                                                                  {KeyPress::rightKey, "RightArrow"},
                                                                  {KeyPress::pageUpKey, "PageUp"},
                                                                  {KeyPress::pageDownKey, "PageDown"},
                                                                  {KeyPress::homeKey, "Home"},
                                                                  {KeyPress::endKey, "End"},
                                                                  {KeyPress::F1Key, "F1"},
                                                                  {KeyPress::F2Key, "F2"},
                                                                  {KeyPress::F3Key, "F3"},
                                                                  {KeyPress::F4Key, "F4"},
                                                                  {KeyPress::F5Key, "F5"},
                                                                  {KeyPress::F6Key, "F6"},
                                                                  {KeyPress::F7Key, "F7"},
                                                                  {KeyPress::F8Key, "F8"},
                                                                  {KeyPress::F9Key, "F9"},
                                                                  {KeyPress::F10Key, "F10"},
                                                                  {KeyPress::F11Key, "F11"},
                                                                  {KeyPress::F12Key, "F12"},
                                                                  {KeyPress::F13Key, "F13"},
                                                                  {KeyPress::F14Key, "F14"},
                                                                  {KeyPress::F15Key, "F15"},
                                                                  {KeyPress::F16Key, "F16"},
                                                                  {KeyPress::F17Key, "F17"},
                                                                  {KeyPress::F18Key, "F18"},
                                                                  {KeyPress::F19Key, "F19"},
                                                                  {KeyPress::numberPad0, "Numpad0"},
                                                                  {KeyPress::numberPad1, "Numpad1"},
                                                                  {KeyPress::numberPad2, "Numpad2"},
                                                                  {KeyPress::numberPad3, "Numpad3"},
                                                                  {KeyPress::numberPad4, "Numpad4"},
                                                                  {KeyPress::numberPad5, "Numpad5"},
                                                                  {KeyPress::numberPad6, "Numpad6"},
                                                                  {KeyPress::numberPad7, "Numpad7"},
                                                                  {KeyPress::numberPad8, "Numpad8"},
                                                                  {KeyPress::numberPad9, "Numpad9"},
                                                                  {KeyPress::numberPadMultiply, "Numpad*"},
                                                                  {KeyPress::numberPadDelete, "NumpadClear"},
                                                                  {KeyPress::numberPadAdd, "Numpad+"},
                                                                  {KeyPress::numberPadSubtract, "Numpad-"},
                                                                  {KeyPress::numberPadEquals, "Numpad="},
                                                                  {KeyPress::numberPadDivide, "Numpad/"},
                                                                  {KeyPress::numberPadDecimalPoint, "Numpad."}};
        auto code = kp.getKeyCode();
        uint16_t kc = NOKEY;
        auto it = std::find_if(std::begin(specialKeys), std::end(specialKeys),
                               [code](const auto& k) { return k.first == code; });
        if (it != std::end(specialKeys)) {
            kc = getKeyCode(it->second);
            consumed = code != KeyPress::spaceKey;  // don't consume the space key
        } else if (code > 0 && code < 128) {
            auto ch = String::charToString((juce_wchar)code).toUpperCase().toStdString();
            kc = getKeyCode(ch);
            // other layouts have some of these unshifted, the server needs shift to type them
            if (isShiftedSymbol(ch) && !modkeys.isShiftDown()) {
                keysToPress.push_back(getKeyCode("Shift"));
            }
        }
        if (NOKEY != kc) {
            keysToPress.push_back(kc);
        }
    }

    Message<Key> msg(this);
    PLD(msg).setData(reinterpret_cast<const char*>(keysToPress.data()),
                     static_cast<int>(keysToPress.size() * sizeof(uint16_t)));
    LockByID lock(*this, KEYPRESSED);
    msg.send(m_cmdOut.get());

    return consumed;
}

void Client::updateScreenCaptureArea(int val) {
    traceScope();
    Message<UpdateScreenCaptureArea> msg(this);
    PLD(msg).setNumber(val);
    LockByID lock(*this, UPDATESCREENCAPTUREAREA);
    msg.send(m_cmdOut.get());
}

void Client::rescan(bool wipe) {
    traceScope();
    Message<Rescan> msg(this);
    PLD(msg).setNumber(wipe ? 1 : 0);
    LockByID lock(*this, RESCAN);
    msg.send(m_cmdOut.get());
}

void Client::restart() {
    traceScope();
    Message<Restart> msg(this);
    LockByID lock(*this, RESTART);
    msg.send(m_cmdOut.get());
}

void Client::updatePluginList(bool sendRequest) {
    traceScope();
    Message<PluginList> msg(this);
    LockByID lock(*this, UPDATEPLUGINLIST, false);  // NOT enforcing the lock as this is called from init()
    if (sendRequest) {
        msg.send(m_cmdOut.get());
    }
    std::vector<ServerPlugin> plugins;
    MessageHelper::Error err;
    if (!msg.read(m_cmdOut.get(), &err, LOAD_PLUGIN_TIMEOUT)) {
        logln("failed reading plugin list: " << err.toString());
    } else {
        auto jlist = PLD(msg).getJson();
        if (jsonHasValue(jlist, "plugins")) {
            try {
                for (auto jplug : jlist["plugins"]) {
                    plugins.push_back(ServerPlugin::fromJson(jplug));
                }
            } catch (const json::exception& e) {
                logln("invalid plugin list: " << e.what());
            }
        }
    }
    std::lock_guard<std::mutex> pluginsLock(m_pluginsMtx);
    m_plugins = std::move(plugins);
}

void Client::updateCPULoad() {
    traceScope();
    auto srvInfo = ServiceReceiver::lookupServerInfo(getServer().getHost());
    bool updated = false;
    int now = (int)(Time::getMillisecondCounter() / 1000);
    if (srvInfo.isValid()) {
        traceln("updating cpu load from mDNS");
        LockByID lock(*this, UPDATECPULOAD1);
        if (m_srvLoad != srvInfo.getLoad()) {
            m_srvLoad = srvInfo.getLoad();
            updated = true;
        }
        m_srvLoadLastUpdated = now;
    } else if (m_srvLoadLastUpdated + 10 < now) {
        traceln("updating cpu load via server request");
        Message<CPULoad> msg(this);
        LockByID lock(*this, UPDATECPULOAD2);
        msg.send(m_cmdOut.get());
        if (!msg.read(m_cmdOut.get())) {
            logln("failed to read CPULoad message");
            m_error = true;
        } else if (m_srvLoad != PLD(msg).getFloat()) {
            m_srvLoad = PLD(msg).getFloat();
            updated = true;
        }
        m_srvLoadLastUpdated = now;
    }
    if (updated) {
        m_processor->setCPULoad(m_srvLoad);
    }
}

StreamingSocket* Client::accept(StreamingSocket& sock) const {
    traceScope();
    StreamingSocket* clnt = nullptr;
    int retry = 100;
    do {
        if (sock.waitUntilReady(true, 200) > 0) {
            clnt = sock.waitForNextConnection();
            if (nullptr != clnt) {
                break;
            }
        }
    } while (--retry > 0);
    return clnt;
}

template <>
std::shared_ptr<AudioStreamer<float>> Client::getStreamer() {
    std::lock_guard<std::mutex> lock(m_audioMtx);
    return m_audioStreamerF;
}

template <>
std::shared_ptr<AudioStreamer<double>> Client::getStreamer() {
    std::lock_guard<std::mutex> lock(m_audioMtx);
    return m_audioStreamerD;
}

bool Client::audioConnectionOk() {
    traceScope();
    std::lock_guard<std::mutex> lock(m_audioMtx);
    return (nullptr != m_audioStreamerF && m_audioStreamerF->isOk()) ||
           (nullptr != m_audioStreamerD && m_audioStreamerD->isOk());
}

int Client::getNumActiveChannels() const {
    return (int)m_processor->getActiveChannels().getNumActiveChannelsCombined();
}

}  // namespace e47
