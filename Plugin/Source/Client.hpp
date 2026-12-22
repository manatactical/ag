/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef Client_hpp
#define Client_hpp

#include <JuceHeader.h>

#include "Message.hpp"
#include "ServerPlugin.hpp"
#include "Defaults.hpp"
#include "Utils.hpp"
#include "Metrics.hpp"
#include "ImageReader.hpp"

#include <memory>

namespace e47 {

class PluginProcessor;

template <typename T>
class AudioStreamer;

class Client : public Thread, public LogTag, public MouseListener, public KeyListener {
  public:
    static std::atomic_uint32_t count;

    Client(PluginProcessor* processor);
    ~Client() override;

    struct Parameter {
        int idx = -1;
        String name;
        float defaultValue = 0.0f;
        AudioProcessorParameter::Category category = AudioProcessorParameter::genericParameter;
        String label;
        int numSteps = 0x7fffffff;
        bool isBoolean = false;
        bool isDiscrete = false;
        bool isMeta = false;
        bool isOrientInv = false;
        StringArray allValues;

        int automationSlot = -1;
        float currentValue = 0.0f;

        NormalisableRange<double> range;

        static Parameter fromJson(const json& j) {
            Parameter p;
            p.idx = jsonGetValue(j, "idx", p.idx);
            p.name = jsonGetValue(j, "name", p.name);
            p.defaultValue = jsonGetValue(j, "defaultValue", p.defaultValue);
            p.category = jsonGetValue(j, "category", p.category);
            p.label = jsonGetValue(j, "label", p.label);
            p.numSteps = jsonGetValue(j, "numSteps", p.numSteps);
            p.isBoolean = jsonGetValue(j, "isBoolean", p.isBoolean);
            p.isDiscrete = jsonGetValue(j, "isDiscrete", p.isDiscrete);
            p.isMeta = jsonGetValue(j, "isMeta", p.isMeta);
            p.isOrientInv = jsonGetValue(j, "isOrientInv", p.isOrientInv);
            auto val = jsonGetValue(j, "minValue", String());
            if (val.isNotEmpty() && val.containsOnly("0123456789-.")) {
                p.range.start = val.getFloatValue();
            }
            val = jsonGetValue(j, "maxValue", String());
            if (val.isNotEmpty() && val.containsOnly("0123456789-.")) {
                p.range.end = val.getFloatValue();
            }
            if (p.range.start >= p.range.end) {
                p.range.start = 0.0;
                p.range.end = 1.0;
            }
            for (auto& s : jsonGetValue(j, "allValues", std::vector<std::string>())) {
                p.allValues.add(s);
            }
            if (p.allValues.size() > 2) {
                p.range.start = 0.0f;
                p.range.end = p.allValues.size() - 1;
                p.range.interval = 1.0 / p.allValues.size();
            } else if (p.isDiscrete && p.numSteps > 0) {
                p.range.interval = 1.0 / p.numSteps;
                if (p.numSteps == 2) {
                    p.isBoolean = true;
                }
            }
            p.automationSlot = jsonGetValue(j, "automationSlot", p.automationSlot);
            p.currentValue = jsonGetValue(j, "currentValue", p.defaultValue);
            return p;
        }

        json toJson() const {
            json j = {{"idx", idx},
                      {"name", name.toStdString()},
                      {"defaultValue", defaultValue},
                      {"currentValue", currentValue},
                      {"category", category},
                      {"label", label.toStdString()},
                      {"numSteps", numSteps},
                      {"isBoolean", isBoolean},
                      {"isDiscrete", isDiscrete},
                      {"isMeta", isMeta},
                      {"isOrientInv", isOrientInv},
                      {"minValue", String(range.start).toStdString()},
                      {"maxValue", String(range.end).toStdString()},
                      {"automationSlot", automationSlot}};
            j["allValues"] = json::array();
            for (auto& s : allValues) {
                j["allValues"].push_back(s.toStdString());
            }
            return j;
        }

        float getValue() const { return (float)range.convertFrom0to1(currentValue); }

