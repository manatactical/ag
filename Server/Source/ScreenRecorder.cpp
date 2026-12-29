/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#include "ScreenRecorder.hpp"
#include "Screen.h"
#include "Metrics.hpp"

#ifdef JUCE_WINDOWS
#include <dxgi.h>
#include <wrl/client.h>
#endif

namespace e47 {

#ifdef JUCE_WINDOWS
// Returns the index of the output that fully contains rect and fills rel with the rect relative to that output.
// shortcut: only outputs of the default adapter, upgrade if multi-GPU hosts need ddagrab on other adapters
static int findDdagrabOutput(const juce::Rectangle<int>& rect, juce::Rectangle<int>& rel) {
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)factory.GetAddressOf()))) {
        return -1;
    }
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(factory->EnumAdapters1(0, adapter.GetAddressOf()))) {
        return -1;
    }
    Microsoft::WRL::ComPtr<IDXGIOutput> output;
    for (UINT i = 0; SUCCEEDED(adapter->EnumOutputs(i, output.ReleaseAndGetAddressOf())); i++) {
        DXGI_OUTPUT_DESC desc;
        if (FAILED(output->GetDesc(&desc))) {
            continue;
        }
        auto& dc = desc.DesktopCoordinates;
        juce::Rectangle<int> r(dc.left, dc.top, dc.right - dc.left, dc.bottom - dc.top);
        if (r.contains(rect)) {
            rel = rect.translated(-r.getX(), -r.getY());
            return (int)i;
        }
    }
    return -1;
}

static std::atomic_bool s_ddagrabUnavailable{false};
#endif

String ScreenRecorder::m_inputFmtName;
String ScreenRecorder::m_inputStreamUrl;
const AVInputFormat* ScreenRecorder::m_inputFmt = nullptr;
const AVCodec* ScreenRecorder::m_outputCodec = nullptr;
bool ScreenRecorder::s_available = false;
bool ScreenRecorder::m_initialized = false;

ScreenRecorder::EncoderMode ScreenRecorder::m_encMode = ScreenRecorder::WEBP;
int ScreenRecorder::m_quality;
bool ScreenRecorder::m_downScale = false;

// ffmpeg divides these by 118 to get the WebP quality, 10620 is quality 90
int WEBP_QUALITY[3] = {4000, 8000, 10620};
int MJPEG_QUALITY[3] = {9000000, 14000000, 20000000};

void avLog(void* avcl, int level, const char* fmt, va_list vl) {
    if (level > AV_LOG_ERROR) {
        return;
    }

    static int printPrefix = 1;
    static constexpr size_t lineSize = 1024;

    char line[lineSize];
    av_log_format_line2(avcl, level, fmt, vl, line, lineSize, &printPrefix);

    setLogTagStatic("screenrec");
    logln(line);
}

void ScreenRecorder::initialize(ScreenRecorder::EncoderMode encMode, EncoderQuality quality) {
    setLogTagStatic("screenrec");
    traceScope();

    s_available = true;

    av_log_set_callback(avLog);

    m_encMode = encMode;
    const char* encName = "unset";
    switch (m_encMode) {
        case WEBP:
            encName = "libwebp";
            m_quality = WEBP_QUALITY[quality];
            break;
        case MJPEG:
            encName = "mjpeg";
            m_quality = MJPEG_QUALITY[quality];
            break;
    }
    m_outputCodec = avcodec_find_encoder_by_name(encName);
    if (nullptr == m_outputCodec) {
        logln("unable to find output codec " << encName);
        return;
    }

#ifdef JUCE_MAC
    m_downScale = quality != ENC_QUALITY_HIGH;
#endif

    if (m_initialized) {
        return;
    }

    avdevice_register_all();

#ifdef JUCE_MAC
    askForScreenRecordingPermission();
    m_inputFmtName = "avfoundation";
    m_inputStreamUrl = String(getCaptureDeviceIndex()) + ":none";
#elif defined JUCE_LINUX
    m_inputFmtName = "x11grab";
    m_inputStreamUrl = ":0.0";
#else
    m_inputFmtName = "gdigrab";
    m_inputStreamUrl = "desktop";
#endif

    logln("using device " << m_inputFmtName << " with stream URL '" << m_inputStreamUrl << "'");

    m_inputFmt = av_find_input_format(m_inputFmtName.getCharPointer());
    if (nullptr == m_inputFmt) {
        logln("unable to find " << m_inputFmtName << " input format");
        return;
    }

    m_initialized = true;
}

