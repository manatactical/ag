/*
 * Copyright (c) 2022 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _SERVERLISTTEST_HPP_
#define _SERVERLISTTEST_HPP_

#include <JuceHeader.h>

#include "NewServerWindow.hpp"
#include "PluginProcessor.hpp"

namespace e47 {

class ServerListTest : public UnitTest {
  public:
    ServerListTest() : UnitTest("ServerList") {}

    void runTest() override {
        beginTest("Two instances do not overwrite the server list of each other");
        {
            json file;
            StringArray a, b;
            auto save = [&](StringArray& own, const String& add = {}, const String& remove = {}) {
                own = PluginProcessor::mergeServers(file, own, add, remove);
                file["Servers"] = json::array();
                for (auto& s : own) {
                    file["Servers"].push_back(s.toStdString());
                }
            };
            save(a, "one");
            save(b);
            expectEquals(b.joinIntoString(","), String("one"));
            save(a, "two");
            save(b);  // B saves something else
            expectEquals(b.joinIntoString(","), String("one,two"));
            save(a, {}, "one");
            save(b);  // B still has the removed one
            expectEquals(b.joinIntoString(","), String("two"));
            save(a, "two");
            expectEquals(a.joinIntoString(","), String("two"));
            save(a, {}, "two");
            save(b);
            expect(b.isEmpty());
        }

        beginTest("A missing or broken list falls back, bad entries are skipped");
        {
            StringArray own("one");
            expectEquals(PluginProcessor::mergeServers({}, own).joinIntoString(","), String("one"));
            expectEquals(PluginProcessor::mergeServers({{"Servers", 1}}, own).joinIntoString(","), String("one"));
            expectEquals(PluginProcessor::mergeServers(json::array(), own).joinIntoString(","), String("one"));
            json cfg = {{"Servers", {1, "two", nullptr, "two"}}};
            expectEquals(PluginProcessor::mergeServers(cfg, own).joinIntoString(","), String("two"));
        }

        beginTest("New server input is checked, everything the parser understands is accepted");
        for (auto* ok : {"host", "host.local", "192.168.1.2", "host:1", "host:1:My Server", "::1", "fe80::1%en0",
                         "2001:db8::2", R"({"host": "::1", "id": 0})"}) {
            expect(NewServerWindow::getInputError(ok).isEmpty(), ok);
        }
        for (auto* bad : {"", "my host", "http://host", "host/path", ":1", "host:-1", "{broken"}) {
            expect(NewServerWindow::getInputError(bad).isNotEmpty(), bad);
        }
    }
};

static ServerListTest serverListTest;

}  // namespace e47

#endif  // _SERVERLISTTEST_HPP_