        void setValue(float val) { currentValue = (float)range.convertTo0to1(val); }
    };

    using ParameterList = std::vector<Parameter>;
    using ParameterByChannelList = std::vector<ParameterList>;

    std::atomic_int NUM_OF_BUFFERS{Defaults::DEFAULT_NUM_OF_BUFFERS};
    std::atomic_int LOAD_PLUGIN_TIMEOUT{Defaults::DEFAULT_LOAD_PLUGIN_TIMEOUT};

    // Don't send smaller chunks of samples than the blocksize reported by the DAW
    std::atomic_bool FIXED_OUTBOUND_BUFFER{true};

    // Calculates the read timeout based on the blocksize and sample rate to make sure the plugin responds fast enough
    // for processing the audio in realtime, even if it has to drop samples
    std::atomic_bool LIVE_MODE{false};
    std::atomic_bool NON_REALTIME{false};  // the host renders offline
    // blocks are only dropped to keep up with a realtime host
    bool isLive() const { return LIVE_MODE && !NON_REALTIME; }

    void run() override;

    void setServer(const ServerInfo& srv);
    ServerInfo getServer();
    bool isServerLocalMode() const { return m_srvLocalMode; }
    int getChannelsIn() const { return m_channelsIn; }
    int getChannelsOut() const { return m_channelsOut; }
    int getChannelsSC() const { return m_channelsSC; }
    int getNumActiveChannels() const;
    double getSampleRate() const { return m_sampleRate; }
    int getSamplesPerBlock() const { return m_samplesPerBlock; }
    bool isUsingDoublePrecission() const { return m_doublePrecission; }
    // the buffers the running stream was prefilled with, NUM_OF_BUFFERS applies to the next one
    int getLatencySamples() const {
        int numBuffers = m_streamerNumBuffers;
        return m_latency + (numBuffers > -1 ? numBuffers : NUM_OF_BUFFERS.load()) * m_samplesPerBlock +
               m_latencyManual;
    }
    void setLatencySamplesManual(int s) { m_latencyManual = s; }
    int getLatencySamplesManual() { return m_latencyManual; }

    inline bool isFx() const noexcept {
#if !JucePlugin_IsSynth && !JucePlugin_IsMidiEffect
        return true;
#else
        return false;
#endif
    }

    void setLatency(int i) { m_latency = i; }

    bool isReady(int timeout = 1000);
    bool isReadyLockFree();
    void init(int channelsIn, int channelsOut, int channelsSC, double rate, int samplesPerBlock, bool doublePrecission);

    void reconnect() { m_needsReconnect = true; }
    bool isReconnectPending() const { return m_needsReconnect; }
    void close();

    template <typename T>
    std::shared_ptr<AudioStreamer<T>> getStreamer();

    std::vector<ServerPlugin> getPlugins() const {  // copy: the client thread replaces the list (#1170)
        std::lock_guard<std::mutex> lock(m_pluginsMtx);
        return m_plugins;
    }
    Image getPluginScreen();  // create copy
    void setPluginScreen(std::shared_ptr<Image> img, int w, int h);

    using ScreenUpdateCallback = std::function<void(std::shared_ptr<Image>, int, int)>;
    void setPluginScreenUpdateCallback(ScreenUpdateCallback fn);

    using OnConnectCallback = std::function<void()>;
    void setOnConnectCallback(OnConnectCallback fn);

    using OnCloseCallback = std::function<void()>;
    void setOnCloseCallback(OnCloseCallback fn);

    bool addPlugin(String id, StringArray& presets, ParameterByChannelList& params, bool& hasEditor, bool& scDisabled,
                   const String& settings, const String& layout, uint64 monoChannels, String& err);
    // false with err set, if the reply of the server to AddPlugin is a failure or can not be used
    static bool checkAddPluginResult(const json& j, String& err);
    // true if the modification time or the size differ from the ones in stamp, which gets updated
    static bool configFileChanged(const File& file, std::pair<int64, int64>& stamp);
    void delPlugin(int idx);
    void editPlugin(int idx, int channel, int x, int y);
    void hidePlugin();
    // the client thread fetches the settings of all plugins, so that the caller does not wait for the server
    void requestSettingsFetch() { m_settingsFetchRequested = true; }
    String getPluginSettings(int idx);
    void setPluginSettings(int idx, String settings);
    void bypassPlugin(int idx);
    void unbypassPlugin(int idx);
    void exchangePlugins(int idxA, int idxB);
    Array<ServerPlugin> getRecents();
    void setPreset(int idx, int channel, int preset);

