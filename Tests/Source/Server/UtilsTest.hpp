/*
 * Copyright (c) 2026 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _UTILSTEST_HPP_
#define _UTILSTEST_HPP_

#include <JuceHeader.h>

#include "Utils.hpp"

namespace e47 {

class UtilsTest : UnitTest {
  public:
    UtilsTest() : UnitTest("Utils") {}

    void runTest() override {
        beginTest("jsonGetValue returns the default for a wrong type");

        json j = {{"num", 5}, {"str", "text"}, {"nil", nullptr}};

        expectEquals(jsonGetValue(j, "num", 1), 5);
        expectEquals(jsonGetValue(j, "str", 1), 1);
        expectEquals(jsonGetValue(j, "nil", 1), 1);
        expectEquals(jsonGetValue(j, "num", String("def")), String("def"));
        expectEquals(jsonGetValue(j, "str", String("def")), String("text"));
    }
};

static UtilsTest utilsTest;

}  // namespace e47

#endif  // _UTILSTEST_HPP_
