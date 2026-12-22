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
#include "Message.hpp"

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

        beginTest("malformed sandbox/tray messages are rejected without an exception");

        for (String data : {"{", "null", "[]", "{}", "{\"type\":\"x\"}", "{\"type\":1,\"uuid\":5}"}) {
            MemoryBlock block(data.toRawUTF8(), data.getNumBytesAsUTF8());
            SandboxMessage msg;
            msg.deserialize(block);
            expectEquals((int)msg.type, 0);
            expect(msg.data.is_null());
        }

        beginTest("a broken json file is kept as .corrupt");

        TemporaryFile tmp(".cfg");
        auto file = tmp.getFile();
        File backup(file.getFullPathName() + ".corrupt");
        file.replaceWithText("{\"NAME\": \"x\",}");

        for (int i = 0; i < 2; i++) {
            expect(configParseFile(file.getFullPathName()).empty());
            expectEquals(backup.loadFileAsString(), file.loadFileAsString());
        }
        expectEquals(file.loadFileAsString(), String("{\"NAME\": \"x\",}"));

        backup.deleteFile();
    }
};

static UtilsTest utilsTest;

}  // namespace e47

#endif  // _UTILSTEST_HPP_