    void setMonoChannels(int idx, uint64 channels);

    float getParameterValue(int idx, int channel, int paramIdx);
    void setParameterValue(int idx, int channel, int paramIdx, float val);

    struct ParameterResult {
        int idx;
        int channel;
        float value;
    };

    Array<ParameterResult> getAllParameterValues(int idx, int count);

    void updateScreenCaptureArea(int val);

    void rescan(bool wipe = false);
    void restart();

    void updatePluginList(bool sendRequest = false);

    void updateCPULoad();
    float getCPULoad() const { return m_srvLoad; }

    // MouseListener
    void mouseMove(const MouseEvent& event) override;
    void mouseEnter(const MouseEvent& event) override;
    void mouseExit(const MouseEvent& /* event */) override {}
    void mouseDown(const MouseEvent& event) override;
    void mouseDrag(const MouseEvent& event) override;
    void mouseUp(const MouseEvent& event) override;
    void mouseDoubleClick(const MouseEvent& event) override;
    void mouseWheelMove(const MouseEvent& event, const MouseWheelDetails& wheel) override;

    void sendMouseEvent(MouseEvType ev, Point<float> p, bool isShiftDown, bool isCtrlDown, bool isAltDown,
                        const MouseWheelDetails* wheel = nullptr);

    // KeyListener
    bool keyPressed(const KeyPress& kp, Component* originatingComponent) override;

    void setLoadedPluginsString(const String& s) { m_loadedPluginsString = s; }
    String getLoadedPluginsString() const { return m_loadedPluginsString; }

    void setError() { m_error = true; }

  private:
    friend AudioStreamer<float>;
    friend AudioStreamer<double>;

    PluginProcessor* m_processor;
    String m_loadedPluginsString;
    std::mutex m_srvMtx;
    ServerInfo m_srvInfo;
    float m_srvLoad = 0.0f;
    bool m_srvLocalMode = false;
    int m_srvLoadLastUpdated = 0;
    std::atomic_bool m_needsReconnect{false};
    std::atomic_bool m_settingsFetchRequested{false};
    std::atomic_bool m_hideRequested{false};
    double m_sampleRate = 0;
    bool m_doublePrecission = false;

    std::atomic_int m_channelsIn{0};
    std::atomic_int m_channelsOut{0};
    std::atomic_int m_channelsSC{0};
    std::atomic_int m_samplesPerBlock{0};
    std::atomic_int m_latency{0};
    std::atomic_int m_latencyManual{0};

    std::atomic_bool m_ready{false};
    std::atomic_bool m_connected{false};  // from a successful init() until close()
    std::atomic_int m_streamerNumBuffers{-1};
    std::atomic_bool m_error{false};

    enum LockID {
        NOLOCK = 0,
        SETPLUGINSCREENUPDATECALLBACK,
        SETONCONNECTCALLBACK,
        SETONCLOSECALLBACK,
        INIT1,
        INIT2,
        CLOSE,
        ADDPLUGIN,
        DELPLUGIN,
        EDITPLUGIN,
        HIDEPLUGIN,
        GETPLUGINSETTINGS,
        SETPLUGINSETTINGS,
        BYPASSPLUGIN,
        UNBYPASSPLUGIN,
        EXCHANGEPLUGINS,
        GETRECENTS,
        SETPRESET,
        GETPARAMETERVALUE,
        SETPARAMETERVALUE,
        GETALLPARAMETERVALUES,
        SENDMOUSEEVENT,
        KEYPRESSED,
        UPDATESCREENCAPTUREAREA,
        RESCAN,
        RESTART,
        UPDATECPULOAD1,
        UPDATECPULOAD2,
        GETLOADEDPLUGINSSTRING,
        UPDATEPLUGINLIST,
        SETMONOCHANNELS
    };