// Updates the scale as well: the DPI setting can change while the server runs and every monitor has its own
juce::Rectangle<int> ScreenRecorder::toPhysical(juce::Rectangle<int> rect) {
    auto* disp = Desktop::getInstance().getDisplays().getDisplayForRect(rect);
    if (nullptr == disp) {
        m_scale = 1.0;
        return rect;
    }
    m_scale = disp->scale;
    auto origin = disp->totalArea.getPosition();
    return (rect - origin) * m_scale + disp->physicalBounds.getPosition();
}

ScreenRecorder::ScreenRecorder() : LogTag("screenrec") { traceScope(); }

ScreenRecorder::~ScreenRecorder() {
    traceScope();
    // the thread holds a reference, so it has been joined or detached by stop()
    cleanupInput();
    cleanupOutput();
}

void ScreenRecorder::cleanupInput() {
    traceScope();
    if (nullptr != m_capturePacket) {
        av_packet_free(&m_capturePacket);
        m_capturePacket = nullptr;
    }

    if (nullptr != m_captureFrame) {
        av_frame_unref(m_captureFrame);
        av_frame_free(&m_captureFrame);
    }

    if (nullptr != m_cropFrame) {
        av_frame_unref(m_cropFrame);
        av_frame_free(&m_cropFrame);
    }

    if (nullptr != m_captureCodecCtx) {
        avcodec_free_context(&m_captureCodecCtx);
    }

    if (nullptr != m_captureFmtCtx) {
        avformat_close_input(&m_captureFmtCtx);
        if (nullptr != m_captureFmtCtx) {
            logln("avformat_close_input failed");
            avformat_free_context(m_captureFmtCtx);
            m_captureFmtCtx = nullptr;
        }
    }
}

void ScreenRecorder::cleanupOutput() {
    traceScope();
    if (nullptr != m_outputPacket) {
        av_packet_free(&m_outputPacket);
        m_outputPacket = nullptr;
    }

    if (nullptr != m_outputFrameBuf) {
        av_free(m_outputFrameBuf);
        m_outputFrameBuf = nullptr;
    }

    if (nullptr != m_outputFrame) {
        av_frame_unref(m_outputFrame);
        av_frame_free(&m_outputFrame);
    }

    if (nullptr != m_outputCodecCtx) {
        avcodec_free_context(&m_outputCodecCtx);
    }

    if (nullptr != m_swsCtx) {
        sws_freeContext(m_swsCtx);
        m_swsCtx = nullptr;
    }
}

void ScreenRecorder::start(juce::Rectangle<int> rect, CaptureCallback callbackFn, ErrorCallback errorFn,
                           bool onFakeDisplay) {
    traceScope();
    jassert(!m_capture && !m_thread.joinable());

    m_errorCallback = errorFn;

    if (!m_initialized) {
        logError("screen recording not possible: initialization failed");
        return;
    }

    m_captureCallback = callbackFn;
    m_onFakeDisplay = onFakeDisplay;
    // the thread can't access the displays
    m_captureRect = toPhysical(rect);
    m_capture = true;
    m_thread = std::thread([self = shared_from_this()] { self->run(); });
}

void ScreenRecorder::stop() {
    traceScope();

    bool mayBlock;
    {
        std::lock_guard<std::mutex> lock(m_mtx);
        m_capture = false;
        m_captureCallback = nullptr;
        m_errorCallback = nullptr;
        mayBlock = m_mayBlock;
    }

    if (m_thread.joinable()) {
        if (mayBlock) {
            // waiting could hang the message thread for ever, the thread ends with the next change on the monitor
            m_thread.detach();
        } else {
            m_thread.join();
        }
    }
}

void ScreenRecorder::run() {
    Thread::setCurrentThreadName("ScreenRecorder");
    traceScope();
    int retryMs = 500;
    // capturing breaks on UAC/lock screen, resolution changes or RDP (re-)connects, so keep reopening until stopped
    while (m_capture) {
        bool gotFrames = prepareInput() && prepareOutput() && record();
        cleanupInput();
        cleanupOutput();
        if (gotFrames) {
            retryMs = 500;
        }
        // report an outage only once
        m_silentErrors = !gotFrames;
        for (int waited = 0; waited < retryMs && m_capture; waited += 50) {
            Thread::sleep(50);
        }
        if (!gotFrames) {
            retryMs = jmin(retryMs * 2, 4000);
        }
    }
}

