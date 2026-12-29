/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef ScreenRecorder_hpp
#define ScreenRecorder_hpp

#include <JuceHeader.h>

#include "Utils.hpp"

#include <thread>

JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE("-Wsign-conversion", "-Wconversion")
JUCE_BEGIN_IGNORE_WARNINGS_MSVC(4244)
extern "C" {
#include "libavcodec/avcodec.h"
#include "libavdevice/avdevice.h"
#include "libavutil/imgutils.h"
#include "libswscale/swscale.h"
}
JUCE_END_IGNORE_WARNINGS_MSVC
JUCE_END_IGNORE_WARNINGS_GCC_LIKE

#ifdef JUCE_WINDOWS
#pragma comment(lib, "strmiids.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "secur32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "mfuuid.lib")
#endif

namespace e47 {

// Records one window once: start() after stop() needs a new object. The thread keeps the object alive, so stop() has to
// be called, or it records for ever. Everything here has to be called on the message thread.
class ScreenRecorder : public LogTag, public std::enable_shared_from_this<ScreenRecorder> {
  public:
    using CaptureCallback = std::function<void(const uint8_t* data, int size, int width, int height, int widthPadded,
                                               int heightPadded, double scale)>;
    using ErrorCallback = std::function<void(const String&)>;

    enum EncoderMode { WEBP, MJPEG };

    ScreenRecorder();
    ~ScreenRecorder();

    // on the fake display gdigrab is never used, it can make the real mouse cursor flicker
    void start(juce::Rectangle<int> rect, CaptureCallback callbackFn, ErrorCallback errorFn,
               bool onFakeDisplay = false);
    // no callback is called after this returns
    void stop();

    enum EncoderQuality : int { ENC_QUALITY_LOW = 0, ENC_QUALITY_MEDIUM = 1, ENC_QUALITY_HIGH = 2 };

    static void initialize(EncoderMode encMode = WEBP, EncoderQuality quality = ENC_QUALITY_MEDIUM);
    // false in processes that don't capture, initialize() has never been called there
    static bool isAvailable() { return s_available; }

  private:
    enum Source { DEFAULT, DDAGRAB, GFXCAPTURE };

    static bool s_available;
    static String m_inputFmtName;
    static String m_inputStreamUrl;
    static const AVInputFormat* m_inputFmt;
    AVFormatContext* m_captureFmtCtx = nullptr;
    const AVCodec* m_captureCodec = nullptr;
    AVCodecContext* m_captureCodecCtx = nullptr;
    AVFrame* m_captureFrame = nullptr;
    AVFrame* m_cropFrame = nullptr;
    AVPacket* m_capturePacket = nullptr;
    AVStream* m_captureStream = nullptr;
    int m_captureStreamIndex = -1;

    static const AVCodec* m_outputCodec;
    AVCodecContext* m_outputCodecCtx = nullptr;
    AVFrame* m_outputFrame = nullptr;
    uint8_t* m_outputFrameBuf = nullptr;
    AVPacket* m_outputPacket = nullptr;

    static bool m_initialized;

    SwsContext* m_swsCtx = nullptr;

    juce::Rectangle<int> m_captureRect;
    int m_pxSize = 0;
    int m_scaledWith = 0;
    int m_scaledHeight = 0;

    static EncoderMode m_encMode;
    double m_scale = 1.0;
    juce::Rectangle<int> toPhysical(juce::Rectangle<int> rect);
    static int m_quality;
    static bool m_downScale;

    std::thread m_thread;
    std::atomic_bool m_capture{false};
    // held while a callback runs
    std::mutex m_mtx;
    bool m_mayBlock = false;  // reading from gfxcapture, which only returns when the picture changes

    CaptureCallback m_captureCallback;
    ErrorCallback m_errorCallback;
    bool m_silentErrors = false;  // a failed ddagrab attempt falls back, so the client must not see it
    bool m_onFakeDisplay = false;
    bool m_gfxcapture = false;  // the source of the open input

    bool prepareInput();
    bool openInput(Source source);
    bool prepareOutput();

    void cleanupInput();
    void cleanupOutput();

    // returns true if at least one frame could be read
    bool record();
    void run();

    inline void logError(const String& err) {
        if (!m_silentErrors) {
            std::lock_guard<std::mutex> lock(m_mtx);
            if (nullptr != m_errorCallback) {
                m_errorCallback(err);
            }
        }
        logln(err);
    }
};

}  // namespace e47
#endif /* ScreenRecorder_hpp */
