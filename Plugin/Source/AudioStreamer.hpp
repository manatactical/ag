/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef AudioStreamer_hpp
#define AudioStreamer_hpp

#include <cstring>
#include <memory>
#include <vector>

#include "Client.hpp"
#include "Metrics.hpp"
#include "SpscQueue.hpp"

namespace e47 {

class AudioMidiBufferTest;

template <typename T>
class AudioStreamer : public Thread, public LogTagDelegate {
    friend class AudioMidiBufferTest;

  public:
    AudioStreamer(Client* clnt, StreamingSocket* sock)
        : Thread("AudioStreamer"),
          LogTagDelegate(clnt),
          m_client(clnt),
          m_socket(std::unique_ptr<StreamingSocket>(sock)),
          m_numBuffers(clnt->NUM_OF_BUFFERS),
          m_queueSize((size_t)m_numBuffers * 8),
          m_queueHighWaterMark((size_t)m_numBuffers * 7),
          m_writeQ(m_queueSize),
          m_readQ(m_queueSize),
          m_durationGlobal(TimeStatistic::getDuration("audio_stream")),
          m_durationLocal(TimeStatistic::getDuration(String("audio_stream.") + String(getTagId()), false, false)),
          m_readQMeter((size_t)(clnt->getSampleRate() / clnt->getSamplesPerBlock()) + 1),
          // below 2ms per block this would be 0, failing every direct read
          m_readTimeoutMs(jmax(1, (int)(clnt->getSamplesPerBlock() / clnt->getSampleRate() * 1000 - 1))) {
        traceScope();

        for (int i = 0; i < m_numBuffers; i++) {
            AudioMidiBuffer buf;
            buf.channelsRequested = clnt->getChannelsOut();
            buf.samplesRequested = clnt->getSamplesPerBlock();
            buf.audio.setSize(clnt->getChannelsIn(), clnt->getSamplesPerBlock());
            buf.audio.clear();
            buf.workingSamples = buf.audio.getNumSamples();
            m_readQ.push(std::move(buf));
        }
        m_readBuffer.audio.clear();
        m_pool.reserve(m_queueSize + 2);

        m_bytesOutMeter = Metrics::getStatistic<Meter>("NetBytesOut");
        m_bytesInMeter = Metrics::getStatistic<Meter>("NetBytesIn");
    }

    ~AudioStreamer() {
        traceScope();
        logln("audio streamer cleaning up");
        stop();
        waitForThreadAndLog(getLogTagSource(), this);
        logln("audio streamer cleanup done");
    }

    // Wakes both the streamer thread and an audio thread waiting for data
    void stop() {
        signalThreadShouldExit();
        notifyWrite();
        notifyRead();
        m_ioDataReady.signal();
    }

    bool isOk() {
        traceScope();
        if (!m_error) {
            return m_socket->isConnected();
        }
        return false;
    }

    const SizeMeter& getReadQueueMeter() const { return m_readQMeter; }
    int getReadTimeoutMs() const { return m_readTimeoutMs; }
    int getNumBuffers() const { return m_numBuffers; }
    uint64_t getReadErrors() const { return m_readErrors; }

