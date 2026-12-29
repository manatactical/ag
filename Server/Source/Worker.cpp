/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#include "Worker.hpp"
#include "Sandbox.hpp"
#include "Server.hpp"
#include "Processor.hpp"
#include "KeyAndMouse.hpp"
#include "Defaults.hpp"
#include "App.hpp"
#include "FakeDisplay.hpp"
#include "CPUInfo.hpp"
#include "ChannelSet.hpp"

#if defined(JUCE_MAC) || defined(JUCE_LINUX)
#include <sys/socket.h>
#include <fcntl.h>
#else
#include <windows.h>
#endif

namespace e47 {

std::atomic_uint32_t Worker::count{0};
std::atomic_uint32_t Worker::runCount{0};

Worker::Worker(std::shared_ptr<StreamingSocket> masterSocket, const HandshakeRequest& cfg, int sandboxModeRuntime,
               const String& peerHost)
    : Thread("Worker"),
      LogTag("worker"),
      m_masterSocket(masterSocket),
      m_cfg(cfg),
      m_audio(std::make_shared<AudioWorker>(this)),
      m_screen(std::make_shared<ScreenWorker>(this)),
      m_msgFactory(this),
      m_sandboxModeRuntime(sandboxModeRuntime),
      m_peerHost(peerHost),
      m_keyWatcher(std::make_unique<KeyWatcher>(this)),
      m_clipboardTracker(std::make_unique<ClipboardTracker>(this)) {
    traceScope();
    initAsyncFunctors();
    count++;
}

Worker::~Worker() {
    traceScope();
    stopAsyncFunctors();
    if (nullptr != m_cmdIn && m_cmdIn->isConnected()) {
        m_cmdIn->close();
    }
    waitForThreadAndLog(this, this);
    m_cmdIn.reset();
    m_cmdOut.reset();
    m_audio.reset();
    m_screen.reset();
    m_keyWatcher.reset();
    m_clipboardTracker.reset();
    count--;
}

void Worker::run() {
    traceScope();
    runCount++;
    setLogTagExtra("client:" + String::toHexString(m_cfg.clientId));

    getApp()->setWorkerErrorCallback(getThreadId(), [this](const String& err) {
        if (isThreadRunning()) {
            sendError(err);
        }
    });

    // lets the plugin windows of a plugin sandbox report their moves at once
    if (m_sandboxModeRuntime == Server::SANDBOX_PLUGIN) {
        getApp()->setWorkerBoundsCallback(getThreadId(),
                                          [this](juce::Rectangle<int> bounds) { sendScreenBounds(bounds); });
    }

    // make sure every exit path (early returns included) unregisters the callback and decrements runCount
    struct Cleanup {
        Worker* w;
        ~Cleanup() {
            getApp()->setWorkerErrorCallback(w->getThreadId(), nullptr);
            getApp()->setWorkerBoundsCallback(w->getThreadId(), nullptr);
            runCount--;
        }
    } cleanup{this};

    // accept a connection, but only from the host that did the handshake (if known)
    auto acceptPeer = [this](int timeoutMs) -> StreamingSocket* {
        // a stray connector must not abort the session: keep accepting until the deadline
        auto deadline = Time::getMillisecondCounter() + (uint32)timeoutMs;
        int left = timeoutMs;
        while (left > 0) {
            auto* s = accept(m_masterSocket.get(), left);
            if (nullptr == s) {
                return nullptr;
            }
            setNoInherit(*s);
            if (m_peerHost.isEmpty() || s->getHostName() == m_peerHost) {
                return s;
            }
            logln("rejecting connection from unexpected host " << s->getHostName());
            delete s;
            left = (int)(deadline - Time::getMillisecondCounter());
        }
        return nullptr;
    };

    m_noPluginListFilter = m_cfg.isFlag(HandshakeRequest::NO_PLUGINLIST_FILTER);

    // set master socket non-blocking
    if (!setNonBlocking(m_masterSocket->getRawSocketHandle())) {
        logln("failed to set master socket non-blocking");
    }

    m_cmdIn.reset(acceptPeer(5000));
    if (nullptr != m_cmdIn && m_cmdIn->isConnected()) {
        logln("client connected " << m_cmdIn->getHostName());
    } else {
        logln("no client, giving up");
        return;
    }

    // command sending socket
    m_cmdOut.reset(acceptPeer(2000));
    if (nullptr == m_cmdOut || !m_cmdOut->isConnected()) {
        logln("failed to establish command connection");
        return;
    }

    std::unique_ptr<StreamingSocket> sock;

    // start audio processing
    sock.reset(acceptPeer(2000));
    if (nullptr != sock && sock->isConnected()) {
        m_audio->init(std::move(sock), m_cfg);
        auto opts =
            RealtimeOptions().withProcessingTimeMs(jmax(1.0, m_cfg.samplesPerBlock / m_cfg.sampleRate * 1000 - 1));
        if (!m_audio->startRealtimeThread(opts)) {
            logln("failed to start the realtime audio thread, falling back to a normal thread");
            m_audio->startThread();
        }
    } else {
        logln("failed to establish audio connection");
        // without audio there is no processor chain, the command handlers can't run
        return;
    }

    // start screen capturing
    if (m_sandboxModeRuntime != Server::SANDBOX_PLUGIN) {
        sock.reset(acceptPeer(2000));
        if (nullptr != sock && sock->isConnected()) {
            m_screen->init(std::move(sock));
            m_screen->startThread();
        } else {
            logln("failed to establish screen connection");
        }
    }

    m_masterSocket->close();
    m_masterSocket.reset();

    // send list of plugins
    if (m_sandboxModeRuntime != Server::SANDBOX_PLUGIN) {
        auto msgPL = std::make_shared<Message<PluginList>>(this);
        handleMessage(msgPL);
    }

    // enter message loop
    logln("command processor started");
    while (!threadShouldExit() && nullptr != m_cmdIn && m_cmdIn->isConnected() && m_audio->isOkNoLock() &&
           m_screen->isOkNoLock()) {
        MessageHelper::Error e;
        std::shared_ptr<Message<Any>> msg;
        msg = m_msgFactory.getNextMessage(m_cmdIn.get(), &e);
        if (nullptr != msg) {
            switch (msg->getType()) {
                case Quit::Type:
                    dispatch<Quit>(msg);
                    break;
                case AddPlugin::Type:
                    dispatch<AddPlugin>(msg);
                    break;
                case DelPlugin::Type:
                    dispatch<DelPlugin>(msg);
                    break;
                case EditPlugin::Type:
                    dispatch<EditPlugin>(msg);
                    break;
                case HidePlugin::Type:
                    dispatch<HidePlugin>(msg);
                    break;
                case Mouse::Type:
                    dispatch<Mouse>(msg);
                    break;
                case Key::Type:
                    dispatch<Key>(msg);
                    break;
                case GetPluginSettings::Type:
                    dispatch<GetPluginSettings>(msg);
                    break;
                case SetPluginSettings::Type:
                    dispatch<SetPluginSettings>(msg);
                    break;
                case BypassPlugin::Type:
                    dispatch<BypassPlugin>(msg);
                    break;
                case UnbypassPlugin::Type:
                    dispatch<UnbypassPlugin>(msg);
                    break;
                case ExchangePlugins::Type:
                    dispatch<ExchangePlugins>(msg);
                    break;
                case RecentsList::Type:
                    dispatch<RecentsList>(msg);
                    break;
                case Preset::Type:
                    dispatch<Preset>(msg);
                    break;
                case ParameterValue::Type:
                    dispatch<ParameterValue>(msg);
                    break;
                case GetParameterValue::Type:
                    dispatch<GetParameterValue>(msg);
                    break;
                case GetAllParameterValues::Type:
                    dispatch<GetAllParameterValues>(msg);
                    break;
                case UpdateScreenCaptureArea::Type:
                    dispatch<UpdateScreenCaptureArea>(msg);
                    break;
                case Rescan::Type:
                    dispatch<Rescan>(msg);
                    break;
                case Restart::Type:
                    dispatch<Restart>(msg);
                    break;
                case CPULoad::Type:
                    dispatch<CPULoad>(msg);
                    break;
                case PluginList::Type:
                    dispatch<PluginList>(msg);
                    break;
                case GetScreenBounds::Type:
                    dispatch<GetScreenBounds>(msg);
                    break;
                case Clipboard::Type:
                    dispatch<Clipboard>(msg);
                    break;
                case SetMonoChannels::Type:
                    dispatch<SetMonoChannels>(msg);
                    break;
                default:
                    logln("unknown message type " << msg->getType());
            }
        } else if (e.code != MessageHelper::E_TIMEOUT) {
            logln("failed to get next message: " << e.toString());
            break;
        }
    }

    releaseMouseButtons();
    // queued behind the release
    MessageManager::callAsync([client = getThreadId()] { FakeDisplay::removeClient(client); });

    if (nullptr != m_screen) {
        if (m_activeEditorIdx > -1) {
            m_screen->hideEditor();
        }
        m_screen->shutdown();
        m_screen->waitForThreadToExit(-1);
    }

    if (nullptr != m_audio) {
        m_audio->shutdown();
        m_audio->waitForThreadToExit(-1);
    }

    logln("command processor terminated");
}

template <typename T>
void Worker::dispatch(const std::shared_ptr<Message<Any>>& msg) {
    auto m = Message<Any>::convert<T>(msg);
    if (nullptr == m) {
        logln("invalid message of type " << msg->getType());
        return;
    }
    handleMessage(m);
}

void Worker::shutdown() {
    traceScope();
    signalThreadShouldExit();
}

void Worker::handleMessage(std::shared_ptr<Message<Quit>> /* msg */) {
    traceScope();
    shutdown();
}

void Worker::handleMessage(std::shared_ptr<Message<AddPlugin>> msg) {
    traceScope();
    auto jmsg = pPLD(msg).getJson();
    auto id = jsonGetValue(jmsg, "id", String());
    auto settings = jsonGetValue(jmsg, "settings", String());
    auto layout = jsonGetValue(jmsg, "layout", String());
    auto monoChannels = jsonGetValue(jmsg, "monoChannels", 0ull);

    logln("adding plugin " << id << "...");

    String err;
    bool wasSidechainDisabled = m_audio->isSidechainDisabled();
    bool success = m_audio->addPlugin(id, settings, layout, monoChannels, err);
    if (!success) {
        logln("error: " << err);
    }
    std::shared_ptr<Processor> proc;
    json jresult;
    jresult["success"] = success;
    jresult["err"] = err.toStdString();
    if (success) {
        if ((proc = m_audio->getProcessor(m_audio->getSize() - 1))) {
            jresult["latency"] = m_audio->getLatencySamples();
            jresult["disabledSideChain"] = !wasSidechainDisabled && m_audio->isSidechainDisabled();
            jresult["name"] = proc->getName().toStdString();
            jresult["hasEditor"] = proc->hasEditor();
            jresult["supportsDoublePrecision"] = proc->supportsDoublePrecisionProcessing();
            jresult["channelInstances"] = proc->getChannelInstances();
            auto ts = proc->getTailLengthSeconds();
            if (ts == std::numeric_limits<double>::infinity()) {
                ts = 0.0;
            }
            jresult["tailSeconds"] = ts;
            jresult["numOutputChannels"] = proc->getTotalNumOutputChannels();
            proc->setCallbacks(
                [this, ctx = getAsyncContext()](int idx, int channel, int paramIdx, float val) mutable {
                    ctx.execute(
                        [this, idx, channel, paramIdx, val] { sendParamValueChange(idx, channel, paramIdx, val); });
                },
                [this, ctx = getAsyncContext()](int idx, int channel, int paramIdx, bool gestureIsStarting) mutable {
                    ctx.execute([this, idx, channel, paramIdx, gestureIsStarting] {
                        sendParamGestureChange(idx, channel, paramIdx, gestureIsStarting);
                    });
                },
                [this, ctx = getAsyncContext()](Message<Key>& m) mutable {
                    ctx.execute([this, &m] {
                        std::lock_guard<std::mutex> lock(m_cmdOutMtx);
                        m.send(m_cmdOut.get());
                    });
                },
                [this, ctx = getAsyncContext()](int idx, bool ok, const String& procErr) mutable {
                    ctx.execute([this, idx, ok, &procErr] { sendStatusChange(idx, ok, procErr); });
                });
        } else {
            logln("error: getProcessor returned nullptr");
            jresult["success"] = success = false;
            jresult["err"] = "failed to load processor after adding";
        }
    }
    Message<AddPluginResult> msgResult(this);
    PLD(msgResult).setJson(jresult);
    if (!msgResult.send(m_cmdIn.get())) {
        logln("failed to send result");
        m_cmdIn->close();
        return;
    }
    logln("..." << (success ? "ok" : "failed"));
    if (!success) {
        return;
    }
    logln("sending presets...");
    String presets;
    bool first = true;
    for (int i = 0; i < proc->getNumPrograms(); i++) {
        if (first) {
            first = false;
        } else {
            presets << "|";
        }
        // "|" separates the names on the wire
        presets << proc->getProgramName(i).replaceCharacter('|', '/');
    }
    Message<Presets> msgPresets(this);
    msgPresets.payload.setString(presets);
    if (!msgPresets.send(m_cmdIn.get())) {
        logln("failed to send Presets message");
        m_cmdIn->close();
        return;
    }
    logln("...ok");
    logln("sending parameters...");
    Message<Parameters> msgParams(this);
    PLD(msgParams).setJson(proc->getParameters());
    if (!msgParams.send(m_cmdIn.get())) {
        logln("failed to send Parameters message");
        m_cmdIn->close();
        return;
    }
    logln("...ok");
    m_audio->addToRecentsList(id, m_cmdIn->getHostName());
}

void Worker::handleMessage(std::shared_ptr<Message<DelPlugin>> msg) {
    traceScope();
    int idx = pPLD(msg).getNumber();
    if (idx == m_activeEditorIdx) {
        if (auto srv = getApp()->getServer()) {
            srv->sandboxHideEditor();
        }
        releaseMouseButtons();
        m_screen->hideEditor();
        m_clipboardTracker->stop();
        m_activeEditorIdx = -1;
    } else if (idx >= 0 && idx < m_activeEditorIdx) {
        m_activeEditorIdx--;
    }
    m_audio->delPlugin(idx);
    // send new updated latency samples back
    m_msgFactory.sendResult(m_cmdIn.get(), m_audio->getLatencySamples());
}

void Worker::handleMessage(std::shared_ptr<Message<EditPlugin>> msg) {
    traceScope();
    int idx = pDATA(msg)->index;
    if (auto proc = m_audio->getProcessor(idx)) {
        if (auto srv = getApp()->getServer()) {
            srv->sandboxShowEditor();
            releaseMouseButtons();
            // first, the editor can be closed again before showEditor() returns
            m_activeEditorIdx = idx;
            m_screen->showEditor(getThreadId(), proc, pDATA(msg)->channel, pDATA(msg)->x, pDATA(msg)->y,
                                 // the index can change while the editor is open
                                 [this] {
                                     releaseMouseButtons();
                                     int activeIdx = m_activeEditorIdx;
                                     if (activeIdx > -1) {
                                         sendHideEditor(activeIdx);
                                     }
                                 });
            if (srv->getScreenLocalMode()) {
                runOnMsgThreadAsync([this] { getApp()->addKeyListener(getThreadId(), m_keyWatcher.get()); });
            } else if (!srv->getScreenCapturingOff() && srv->getClipboardSync()) {
                m_clipboardTracker->start();
            }
        }
    }
}

void Worker::handleMessage(std::shared_ptr<Message<HidePlugin>> /* msg */, bool fromMaster) {
    traceScope();
    if (m_activeEditorIdx > -1) {
        if (!fromMaster) {
            if (auto srv = getApp()->getServer()) {
                srv->sandboxHideEditor();
            }
        }
        releaseMouseButtons();
        m_screen->hideEditor();
        m_clipboardTracker->stop();
        m_activeEditorIdx = -1;
    }
    logln("hiding done (worker)");
}

static String getFakeDisplay() {
    auto srv = getApp()->getServer();
    return nullptr != srv ? srv->getFakeDisplay() : String();
}

static void sendMouseEvent(Thread::ThreadID client, MouseEvType t, Point<float> pos, uint64_t flags = 0) {
    auto disp = getFakeDisplay();
    if (disp.isNotEmpty()) {
        FakeDisplay::mouseEvent(disp, client, t, pos, flags);
    } else {
        mouseEvent(t, pos.x, pos.y, flags);
    }
}

void Worker::handleMessage(std::shared_ptr<Message<Mouse>> msg) {
    traceScope();
    auto ev = *pDATA(msg);
    runOnMsgThreadAsync([this, ev] {
        traceScope();
        if (m_activeEditorIdx > -1) {
            auto point = getApp()->localPointToGlobal(getThreadId(), {ev.x, ev.y});
            uint64_t flags = 0;
            if (ev.isShiftDown) {
                setShiftKey(flags);
            }
            if (ev.isCtrlDown) {
                setControlKey(flags);
            }
            if (ev.isAltDown) {
                setAltKey(flags);
            }
            if (ev.type == MouseEvType::WHEEL) {
                auto disp = getFakeDisplay();
                if (disp.isNotEmpty()) {
                    FakeDisplay::mouseScrollEvent(disp, getThreadId(), point, ev.deltaX, ev.deltaY, flags);
                } else {
                    mouseScrollEvent(point.x, point.y, ev.deltaX, ev.deltaY, ev.isSmooth, flags);
                }
            } else {
                m_mouseButtons->track(ev.type, point);
                sendMouseEvent(getThreadId(), ev.type, point, flags);
            }
        } else if (m_mouseButtons->isReleaseOfPressed(ev.type)) {
            // the editor is gone, the client coordinates can't be mapped anymore
            m_mouseButtons->track(ev.type, m_mouseButtons->pos);
            sendMouseEvent(getThreadId(), ev.type, m_mouseButtons->pos);
        }
    });
}

void Worker::releaseMouseButtons() {
    // queued behind the pending mouse events, not bound to the worker's lifetime
    MessageManager::callAsync([buttons = m_mouseButtons, client = getThreadId()] {
        buttons->releaseAll([client](MouseEvType t, Point<float> p) { sendMouseEvent(client, t, p); });
    });
}

void Worker::handleMessage(std::shared_ptr<Message<Key>> msg) {
    traceScope();
    runOnMsgThreadAsync([this, msg] {
        traceScope();
        if (m_activeEditorIdx > -1) {
            auto* codes = pPLD(msg).getKeyCodes();
            auto num = pPLD(msg).getKeyCount();
            uint16_t key = 0;
            uint64_t flags = 0;
            if (decodeKeys(codes, num, key, flags)) {
                auto disp = getFakeDisplay();
                if (disp.isNotEmpty()) {
                    FakeDisplay::keyEvent(disp, getThreadId(), key, flags);
                } else {
                    keyEventDown(key, flags);
                    keyEventUp(key, flags);
                }
            }
        }
    });
}

void Worker::handleMessage(std::shared_ptr<Message<GetPluginSettings>> msg) {
    traceScope();
    String settings;
    if (auto proc = m_audio->getProcessor(pPLD(msg).getNumber())) {
        // Load plugin state on the message thread
        proc->getStateInformation(settings);
    } else {
        logln("error: failed to read plugin settings: invalid index " << pPLD(msg).getNumber());
    }
    Message<PluginSettings> ret(this);
    PLD(ret).setString(settings);
    ret.send(m_cmdIn.get());
}

void Worker::handleMessage(std::shared_ptr<Message<SetPluginSettings>> msg) {
    traceScope();
    // consume the payload even for an unknown index, to keep the command stream in sync
    Message<PluginSettings> msgSettings(this);
    if (!msgSettings.read(m_cmdIn.get())) {
        logln("failed to read PluginSettings message");
        m_cmdIn->close();
        return;
    }
    if (auto proc = m_audio->getProcessor(pPLD(msg).getNumber())) {
        auto settings = PLD(msgSettings).getString();
        if (settings.length() > 0) {
            proc->setStateInformation(settings);
        } else {
            logln("warning: empty settings message");
        }
    }
}

void Worker::handleMessage(std::shared_ptr<Message<BypassPlugin>> msg) {
    traceScope();
    if (auto proc = m_audio->getProcessor(pPLD(msg).getNumber())) {
        proc->suspendProcessing(true);
    }
}

void Worker::handleMessage(std::shared_ptr<Message<UnbypassPlugin>> msg) {
    traceScope();
    if (auto proc = m_audio->getProcessor(pPLD(msg).getNumber())) {
        proc->suspendProcessing(false);
    }
}

void Worker::handleMessage(std::shared_ptr<Message<ExchangePlugins>> msg) {
    traceScope();
    int idxA = pDATA(msg)->idxA;
    int idxB = pDATA(msg)->idxB;
    m_audio->exchangePlugins(idxA, idxB);
    // the chain ignores invalid indexes
    if (nullptr != m_audio->getProcessor(idxA) && nullptr != m_audio->getProcessor(idxB)) {
        if (m_activeEditorIdx == idxA) {
            m_activeEditorIdx = idxB;
        } else if (m_activeEditorIdx == idxB) {
            m_activeEditorIdx = idxA;
        }
    }
}

void Worker::handleMessage(std::shared_ptr<Message<RecentsList>> msg) {
    traceScope();
    auto list = m_audio->getRecentsList(m_cmdIn->getHostName());
    pPLD(msg).setString(list);
    msg->send(m_cmdIn.get());
}

void Worker::handleMessage(std::shared_ptr<Message<Preset>> msg) {
    traceScope();
    if (auto proc = m_audio->getProcessor(pDATA(msg)->idx)) {
        proc->setCurrentProgram(pDATA(msg)->preset, pDATA(msg)->channel);
    }
}

void Worker::handleMessage(std::shared_ptr<Message<ParameterValue>> msg) {
    traceScope();
    if (auto proc = m_audio->getProcessor(pDATA(msg)->idx)) {
        proc->setParameterValue(pDATA(msg)->channel, pDATA(msg)->paramIdx, pDATA(msg)->value);
    }
}

void Worker::handleMessage(std::shared_ptr<Message<GetParameterValue>> msg) {
    traceScope();
    Message<ParameterValue> ret(this);
    DATA(ret)->idx = pDATA(msg)->idx;
    DATA(ret)->paramIdx = pDATA(msg)->paramIdx;
    DATA(ret)->value = m_audio->getParameterValue(pDATA(msg)->idx, pDATA(msg)->channel, pDATA(msg)->paramIdx);
    ret.send(m_cmdIn.get());
}

void Worker::handleMessage(std::shared_ptr<Message<GetAllParameterValues>> msg) {
    traceScope();
    if (auto proc = m_audio->getProcessor(pPLD(msg).getNumber())) {
        for (auto& param : proc->getAllParamaterValues()) {
            Message<ParameterValue> ret(this);
            DATA(ret)->idx = pPLD(msg).getNumber();
            DATA(ret)->paramIdx = param.paramIdx;
            DATA(ret)->value = param.value;
            DATA(ret)->channel = param.channel;
            ret.send(m_cmdIn.get());
        }
    }
}

void Worker::handleMessage(std::shared_ptr<Message<UpdateScreenCaptureArea>> msg) {
    traceScope();
    // on the message thread: App holds m_processorsMtx while asking for the editor bounds, which needs that thread
    runOnMsgThreadAsync([tid = getThreadId(), val = pPLD(msg).getNumber()] {
        getApp()->updateScreenCaptureArea(tid, val);
    });
}

void Worker::handleMessage(std::shared_ptr<Message<Rescan>> msg) {
    traceScope();
    bool wipe = pPLD(msg).getNumber() == 1;
    runOnMsgThreadAsync([this, wipe] {
        traceScope();
        // the wipe happens inside restartServer once the old server has shut down
        getApp()->restartServer(true, wipe);
    });
}

void Worker::handleMessage(std::shared_ptr<Message<Restart>> /*msg*/) {
    traceScope();
    runOnMsgThreadAsync([this] {
        traceScope();
        getApp()->prepareShutdown(App::EXIT_RESTART);
    });
}

void Worker::handleMessage(std::shared_ptr<Message<CPULoad>> msg) {
    traceScope();
    pPLD(msg).setFloat(CPUInfo::getUsage());
    msg->send(m_cmdIn.get());
}

void Worker::handleMessage(std::shared_ptr<Message<PluginList>> msg) {
    traceScope();

    json jlist = json::array();

    auto srv = getApp()->getServer();

    if (nullptr != srv) {
        bool isFxChain = m_cfg.channelsIn > 0;

        auto& pluginList = getApp()->getPluginList();
        for (auto& plugin : pluginList.getTypes()) {
            auto jplug = Processor::createJson(plugin);
            auto pluginId = Processor::createPluginID(plugin);
            int pluginChIn = 0, pluginChOut = 0;
            bool hasMono = false;

            // add layouts, that match the number of output channels
            auto& layouts = srv->getPluginLayouts(pluginId);
            StringArray slayouts;
            for (auto& l : layouts) {
                int chIn = getLayoutNumChannels(l, true);
                int chOut = getLayoutNumChannels(l, false);

                pluginChIn = jmax(pluginChIn, chIn);
                pluginChOut = jmax(pluginChOut, chOut);

                bool match = false;

                if (isFxChain) {
                    if (l.inputBuses == l.outputBuses /* same inputs and outputs */ ||
                        (l.inputBuses.size() == 2 /* main input bus and sidechain  */ &&
                         l.outputBuses.size() == 1 /* single main output bus */ &&
                         l.inputBuses[0] == l.outputBuses[0] /* main in and out buses are the same */)) {
                        // the layout should match the outs exactly
                        match = m_cfg.channelsOut == chOut;
                    }
                    if (chOut == 1) {
                        hasMono = true;
                    }
                } else {
                    match = plugin.isInstrument && m_cfg.channelsOut >= chOut;
                }

                if (match) {
                    slayouts.addIfNotAlreadyThere(LogTag::getStrWithLeadingZero(chOut) + ":" +
                                                  describeLayout(l, false, true, true));
                }
            }

            auto jlayouts = json::array();

            if (slayouts.isEmpty()) {
                jlayouts.push_back("Default");
            }

            if (hasMono && m_cfg.channelsOut > 1) {
                slayouts.add("01:Multi-Mono");
            }

            slayouts.sort(false);

            for (auto& l : slayouts) {
                auto parts = StringArray::fromTokens(l, ":", "");
                if (!jlayouts.contains(parts[1].toStdString())) {
                    jlayouts.push_back(parts[1].toStdString());
                }
            }

            jplug["layouts"] = jlayouts;

            bool match = m_noPluginListFilter;
            // exact match is fine
            match = (m_cfg.channelsIn == pluginChIn) || match;
            // hide plugins with no inputs if we have inputs
            match = (m_cfg.channelsIn > 0 && plugin.numInputChannels > 0) || match;
            // for instruments (no inputs) allow any plugin with the isInstrument flag
            match = (m_cfg.channelsIn == 0 && plugin.isInstrument) || match;

            if (match) {
                jlist.push_back(jplug);
            }
        }
    }

    pPLD(msg).setJson({{"plugins", jlist}});
    msg->send(m_cmdIn.get());
}

void Worker::handleMessage(std::shared_ptr<Message<GetScreenBounds>> /*msg*/) {
    traceScope();
    juce::Rectangle<int> rect;
    if (auto proc = getApp()->getCurrentWindowProc(getThreadId())) {
        rect = proc->getScreenBounds();
    } else {
        logln("failed to get processor screen bounds: no active editor");
    }
    sendScreenBounds(rect);

    // a plugin sandbox has no screen capturing, this is its periodic check of the windows on the fake display
    if (m_sandboxModeRuntime == Server::SANDBOX_PLUGIN && getFakeDisplay().isNotEmpty()) {
        runOnMsgThreadAsync([tid = getThreadId()] { getApp()->updateScreenCaptureArea(tid); });
    }
}

void Worker::sendScreenBounds(juce::Rectangle<int> rect) {
    Message<ScreenBounds> res(this);
    DATA(res)->x = rect.getX();
    DATA(res)->y = rect.getY();
    DATA(res)->w = rect.getWidth();
    DATA(res)->h = rect.getHeight();
    bool isPluginRuntime = false;
    if (auto srv = getApp()->getServer()) {
        isPluginRuntime = srv->getSandboxModeRuntime() == Server::SANDBOX_PLUGIN;
    }
    if (isPluginRuntime) {
        // We don't want to block for updating the bounds of a plugin UI in a plugin isolation sandbox, so the response
        // goes back on the "command out" channel.
        std::lock_guard<std::mutex> lock(m_cmdOutMtx);
        res.send(m_cmdOut.get());
    } else {
        res.send(m_cmdIn.get());
    }
}

void Worker::handleMessage(std::shared_ptr<Message<Clipboard>> msg) {
    traceScope();
    runOnMsgThreadAsync([str = pPLD(msg).getString()] { SystemClipboard::copyTextToClipboard(str); });
}

void Worker::handleMessage(std::shared_ptr<Message<SetMonoChannels>> msg) {
    traceScope();
    if (auto proc = m_audio->getProcessor(pDATA(msg)->idx)) {
        proc->setMonoChannels(pDATA(msg)->channels);
    }
}

void Worker::sendKeys(const std::vector<uint16_t>& keysToPress) {
    Message<Key> msg(this);
    PLD(msg).setData(reinterpret_cast<const char*>(keysToPress.data()),
                     static_cast<int>(keysToPress.size() * sizeof(uint16_t)));
    std::lock_guard<std::mutex> lock(m_cmdOutMtx);
    msg.send(m_cmdOut.get());
}

void Worker::sendClipboard(const String& val) {
    Message<Clipboard> msg(this);
    PLD(msg).setString(val);
    std::lock_guard<std::mutex> lock(m_cmdOutMtx);
    msg.send(m_cmdOut.get());
}

bool Worker::KeyWatcher::keyPressed(const KeyPress& kp, Component*) {
    std::vector<uint16_t> keysToPress;
    auto modkeys = kp.getModifiers();
    auto c = static_cast<char>(kp.getKeyCode());
    String key(CharPointer_UTF8(&c), 1);
    auto keyCode = getKeyCode(key.toUpperCase().toStdString());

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
#if JUCE_MAC
        if (key.toUpperCase() == "Q") {
            // don't shut down the server
            return true;
        }
        // elsewhere "command" is the control key, which is in the list already
        keysToPress.push_back(getKeyCode("Command"));
#endif
    }
    if (kp.isKeyCurrentlyDown(KeyPress::escapeKey)) {
        keysToPress.push_back(getKeyCode("Escape"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::spaceKey)) {
        keysToPress.push_back(getKeyCode("Space"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::returnKey)) {
        keysToPress.push_back(getKeyCode("Return"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::tabKey)) {
        keysToPress.push_back(getKeyCode("Tab"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::deleteKey)) {
        keysToPress.push_back(getKeyCode("Delete"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::backspaceKey)) {
        keysToPress.push_back(getKeyCode("Backspace"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::upKey)) {
        keysToPress.push_back(getKeyCode("UpArrow"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::downKey)) {
        keysToPress.push_back(getKeyCode("DownArrow"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::leftKey)) {
        keysToPress.push_back(getKeyCode("LeftArrow"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::rightKey)) {
        keysToPress.push_back(getKeyCode("RightArrow"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::pageUpKey)) {
        keysToPress.push_back(getKeyCode("PageUp"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::pageDownKey)) {
        keysToPress.push_back(getKeyCode("PageDown"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::homeKey)) {
        keysToPress.push_back(getKeyCode("Home"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::endKey)) {
        keysToPress.push_back(getKeyCode("End"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F1Key)) {
        keysToPress.push_back(getKeyCode("F1"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F2Key)) {
        keysToPress.push_back(getKeyCode("F2"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F3Key)) {
        keysToPress.push_back(getKeyCode("F3"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F4Key)) {
        keysToPress.push_back(getKeyCode("F4"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F5Key)) {
        keysToPress.push_back(getKeyCode("F5"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F6Key)) {
        keysToPress.push_back(getKeyCode("F6"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F7Key)) {
        keysToPress.push_back(getKeyCode("F7"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F8Key)) {
        keysToPress.push_back(getKeyCode("F8"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F9Key)) {
        keysToPress.push_back(getKeyCode("F9"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F10Key)) {
        keysToPress.push_back(getKeyCode("F10"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F11Key)) {
        keysToPress.push_back(getKeyCode("F11"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F12Key)) {
        keysToPress.push_back(getKeyCode("F12"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F13Key)) {
        keysToPress.push_back(getKeyCode("F13"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F14Key)) {
        keysToPress.push_back(getKeyCode("F14"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F15Key)) {
        keysToPress.push_back(getKeyCode("F15"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F16Key)) {
        keysToPress.push_back(getKeyCode("F16"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F17Key)) {
        keysToPress.push_back(getKeyCode("F17"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F18Key)) {
        keysToPress.push_back(getKeyCode("F18"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::F19Key)) {
        keysToPress.push_back(getKeyCode("F19"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPad0)) {
        keysToPress.push_back(getKeyCode("Numpad0"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPad1)) {
        keysToPress.push_back(getKeyCode("Numpad1"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPad2)) {
        keysToPress.push_back(getKeyCode("Numpad2"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPad3)) {
        keysToPress.push_back(getKeyCode("Numpad3"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPad4)) {
        keysToPress.push_back(getKeyCode("Numpad4"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPad5)) {
        keysToPress.push_back(getKeyCode("Numpad5"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPad6)) {
        keysToPress.push_back(getKeyCode("Numpad6"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPad7)) {
        keysToPress.push_back(getKeyCode("Numpad7"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPad8)) {
        keysToPress.push_back(getKeyCode("Numpad8"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPad9)) {
        keysToPress.push_back(getKeyCode("Numpad9"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPadMultiply)) {
        keysToPress.push_back(getKeyCode("Numpad*"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPadDelete)) {
        keysToPress.push_back(getKeyCode("NumpadClear"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPadAdd)) {
        keysToPress.push_back(getKeyCode("Numpad+"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPadSubtract)) {
        keysToPress.push_back(getKeyCode("Numpad-"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPadEquals)) {
        keysToPress.push_back(getKeyCode("Numpad="));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPadDivide)) {
        keysToPress.push_back(getKeyCode("Numpad/"));
    } else if (kp.isKeyCurrentlyDown(KeyPress::numberPadDecimalPoint)) {
        keysToPress.push_back(getKeyCode("Numpad."));
    } else {
        if (NOKEY != keyCode) {
            keysToPress.push_back(keyCode);
        }
    }
    worker->sendKeys(keysToPress);

    return true;
}

void Worker::sendParamValueChange(int idx, int channel, int paramIdx, float val) {
    Message<ParameterValue> msg(this);
    DATA(msg)->idx = idx;
    DATA(msg)->paramIdx = paramIdx;
    DATA(msg)->value = val;
    DATA(msg)->channel = channel;
    std::lock_guard<std::mutex> lock(m_cmdOutMtx);
    msg.send(m_cmdOut.get());
}

void Worker::sendParamGestureChange(int idx, int channel, int paramIdx, bool guestureIsStarting) {
    Message<ParameterGesture> msg(this);
    DATA(msg)->idx = idx;
    DATA(msg)->paramIdx = paramIdx;
    DATA(msg)->gestureIsStarting = guestureIsStarting;
    DATA(msg)->channel = channel;
    std::lock_guard<std::mutex> lock(m_cmdOutMtx);
    msg.send(m_cmdOut.get());
}

void Worker::sendStatusChange(int idx, bool ok, const String& err) {
    logln("sending plugin status (index=" << idx << ", ok=" << (int)ok << ", err=" << err << ")");
    Message<PluginStatus> msg(this);
    PLD(msg).setJson({{"idx", idx}, {"ok", ok}, {"err", err.toStdString()}});
    std::lock_guard<std::mutex> lock(m_cmdOutMtx);
    msg.send(m_cmdOut.get());
}

void Worker::sendHideEditor(int idx) {
    logln("sending hide editor (index=" << idx << ")");
    Message<HidePlugin> msg(this);
    PLD(msg).setNumber(idx);
    std::lock_guard<std::mutex> lock(m_cmdOutMtx);
    msg.send(m_cmdOut.get());
}

void Worker::sendError(const String& error) {
    Message<ServerError> msg(this);
    PLD(msg).setString(error);
    std::lock_guard<std::mutex> lock(m_cmdOutMtx);
    msg.send(m_cmdOut.get());
}

}  // namespace e47
