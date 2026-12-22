/*
 * Copyright (c) 2022 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _AUDIOMESSAGETEST_HPP_
#define _AUDIOMESSAGETEST_HPP_

#include <JuceHeader.h>

#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include "Utils.hpp"
#include "Defaults.hpp"
#include "Message.hpp"

namespace e47 {

class AudioMessageTest : public UnitTest {
  public:
    AudioMessageTest() : UnitTest("AudioMessage") {}

    // connected pair: a is the "client" side, b the accepted "server" side
    bool connectPair(StreamingSocket& listener, StreamingSocket& a, std::unique_ptr<StreamingSocket>& b) {
        File path = Defaults::getSocketPath(Defaults::SERVER_SOCK, {{"id", "998"}}, true);
        setNonBlocking(listener.getRawSocketHandle());
        if (!listener.createListener(path) || !a.connect(path, 1000)) {
            return false;
        }
        b.reset(accept(&listener, 2000));
        return b != nullptr;
    }

    static AudioBuffer<float>& getBuf(AudioBuffer<float>& f, AudioBuffer<double>&, float*) { return f; }
    static AudioBuffer<double>& getBuf(AudioBuffer<float>&, AudioBuffer<double>& d, double*) { return d; }

    template <typename T>
    void roundTrip(StreamingSocket& a, StreamingSocket& b, int channels, int samples, bool withMidi) {
        LogTag tag("test");
        AudioMessage tx(&tag), rx(&tag);
        Meter bytes;
        MessageHelper::Error e;

        AudioBuffer<T> in(channels, samples);
        for (int c = 0; c < channels; c++) {
            for (int s = 0; s < samples; s++) {
                in.setSample(c, s, (T)(c * 1000 + s) + (T)0.25);
            }
        }
        MidiBuffer midiIn;
        if (withMidi) {
            midiIn.addEvent(MidiMessage::noteOn(1, 60, (uint8)100), 0);
            midiIn.addEvent(MidiMessage::controllerEvent(2, 7, 99), jmax(0, samples - 1));
        }
        AudioPlayHead::PositionInfo pos;
        pos.setBpm(123.5);
        pos.setIsPlaying(true);

        // request, twice to cover buffer reuse
        for (int run = 0; run < 2; run++) {
            expect(tx.sendToServer(&a, in, midiIn, pos, -1, -1, &e, bytes), "send request");
            AudioBuffer<float> outF;
            AudioBuffer<double> outD;
            MidiBuffer midiOut;
            AudioPlayHead::PositionInfo posOut;
            Uuid traceId;
            expect(rx.readFromClient(&b, outF, outD, midiOut, posOut, &e, bytes, traceId), "read request");
            auto& out = getBuf(outF, outD, (T*)nullptr);
            expect(rx.isDouble() == std::is_same<T, double>::value);
            expectEquals(out.getNumChannels(), channels);
            expectEquals(out.getNumSamples(), samples);
            for (int c = 0; c < channels; c++) {
                expect(std::memcmp(in.getReadPointer(c), out.getReadPointer(c), (size_t)samples * sizeof(T)) == 0,
                       "request audio");
            }
            expectEquals(midiOut.getNumEvents(), midiIn.getNumEvents());
            compareMidi(midiIn, midiOut);
            expect(posOut.getBpm() == pos.getBpm() && posOut.getIsPlaying() == pos.getIsPlaying(), "pos info");

            // reply
            expect(rx.sendToClient(&b, out, midiOut, 17, channels, &e, bytes), "send reply");
            AudioBuffer<T> back;
            back.setSize(channels, samples);
            MidiBuffer midiBack;
            expect(tx.readFromServer(&a, back, midiBack, &e, bytes), "read reply");
            expectEquals(tx.getLatencySamples(), 17);
            for (int c = 0; c < channels; c++) {
                expect(std::memcmp(in.getReadPointer(c), back.getReadPointer(c), (size_t)samples * sizeof(T)) == 0,
                       "reply audio");
            }
            compareMidi(midiIn, midiBack);
        }
    }

    void compareMidi(const MidiBuffer& x, const MidiBuffer& y) {
        auto ix = x.begin();
        auto iy = y.begin();
        for (; ix != x.end() && iy != y.end(); ++ix, ++iy) {
            auto mx = *ix, my = *iy;
            expectEquals(mx.samplePosition, my.samplePosition);
            expectEquals(mx.numBytes, my.numBytes);
            expect(std::memcmp(mx.data, my.data, (size_t)mx.numBytes) == 0, "midi data");
        }
    }

    // Bytes are appended by hand, the expected frames are not produced by the code under test.
    struct Bytes {
        std::vector<char> v;
        template <typename X>
        void add(const X& x) {
            v.insert(v.end(), (const char*)&x, (const char*)&x + sizeof(X));
        }
    };

    // request: RequestHeader | channels of T | MidiHeader + data per event | PositionInfo
    template <typename T>
    std::vector<char> checkRequest(StreamingSocket& a, StreamingSocket& b, bool withMidi) {
        LogTag tag("test");
        AudioMessage tx(&tag);
        Meter bytes;
        MessageHelper::Error e;
        AudioBuffer<T> in(2, 3);
        for (int c = 0; c < 2; c++) {
            for (int s = 0; s < 3; s++) {
                in.setSample(c, s, (T)(c * 10 + s));
            }
        }
        auto m = MidiMessage::noteOn(1, 64, (uint8)90);
        MidiBuffer midiIn;
        if (withMidi) {
            midiIn.addEvent(m, 2);
        }
        AudioPlayHead::PositionInfo pos;
        pos.setBpm(100.0);
        expect(tx.sendToServer(&a, in, midiIn, pos, 4, 5, &e, bytes), "send");

        Bytes ex;
        AudioMessage::RequestHeader hdr;
        std::memset(&hdr, 0, sizeof(hdr));
        hdr.channels = 2;
        hdr.samples = 3;
        hdr.channelsRequested = 4;
        hdr.samplesRequested = 5;
        hdr.numMidiEvents = withMidi ? 1 : 0;
        hdr.isDouble = std::is_same<T, double>::value;
        hdr.traceId = TimeTrace::getTraceId();
        ex.add(hdr);
        for (int c = 0; c < 2; c++) {
            for (int s = 0; s < 3; s++) {
                ex.add((T)(c * 10 + s));
            }
        }
        if (withMidi) {
            ex.add(2);
            ex.add(m.getRawDataSize());
            ex.v.insert(ex.v.end(), (const char*)m.getRawData(), (const char*)m.getRawData() + m.getRawDataSize());
        }
        ex.add(pos);

        std::vector<char> got(ex.v.size());
        expect(b.read(got.data(), (int)got.size(), true) == (int)got.size(), "raw read");
        auto* gh = reinterpret_cast<AudioMessage::RequestHeader*>(got.data());
        expectEquals(gh->channels, 2);
        expectEquals(gh->samples, 3);
        expectEquals(gh->channelsRequested, 4);
        expectEquals(gh->samplesRequested, 5);
        expectEquals(gh->numMidiEvents, hdr.numMidiEvents);
        expect(gh->isDouble == hdr.isDouble);
        expect(gh->traceId == hdr.traceId);
        // the header has padding that is not defined, everything after it is
        expect(std::memcmp(got.data() + sizeof(hdr), ex.v.data() + sizeof(hdr), ex.v.size() - sizeof(hdr)) == 0,
               "wire layout after the header");
        expect(b.waitUntilReady(true, 50) == 0, "extra bytes on the wire");
        return got;
    }

    // reply: ResponseHeader (four ints) | channels of float | MidiHeader + data per event
    void checkReply(StreamingSocket& a, StreamingSocket& b) {
        LogTag tag("test");
        AudioMessage tx(&tag);
        Meter bytes;
        MessageHelper::Error e;
        AudioBuffer<float> out(3, 4);
        out.clear();
        for (int c = 0; c < 3; c++) {
            for (int s = 0; s < 4; s++) {
                out.setSample(c, s, (float)(c * 10 + s));
            }
        }
        auto m = MidiMessage::noteOff(1, 64);
        MidiBuffer midi;
        midi.addEvent(m, 1);
        // only two of the three channels go out
        expect(tx.sendToClient(&a, out, midi, 9, 2, &e, bytes), "send reply");

        Bytes ex;
        for (int v : {2, 4, 1, 9}) {
            ex.add(v);
        }
        for (int c = 0; c < 2; c++) {
            for (int s = 0; s < 4; s++) {
                ex.add((float)(c * 10 + s));
            }
        }
        ex.add(1);
        ex.add(m.getRawDataSize());
        ex.v.insert(ex.v.end(), (const char*)m.getRawData(), (const char*)m.getRawData() + m.getRawDataSize());

        std::vector<char> got(ex.v.size());
        expect(b.read(got.data(), (int)got.size(), true) == (int)got.size(), "raw read");
        expect(got == ex.v, "reply layout");
        expect(b.waitUntilReady(true, 50) == 0, "extra bytes on the wire");
    }

    // target buffer smaller than the header: surplus channels and samples are discarded, the next message stays in sync
    void checkSmallTarget(StreamingSocket& a, StreamingSocket& b) {
        LogTag tag("test");
        AudioMessage rx(&tag);
        Meter bytes;
        MessageHelper::Error e;
        Bytes w;
        for (int v : {3, 5, 1, 7}) {
            w.add(v);
        }
        for (int c = 0; c < 3; c++) {
            for (int s = 0; s < 5; s++) {
                w.add((float)(c * 10 + s));
            }
        }
        auto m = MidiMessage::noteOn(1, 60, (uint8)50);
        w.add(4);
        w.add(m.getRawDataSize());
        w.v.insert(w.v.end(), (const char*)m.getRawData(), (const char*)m.getRawData() + m.getRawDataSize());
        // next message: 1 channel, 2 samples, no midi
        for (int v : {1, 2, 0, 8}) {
            w.add(v);
        }
        w.add(100.f);
        w.add(101.f);
        expect(a.write(w.v.data(), (int)w.v.size()) == (int)w.v.size());

        AudioBuffer<float> small(2, 3);
        MidiBuffer midi;
        expect(rx.readFromServer(&b, small, midi, &e, bytes), "read into small buffer");
        expectEquals(rx.getLatencySamples(), 7);
        for (int c = 0; c < 2; c++) {
            for (int s = 0; s < 3; s++) {
                expectEquals(small.getSample(c, s), (float)(c * 10 + s));
            }
        }
        expectEquals(midi.getNumEvents(), 1);
        expectEquals((*midi.begin()).samplePosition, 4);

        AudioBuffer<float> next(1, 2);
        expect(rx.readFromServer(&b, next, midi, &e, bytes), "read next message");
        expectEquals(rx.getLatencySamples(), 8);
        expectEquals(next.getSample(0, 0), 100.f);
        expectEquals(next.getSample(0, 1), 101.f);
        expectEquals(midi.getNumEvents(), 0);
    }

    // instruments send no audio, the block length is only in samplesRequested
    void checkMidiOnly(StreamingSocket& a, StreamingSocket& b) {
        LogTag tag("test");
        AudioMessage tx(&tag), rx(&tag);
        Meter bytes;
        MessageHelper::Error e;
        AudioBuffer<float> in, outF;
        AudioBuffer<double> outD;
        MidiBuffer midiIn, midiOut;
        midiIn.addEvent(MidiMessage::noteOn(1, 60, (uint8)100), 0);
        midiIn.addEvent(MidiMessage::noteOff(1, 60), 63);
        AudioPlayHead::PositionInfo pos, posOut;
        Uuid traceId;
        expect(tx.sendToServer(&a, in, midiIn, pos, 2, 64, &e, bytes), "send");
        expect(rx.readFromClient(&b, outF, outD, midiOut, posOut, &e, bytes, traceId), "read");
        expectEquals(outF.getNumSamples(), 64);
        expectEquals(midiOut.getNumEvents(), 2);
        compareMidi(midiIn, midiOut);

        // no channel data from the client: the buffer must not keep the last block
        FloatVectorOperations::fill(outF.getWritePointer(1), 1.0f, 64);

        // outside of the block
        midiIn.clear();
        midiIn.addEvent(MidiMessage::noteOn(1, 60, (uint8)100), 64);
        expect(tx.sendToServer(&a, in, midiIn, pos, 2, 64, &e, bytes), "send");
        expect(rx.readFromClient(&b, outF, outD, midiOut, posOut, &e, bytes, traceId), "read");
        expectEquals(midiOut.getNumEvents(), 0);
        expectEquals(outF.getMagnitude(0, 64), 0.0f);
    }

    void checkStringPayloads() {
        for (auto& s : {String(), String("abc"), String::fromUTF8("Fl\xc3\xb6te \xe2\x82\xac \xf0\x9f\x8e\xb9")}) {
            StringPayload p(0);
            p.setString(s);
            expect(p.isValid());
            expectEquals(p.getString(), s);

            Result r;
            r.setResult(1, s);
            expect(r.isValid());
            expectEquals(r.getString(), s);
        }
    }

    // a request delivered in two partial writes
    void checkPartialWrites(StreamingSocket& a, StreamingSocket& b, const std::vector<char>& frame) {
        LogTag tag("test");
        AudioMessage rx(&tag);
        Meter bytes;
        MessageHelper::Error e;
        AudioBuffer<float> outF;
        AudioBuffer<double> outD;
        MidiBuffer midiOut;
        AudioPlayHead::PositionInfo posOut;
        Uuid traceId;
        std::atomic_bool done{false};
        bool ok = false;
        FnThread reader;
        reader.fn = [&] {
            ok = rx.readFromClient(&b, outF, outD, midiOut, posOut, &e, bytes, traceId);
            done = true;
        };
        reader.startThread();
        expect(a.write(frame.data(), 7) == 7);
        Thread::sleep(50);
        int rest = (int)frame.size() - 7;
        expect(a.write(frame.data() + 7, rest) == rest);
        for (int i = 0; i < 100 && !done; i++) {
            Thread::sleep(20);
        }
        reader.stopThread(1000);
        expect(done && ok, "partial writes");
        expectEquals(outF.getNumChannels(), 4);
        expectEquals(outF.getNumSamples(), 5);
        expectEquals(outF.getSample(1, 2), 12.0f);
        expectEquals(midiOut.getNumEvents(), 1);
        expect(posOut.getBpm() == 100.0, "pos info");
    }

    void runTest() override {
        StreamingSocket listener, a;
        std::unique_ptr<StreamingSocket> b;
        beginTest("The read timeout limits the time without progress");
        {
            StreamingSocket listener, a;
            std::unique_ptr<StreamingSocket> b;
            expect(connectPair(listener, a, b), "connect");
            char out[6] = {1, 2, 3, 4, 5, 6}, in[6] = {};
            std::thread sender([&] {
                for (char c : out) {
                    Thread::sleep(100);
                    a.write(&c, 1);
                }
            });
            MessageHelper::Error e;
            expect(e47::read(b.get(), in, sizeof(in), 300, &e), "slow but steady body");
            sender.join();
            expect(std::memcmp(in, out, sizeof(in)) == 0, "data");

            a.write(out, 3);
            expect(!e47::read(b.get(), in, sizeof(in), 200, &e), "stalled body");
            expectEquals((int)e.code, (int)MessageHelper::E_TIMEOUT);
        }

        beginTest("socket pair");
        if (!connectPair(listener, a, b)) {
            expect(false, "can't create a socket pair");
            return;
        }
        beginTest("round trip");
        for (int ch : {1, 2, 6}) {
            roundTrip<float>(a, *b, ch, 64, true);
            roundTrip<double>(a, *b, ch, 33, false);
        }
        roundTrip<float>(a, *b, 2, 0, false);
        roundTrip<double>(a, *b, 1, 0, false);

        beginTest("midi without audio");
        checkMidiOnly(a, *b);

        beginTest("string payloads");
        checkStringPayloads();

        beginTest("wire layout");
        std::vector<char> frame = checkRequest<float>(a, *b, true);
        checkRequest<float>(a, *b, false);
        checkRequest<double>(a, *b, true);
        checkRequest<double>(a, *b, false);
        checkReply(a, *b);

        beginTest("small target buffer");
        checkSmallTarget(a, *b);

        beginTest("partial writes");
        checkPartialWrites(a, *b, frame);
    }
};

static AudioMessageTest audioMessageTest;

}  // namespace e47

#endif