    void run() {
        traceScope();
        bool isDouble = std::is_same<T, double>::value;
        logln("audio streamer ready, isDouble = " << (int)isDouble);
        while (!threadShouldExit() && !m_error && m_socket->isConnected()) {
            if (m_queueSize > 0) {
                while (m_writeQ.size() > 0) {
                    AudioMidiBuffer buf;
                    m_writeQ.pop(buf);
                    if (!buf.skip) {
                        m_durationLocal.reset();
                        m_durationGlobal.reset();
                        if (!sendInternal(m_ioSendMsg, buf)) {
                            logln("error: " << getInstanceString() << ": send failed");
                            setError();
                            return;
                        }
                        MessageHelper::Error err;
                        if (!readInternal(m_ioReadMsg, buf, &err)) {
                            logln("error: " << getInstanceString() << ": read failed: " << err.toString());
                            setError();
                            return;
                        }
                        // drop samples in case we had read error(s)
                        if (m_dropSamples > 0) {
                            int samples = m_dropSamples.exchange(0);
                            if (samples < buf.workingSamples) {
                                buf.consume(samples);
                            } else {
                                m_dropSamples += samples - buf.workingSamples;
                                buf.workingSamples = 0;
                            }
                        }
                        m_durationLocal.update();
                        m_durationGlobal.update();
                    } else {
                        // add silence
                        setSizeReuse(buf.audio, buf.channelsRequested, buf.samplesRequested);
                        buf.audio.clear();
                        buf.workingSamples = buf.samplesRequested;
                    }
                    if (buf.workingSamples > 0) {
                        m_readQ.push(std::move(buf));
                        notifyRead();
                    }
                }
                logWarnings();
                waitWrite();
            } else {
                logWarnings();
                if (waitRead()) {
                    MessageHelper::Error err;
                    if (!readInternal(m_ioReadMsg, m_readBuffer, &err)) {
                        logln("error: " << getInstanceString() << ": read failed: " << err.toString());
                        // a timeout too: the late reply would be taken for the next block
                        setError();
                    }
                    m_ioThreadBusy = false;
                    m_ioDataReady.signal();
                }
            }
        }
        // nobody serves a pending request anymore
        m_ioThreadBusy = false;
        m_ioDataReady.signal();
        m_durationLocal.clear();
        m_durationGlobal.clear();
        logln("audio streamer terminated");
    }

    // After a pause in the transfer, everything still in the pipeline is old audio. Audio thread only: read() replaces it
    // with silence, the sample count and with it the latency stays the same.
    void muteBuffered() {
        m_muteSamples = m_numBuffers * m_client->getSamplesPerBlock();
        // old notes must not start now, but a lost note-off would leave a note hanging
        MidiBuffer keep;
        for (auto ev : m_droppedMidi) {
            if (!ev.getMessage().isNoteOn()) {
                keep.addEvent(ev.data, ev.numBytes, 0);
            }
        }
        m_droppedMidi.swapWith(keep);
    }