bool ScreenRecorder::prepareInput() {
    traceScope();
    m_gfxcapture = false;
#ifdef JUCE_WINDOWS
    if (!s_ddagrabUnavailable) {
        bool wasSilent = m_silentErrors;
        m_silentErrors = true;
        bool ok = openInput(DDAGRAB);
        m_silentErrors = wasSilent;
        if (ok) {
            return true;
        }
        cleanupInput();
        logln("ddagrab capture failed, falling back");
    }
    if (m_onFakeDisplay) {
        m_gfxcapture = true;
        return openInput(GFXCAPTURE);
    }
#endif
    return openInput(DEFAULT);
}

bool ScreenRecorder::openInput(Source source) {
    traceScope();
    AVDictionary* opts = nullptr;
    const AVInputFormat* inputFmt = m_inputFmt;
    String inputFmtName = m_inputFmtName;
    String streamUrl = m_inputStreamUrl;
#ifndef JUCE_WINDOWS
    (void)source;
#endif

#ifndef JUCE_WINDOWS
    // check if the plugin window is fully visible, on Windows a monitor can have a negative position
    if (m_captureRect.getX() < 0 || m_captureRect.getY() < 0) {
        logError("The plugin window must be fully visible to be captured!");
        return false;
    }
#endif

#ifdef JUCE_MAC
    // This works only when building ffmpeg for OSX 10.8+. Thats why there is a separate 10.7 build.
    // av_dict_set(&opts, "capture_cursor", "0", 0); // the default is 0 anyways, so we don't need to call this.
    av_dict_set(&opts, "pixel_format", "yuyv422", 0);
#else
    if (source == DDAGRAB) {
        juce::Rectangle<int> rel;
        int idx = findDdagrabOutput(m_captureRect, rel);
        if (idx < 0) {
            logln("ddagrab not usable: no output of the default adapter contains the capture rect");
            return false;
        }
        inputFmtName = "lavfi";
        inputFmt = av_find_input_format("lavfi");
        if (nullptr == inputFmt) {
            logln("ddagrab not usable: lavfi input format not found");
            s_ddagrabUnavailable = true;
            return false;
        }
        // hwdownload moves the GPU frame to system memory, the existing decode/scale/encode path takes it from there
        streamUrl = "ddagrab=output_idx=" + String(idx) + ":framerate=30:draw_mouse=0:video_size=" +
                    String(rel.getWidth()) + "x" + String(rel.getHeight()) + ":offset_x=" + String(rel.getX()) +
                    ":offset_y=" + String(rel.getY()) + ",hwdownload,format=bgra";
        logln("using ddagrab capture");
    } else if (source == GFXCAPTURE) {
        RECT r = {m_captureRect.getX(), m_captureRect.getY(), m_captureRect.getRight(), m_captureRect.getBottom()};
        auto monitor = MonitorFromRect(&r, MONITOR_DEFAULTTONULL);
        MONITORINFO info = {};
        info.cbSize = sizeof(info);
        if (nullptr == monitor || !GetMonitorInfoW(monitor, &info) || r.left < info.rcMonitor.left ||
            r.top < info.rcMonitor.top || r.right > info.rcMonitor.right || r.bottom > info.rcMonitor.bottom) {
            logError("gfxcapture not usable: no monitor contains the capture rect");
            return false;
        }
        inputFmtName = "lavfi";
        inputFmt = av_find_input_format("lavfi");
        if (nullptr == inputFmt) {
            logError("gfxcapture not usable: lavfi input format not found");
            return false;
        }
        streamUrl = "gfxcapture=hmonitor=" + String((uint64)(uintptr_t)monitor) +
                    ":capture_cursor=0:max_framerate=30:crop_left=" + String((int)(r.left - info.rcMonitor.left)) +
                    ":crop_top=" + String((int)(r.top - info.rcMonitor.top)) +
                    ":crop_right=" + String((int)(info.rcMonitor.right - r.right)) +
                    ":crop_bottom=" + String((int)(info.rcMonitor.bottom - r.bottom)) + ",hwdownload,format=bgra";
        logln("using gfxcapture capture");
    } else {
        logln("using gdigrab capture");
        av_dict_set(&opts, "draw_mouse", "0", 0);
        av_dict_set(&opts, "framerate", "30", 0);
        String vidSize;
        vidSize << m_captureRect.getWidth() << "x" << m_captureRect.getHeight();
        av_dict_set(&opts, "video_size", vidSize.getCharPointer(), 0);
        av_dict_set(&opts, "offset_x", String(m_captureRect.getX()).getCharPointer(), 0);
        av_dict_set(&opts, "offset_y", String(m_captureRect.getY()).getCharPointer(), 0);

        logln("setting input options:");
        logln("  video_size=" << vidSize);
        logln("  offset_x=" << m_captureRect.getX());
        logln("  offset_y=" << m_captureRect.getY());
    }
#endif

    int ret;
#ifdef JUCE_LINUX
    streamUrl = streamUrl << "+" << m_captureRect.getX() << "," << m_captureRect.getY();
#endif
    logln("opening input format " << inputFmtName << ": " << streamUrl);

    m_captureFmtCtx = avformat_alloc_context();
    ret = avformat_open_input(&m_captureFmtCtx, streamUrl.getCharPointer(), inputFmt, &opts);
    if (ret != 0) {
        av_dict_free(&opts);
#ifdef JUCE_WINDOWS
        if (source == DDAGRAB && ret == AVERROR_FILTER_NOT_FOUND) {
            logln("ddagrab filter not compiled into FFmpeg");
            s_ddagrabUnavailable = true;
        }
#endif
        logError("prepareInput: avformat_open_input failed: err = " + String(ret));
        return false;
    }

    av_dict_free(&opts);  // entries not consumed by the demuxer are left in opts

    // it reads several frames, which takes for ever with gfxcapture on a static picture. lavfi has set up the stream
    // when opening it already.
    if (!m_gfxcapture) {
        ret = avformat_find_stream_info(m_captureFmtCtx, nullptr);
        if (ret < 0) {
            logError("prepareInput: avformat_find_stream_info failed: " + String(ret));
            return false;
        }
    }

    logln("looking for video stream (input has " << String(m_captureFmtCtx->nb_streams) << " streams)");

    m_captureStreamIndex = -1;
    for (uint16 i = 0; i < m_captureFmtCtx->nb_streams; i++) {
        m_captureStream = m_captureFmtCtx->streams[i];
        if (m_captureStream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            m_captureStreamIndex = i;
            break;
        }
    }
    if (m_captureStreamIndex < 0) {
        logError("prepareInput: unable to find video stream");
        return false;
    }

    logln("found video stream at index " << m_captureStreamIndex);
    logln("  codec.codec_id=" << m_captureStream->codecpar->codec_id);
    logln("  codec.codec_tag=" << String(m_captureStream->codecpar->codec_tag));
    logln("  codec.format=" << String(m_captureStream->codecpar->format));
    logln("  codec.bit_rate=" << String(m_captureStream->codecpar->bit_rate));
    logln("  codec.color_range=" << m_captureStream->codecpar->color_range);
    logln("  codec.color_space=" << m_captureStream->codecpar->color_space);
    logln("  codec.width=" << String(m_captureStream->codecpar->width));
    logln("  codec.height=" << String(m_captureStream->codecpar->height));

    m_captureCodec = avcodec_find_decoder(m_captureStream->codecpar->codec_id);
    if (nullptr == m_captureCodec) {
        logError("prepareInput: unable to find capture codec");
        return false;
    }

    logln("found decoder " << m_captureCodec->name << " (" << m_captureCodec->long_name << ")");

    m_captureCodecCtx = avcodec_alloc_context3(m_captureCodec);
    if (nullptr == m_captureCodecCtx) {
        logError("prepareInput: unable to allocate codec context");
        return false;
    }
    ret = avcodec_parameters_to_context(m_captureCodecCtx, m_captureStream->codecpar);
    if (ret < 0) {
        logError("prepareInput: avcodec_parameters_to_context failed: err = " + String(ret));
        return false;
    }
    ret = avcodec_open2(m_captureCodecCtx, m_captureCodec, nullptr);
    if (ret < 0) {
        logError("prepareInput: avcodec_open2 failed: err = " + String(ret));
        return false;
    }

    if (m_captureCodecCtx->pix_fmt < 0 || m_captureCodecCtx->pix_fmt >= AV_PIX_FMT_NB) {
#ifdef JUCE_WINDOWS
        if (strncmp(m_captureCodec->name, "bmp", 3) == 0) {
            logln("prepareInput: warning: invalid input pixel format: pix_fmt = " + String(m_captureCodecCtx->pix_fmt));
            logln("prepareInput: setting pixel format to AV_PIX_FMT_BGRA");
            m_captureCodecCtx->pix_fmt = AV_PIX_FMT_BGRA;
        } else {
            logError("prepareInput: invalid input pixel format: pix_fmt = " + String(m_captureCodecCtx->pix_fmt));
            return false;
        }
#else
        logError("prepareInput: invalid input pixel format: pix_fmt = " + String(m_captureCodecCtx->pix_fmt));
        return false;
#endif
    }

    logln("prepareInput: input pixel format is " << m_captureCodecCtx->pix_fmt);

    m_pxSize = av_image_get_linesize(m_captureCodecCtx->pix_fmt, 10, 0) / 10;

    return true;
}