    struct LockByID : public LogTagDelegate {
        Client& client;
        LockID lockid;
        bool locked = false;

        LockByID(Client& c, LockID id, bool enforce = true) : client(c), lockid(id) {
            setLogTagSource(&client);
            traceScope();
            traceln("id=" << (int)id << " enforce=" << (int)enforce);
            if (enforce) {
                lock();
                locked = true;
                traceln("locked");
            } else {
                if (tryLock()) {
                    locked = true;
                    traceln("locked");
                } else {
                    traceln("lock failed, lock aquired by id " << client.m_clientMtxId.load());
                }
            }
        }

        ~LockByID() {
            traceScope();
            if (locked) {
                unlock();
                traceln("unlocked id " << lockid);
            }
        }

        inline void lock() {
            client.m_clientMtx.lock();
            client.m_clientMtxId = lockid;
        }

        inline bool tryLock() {
            if (client.m_clientMtx.try_lock()) {
                client.m_clientMtxId = lockid;
                return true;
            }
            return false;
        }

        inline void unlock() {
            client.m_clientMtxId = NOLOCK;
            client.m_clientMtx.unlock();
        }
    };

    std::mutex m_clientMtx;
    std::atomic<LockID> m_clientMtxId{NOLOCK};

    std::unique_ptr<StreamingSocket> m_cmdOut;
    std::unique_ptr<StreamingSocket> m_cmdIn;
    std::unique_ptr<StreamingSocket> m_screenSocket;
    std::vector<ServerPlugin> m_plugins;
    mutable std::mutex m_pluginsMtx;

    MessageFactory m_msgFactory;

    class ScreenReceiver : public Thread, public LogTagDelegate {
      public:
        ScreenReceiver(Client* clnt, StreamingSocket* sock) : Thread("ScreenWorker"), m_client(clnt), m_socket(sock) {
            setLogTagSource(clnt);
            traceScope();
            m_imgReader.setLogTagSource(clnt);
        }

        ~ScreenReceiver() {
            traceScope();
            signalThreadShouldExit();
            waitForThreadAndLog(m_client, this, 1000);
        }

        void run();

      private:
        Client* m_client;
        StreamingSocket* m_socket;
        std::shared_ptr<Image> m_image;
        ImageReader m_imgReader;
    };

    std::unique_ptr<ScreenReceiver> m_screenWorker;
    std::shared_ptr<Image> m_pluginScreen;
    ScreenUpdateCallback m_pluginScreenUpdateCallback;
    std::mutex m_pluginScreenMtx;

    OnConnectCallback m_onConnectCallback;
    OnCloseCallback m_onCloseCallback;

    void quit();
    void init();

    StreamingSocket* accept(StreamingSocket& sock) const;

    std::mutex m_audioMtx;
    std::shared_ptr<AudioStreamer<float>> m_audioStreamerF;
    std::shared_ptr<AudioStreamer<double>> m_audioStreamerD;
    // Closed streamers the audio thread may still hold. The client thread destroys them, as that joins a thread.
    std::vector<std::shared_ptr<void>> m_retiredStreamers;
    void purgeRetiredStreamers();

    bool audioConnectionOk();

    void handleMessage(std::shared_ptr<Message<Key>> msg);
    void handleMessage(std::shared_ptr<Message<Clipboard>> msg);
    void handleMessage(std::shared_ptr<Message<ParameterValue>> msg);
    void handleMessage(std::shared_ptr<Message<ParameterGesture>> msg);
    void handleMessage(std::shared_ptr<Message<PluginStatus>> msg);
    void handleMessage(std::shared_ptr<Message<HidePlugin>> msg);
    void handleMessage(std::shared_ptr<Message<ServerError>> msg);

    ENABLE_ASYNC_FUNCTORS();
};

}  // namespace e47

#endif /* Client_hpp */