    bool send(AudioBuffer<T>& buffer, MidiBuffer& midi, AudioPlayHead::PositionInfo& posInfo) {
        traceScope();

        if (m_error) {
            // the caller would output the unprocessed and undelayed input otherwise
            buffer.clear();
            midi.clear();
            return false;
        }

        traceln("  client: numBuffers=" << m_numBuffers << ", blockSize=" << m_client->getSamplesPerBlock()
                                        << ", fixed=" << (int)m_client->FIXED_OUTBOUND_BUFFER
                                        << ", isFx=" << (int)m_client->isFx());
        traceln("  queues: r.size=" << m_readQ.size() << ", w.size=" << m_writeQ.size());
        traceln("  buffer (in): channels=" << buffer.getNumChannels() << ", samples=" << buffer.getNumSamples());

        TimeTrace::addTracePoint("as_prep");

        if (m_numBuffers > 0) {
            if ((m_client->isLive() && m_writeQ.size() > (size_t)m_numBuffers) ||
                m_writeQ.size() > m_queueHighWaterMark) {
                m_warnDropped++;
                m_readErrors++;
                keepDroppedMidi(midi);
                // add a skip reqord to the queue
                AudioMidiBuffer buf;
                buf.skip = true;
                buf.channelsRequested = buffer.getNumChannels();
                buf.samplesRequested = buffer.getNumSamples();
                m_writeQ.push(std::move(buf));
                notifyWrite();
                TimeTrace::addTracePoint("as_skip");
                return true;
            }

            addDroppedMidi(m_writeBuffer);

            if (m_client->isFx()) {
                m_writeBuffer.copyFrom(buffer, midi);
            } else {
                m_writeBuffer.copyFrom({}, midi, 0, buffer.getNumSamples());
            }

            TimeTrace::addTracePoint("as_copy_to_wbuf");

            m_writeBuffer.updatePosition(posInfo);

            TimeTrace::addTracePoint("as_upd_pos");

            traceln("  buffer (write, after copy): working samples=" << m_writeBuffer.workingSamples);

            if (!m_client->FIXED_OUTBOUND_BUFFER || m_writeBuffer.workingSamples >= m_client->getSamplesPerBlock()) {
                int samples = m_writeBuffer.workingSamples;
                if (m_client->FIXED_OUTBOUND_BUFFER) {
                    samples = m_client->getSamplesPerBlock();
                }

                auto buf = takeBuffer();
                buf.posInfo = m_writeBuffer.posInfo;
                buf.copyFromAndConsume(m_writeBuffer, samples);

                TimeTrace::addTracePoint("as_copy_from_wbuf");

                if (!m_client->isFx()) {
                    buf.channelsRequested = buffer.getNumChannels();
                    buf.samplesRequested = samples;
                }

                traceln("  buffer (out): ch req=" << buf.channelsRequested << ", smpls req=" << buf.samplesRequested
                                                  << ", smpls out=" << buf.audio.getNumSamples() << ",");
                traceln("    midi.events=" << buf.midi.getNumEvents());
                traceln("  buffer (write, after send): working samples=" << m_writeBuffer.workingSamples);

                m_writeQ.push(std::move(buf));

                TimeTrace::addTracePoint("as_push");

                notifyWrite();

                TimeTrace::addTracePoint("as_notify");
            }
        } else {
            if (m_client->isLive() && m_ioThreadBusy) {
                m_warnDropped++;
                m_readErrors++;
                keepDroppedMidi(midi);
                buffer.clear();
                return false;
            }

            // the host went offline while the IO thread still waits for a late block, the socket is in use until then
            while (m_ioThreadBusy && !m_error && isThreadRunning() && !threadShouldExit()) {
                waitForIoThread();
            }
            if (m_error || threadShouldExit()) {
                buffer.clear();
                midi.clear();
                return false;
            }

            auto& buf = m_directBuffer;
            buf.reset();
            buf.posInfo = posInfo;
            addDroppedMidi(buf);

            if (m_client->isFx()) {
                buf.copyFrom(buffer, midi);
            } else {
                buf.channelsRequested = buffer.getNumChannels();
                buf.samplesRequested = buffer.getNumSamples();
                buf.copyFrom({}, midi, 0, buffer.getNumSamples());
            }

            TimeTrace::addTracePoint("as_copy");

            m_durationLocal.reset();
            m_durationGlobal.reset();

            if (!sendInternal(m_sendMsg, buf)) {
                logln("error: " << getInstanceString() << ": send failed");
                setError();
                buffer.clear();
                return false;
            }

            TimeTrace::addTracePoint("as_send");
        }

        return true;
    }

