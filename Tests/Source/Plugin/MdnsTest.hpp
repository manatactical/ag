/*
 * Copyright (c) 2026 AudioGridder
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 */

#ifndef _MDNSTEST_HPP_
#define _MDNSTEST_HPP_

#include <JuceHeader.h>
#include "mDNSConnector.hpp"
#include "ServiceReceiver.hpp"

#ifdef JUCE_WINDOWS
#include <Winsock2.h>
#include <Ws2tcpip.h>
#else
#include <netinet/in.h>
#include <arpa/inet.h>
#endif

namespace e47 {

// Feeds packets through a loopback socket into the real parser entry points. The receive buffer has exactly the size of
// the packet, so that AddressSanitizer catches any read past its end.
class MdnsTest : UnitTest {
  public:
    MdnsTest() : UnitTest("mDNS") {}

    void runTest() override {
        beginTest("valid records");
        DatagramSocket sock;
        expect(sock.bindToPort(0, "127.0.0.1"));
        m_sock = &sock;

        auto response = createResponse();
        auto query = createQuery();

        Result res = parse(response, false);
        expectEquals(res.port, 55056);
        expectEquals(res.name, String("myhost"));
        expect(res.infoValid);
        expectEquals(res.id, 1);
        expectEquals(res.version, String("1.2.3"));
        expectEquals(res.addr4, String("192.168.1.2"));
        expectEquals(parse(query, true).name, String("_agridder._tcp.local."));

        beginTest("malformed INFO records");
        for (auto* info : {"", "{", "[1]", "1", "null", R"({"ID":"a"})", R"({"UUID":1})", R"({"LM":1})",
                           R"({"V":[]})", R"({"LOAD":{}})"}) {
            int id = 7;
            String uuid, version;
            float load = 0;
            bool lm = false;
            expect(!parseInfoRecord(info, id, uuid, load, lm, version), info);
            expectEquals(id, 7);
        }

        beginTest("truncated packets");
        for (auto* packet : {&response, &query}) {
            for (size_t len = 0; len < packet->size(); len++) {
                parse({packet->begin(), packet->begin() + (ptrdiff_t)len}, packet == &query);
            }
        }

        beginTest("compression loops");
        // a label followed by a pointer back to it, and a pointer to itself
        for (auto& name : {std::vector<uint8_t>{1, 'a', 0xc0, 12}, std::vector<uint8_t>{0xc0, 12}}) {
            std::vector<uint8_t> packet = {0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0};
            packet.insert(packet.end(), name.begin(), name.end());
            // type PTR, class IN, ttl 1, rdata: pointer to the looping name
            packet.insert(packet.end(), {0, 12, 0, 1, 0, 0, 0, 1, 0, 2, 0xc0, 12});
            parse(packet, false);
            size_t offset = 12;
            char str[256];
            mdns_string_extract(packet.data(), packet.size(), &offset, str, sizeof(str));
            packet = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
            packet.insert(packet.end(), name.begin(), name.end());
            packet.insert(packet.end(), {0, 12, 0, 1});
            parse(packet, true);
        }

        beginTest("random mutations");
        Random rnd(4711);
        for (int i = 0; i < 4000; i++) {
            bool isQuery = i % 4 == 0;
            auto packet = isQuery ? query : response;
            for (int m = rnd.nextInt(8); m >= 0; m--) {
                auto pos = (size_t)rnd.nextInt((int)packet.size());
                // bias towards compression pointers and large lengths
                packet[pos] = (uint8_t)(rnd.nextBool() ? 0xc0 + rnd.nextInt(64) : rnd.nextInt(256));
            }
            if (rnd.nextInt(4) == 0) {
                packet.resize((size_t)rnd.nextInt((int)packet.size() + 1));
            }
            parse(packet, isQuery);
        }

        m_sock = nullptr;
    }

  private:
    struct Result {
        int port = 0;
        int id = 0;
        bool infoValid = false;
        String name, version, addr4;
    };

    DatagramSocket* m_sock = nullptr;

