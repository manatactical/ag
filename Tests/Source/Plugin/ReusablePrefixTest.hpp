/*
 * Copyright (c) 2022 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _REUSABLEPREFIXTEST_HPP_
#define _REUSABLEPREFIXTEST_HPP_

#include <JuceHeader.h>

#include "PluginProcessor.hpp"

namespace e47 {

class ReusablePrefixTest : public UnitTest {
  public:
    ReusablePrefixTest() : UnitTest("ReusablePrefix") {}

    using Plug = PluginProcessor::LoadedPlugin;

    static Plug plug(const String& id, bool ok = true, const String& layout = "", uint64 mono = 0) {
        Plug p;
        p.id = id;
        p.ok = ok;
        p.layout = layout;
        p.monoChannels = ChannelSet(mono, 0, Defaults::PLUGIN_CHANNELS_MAX);
        return p;
    }

    void runTest() override {
        beginTest("reusable prefix");

        std::vector<Plug> cur = {plug("a"), plug("b"), plug("c")};

        expectEquals((int)PluginProcessor::getReusablePrefix(cur, {plug("a"), plug("b"), plug("c")}), 3);
        expectEquals((int)PluginProcessor::getReusablePrefix(cur, {plug("a"), plug("b")}), 2);
        expectEquals((int)PluginProcessor::getReusablePrefix(cur, {plug("a"), plug("b"), plug("c"), plug("d")}), 3);
        expectEquals((int)PluginProcessor::getReusablePrefix(cur, {plug("a"), plug("x"), plug("c")}), 1);
        expectEquals((int)PluginProcessor::getReusablePrefix(cur, {plug("x"), plug("a"), plug("b")}), 0);
        expectEquals((int)PluginProcessor::getReusablePrefix(cur, {}), 0);
        expectEquals((int)PluginProcessor::getReusablePrefix({}, {plug("a")}), 0);

        // layout and mono channel changes require a reload
        expectEquals((int)PluginProcessor::getReusablePrefix(cur, {plug("a"), plug("b", true, "Multi-Mono")}), 1);
        expectEquals((int)PluginProcessor::getReusablePrefix(cur, {plug("a"), plug("b", true, "", 3)}), 1);

        // a slot that failed to load is retried
        std::vector<Plug> failed = {plug("a"), plug("b", false), plug("c")};
        expectEquals((int)PluginProcessor::getReusablePrefix(failed, {plug("a"), plug("b"), plug("c")}), 1);
    }
};

static ReusablePrefixTest reusablePrefixTest;

}  // namespace e47

#endif  // _REUSABLEPREFIXTEST_HPP_