    void read(AudioBuffer<T>& buffer, MidiBuffer& midi) {
        traceScope();

        midi.clear();

        if (m_error) {
            buffer.clear();
            return;
        }

        traceln("  client: num buffers=" << m_numBuffers);
        traceln("  queues: r.size=" << m_readQ.size() << ", w.size=" << m_writeQ.size());

        AudioMidiBuffer buf;

        if (m_numBuffers > 0) {
            int mute = jmin(m_muteSamples, buffer.getNumSamples());
            m_muteSamples -= mute;

            if (m_readBuffer.workingSamples < buffer.getNumSamples()) {
                traceln("  buffer (read): working samples=" << m_readBuffer.workingSamples << ",");
                traceln("    channels=" << m_readBuffer.audio.getNumChannels()
                                        << ", samples=" << m_readBuffer.audio.getNumSamples());
            }

            TimeTrace::startGroup();

            while (m_readBuffer.workingSamples < buffer.getNumSamples()) {
                traceln("  waiting for data...");
                if (!waitRead()) {
                    m_dropSamples += buffer.getNumSamples();
                    m_readErrors++;
                    m_warnDropped++;
                    TimeTrace::finishGroup("as_wait_read_failed");
                    buffer.clear();
                    return;
                }

                TimeTrace::addTracePoint("as_wait_read");

                if (m_readQ.pop(buf)) {
                    TimeTrace::addTracePoint("as_pop");

                    traceln("  pop buffer: channels=" << buf.audio.getNumChannels() << ", samples="
                                                      << buf.audio.getNumSamples() << ", skip=" << (int)buf.skip);

                    m_readBuffer.copyFrom(buf);
                    recycleBuffer(std::move(buf));

                    TimeTrace::addTracePoint("as_copy_to_rbuf");
                } else {
                    m_warnDropped++;
                    buffer.clear();
                    return;
                }
            }

            TimeTrace::finishGroup("as_get_buffer");

            traceln("  buffer (read, after pop): working samples=" << m_readBuffer.workingSamples << ",");
            traceln("    channels=" << m_readBuffer.audio.getNumChannels()
                                    << ", samples=" << m_readBuffer.audio.getNumSamples());

            int maxCh = jmin(buffer.getNumChannels(), m_readBuffer.audio.getNumChannels());

            // clear channels of the target buffer, that we have no data for in the src buffer
            for (int chan = maxCh; chan < buffer.getNumChannels(); chan++) {
                traceln("  clearing channel " << chan << "...");
                buffer.clear(chan, 0, buffer.getNumSamples());
            }

            m_readBuffer.copyToAndConsume(buffer, midi, maxCh, buffer.getNumSamples());

            if (mute > 0) {
                buffer.clear(0, mute);
                midi.clear(0, mute);
            }

            traceln("  buffer (read, after consume): working samples=" << m_readBuffer.workingSamples << ",");
            traceln("    channels=" << m_readBuffer.audio.getNumChannels()
                                    << ", samples=" << m_readBuffer.audio.getNumSamples());

            TimeTrace::addTracePoint("as_consume");

            traceln("  consumed " << buffer.getNumSamples() << " samples");
        } else {
            bool live = m_client->isLive();

            if (live && m_ioThreadBusy) {
                traceln("io thread busy");
                m_readErrors++;
                buffer.clear();
                TimeTrace::addTracePoint("as_io_busy");
                return;
            }

            m_readBuffer.channelsRequested = buffer.getNumChannels();
            m_readBuffer.samplesRequested = buffer.getNumSamples();
            setSizeReuse(m_readBuffer.audio, buffer.getNumChannels(), buffer.getNumSamples());
            m_readBuffer.midi.clear();

            if (live) {
                // set here and not by the IO thread, it may not run before the next block
                m_ioThreadBusy = true;
                notifyRead();
                if (!waitForIoThread()) {
                    m_warnDropped++;
                    m_readErrors++;
                    buffer.clear();
                    TimeTrace::addTracePoint("as_io_timeout");
                    return;
                }
                if (m_error || threadShouldExit()) {
                    buffer.clear();
                    return;
                }
            } else {
                MessageHelper::Error err;
                if (!readInternal(m_readMsg, m_readBuffer, &err)) {
                    logln("error: " << getInstanceString() << ": read failed: " << err.toString());
                    setError();
                    buffer.clear();
                    return;
                }
            }

            TimeTrace::addTracePoint("as_read");

            m_durationLocal.update();
            m_durationGlobal.update();
            m_readBuffer.copyToAndConsume(buffer, midi, buffer.getNumChannels(), buffer.getNumSamples());

            TimeTrace::addTracePoint("as_consume");
        }
    }

  private:
    struct AudioMidiBuffer {
        int channelsRequested = -1;
        int samplesRequested = -1;
        int workingSamples = 0;
        AudioBuffer<T> audio;
        MidiBuffer midi;
        AudioPlayHead::PositionInfo posInfo;
        bool needsPositionUpdate = true;
        bool skip = false;

        // shared, a tag per buffer would cost a String per temporary
        static inline LogTag tag = LogTag("audiomidibuffer");
        // reused by shiftAndResize
        MidiBuffer midiTmp;

        // Back to empty while keeping the allocations, for buffers that go round again
        void reset() {
            channelsRequested = -1;
            samplesRequested = -1;
            workingSamples = 0;
            midi.clear();
            needsPositionUpdate = true;
            skip = false;
            // 0 channels like a new buffer: a midi only message must not announce channels
            setSizeReuse(audio, 0, 0);
        }