    static int callback(int, const struct sockaddr*, size_t, mdns_entry_type_t entry, uint16_t, uint16_t rtype,
                        uint16_t, uint32_t, const void* data, size_t size, size_t, size_t, size_t offset, size_t length,
                        void* userData) {
        auto& res = *static_cast<Result*>(userData);
        char str[1024];
        if (entry == MDNS_ENTRYTYPE_QUESTION || rtype == MDNS_RECORDTYPE_PTR) {
            auto ptr = mdns_record_parse_ptr(data, size, offset, length, str, sizeof(str));
            if (entry == MDNS_ENTRYTYPE_QUESTION) {
                res.name = MDNS_TO_JUCE_STRING(ptr);
            }
        } else if (rtype == MDNS_RECORDTYPE_SRV) {
            auto srv = mdns_record_parse_srv(data, size, offset, length, str, sizeof(str));
            res.port = srv.port;
            res.name = MDNS_TO_JUCE_STRING(srv.name).dropLastCharacters(7);
        } else if (rtype == MDNS_RECORDTYPE_A) {
            struct sockaddr_in addr;
            mdns_record_parse_a(data, size, offset, length, &addr);
            res.addr4 = mDNSConnector::ipv4ToString(&addr, sizeof(addr));
        } else if (rtype == MDNS_RECORDTYPE_AAAA) {
            struct sockaddr_in6 addr;
            mdns_record_parse_aaaa(data, size, offset, length, &addr);
        } else if (rtype == MDNS_RECORDTYPE_TXT) {
            mdns_record_txt_t txt[16];
            auto num = mdns_record_parse_txt(data, size, offset, length, txt, 16);
            for (size_t i = 0; i < num; i++) {
                if (MDNS_TO_JUCE_STRING(txt[i].key) == "INFO") {
                    String uuid;
                    float load;
                    bool lm;
                    res.infoValid =
                        parseInfoRecord(MDNS_TO_JUCE_STRING(txt[i].value), res.id, uuid, load, lm, res.version);
                }
            }
        }
        return 0;
    }

    bool send(const void* data, size_t len) {
        return m_sock->write("127.0.0.1", m_sock->getBoundPort(), data, (int)len) == (int)len;
    }

    Result parse(const std::vector<uint8_t>& packet, bool isQuery) {
        Result res;
        if (packet.empty()) {
            return res;
        }
        if (!send(packet.data(), packet.size()) || m_sock->waitUntilReady(true, 1000) != 1) {
            expect(false, "loopback failed");
            return res;
        }
        std::vector<uint8_t> buf(packet.size());
        if (isQuery) {
            mdns_socket_listen(m_sock->getRawSocketHandle(), buf.data(), buf.size(), callback, &res);
        } else {
            mdns_query_recv(m_sock->getRawSocketHandle(), buf.data(), buf.size(), callback, &res, 0);
        }
        return res;
    }

    std::vector<uint8_t> receive() {
        std::vector<uint8_t> buf(2048);
        int len = 0;
        if (m_sock->waitUntilReady(true, 1000) == 1) {
            len = m_sock->read(buf.data(), (int)buf.size(), false);
        }
        expect(len > 0);
        buf.resize((size_t)jmax(0, len));
        return buf;
    }

    // What the server's ServiceResponder sends
    std::vector<uint8_t> createResponse() {
        struct sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = inet_addr("127.0.0.1");
        addr.sin_port = htons((uint16_t)m_sock->getBoundPort());

        const String service = "_agridder._tcp.local.";
        const String info = R"(INFO={"ID":1,"UUID":"a","LM":false,"LOAD":1.5,"V":"1.2.3"})";
        const char* txt[] = {info.toRawUTF8()};
        size_t txtLen[] = {(size_t)info.length()};
        uint8_t ipv6[16] = {0xfe, 0x80};
        char buf[1024];
        expectEquals(mdns_query_answer(m_sock->getRawSocketHandle(), &addr, sizeof(addr), buf, sizeof(buf), 0,
                                       service.toRawUTF8(), (size_t)service.length(), "myhost", 6,
                                       inet_addr("192.168.1.2"), ipv6, 55056, txt, txtLen, 1),
                     0);
        return receive();
    }

    std::vector<uint8_t> createQuery() {
        std::vector<uint8_t> packet = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
        const char name[] = "\x09_agridder\x04_tcp\x05local";
        packet.insert(packet.end(), name, name + sizeof(name));
        packet.insert(packet.end(), {0, 12, 0x80, 1});
        return packet;
    }
};

static MdnsTest mdnsTest;

}  // namespace e47

#endif  // _MDNSTEST_HPP_
