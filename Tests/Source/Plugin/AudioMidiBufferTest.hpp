/*
 * Copyright (c) 2022 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _AUDIOMIDIBUFFERTEST_HPP_
#define _AUDIOMIDIBUFFERTEST_HPP_

#include <JuceHeader.h>

#include "AudioStreamer.hpp"

namespace e47 {

class AudioMidiBufferTest : public UnitTest {
  public:
    AudioMidiBufferTest() : UnitTest("AudioMidiBuffer") {}

    using Buf = AudioStreamer<float>::AudioMidiBuffer;

    static AudioBuffer<float> ramp(int ch, int n, float base) {
        AudioBuffer<float> b(ch, n);
        for (int c = 0; c < ch; c++) {
            for (int s = 0; s < n; s++) {
                b.setSample(c, s, base + (float)(c * 1000 + s));
            }
        }
        return b;
    }

    void checkChannels(AudioBuffer<float>& b, int ch, int n, float base) {
        expectEquals(b.getNumChannels(), ch);
        for (int c = 0; c < ch; c++) {
            for (int s = 0; s < n; s++) {
                b.setSample(c, s, base + (float)(c * 1000 + s));
            }
        }
        bool ok = true;
        for (int c = 0; c < ch; c++) {
            for (int s = 0; s < n; s++) {
                ok = ok && b.getSample(c, s) == base + (float)(c * 1000 + s);
            }
        }
        expect(ok, "all channels read back");
    }

    void runTest() override {
        beginTest("write, consume, shift");
        {
            Buf buf;
            // 7 samples with midi at 5, then 5 samples with midi at 1 (appended at 8)
            auto a = ramp(2, 7, 0.f);
            MidiBuffer ma;
            ma.addEvent(MidiMessage::noteOn(1, 61, (uint8)1), 5);
            buf.copyFrom(a, ma);
            auto b = ramp(2, 5, 100.f);
            MidiBuffer mb;
            mb.addEvent(MidiMessage::noteOn(1, 62, (uint8)1), 1);
            buf.copyFrom(b, mb);
            expectEquals(buf.workingSamples, 12);

            // consume 3: remaining samples 3..6 of a, then b; events at 5-3=2 and 8-3=5
            buf.consume(3);
            expectEquals(buf.workingSamples, 9);
            expect(buf.audio.getNumSamples() >= 9);
            for (int c = 0; c < 2; c++) {
                for (int s = 0; s < 9; s++) {
                    float expected = s < 4 ? (float)(c * 1000 + s + 3) : 100.f + (float)(c * 1000 + s - 4);
                    expectEquals(buf.audio.getSample(c, s), expected);
                }
            }
            expectEquals(buf.midi.getNumEvents(), 2);
            std::vector<int> pos;
            for (auto m : buf.midi) {
                pos.push_back(m.samplePosition);
            }
            expectEquals(pos[0], 2);
            expectEquals(pos[1], 5);

            // consume 4 more (not a divisor of 9): 5 left, the event at 5 moves to 1; the one at 2 is dropped
            auto cap = buf.audio.getNumSamples();
            buf.consume(4);
            expectEquals(buf.workingSamples, 5);
            expectEquals(buf.audio.getSample(1, 0), 1100.f);
            expectEquals(buf.audio.getSample(0, 4), 104.f);
            expectEquals(buf.midi.getNumEvents(), 1);
            expectEquals((*buf.midi.begin()).samplePosition, 1);
            expect(cap >= buf.audio.getNumSamples());

            buf.consume(5);
            expectEquals(buf.workingSamples, 0);
            expectEquals(buf.midi.getNumEvents(), 0);
        }

        beginTest("copyFromAndConsume and copyToAndConsume");
        {
            Buf src, dst;
            auto a = ramp(1, 10, 0.f);
            MidiBuffer ma;
            ma.addEvent(MidiMessage::noteOn(1, 60, (uint8)1), 7);
            src.copyFrom(a, ma);

            dst.copyFromAndConsume(src, 4);
            expectEquals(dst.workingSamples, 4);
            expectEquals(src.workingSamples, 6);
            expectEquals(dst.audio.getSample(0, 3), 3.f);
            expectEquals(src.audio.getSample(0, 0), 4.f);
            expectEquals(src.audio.getSample(0, 5), 9.f);
            expectEquals((*src.midi.begin()).samplePosition, 3);
            expectEquals(dst.midi.getNumEvents(), 0);

            // whole buffer swap, source stays usable
            dst.reset();
            dst.copyFromAndConsume(src, 6);
            expectEquals(dst.workingSamples, 6);
            expectEquals(src.workingSamples, 0);
            expectEquals(dst.audio.getSample(0, 5), 9.f);
            expectEquals((*dst.midi.begin()).samplePosition, 3);
            auto c = ramp(1, 3, 50.f);
            src.copyFrom(c, MidiBuffer());
            expectEquals(src.workingSamples, 3);
            expectEquals(src.audio.getSample(0, 2), 52.f);

            AudioBuffer<float> out(1, 4);
            MidiBuffer outMidi;
            dst.copyToAndConsume(out, outMidi, 1, 4);
            expectEquals(out.getSample(0, 0), 4.f);
            expectEquals(out.getSample(0, 3), 7.f);
            expectEquals(dst.workingSamples, 2);
            expectEquals(dst.audio.getSample(0, 0), 8.f);
            expectEquals(dst.audio.getSample(0, 1), 9.f);
        }

        beginTest("accumulation with variable block sizes");
        {
            // the host delivers varying blocks, the stream takes fixed ones: nothing may be lost or repeated
            Buf in, out;
            int written = 0, read = 0;
            const float* storage = nullptr;
            bool ok = true;
            for (int i = 0; i < 300; i++) {
                for (int n : {100, 256, 37, 1}) {
                    in.copyFrom(ramp(2, n, (float)written), MidiBuffer());
                    written += n;
                    while (in.workingSamples >= 256) {
                        out.reset();
                        out.copyFromAndConsume(in, 256);
                        for (int s = 0; s < 256; s++) {
                            ok = ok && out.audio.getSample(1, s) == (float)(1000 + read + s);
                        }
                        ok = ok && out.audio.getNumSamples() == 256;
                        read += 256;
                    }
                }
                if (i == 150) {  // all residues seen
                    storage = in.audio.getReadPointer(0);
                }
            }
            expect(ok, "continuous data in blocks of the requested size");
            expect(storage == in.audio.getReadPointer(0), "no allocation once the peak size was seen");
        }

        beginTest("reset keeps capacity");
        {
            Buf buf;
            buf.copyFrom(ramp(2, 64, 0.f), MidiBuffer());
            auto* p = buf.audio.getReadPointer(0);
            buf.reset();
            expectEquals(buf.workingSamples, 0);
            expectEquals(buf.audio.getNumChannels(), 0);
            buf.copyFrom(ramp(2, 64, 1.f), MidiBuffer());
            expect(buf.audio.getReadPointer(0) == p, "allocation reused");
            expectEquals(buf.audio.getSample(1, 63), 1064.f);
        }

        // A moved buffer keeps its channel list in a 32 entry inline array, 40 channels must not be written there.
        beginTest("40 channels after a move");
        {
            // pooled path: reset, move into a pool, move out, resize like readInternal
            Buf buf;
            buf.copyFrom(ramp(40, 64, 0.f), MidiBuffer());
            buf.reset();
            std::vector<Buf> pool;
            pool.reserve(2);
            pool.push_back(std::move(buf));
            Buf out = std::move(pool.back());
            pool.pop_back();
            out.reset();
            AudioStreamer<float>::setSizeReuse(out.audio, 40, 64);
            checkChannels(out.audio, 40, 64, 5.f);

            // swap path: the source takes over the emptied buffer of the destination
            Buf src, dst;
            src.copyFrom(ramp(40, 64, 0.f), MidiBuffer());
            dst.copyFrom(ramp(40, 64, 0.f), MidiBuffer());
            dst.reset();
            dst.copyFromAndConsume(src, 64);
            expectEquals(dst.workingSamples, 64);
            src.copyFrom(ramp(40, 64, 7.f), MidiBuffer());
            checkChannels(src.audio, 40, 64, 7.f);
        }
    }
};

static AudioMidiBufferTest audioMidiBufferTest;

}  // namespace e47

#endif
