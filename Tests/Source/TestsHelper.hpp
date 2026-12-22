/*
 * Copyright (c) 2022 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _TESTSHELPER_HPP_
#define _TESTSHELPER_HPP_

#include <JuceHeader.h>

#ifndef AG_TESTS_DATA
#define AG_TESTS_DATA ""
#endif

namespace e47 {
namespace TestsHelper {

inline File getTestsDataDir() {
#if JUCE_MAC
    return File(AG_TESTS_DATA).getChildFile("macos");
#elif JUCE_WINDOWS
    return File(AG_TESTS_DATA).getChildFile("windows");
#else
    return {};
#endif
}

struct TestPlayHead : AudioPlayHead {
    AudioPlayHead::PositionInfo posInfo;
    TestPlayHead() { posInfo.setTimeInSamples(makeOptional(0)); }
    Optional<AudioPlayHead::PositionInfo> getPosition() const { return makeOptional(posInfo); }
};

#define setBufferSamples(b, v)                            \
    do {                                                  \
        for (int c = 0; c < b.getNumChannels(); c++) {    \
            for (int s = 0; s < b.getNumSamples(); s++) { \
                b.setSample(c, s, v);                     \
            }                                             \
        }                                                 \
    } while (0)

// describes the first sample that is off by more than the tolerance, empty if there is none
inline String findBadSample(const AudioBuffer<float>& buf, float expected, int ch, int numChannels, int sample,
                            int numSamples, float tolerance) {
    for (int c = ch; c < ch + numChannels; c++) {
        for (int s = sample; s < sample + numSamples; s++) {
            auto x = buf.getSample(c, s);
            if (!(std::abs(x - expected) <= tolerance)) {
                return "sample at channel " + String(c) + ", position " + String(s) + " should be " + String(expected) +
                       " but is " + String(x);
            }
        }
    }
    return {};
}

#define checkBufferSamples(b, v)                                                                             \
    do {                                                                                                     \
        auto __err = TestsHelper::findBadSample(b, v, 0, b.getNumChannels(), 0, b.getNumSamples(), 0.0f);    \
        expect(__err.isEmpty(), __err);                                                                      \
    } while (0)

#define checkBufferSamples2(b, v, ch, numChannels, sample, numSamples)                                       \
    do {                                                                                                     \
        auto __err = TestsHelper::findBadSample(b, v, ch, numChannels, sample, numSamples, 0.1f);            \
        expect(__err.isEmpty(), __err);                                                                      \
    } while (0)

}  // namespace TestsHelper
}  // namespace e47

#endif  // _TESTSHELPER_HPP_