bool ScreenRecorder::prepareOutput() {
    traceScope();

    if (nullptr == m_captureCodecCtx) {
        logError("prepareOutput: input not ready");
        return false;
    }

    m_capturePacket = av_packet_alloc();
    if (nullptr == m_capturePacket) {
        logError("prepareOutput: unable to allocate AVPacket");
        return false;
    }

    m_captureFrame = av_frame_alloc();
    if (nullptr == m_captureFrame) {
        logError("prepareOutput: unable to allocate AVFrame");
        return false;
    }

    m_outputPacket = av_packet_alloc();
    if (nullptr == m_outputPacket) {
        logError("prepareOutput: unable to allocate AVPacket");
        return false;
    }

    // an opened context can't be reused (avcodec_close was removed in FFmpeg 8), so start with a fresh one
    if (nullptr != m_outputCodecCtx) {
        avcodec_free_context(&m_outputCodecCtx);
    }
    m_outputCodecCtx = avcodec_alloc_context3(m_outputCodec);
    if (nullptr == m_outputCodecCtx) {
        logError("prepareOutput: unable to allocate codec context");
        return false;
    }

    m_scaledWith = m_downScale ? (int)(m_captureRect.getWidth() / m_scale) : m_captureRect.getWidth();
    m_scaledHeight = m_downScale ? (int)(m_captureRect.getHeight() / m_scale) : m_captureRect.getHeight();

    m_outputCodecCtx->pix_fmt = m_encMode == MJPEG ? AV_PIX_FMT_YUVJ420P : AV_PIX_FMT_YUV420P;
    m_outputCodecCtx->time_base.num = 1;
    m_outputCodecCtx->time_base.den = 30;
    m_outputCodecCtx->width = m_scaledWith;
    m_outputCodecCtx->height = m_scaledHeight;

    // avcodec_align_dimensions(m_outputCodecCtx, &m_outputCodecCtx->width, &m_outputCodecCtx->height);

    logln("prepareOutput: setting output codec context dimensions to "
          << m_outputCodecCtx->width << "x" << m_outputCodecCtx->height << " (unalligned " << m_scaledWith << "x"
          << m_scaledHeight << ")");

    AVDictionary* opts = nullptr;
    switch (m_encMode) {
        case WEBP:
            av_dict_set(&opts, "preset", "none", 0);
            av_dict_set(&opts, "compression_level", "1", 0);
            av_dict_set(&opts, "global_quality", String(m_quality).getCharPointer(), 0);
            break;
        case MJPEG:
            av_dict_set(&opts, "b", String(m_quality).getCharPointer(), 0);
            break;
    }
    int ret = avcodec_open2(m_outputCodecCtx, m_outputCodec, &opts);
    av_dict_free(&opts);
    if (ret < 0) {
        logError("prepareOutput: avcodec_open2 failed: err = " + String(ret));
        return false;
    }

    if (nullptr == m_outputFrame) {
        m_outputFrame = av_frame_alloc();
        if (nullptr == m_outputFrame) {
            logError("prepareOutput: unable to allocate AVFrame");
            return false;
        }
    } else {
        av_frame_unref(m_outputFrame);
    }
    m_outputFrame->width = m_outputCodecCtx->width;
    m_outputFrame->height = m_outputCodecCtx->height;
    m_outputFrame->format = m_outputCodecCtx->pix_fmt;

    int widthAlligned = m_outputCodecCtx->width, heightAlligned = m_outputCodecCtx->height;
    avcodec_align_dimensions(m_outputCodecCtx, &widthAlligned, &heightAlligned);

    auto outputFrameBufSize =
        (size_t)av_image_get_buffer_size(m_outputCodecCtx->pix_fmt, widthAlligned, heightAlligned, 32) +
        AV_INPUT_BUFFER_PADDING_SIZE;

    logln("prepareOutput: allocating output frame buffer with " << outputFrameBufSize << " bytes");

    m_outputFrameBuf = (uint8_t*)av_malloc(outputFrameBufSize);

    if (nullptr == m_outputFrameBuf) {
        logError("prepareOutput: unable to allocate output frame buffer");
        return false;
    }

    ret = av_image_fill_arrays(m_outputFrame->data, m_outputFrame->linesize, m_outputFrameBuf,
                               m_outputCodecCtx->pix_fmt, m_outputFrame->width, m_outputFrame->height, 32);
    if (ret < 0) {
        logError("prepareOutput: av_image_fill_arrays failed: err = " + String(ret));
        return false;
    }

    m_swsCtx = sws_getContext(m_captureRect.getWidth(), m_captureRect.getHeight(), m_captureCodecCtx->pix_fmt,
                              m_outputFrame->width, m_outputFrame->height, m_outputCodecCtx->pix_fmt,
                              m_scale < 1.0 ? SWS_BICUBIC : SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
    if (nullptr == m_swsCtx) {
        logError("prepareOutput: sws_getContext failed");
        return false;
    }

    if (nullptr == m_cropFrame) {
        m_cropFrame = av_frame_alloc();
        if (nullptr == m_cropFrame) {
            logError("prepareOutput: unable to allocate AVFrame");
            return false;
        }
    } else {
        av_frame_unref(m_cropFrame);
    }
    m_cropFrame->width = m_captureRect.getWidth();
    m_cropFrame->height = m_captureRect.getHeight();
    m_cropFrame->format = m_captureCodecCtx->pix_fmt;
    if (av_frame_get_buffer(m_cropFrame, 0) < 0) {
        logError("prepareOutput: unable to allocate AVFrame crop buffers");
        return false;
    }

    return true;
}

bool ScreenRecorder::record() {
    traceScope();
    logln("started capturing: rectangle " << m_captureRect.getX() << "," << m_captureRect.getY() << ":"
                                          << m_captureRect.getWidth() << "x" << m_captureRect.getHeight() << " scale *"
                                          << m_scale << " <- input rectange " << m_captureCodecCtx->width << "x"
                                          << m_captureCodecCtx->height << ", codecs: in=" << m_captureCodec->name
                                          << " out=" << m_outputCodec->name);
    auto durationPkt = TimeStatistic::getDuration("screen-pkt");
    auto durationScale = TimeStatistic::getDuration("screen-scale");
    auto durationEnc = TimeStatistic::getDuration("screen-enc");
    // avoid flickering at switching between plugins when an editor is initailly painting. gfxcapture only delivers
    // changes, a static plugin would never show up.
    int initalFramesToSkip = m_gfxcapture ? 0 : 3;
    // Both encoders (WEBP, MJPEG) are intra-only and the client decodes each packet standalone, so unchanged frames
    // can be dropped. The state is local: every start/resize/rect change runs record() anew and sends the first frame.
    std::vector<uint8_t> prevFrame;
    bool prevValid = false;
    uint32 lastSentMs = 0;
    bool gotFrames = false;
    int retRDF;
    if (m_gfxcapture) {
        std::lock_guard<std::mutex> lock(m_mtx);
        if (!m_capture) {
            return false;
        }
        m_mayBlock = true;
    }
    do {
        retRDF = av_read_frame(m_captureFmtCtx, m_capturePacket);
        if (retRDF == 0 && m_capture) {
            gotFrames = true;
            if (m_capturePacket->stream_index == m_captureStreamIndex) {
                durationPkt.reset();
                int retSDP = avcodec_send_packet(m_captureCodecCtx, m_capturePacket);
                if (retSDP < 0) {
                    logError("record: avcodec_send_packet failed: err = " + String(retSDP));
                    break;
                }
                int retRCF;
                do {
                    retRCF = avcodec_receive_frame(m_captureCodecCtx, m_captureFrame);
                    if (retRCF == 0) {
                        auto* frame = m_captureFrame;
                        if (m_captureFrame->width != m_cropFrame->width ||
                            m_captureFrame->height != m_cropFrame->height) {
                            // crop the frame to the window dimension
                            // drop frames that don't contain the capture rect (e.g. window moved off screen)
                            bool cropErr = m_captureRect.getX() < 0 || m_captureRect.getY() < 0 ||
                                           m_captureRect.getRight() > m_captureFrame->width ||
                                           m_captureRect.getBottom() > m_captureFrame->height;
                            if (cropErr) {
                                continue;
                            }
                            for (int y = m_captureRect.getY(); y < m_captureRect.getBottom(); y++) {
                                auto* src = m_captureFrame->data[0] + m_captureFrame->linesize[0] * y +
                                            m_captureRect.getX() * m_pxSize;
                                auto* dst =
                                    m_cropFrame->data[0] + m_cropFrame->linesize[0] * (y - m_captureRect.getY());
                                if (nullptr != src && nullptr != dst) {
                                    memcpy(dst, src, (size_t)(m_captureRect.getWidth() * m_pxSize));
                                } else {
                                    cropErr = true;
                                    break;
                                }
                            }
                            if (cropErr) {
                                continue;
                            }
                            frame = m_cropFrame;
                        }

                        if (initalFramesToSkip == 0) {
                            // skip identical frames, but refresh at least every 2s so a client that missed one recovers
                            auto now = Time::getMillisecondCounter();
                            auto rowBytes = (size_t)frame->width * (size_t)m_pxSize;
                            auto total = rowBytes * (size_t)frame->height;
                            bool same = prevValid && prevFrame.size() == total && now - lastSentMs < 2000;
                            prevFrame.resize(total);
                            for (int y = 0; y < frame->height; y++) {
                                auto* src = frame->data[0] + (ptrdiff_t)frame->linesize[0] * y;
                                auto* dst = prevFrame.data() + rowBytes * (size_t)y;
                                if (same && memcmp(dst, src, rowBytes) == 0) {
                                    continue;
                                }
                                same = false;
                                memcpy(dst, src, rowBytes);
                            }
                            prevValid = true;
                            if (same) {
                                continue;
                            }
                            lastSentMs = now;
                        }

                        // convert pixel format
                        durationScale.reset();
                        sws_scale(m_swsCtx, frame->data, frame->linesize, 0, frame->height, m_outputFrame->data,
                                  m_outputFrame->linesize);
                        durationScale.update();

                        // convert to WEBP
                        durationEnc.reset();
                        int retSDF = avcodec_send_frame(m_outputCodecCtx, m_outputFrame);
                        if (retSDF < 0) {
                            logln("record: avcodec_send_frame failed: " + String(retSDF));
                            break;
                        }
                        int retRCP;
                        do {
                            retRCP = avcodec_receive_packet(m_outputCodecCtx, m_outputPacket);
                            durationEnc.update();
                            if (retRCP == 0) {
                                if (initalFramesToSkip == 0) {
                                    // Without downscaling (highest quality) the image has physical pixels. The plugin
                                    // divides by the scale, so it shows it at logical size and sends logical mouse
                                    // coordinates back.
                                    double scale = m_downScale ? 1.0 : m_scale;
                                    std::lock_guard<std::mutex> lock(m_mtx);
                                    if (nullptr != m_captureCallback) {
                                        m_captureCallback(m_outputPacket->data, m_outputPacket->size, m_scaledWith,
                                                          m_scaledHeight, m_outputFrame->width, m_outputFrame->height,
                                                          scale);
                                    }
                                } else {
                                    initalFramesToSkip--;
                                }
                                av_packet_unref(m_outputPacket);
                            }
                        } while (retRCP == AVERROR(EAGAIN));
                        av_frame_unref(m_captureFrame);
                    }
                } while (retRCF == AVERROR(EAGAIN));
                av_packet_unref(m_capturePacket);
                durationPkt.update();
            }
        }
    } while (m_capture && (retRDF == 0 || retRDF == AVERROR(EAGAIN)));
    {
        std::lock_guard<std::mutex> lock(m_mtx);
        m_mayBlock = false;
    }
    if (m_capture) {
        String err = "record: capturing interrupted: err = " + String(retRDF);
        if (gotFrames) {
            logln(err << ", restarting");
        } else {
            logError(err);
        }
    }
    logln("stopped capturing");
    return gotFrames;
}

}  // namespace e47
