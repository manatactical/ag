/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _SERVERINFOTEST_HPP_
#define _SERVERINFOTEST_HPP_

#include <JuceHeader.h>

#include "Utils.hpp"
#include "PresetAndReplyTest.hpp"

namespace e47 {

class ServerInfoTest : UnitTest {
  public:
    ServerInfoTest() : UnitTest("ServerInfo") {}

    void runTest() override {
        beginTest("round trip with ':' in host and name");
        Uuid uuid;
        ServerInfo in("fe80::1%en0", "Studio: \"A\"", true, 2, uuid, 0.0f, true, "1.2");
        ServerInfo out(in.serialize());
        expect(out == in);
        expect(out.isIpv6());

        beginTest("format of older versions");
        ServerInfo old("host1:3:name1:1.0:0:1:" + uuid.toDashedString());
        expectEquals(old.getHost(), String("host1"));
        expectEquals(old.getID(), 3);
        expectEquals(old.getName(), String("name1"));
        expect(old.getLocalMode());
        expect(old.getUUID() == uuid);
        expectEquals(ServerInfo(String("host2")).getHost(), String("host2"));

        beginTest("broken input");
        expect(!ServerInfo(String("{\"host\":1}")).isValid());
        expect(!ServerInfo(String("{")).isValid());
    }
};

static ServerInfoTest serverInfoTest;

}  // namespace e47

#endif  // _SERVERINFOTEST_HPP_
