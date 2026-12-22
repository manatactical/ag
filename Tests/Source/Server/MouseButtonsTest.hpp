/*
 * Copyright (c) 2026 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _MOUSEBUTTONSTEST_HPP_
#define _MOUSEBUTTONSTEST_HPP_

#include <JuceHeader.h>

#include "MouseButtons.hpp"
#include "Utils.hpp"
#include "mDNSConnector.hpp"

namespace e47 {

class MouseButtonsTest : UnitTest {
  public:
    MouseButtonsTest() : UnitTest("Server Input") {}

    void runTest() override {
        beginTest("pressed mouse buttons are released once");
        {
            MouseButtons buttons;
            std::vector<MouseEvType> sent;
            Point<float> at;
            auto send = [&](MouseEvType t, Point<float> p) {
                sent.push_back(t);
                at = p;
            };

            buttons.track(LEFT_DOWN, {1, 2});
            buttons.track(RIGHT_DOWN, {1, 2});
            buttons.track(RIGHT_UP, {1, 2});
            buttons.track(LEFT_DRAG, {3, 4});
            expect(buttons.isReleaseOfPressed(LEFT_UP));
            expect(!buttons.isReleaseOfPressed(RIGHT_UP));

            buttons.releaseAll(send);
            buttons.releaseAll(send);
            expect(sent == std::vector<MouseEvType>{LEFT_UP});
            expect(at == Point<float>(3, 4));
        }

        beginTest("a UTF-8 name read from a mDNS record");
        {
            String name = String::fromUTF8("Studio \xc3\xa4\xe2\x82\xac");
            struct {
                const char* str;
                size_t length;
            } record = {name.toRawUTF8(), name.getNumBytesAsUTF8()};
            expectEquals(MDNS_TO_JUCE_STRING(record), name);
        }
    }
};

static MouseButtonsTest mouseButtonsTest;

}  // namespace e47

#endif  // _MOUSEBUTTONSTEST_HPP_