        // Without content to keep the existing allocation is reused, setSize would copy into a new one
        void growAudio(int numChannels, int numSamples) {
            if (workingSamples > 0) {
                audio.setSize(numChannels, numSamples, true, true);
            } else {
                setSizeReuse(audio, numChannels, numSamples);
            }
        }

        void copyFrom(const AudioMidiBuffer& src, int numChannels = -1, int numSamples = -1) {
            copyFrom(src.audio, src.midi, numChannels, numSamples == -1 ? src.workingSamples : numSamples);
        }

        void copyFrom(const AudioBuffer<T>& srcBuffer, const MidiBuffer& srcMidi, int numChannels = -1,
                      int numSamples = -1) {
            setLogTagByRef(tag);
            traceScope();

            if (numChannels == -1) {
                numChannels = srcBuffer.getNumChannels();
            }
            if (numSamples == -1) {
                numSamples = srcBuffer.getNumSamples();
            }

            traceln("  params: channels=" << numChannels << ", samples=" << numSamples);
            traceln("    src: channels=" << srcBuffer.getNumChannels() << ", samples=" << srcBuffer.getNumSamples());
            traceln("    midi: events=" << srcMidi.getNumEvents());
            traceln("    this: working smpls=" << workingSamples << ", ch req=" << channelsRequested
                                               << ", smpls req=" << samplesRequested << ",");
            traceln("    audio.ch=" << audio.getNumChannels() << ", audio.smpls=" << audio.getNumSamples()
                                    << ", midi.events=" << midi.getNumEvents());

            if (numChannels > 0 && numSamples > 0 && srcBuffer.getNumChannels() > 0 && srcBuffer.getNumSamples() > 0) {
                if ((audio.getNumSamples() - workingSamples) < numSamples || audio.getNumChannels() < numChannels) {
                    growAudio(numChannels, workingSamples + numSamples);
                }
                for (int chan = 0; chan < numChannels; chan++) {
                    audio.copyFrom(chan, workingSamples, srcBuffer, chan, 0, numSamples);
                }
                // left over from before, the allocation is never reduced
                for (int chan = numChannels; chan < audio.getNumChannels(); chan++) {
                    audio.clear(chan, workingSamples, numSamples);
                }
            }

            midi.addEvents(srcMidi, 0, numSamples, workingSamples);
            workingSamples += numSamples;
        }

        void copyFromAndConsume(AudioMidiBuffer& src, int numSamples = -1) {
            setLogTagByRef(tag);
            traceScope();
            if (numSamples == -1) {
                numSamples = src.workingSamples;
            }
            moveOrCopyFrom(src.audio, src.midi, numSamples);
            src.consume(numSamples);
        }

        void moveOrCopyFrom(AudioBuffer<T>& srcBuffer, MidiBuffer& srcMidi, int numSamples) {
            setLogTagByRef(tag);
            traceScope();

            traceln("  params: samples=" << numSamples);
            traceln("    src: channels=" << srcBuffer.getNumChannels() << ", samples=" << srcBuffer.getNumSamples());
            traceln("    midi: events=" << srcMidi.getNumEvents());
            traceln("    this: working smpls=" << workingSamples << ", ch req=" << channelsRequested
                                               << ", smpls req=" << samplesRequested << ",");
            traceln("    audio.ch=" << audio.getNumChannels() << ", audio.smpls=" << audio.getNumSamples()
                                    << ", midi.events=" << midi.getNumEvents());

            if (srcBuffer.getNumChannels() > 0 && srcBuffer.getNumSamples() > 0) {
                if (numSamples == srcBuffer.getNumSamples()) {
                    traceln("  swapping audio buffer");
                    // swap so that the source keeps an allocation for its next fill
                    std::swap(audio, srcBuffer);
                } else {
                    if ((audio.getNumSamples() - workingSamples) < numSamples ||
                        audio.getNumChannels() < srcBuffer.getNumChannels()) {
                        growAudio(srcBuffer.getNumChannels(), workingSamples + numSamples);
                    }
                    for (int chan = 0; chan < srcBuffer.getNumChannels(); chan++) {
                        traceln("  copying channel " << chan);
                        audio.copyFrom(chan, workingSamples, srcBuffer, chan, 0, numSamples);
                    }
                }
            }
            midi.addEvents(srcMidi, 0, numSamples, workingSamples);
            workingSamples += numSamples;
        }

