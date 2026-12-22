/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _PRESETANDREPLYTEST_HPP_
#define _PRESETANDREPLYTEST_HPP_

#include <JuceHeader.h>

#include "PluginProcessor.hpp"

namespace e47 {

class PresetAndReplyTest : UnitTest {
  public:
    PresetAndReplyTest() : UnitTest("PresetAndReply") {}

    void runTest() override {
        auto dir = File::getSpecialLocation(File::tempDirectory).getChildFile("ag-preset-test-" + Uuid().toString());

        beginTest("a new default preset never takes an existing file");
        expect(dir.createDirectory().wasOk());
        auto existing = dir.getChildFile("Default.preset");
        expect(existing.replaceWithText("keep me"));
        for (int i = 0; i < 3; i++) {
            auto file = PluginProcessor::getNewDefaultPresetFile(dir);
            expect(!file.exists());
            expectEquals(file.getFileExtension(), String(".preset"));
            expect(PluginProcessor::writePreset(file, {{"version", i}}));
            expectEquals(jsonGetValue(configParseFile(file.getFullPathName()), "version", -1), i);
        }
        expectEquals(existing.loadFileAsString(), String("keep me"));

        beginTest("a failed preset write is reported");
        expect(!PluginProcessor::writePreset(existing.getChildFile("x.preset"), {{"version", 1}}));
        expectEquals(existing.loadFileAsString(), String("keep me"));

        dir.deleteRecursively();

        beginTest("malformed AddPlugin replies are errors");
        for (auto* reply : {"{}", "null", "[]", "{\"channelInstances\":-1}", "{\"success\":true,\"channelInstances\":-1}",
                            "{\"success\":true,\"channelInstances\":1000000}", "{\"success\":\"yes\"}"}) {
            String err;
            expect(!Client::checkAddPluginResult(json::parse(reply), err), reply);
            expect(err.isNotEmpty(), reply);
        }
        String err;
        expect(Client::checkAddPluginResult({{"success", true}, {"channelInstances", 2}}, err));

        beginTest("a malformed plugin layout is skipped");
        expectEquals(ServerPlugin::fromString("{\"layouts\":[1,\"Stereo\",null]}").getLayouts().joinIntoString(","),
                     String("Stereo"));

        beginTest("malformed parameters fall back to defaults");
        for (auto* param : {"{}", "null", "1", "{\"idx\":\"a\",\"allValues\":[1],\"numSteps\":0,\"isDiscrete\":true}"}) {
            auto p = Client::Parameter::fromJson(json::parse(param));
            expectEquals(p.idx, -1);
            expect(p.allValues.isEmpty());
        }
    }
};

static PresetAndReplyTest presetAndReplyTest;

}  // namespace e47

#endif  // _PRESETANDREPLYTEST_HPP_
