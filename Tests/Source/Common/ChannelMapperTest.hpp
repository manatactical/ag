/*
 * Author: Andreas Pohl
 */

#ifndef _CHANNELMAPPERTEST_HPP_
#define _CHANNELMAPPERTEST_HPP_

#include <JuceHeader.h>

#include "ChannelMapper.hpp"

namespace e47 {

class ChannelMapperTest : public UnitTest {
  public:
    ChannelMapperTest() : UnitTest("ChannelMapper") {}

    void runTest() override {
        LogTag tag("test");
        beginTest("FX mapping copies active inputs and returns only active outputs");

        ChannelSet active(0, 3, 3);
        active.setActive(0, true);
        active.setActive(2, true);
        active.setActive(2, false);

        ChannelMapper mapper(&tag, active, true);

        AudioBuffer<float> in(3, 1), packed(2, 1), out(3, 1);
        for (int ch = 0; ch < 3; ch++) {
            in.setSample(ch, 0, (float)ch + 1);
            out.setSample(ch, 0, 9.0f);
        }

        mapper.map(&in, &packed);
        expectEquals(packed.getSample(0, 0), 1.0f);
        expectEquals(packed.getSample(1, 0), 3.0f);

        mapper.mapReverse(&packed, &out);
        expectEquals(out.getSample(0, 0), 0.0f, "inactive output");
        expectEquals(out.getSample(1, 0), 0.0f);
        expectEquals(out.getSample(2, 0), 3.0f);

        beginTest("Reset removes the mapping");
        mapper.reset();
        mapper.map(&in, &packed);
        expectEquals(packed.getSample(0, 0), 0.0f);
    }
};

static ChannelMapperTest channelMapperTest;

}  // namespace e47

#endif  // _CHANNELMAPPERTEST_HPP_