        void copyToAndConsume(AudioBuffer<T>& dstBuffer, MidiBuffer& dstMidi, int numChannels, int numSamples) {
            setLogTagByRef(tag);
            traceScope();

            numChannels = jmin(audio.getNumChannels(), numChannels);

            traceln("  params: ch=" << numChannels << ", smpls=" << numSamples);
            traceln("    audio.ch=" << audio.getNumChannels() << ", audio.smpls=" << audio.getNumSamples()
                                    << ", midi.events=" << midi.getNumEvents());

            if (numChannels > 0 && numSamples > 0 && audio.getNumChannels() > 0 && audio.getNumSamples() > 0) {
                if (dstBuffer.getNumSamples() < numSamples || dstBuffer.getNumChannels() < numChannels) {
                    dstBuffer.setSize(numChannels, numSamples, true, true);
                }
                for (int chan = 0; chan < numChannels; chan++) {
                    dstBuffer.copyFrom(chan, 0, audio, chan, 0, numSamples);
                }
            }
            dstMidi.addEvents(midi, 0, numSamples, 0);
            if (workingSamples > 0) {
                consume(numSamples);
            }
        }

        void updatePosition(const AudioPlayHead::PositionInfo& pos) {
            if (needsPositionUpdate) {
                posInfo = pos;
                needsPositionUpdate = false;
            }
        }

        void consume(int samples) {
            setLogTagByRef(tag);
            traceScope();

            traceln("  params: samples=" << samples);
            traceln("  this: working smpls=" << workingSamples << ", ch req=" << channelsRequested
                                             << ", smpls req=" << samplesRequested << ",");
            traceln("    audio.ch=" << audio.getNumChannels() << ", audio.smpls=" << audio.getNumSamples()
                                    << ", midi.events=" << midi.getNumEvents());

            workingSamples -= samples;
            shiftAndResize(samples);

            needsPositionUpdate = true;
        }

        void shiftAndResize(int samples) {
            if (workingSamples > 0) {
                if (audio.getNumSamples() >= samples + workingSamples) {
                    for (int chan = 0; chan < audio.getNumChannels(); chan++) {
                        auto* data = audio.getWritePointer(chan);
                        std::memmove(data, data + samples, (size_t)workingSamples * sizeof(T));
                    }
                }
                if (midi.getNumEvents() > 0) {
                    midiTmp.clear();
                    // events before the shift point are dropped
                    midiTmp.addEvents(midi, samples, -1, -samples);
                    midi.swapWith(midiTmp);
                }
            } else {
                midi.clear();
            }
            // audio keeps its size: growing a shrunk buffer while it has content allocates
        }
    };

    Client* m_client;
    std::unique_ptr<StreamingSocket> m_socket;
    // the setting can change at any time, this stream keeps the value it was prefilled with
    const int m_numBuffers;
    int m_muteSamples = 0;
    bool m_readRequested = false;  // guarded by m_readMtx
    size_t m_queueSize, m_queueHighWaterMark;
    SpscQueue<AudioMidiBuffer> m_writeQ, m_readQ;
    std::mutex m_writeMtx, m_readMtx, m_sockMtx;
    std::condition_variable m_writeCv, m_readCv;
    TimeStatistic::Duration m_durationGlobal, m_durationLocal;
    std::shared_ptr<Meter> m_bytesOutMeter, m_bytesInMeter;
    SizeMeter m_readQMeter;
    const int m_readTimeoutMs;
    std::atomic_int m_dropSamples{0};
    std::atomic_uint64_t m_readErrors{0};
    std::atomic_int m_warnDropped{0}, m_warnQueueLow{0}, m_warnQueueEmpty{0};
    uint32 m_lastWarningLog = 0;

