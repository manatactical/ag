/*
 * Author: Andreas Pohl
 */

#ifndef _TESTSHELPERTEST_HPP_
#define _TESTSHELPERTEST_HPP_

#include <JuceHeader.h>

#include "TestsHelper.hpp"

namespace e47 {

class TestsHelperTest : public UnitTest {
  public:
    TestsHelperTest() : UnitTest("TestsHelper") {}

    void runTest() override {
        beginTest("Buffer check looks at every channel");

        AudioBuffer<float> buf(2, 4);
        setBufferSamples(buf, 0.5f);
        expect(TestsHelper::findBadSample(buf, 0.5f, 0, 2, 0, 4, 0.0f).isEmpty());

        buf.setSample(1, 2, 0.0f);
        expect(TestsHelper::findBadSample(buf, 0.5f, 0, 2, 0, 4, 0.0f).contains("channel 1, position 2"));
        expect(TestsHelper::findBadSample(buf, 0.5f, 0, 1, 0, 4, 0.0f).isEmpty());
    }
};

static TestsHelperTest testsHelperTest;

}  // namespace e47

#endif  // _TESTSHELPERTEST_HPP_
