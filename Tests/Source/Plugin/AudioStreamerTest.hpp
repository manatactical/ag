/*
 * Copyright (c) 2022 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _AUDIOSTREAMERTEST_HPP_
#define _AUDIOSTREAMERTEST_HPP_

#include <JuceHeader.h>

#include "TestsHelper.hpp"
#include "Utils.hpp"
#include "Defaults.hpp"
#include "AudioStreamer.hpp"
#include "Message.hpp"

#include "PluginProcessor.hpp"

namespace e47 {

class AudioStreamerTest : public UnitTest {
  public:
    AudioStreamerTest() : UnitTest("AudioStremer") {}

    // behaviour of the mock server and what it has seen
    std::atomic_int m_replyDelayMs{0};  // for the next audio reply only
    std::atomic_int m_loadDelayMs{0};
    std::atomic_int m_settingsDelayMs{0};
    std::atomic_bool m_breakLoads{false};  // fail loads in a way that makes the client reconnect
    std::atomic_bool m_loadsOk{false};
    std::atomic_int m_handshakes{0};
    std::atomic<uint64> m_channelMask{0};
    std::mutex m_seenMtx;
    std::vector<int> m_notes;  // note number, plus 1000 for a note on
    StringArray m_loads;
    std::vector<int> m_fetched;  // plugin indexes of the GetPluginSettings requests

    std::vector<int> getNotes() {
        std::lock_guard<std::mutex> lock(m_seenMtx);
        return m_notes;
    }

    StringArray getLoads() {
        std::lock_guard<std::mutex> lock(m_seenMtx);
        return m_loads;
    }

    void resetSeen() {
        std::lock_guard<std::mutex> lock(m_seenMtx);
        m_notes.clear();
        m_loads.clear();
    }

    bool waitFor(std::function<bool()> cond, int timeoutMs) {
        auto until = Time::getMillisecondCounter() + (uint32)timeoutMs;
        while (!cond() && Time::getMillisecondCounter() < until) {
            Thread::sleep(20);
        }
        return cond();
    }

    void handleCommand(StreamingSocket* cmd, std::shared_ptr<Message<Any>> msg) {
        LogTag tag("test");
        if (msg->getType() == CPULoad::Type) {
            Message<CPULoad> load(&tag);
            PLD(load).setFloat(0.0f);
            load.send(cmd);
            return;
        }
        if (msg->getType() == GetPluginSettings::Type) {
            if (auto get = Message<Any>::convert<GetPluginSettings>(msg)) {
                int idx = get->payload.getNumber();
                {
                    std::lock_guard<std::mutex> lock(m_seenMtx);
                    m_fetched.push_back(idx);
                }
                Thread::sleep(m_settingsDelayMs);
                Message<PluginSettings> res(&tag);
                PLD(res).setString("s" + String(idx));
                res.send(cmd);
            }
            return;
        }
        if (msg->getType() != AddPlugin::Type) {
            return;
        }
        auto add = Message<Any>::convert<AddPlugin>(msg);
        if (nullptr == add) {
            return;
        }
        auto id = jsonGetValue(add->payload.getJson(), "id", String());
        {
            std::lock_guard<std::mutex> lock(m_seenMtx);
            m_loads.add(id);
        }
        Thread::sleep(m_loadDelayMs);
        Message<AddPluginResult> result(&tag);
        if (m_loadsOk) {
            PLD(result).setJson({{"success", true}, {"channelInstances", 1}});
            result.send(cmd);
            Message<Presets> presets(&tag);
            PLD(presets).setString("");
            presets.send(cmd);
            Message<Parameters> params(&tag);
            PLD(params).setJson(json::array());
            params.send(cmd);
            return;
        }
        if (m_breakLoads && id.isNotEmpty()) {
            PLD(result).setJson({{"err", "x"}});
        } else {
            PLD(result).setJson({{"success", false}, {"err", "x"}});
        }
        result.send(cmd);
    }

    static void setStereo(PluginProcessor& proc) {
        while (proc.getBusCount(true) > 1 && proc.canRemoveBus(true)) {
            proc.removeBus(true);
        }
        AudioProcessor::BusesLayout l;
        l.inputBuses.add(AudioChannelSet::stereo());
        l.outputBuses.add(AudioChannelSet::stereo());
        proc.setBusesLayout(l);
    }

    void connect(PluginProcessor& proc, int numBuffers, bool liveMode = false) {
        proc.getClient().NUM_OF_BUFFERS = numBuffers;
        proc.getClient().FIXED_OUTBOUND_BUFFER = false;
        proc.getClient().LIVE_MODE = liveMode;
        setStereo(proc);
        proc.prepareToPlay(48000.0, 512);
        proc.setBypassWhenNotConnected(false);
        proc.setTransferMode(PluginProcessor::TM_ALWAYS);
        proc.getClient().setServer(String("127.0.0.1:999:test:0:0:1"));
        expect(waitFor([&] { return proc.getClient().isReadyLockFree(); }, 15000), "client not ready");
        // the streamer is there before the callback that marks the chain as loaded
        Thread::sleep(200);
    }

    static float process(PluginProcessor& proc, float value, const MidiBuffer& midiIn = {}) {
        AudioBuffer<float> buf(2, 512);
        setBufferSamples(buf, value);
        MidiBuffer midi(midiIn);
        proc.processBlock(buf, midi);
        return buf.getSample(0, 0);
    }

    static json pluginState(PluginProcessor& proc, int numPlugins) {
        auto j = proc.getState(false);
        j["loadedPlugins"] = json::array();
        for (int i = 0; i < numPlugins; i++) {
            PluginProcessor::LoadedPlugin plug;
            plug.id = "p1";
            j["loadedPlugins"].push_back(plug.toJson());
        }
        return j;
    }

    void runTest() override {
        // setup a mock server
        FnThread mock;
        mock.fn = [this] {
            StreamingSocket master;
            setNonBlocking(master.getRawSocketHandle());

            if (master.createListener(Defaults::getSocketPath(Defaults::SERVER_SOCK, {{"id", "999"}}, true))) {
                logMessage("mock listener created");
                while (!FnThread::currentThreadShouldExit()) {
                    if (auto* clnt = accept(&master, 3000)) {
                        logMessage("new client");

                        HandshakeRequest cfg;
                        int len = clnt->read(&cfg, sizeof(cfg), true);
                        if (len > 0) {
                            m_channelMask = cfg.activeChannels;
                            m_handshakes++;
                            if (cfg.version >= AG_PROTOCOL_VERSION) {
                                auto workerMasterSocket = std::make_shared<StreamingSocket>();
                                setNonBlocking(workerMasterSocket->getRawSocketHandle());

                                int workerPort = Defaults::CLIENT_PORT;
                                File socketPath = Defaults::getSocketPath(Defaults::WORKER_SOCK,
                                                                          {{"id", "999"}, {"n", String(workerPort)}});
                                if (workerMasterSocket->createListener(socketPath)) {
                                    HandshakeResponse resp = {AG_PROTOCOL_VERSION, 0, 0};
                                    resp.setFlag(HandshakeResponse::LOCAL_MODE);
                                    resp.port = workerPort;
                                    send(clnt, (const char*)&resp, sizeof(resp));

                                    auto* cmdIn = accept(workerMasterSocket.get(), 2000);
                                    auto* cmdOut = accept(workerMasterSocket.get(), 2000);
                                    auto* audio = accept(workerMasterSocket.get(), 2000);
                                    auto* screen = accept(workerMasterSocket.get(), 2000);

                                    workerMasterSocket->close();
                                    workerMasterSocket.reset();

                                    expect(cmdIn && cmdOut && audio && screen, "could not establish all connections");

                                    Message<PluginList> msg;
                                    msg.send(cmdIn);

                                    LogTag testTag("test");

                                    AudioMessage amsg(&testTag);
                                    AudioBuffer<float> bufferF;
                                    AudioBuffer<double> bufferD;
                                    MidiBuffer midi;
                                    AudioPlayHead::PositionInfo posInfo;
                                    auto bytesIn = Metrics::getStatistic<Meter>("NetBytesIn");
                                    auto bytesOut = Metrics::getStatistic<Meter>("NetBytesOut");
                                    Uuid traceId = Uuid::null();
                                    MessageHelper::Error e;

                                    MessageFactory factory(&testTag);

                                    // until the client closes a connection
                                    while (cmdIn && audio && !FnThread::currentThreadShouldExit() && audio->isConnected()) {
                                        if (cmdIn->waitUntilReady(true, 0) != 0) {
                                            auto cmd = factory.getNextMessage(cmdIn, &e, 1000);
                                            if (nullptr == cmd) {
                                                break;
                                            }
                                            handleCommand(cmdIn, cmd);
                                        }
                                        if (audio->waitUntilReady(true, 20) != 0) {
                                            if (!amsg.readFromClient(audio, bufferF, bufferD, midi, posInfo, &e,
                                                                     *bytesIn, traceId)) {
                                                break;
                                            }
                                            {
                                                std::lock_guard<std::mutex> lock(m_seenMtx);
                                                for (auto ev : midi) {
                                                    auto m = ev.getMessage();
                                                    if (m.isNoteOnOrOff()) {
                                                        m_notes.push_back(m.getNoteNumber() + (m.isNoteOn() ? 1000 : 0));
                                                    }
                                                }
                                            }
                                            Thread::sleep(m_replyDelayMs.exchange(0));
                                            if (amsg.isDouble()) {
                                                amsg.sendToClient(audio, bufferD, midi, 0, bufferD.getNumChannels(), &e,
                                                                  *bytesOut);
                                            } else {
                                                amsg.sendToClient(audio, bufferF, midi, 0, bufferF.getNumChannels(), &e,
                                                                  *bytesOut);
                                            }
                                        }
                                    }

                                    delete cmdIn;
                                    delete cmdOut;
                                    delete audio;
                                    delete screen;
                                } else {
                                    expect(false, "can't create worker listener");
                                    delete clnt;
                                    return;
                                }
                            }
                        }
                        delete clnt;
                    }
                }
            } else {
                expect(false, "can't create listener");
                return;
            }
            logMessage("mock server terminated");
        };

        mock.startThread();

        beginTest("The config is only read again after a change");
        {
            TemporaryFile tmp;
            auto file = tmp.getFile();
            std::pair<int64, int64> stamp;
            expect(Client::configFileChanged(file, stamp), "missing");
            expect(Client::configFileChanged(file, stamp), "still missing");
            file.replaceWithText("{}");
            expect(Client::configFileChanged(file, stamp), "created");
            expect(!Client::configFileChanged(file, stamp), "unchanged");
            file.replaceWithText("{ }");
            expect(Client::configFileChanged(file, stamp), "new size");
            expect(file.setLastModificationTime(Time(2000, 0, 1, 0, 0)));
            expect(Client::configFileChanged(file, stamp), "new time");
            file.deleteFile();
            expect(Client::configFileChanged(file, stamp), "deleted");
        }

        beginTest("The default block size is for new instances only");
        {
            PluginProcessor p(AudioProcessor::wrapperType_Undefined);
            p.loadConfig(json{{"BufferSettingByPlugin", true}, {"CustomBlockSizeDefault", 2048}});
            auto j = p.getState(false);
            expectEquals(jsonGetValue(j, "CustomBlockSize", 0), 2048);
            j.erase("CustomBlockSize");
            expect(p.setState(j));
            expect(!jsonHasValue(p.getState(false), "CustomBlockSize"), "an old session took the default");
        }

        beginTest("Plugin Init");

        double sampleRate = 48000.0;
        int blockSize = 512;
        int blockSizeHalf = blockSize / 2;

        PluginProcessor proc(AudioProcessor::wrapperType_Undefined);
        proc.getClient().setServer(String("127.0.0.1:999:test:0:0:1"));
        proc.getClient().NUM_OF_BUFFERS = 2;
        proc.getClient().FIXED_OUTBOUND_BUFFER = false;

        setStereo(proc);

        proc.prepareToPlay(sampleRate, blockSize);

        beginTest("Offline rendering waits for the chain");
        {
            // no samples, nothing is sent, the block only has to wait
            AudioBuffer<float> empty(2, 0);
            MidiBuffer midi;
            proc.setNonRealtime(true);
            proc.processBlock(empty, midi);
            expect(proc.getClient().isReadyLockFree(), "processBlock returned before the client was ready");
            proc.setNonRealtime(false);
        }

        int max = 15;
        while (!proc.getClient().isReadyLockFree() && max-- > 0) {
            Thread::sleep(1000);
        }

        expect(proc.getClient().isReadyLockFree(), "client not ready");
        expect(proc.getLatencySamples() == 1024,
               "lantency samples should be 1024 but is " + String(proc.getLatencySamples()));

        proc.setBypassWhenNotConnected(false);
        proc.setTransferMode(PluginProcessor::TM_ALWAYS);

        auto sendReadAndCheck = [&](float valOut, float valExepcted, int samples) {
            logMessage("sending " + String(samples) + " samples: valOut = " + String(valOut) +
                       ", valExpected = " + String(valExepcted));
            int channels = jmax(proc.getClient().getChannelsOut(),
                                proc.getClient().getChannelsIn() + proc.getClient().getChannelsSC());
            AudioBuffer<float> buf(channels, samples);
            MidiBuffer midi;
            setBufferSamples(buf, valOut);
            proc.processBlock(buf, midi);
            checkBufferSamples(buf, valExepcted);
        };

        beginTest("Send + Receive - Matching block size");

        // we send 1 at the first two calls and expect 0 to come back, because we have two blocks buffered
        sendReadAndCheck(1.0f, 0.0f, blockSize);  // 512
        sendReadAndCheck(0.0f, 0.0f, blockSize);  // 1024
        sendReadAndCheck(0.0f, 1.0f, blockSize);
        sendReadAndCheck(0.0f, 0.0f, blockSize);

        beginTest("Send + Receive - Smaller block size");

        // smaller block size
        sendReadAndCheck(0.0f, 0.0f, blockSizeHalf);
        sendReadAndCheck(0.0f, 0.0f, blockSizeHalf);
        sendReadAndCheck(0.0f, 0.0f, blockSizeHalf);
        sendReadAndCheck(0.0f, 0.0f, blockSizeHalf);

        sendReadAndCheck(1.0f, 0.0f, blockSizeHalf);  // 256
        sendReadAndCheck(0.0f, 0.0f, blockSizeHalf);  // 512
        sendReadAndCheck(0.0f, 0.0f, blockSizeHalf);  // 768
        sendReadAndCheck(0.0f, 0.0f, blockSizeHalf);  // 1024
        sendReadAndCheck(0.0f, 1.0f, blockSizeHalf);
        sendReadAndCheck(0.0f, 0.0f, blockSizeHalf);

        sendReadAndCheck(1.0f, 0.0f, 128);  // 128
        sendReadAndCheck(0.0f, 0.0f, 512);  // 640
        sendReadAndCheck(0.0f, 0.0f, 384);  // 1024
        sendReadAndCheck(0.0f, 1.0f, 128);

        beginTest("Stale audio is muted after a transfer pause");

        sendReadAndCheck(3.0f, 0.0f, blockSize);
        sendReadAndCheck(3.0f, 0.0f, blockSize);
        proc.reset();
        sendReadAndCheck(5.0f, 0.0f, blockSize);
        sendReadAndCheck(5.0f, 0.0f, blockSize);
        sendReadAndCheck(0.0f, 5.0f, blockSize);

        beginTest("Offline, a late reply leaves no gap");

        proc.reset();
        proc.setNonRealtime(true);
        for (int i = 1; i <= 6; i++) {
            if (i == 2) {
                m_replyDelayMs = 1500;
            }
            expectEquals(process(proc, (float)i), (float)jmax(0, i - 2));
        }
        proc.setNonRealtime(false);

        beginTest("The bypass delay starts empty");
        {
            AudioBuffer<float> buf(2, 512);
            MidiBuffer midi;
            for (int i = 0; i < 3; i++) {
                setBufferSamples(buf, 1.0f);
                proc.processBlockBypassed(buf, midi);
            }
            checkBufferSamples(buf, 1.0f);
            process(proc, 0.0f);
            for (int i = 0; i < 2; i++) {
                setBufferSamples(buf, 0.0f);
                proc.processBlockBypassed(buf, midi);
                checkBufferSamples(buf, 0.0f);
            }
        }

        beginTest("A changed channel mask reconnects");
        {
            auto j = proc.getState(false);
            int handshakes = m_handshakes;
            expect(proc.setState(j));
            Thread::sleep(2500);
            expectEquals(m_handshakes.load(), handshakes);

            uint64 mask = jsonGetValue(j, "ActiveChannels", (uint64)0) ^ 2;
            j["ActiveChannels"] = mask;
            expect(proc.setState(j));
            expect(waitFor([&] { return m_handshakes > handshakes && m_channelMask == mask; }, 5000), "no reconnect");
            expect(waitFor([&] { return proc.getClient().isReadyLockFree(); }, 5000), "not ready again");
        }

        proc.releaseResources();
        proc.getClient().signalThreadShouldExit();
        proc.getClient().close();

        beginTest("Notes of dropped blocks reach the server, queued");
        {
            PluginProcessor p(AudioProcessor::wrapperType_Undefined);
            connect(p, 2, true);
            resetSeen();
            m_replyDelayMs = 500;
            std::vector<int> sent;
            for (int note = 0; note < 10; note++) {
                MidiBuffer midi;
                midi.addEvent(MidiMessage::noteOff(1, note), 0);
                process(p, 0.0f, midi);
                sent.push_back(note);
            }
            Thread::sleep(700);
            for (int i = 0; i < 5; i++) {
                process(p, 0.0f);
                Thread::sleep(20);
            }
            expect(waitFor([&] { return getNotes().size() >= sent.size(); }, 2000), "notes lost");
            expect(getNotes() == sent, "notes out of order");
        }

        beginTest("Notes of dropped blocks reach the server, unbuffered");
        {
            PluginProcessor p(AudioProcessor::wrapperType_Undefined);
            connect(p, 0, true);
            resetSeen();
            m_replyDelayMs = 300;
            process(p, 0.0f);
            MidiBuffer on, off, next;
            on.addEvent(MidiMessage::noteOn(1, 60, (uint8)100), 0);
            off.addEvent(MidiMessage::noteOff(1, 60), 0);
            next.addEvent(MidiMessage::noteOn(1, 61, (uint8)100), 0);
            process(p, 0.0f, on);
            process(p, 0.0f, off);
            Thread::sleep(600);
            process(p, 0.0f, next);
            expect(waitFor([&] { return getNotes().size() >= 3; }, 2000), "notes lost");
            expect(getNotes() == std::vector<int>({1060, 60, 1061}), "notes out of order");
        }

        beginTest("A dropped note-off survives a transfer pause");
        {
            PluginProcessor p(AudioProcessor::wrapperType_Undefined);
            connect(p, 0, true);
            resetSeen();
            m_replyDelayMs = 300;
            process(p, 0.0f);
            MidiBuffer on, off, next;
            on.addEvent(MidiMessage::noteOn(1, 60, (uint8)100), 0);
            off.addEvent(MidiMessage::noteOff(1, 60), 0);
            next.addEvent(MidiMessage::noteOn(1, 61, (uint8)100), 0);
            process(p, 0.0f, on);
            process(p, 0.0f, off);
            p.setTransferMode(PluginProcessor::TM_WHEN_PLAYING);
            process(p, 0.0f);
            p.setTransferMode(PluginProcessor::TM_ALWAYS);
            Thread::sleep(600);
            process(p, 0.0f, next);
            expect(waitFor([&] { return getNotes().size() >= 2; }, 2000), "note-off lost");
            expect(getNotes() == std::vector<int>({60, 1061}), "wrong notes");
        }

        beginTest("Going offline waits for the late real-time block");
        {
            PluginProcessor p(AudioProcessor::wrapperType_Undefined);
            connect(p, 0, true);
            m_replyDelayMs = 300;
            process(p, 1.0f);
            p.setNonRealtime(true);
            for (int i = 2; i < 6; i++) {
                expectEquals(process(p, (float)i), (float)i);
            }
        }

        beginTest("Real-time, a late reply is never taken for a later block");
        {
            PluginProcessor p(AudioProcessor::wrapperType_Undefined);
            connect(p, 0, true);
            m_replyDelayMs = 1200;
            bool recovered = false;
            for (int i = 1; i < 120 && !recovered; i++) {
                float out = process(p, (float)i);
                expect(out == 0.0f || out == (float)i, "block " + String(i) + " returned " + String(out));
                recovered = i > 1 && out == (float)i && m_replyDelayMs == 0 && i > 30;
                Thread::sleep(50);
            }
            expect(recovered, "no audio after the late reply");
        }

        beginTest("Removing the plugin during a load does not wait for the chain");
        {
            auto p = std::make_unique<PluginProcessor>(AudioProcessor::wrapperType_Undefined);
            expect(p->setState(pluginState(*p, 4)));
            resetSeen();
            m_loadDelayMs = 1000;
            p->getClient().setServer(String("127.0.0.1:999:test:0:0:1"));
            p->prepareToPlay(48000.0, 512);
            expect(waitFor([&] { return getLoads().size() > 0; }, 15000), "no load");
            auto start = Time::getMillisecondCounter();
            p.reset();
            expect(Time::getMillisecondCounter() - start < 2500, "destructor waited for the whole chain");
            expectEquals(getLoads().size(), 1);
            m_loadDelayMs = 0;
        }

        beginTest("A skipped plugin is tried again on a user reconnect");
        {
            PluginProcessor p(AudioProcessor::wrapperType_Undefined);
            expect(p.setState(pluginState(p, 1)));
            resetSeen();
            m_breakLoads = true;
            p.getClient().setServer(String("127.0.0.1:999:test:0:0:1"));
            p.prepareToPlay(48000.0, 512);
            expect(waitFor([&] { return getLoads().size() >= 3; }, 20000), "loads missing");
            expect(waitFor([&] { return p.getClient().isReadyLockFree(); }, 5000), "not ready");
            m_breakLoads = false;
            p.reconnectByUser();
            expect(waitFor([&] { return getLoads().size() >= 4; }, 5000), "no reload");
            expectEquals(getLoads().joinIntoString(","), String("p1,p1,,p1"));
        }

        beginTest("Closing the editor does not wait for the server");
        {
            m_loadsOk = true;
            PluginProcessor p(AudioProcessor::wrapperType_Undefined);
            p.setSyncRemoteMode(PluginProcessor::SYNC_DISABLED);
            expect(p.setState(pluginState(p, 2)));
            connect(p, 2);
            expect(waitFor([&] { return p.getLoadedPlugin(1).ok; }, 15000), "not loaded");
            Thread::sleep(200);

            auto fetched = [&] {
                std::lock_guard<std::mutex> lock(m_seenMtx);
                return m_fetched;
            };
            auto hideTimeMs = [&] {
                auto start = Time::getMillisecondCounter();
                p.hidePlugin();
                return (int)(Time::getMillisecondCounter() - start);
            };

            p.editPlugin(0, 0, 0, 0);
            {
                std::lock_guard<std::mutex> lock(m_seenMtx);
                m_fetched.clear();
            }
            m_settingsDelayMs = 1000;
            expectLessThan(hideTimeMs(), 500);
            expect(waitFor([&] { return !fetched().empty(); }, 3000), "no fetch");
            // blocks until the fetch of all plugins is done
            expectEquals(p.getLoadedPlugin(1).settings, String("s1"));
            expectEquals(p.getLoadedPlugin(0).settings, String("s0"));
            m_settingsDelayMs = 0;

            // the server is busy loading, the hide message has to wait for it, not the caller
            p.editPlugin(0, 0, 0, 0);
            resetSeen();
            m_loadDelayMs = 1500;
            p.getClient().reconnect();
            expect(waitFor([&] { return !getLoads().isEmpty(); }, 10000), "no reload");
            expectLessThan(hideTimeMs(), 500);
            expect(waitFor([&] { return getLoads().size() == 2; }, 10000), "chain not loaded");
            m_loadDelayMs = 0;
            expectEquals(p.getLoadedPlugin(1).settings, String("s1"));
            m_loadsOk = false;
        }

        beginTest("Sync fetches the active plugin every time, the others every 6th time");
        {
            PluginProcessor p(AudioProcessor::wrapperType_Undefined);
            p.setSyncRemoteMode(PluginProcessor::SYNC_DISABLED);
            expect(p.setState(pluginState(p, 6)));
            m_loadsOk = true;
            p.getClient().setServer(String("127.0.0.1:999:test:0:0:1"));
            p.prepareToPlay(48000.0, 512);
            expect(waitFor([&] { return p.getLoadedPlugin(5).ok; }, 15000), "not loaded");
            Thread::sleep(200);
            p.setSyncRemoteMode(PluginProcessor::SYNC_ALWAYS);

            auto fetched = [&](std::function<void()> fn) {
                {
                    std::lock_guard<std::mutex> lock(m_seenMtx);
                    m_fetched.clear();
                }
                fn();
                std::lock_guard<std::mutex> lock(m_seenMtx);
                StringArray ret;
                for (int idx : m_fetched) {
                    ret.add(String(idx));
                }
                return ret.joinIntoString(",");
            };
            auto sync = [&] { p.sync(); };
            String all = "0,1,2,3,4,5";

            expectEquals(fetched(sync), all, "first");
            for (int i = 0; i < 5; i++) {
                expectEquals(fetched(sync), String(), "nothing active");
            }
            expectEquals(fetched(sync), all, "after a minute");

            p.editPlugin(2, 0, 0, 0);
            expectEquals(fetched(sync), String("2"), "active");
            p.editPlugin(4, 0, 0, 0);
            expectEquals(fetched(sync), String("2,4"), "the previous one once more");
            expectEquals(fetched(sync), String("4"));
            p.editPlugin(1, 0, 0, 0);
            p.editPlugin(3, 0, 0, 0);
            expectEquals(fetched(sync), String("1,3,4"), "active between two syncs");
            expectEquals(fetched([&] { p.fetchPluginSettings(); }), all, "before a reconnect");
            expectEquals(fetched([&] {
                             p.hidePlugin();
                             // the client thread fetches them
                             waitFor(
                                 [&] {
                                     std::lock_guard<std::mutex> lock(m_seenMtx);
                                     return m_fetched.size() == 6;
                                 },
                                 5000);
                         }),
                         all, "editor closed");
            m_loadsOk = false;
        }

        beginTest("Transfer with MIDI: any event and held notes");
        {
            bool notes[128] = {};
            MidiBuffer midi;
            expect(!PluginProcessor::updateActiveMidiNotes(midi, notes), "empty block");
            midi.addEvent(MidiMessage::noteOn(1, 60, (uint8)100), 0);
            midi.addEvent(MidiMessage::noteOff(1, 60), 10);
            expect(PluginProcessor::updateActiveMidiNotes(midi, notes), "note within one block");
            expect(!PluginProcessor::updateActiveMidiNotes({}, notes), "after the note");
            midi.clear();
            midi.addEvent(MidiMessage::controllerEvent(1, 7, 1), 0);
            expect(PluginProcessor::updateActiveMidiNotes(midi, notes), "controller only");
            midi.clear();
            midi.addEvent(MidiMessage::noteOn(1, 61, (uint8)100), 0);
            expect(PluginProcessor::updateActiveMidiNotes(midi, notes), "note on");
            expect(PluginProcessor::updateActiveMidiNotes({}, notes), "held note");
        }

        mock.stopThread(-1);

        beginTest("A failed read outputs silence, not the input");

        PluginProcessor idle(AudioProcessor::wrapperType_Undefined);
        idle.getClient().NUM_OF_BUFFERS = 1;
        idle.getClient().init(2, 2, 0, sampleRate, blockSize, false);

        AudioStreamer<float> streamer(&idle.getClient(), new StreamingSocket());
        AudioBuffer<float> buf(2, blockSize);
        MidiBuffer midi;

        // the prefilled buffer, then nothing is left
        for (int i = 0; i < 2; i++) {
            setBufferSamples(buf, 1.0f);
            streamer.read(buf, midi);
            checkBufferSamples(buf, 0.0f);
        }
    }
};

static AudioStreamerTest audioStreamerTest;

}  // namespace e47

#endif  // _AUDIOSTREAMERTEST_HPP_