    std::atomic_bool m_ioThreadBusy{false};
    WaitableEvent m_ioDataReady;

    AudioMidiBuffer m_readBuffer, m_writeBuffer;

    // Thread ownership. Audio thread (send/read): m_writeBuffer, m_readBuffer (queued), m_pool, m_directBuffer, pushes
    // m_writeQ, pops m_readQ, uses m_sendMsg/m_readMsg for direct (non queued) io. Send thread (run): pops m_writeQ,
    // pushes m_readQ, in non queued mode reads into m_readBuffer; uses m_ioSendMsg/m_ioReadMsg.
    // run() has its own pair, it can overlap briefly with direct calls from the audio thread
    AudioMessage m_sendMsg{m_client}, m_readMsg{m_client};
    AudioMessage m_ioSendMsg{m_client}, m_ioReadMsg{m_client};
    std::vector<AudioMidiBuffer> m_pool;
    AudioMidiBuffer m_directBuffer;

    std::atomic_bool m_error{false};

    // MIDI of dropped blocks, sent with the next one. Audio thread only. The limit keeps a message far below
    // AudioMessage::MAX_MIDI_EVENTS.
    static constexpr int MAX_DROPPED_MIDI_BYTES = 64 * 1024;
    MidiBuffer m_droppedMidi;

    void keepDroppedMidi(const MidiBuffer& midi) {
        for (auto ev : midi) {
            if (m_droppedMidi.data.size() < MAX_DROPPED_MIDI_BYTES) {
                m_droppedMidi.addEvent(ev.data, ev.numBytes, 0);
            }
        }
    }

    // has to run before the events of the new block are added, to keep the order
    void addDroppedMidi(AudioMidiBuffer& buf) {
        buf.midi.addEvents(m_droppedMidi, 0, -1, buf.workingSamples);
        m_droppedMidi.clear();
    }

    void setError() {
        traceScope();
        m_sockMtx.lock();
        m_socket->close();
        m_sockMtx.unlock();
        m_error = true;
        m_client->setError();
        if (m_queueSize > 0) {
            notifyRead();
            notifyWrite();
        }
    }

    String getInstanceString() const {
        traceScope();
        String ret = "instance (";
        ret << m_client->getLoadedPluginsString() << ")";
        return ret;
    }

    void logWarnings() {
        auto now = Time::getMillisecondCounter();
        if (now - m_lastWarningLog < 1000) {
            return;
        }
        int dropped = m_warnDropped.exchange(0);
        int low = m_warnQueueLow.exchange(0);
        int empty = m_warnQueueEmpty.exchange(0);
        if (dropped + low + empty == 0) {
            return;
        }
        m_lastWarningLog = now;
        logln("warning: " << getInstanceString() << ": dropped blocks: " << dropped
                          << ", input buffer below 50%: " << low << ", read queue empty: " << empty
                          << (empty > 0 ? " (try to increase the buffer)" : ""));
    }

    void notifyWrite() {
        traceScope();
        std::lock_guard<std::mutex> lock(m_writeMtx);
        m_writeCv.notify_one();
    }

    bool waitWrite() {
        traceScope();
        if (m_error || threadShouldExit()) {
            return false;
        }
        if (m_writeQ.size() == 0) {
            std::unique_lock<std::mutex> lock(m_writeMtx);
            return m_writeCv.wait_for(lock, std::chrono::seconds(1),
                                      [this] { return m_writeQ.size() > 0 || threadShouldExit(); });
        }
        return true;
    }

    void notifyRead() {
        traceScope();
        if (m_queueSize == 0) {
            m_ioDataReady.reset();
        }
        std::lock_guard<std::mutex> lock(m_readMtx);
        m_readRequested = true;
        m_readCv.notify_one();
    }

