/*
 * Author: Andreas Pohl
 */

#ifndef _AUDIORINGBUFFERTEST_HPP_
#define _AUDIORINGBUFFERTEST_HPP_

#include <JuceHeader.h>

#include "AudioRingBuffer.hpp"

namespace e47 {

class AudioRingBufferTest : public UnitTest {
  public:
    AudioRingBufferTest() : UnitTest("AudioRingBuffer") {}

    void runTest() override {
        beginTest("Rings with less than two samples pass the audio through");
        for (int size : {0, 1}) {
            AudioRingBuffer<float> ring(1, size);
            float data[] = {1.0f, 2.0f, 3.0f};
            float* channels[] = {data};
            ring.process(channels, 3);  // used to loop forever
            expectEquals(data[0], 1.0f);
            expectEquals(data[2], 3.0f);
        }
    }
};

static AudioRingBufferTest audioRingBufferTest;

}  // namespace e47

#endif  // _AUDIORINGBUFFERTEST_HPP_