    bool waitForIoThread() {
        auto until = Time::getMillisecondCounterHiRes() + m_readTimeoutMs;
        int remaining = m_readTimeoutMs;
        while (m_ioDataReady.wait(remaining)) {
            // the signal of an earlier, timed out block can arrive after the reset in notifyRead()
            if (!m_ioThreadBusy) {
                return true;
            }
            remaining = jmax(0, (int)(until - Time::getMillisecondCounterHiRes()));
        }
        return false;
    }

    bool waitRead() {
        traceScope();
        if (m_queueSize > 0) {
            m_readQMeter.update(m_readQ.size());
            if (m_numBuffers > 1 && m_readQ.size() < (size_t)(m_numBuffers / 2) &&
                m_readQ.size() > 0) {
                m_warnQueueLow++;
            } else if (m_readQ.size() == 0) {
                if (m_numBuffers > 1) {
                    m_warnQueueEmpty++;
                }
                if (!m_error && !threadShouldExit()) {
                    // offline longer than the socket timeout in readInternal(), so that one is reported
                    int timeout = m_client->NON_REALTIME ? 11000 : m_client->LIVE_MODE ? m_readTimeoutMs : 1000;
                    std::unique_lock<std::mutex> lock(m_readMtx);
                    return m_readCv.wait_for(lock, std::chrono::milliseconds(timeout),
                                             [this] { return m_readQ.size() > 0 || m_error || threadShouldExit(); });
                }
            }
        } else {
            if (!m_error && !threadShouldExit()) {
                std::unique_lock<std::mutex> lock(m_readMtx);
                // a flag, as the request can arrive before we get here
                m_readCv.wait_for(lock, std::chrono::milliseconds(100),
                                  [this] { return m_readRequested || threadShouldExit(); });
                return std::exchange(m_readRequested, false) && !threadShouldExit();
            }
        }
        return true;
    }

    // A moved AudioBuffer keeps its channel list in a 32 entry inline array. setSize with avoidReallocating does not
    // re-point it, so only use it when the list cannot overflow that array.
    // shortcut: buffers with 32+ channels reallocate per block again after a move, keep the channel count in pooled
    // buffers to avoid it
    static void setSizeReuse(AudioBuffer<T>& b, int channels, int samples, bool keepContent = false) {
        b.setSize(channels, samples, keepContent, false, channels < 32 || b.getNumChannels() >= 32);
    }

    AudioMidiBuffer takeBuffer() {
        if (m_pool.empty()) {
            return {};
        }
        auto buf = std::move(m_pool.back());
        m_pool.pop_back();
        buf.reset();
        return buf;
    }

    // Keeps the allocations of a consumed buffer for the next send, the pool is full when it holds all buffers in flight
    void recycleBuffer(AudioMidiBuffer&& buf) {
        if (m_pool.size() < m_pool.capacity()) {
            m_pool.push_back(std::move(buf));
        }
    }

    bool sendInternal(AudioMessage& msg, AudioMidiBuffer& buffer) {
        traceScope();
        return msg.sendToServer(m_socket.get(), buffer.audio, buffer.midi, buffer.posInfo, buffer.channelsRequested,
                                buffer.samplesRequested, nullptr, *m_bytesOutMeter);
    }

    bool readInternal(AudioMessage& msg, AudioMidiBuffer& buffer, MessageHelper::Error* e) {
        traceScope();
        if (buffer.audio.getNumChannels() < buffer.channelsRequested ||
            buffer.audio.getNumSamples() < buffer.samplesRequested) {
            setSizeReuse(buffer.audio, buffer.channelsRequested, buffer.samplesRequested);
        }
        // offline there is no deadline and a slow plugin must not cost a block
        bool success = msg.readFromServer(m_socket.get(), buffer.audio, buffer.midi, e, *m_bytesInMeter,
                                          m_client->NON_REALTIME ? 10000 : 1000);
        if (success) {
            buffer.workingSamples = buffer.audio.getNumSamples();
            m_client->setLatency(msg.getLatencySamples());
        }
        return success;
    }
};

}  // namespace e47

#endif /* AudioStreamer_hpp */
