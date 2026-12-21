/*
 * Copyright (c) 2021 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#include "Sandbox.hpp"
#include "Server.hpp"

#include <thread>

#ifdef JUCE_WINDOWS
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace e47 {

void setNoInherit([[maybe_unused]] StreamingSocket& sock) {
#ifdef JUCE_WINDOWS
    auto handle = (HANDLE)(pointer_sized_int)sock.getRawSocketHandle();
    if (!SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0)) {
        setLogTagStatic("sandbox");
        logln("failed to disable socket inheritance: error " << (int)GetLastError());
    }
#endif
}

int getOwnProcessId() {
#ifdef JUCE_WINDOWS
    return (int)GetCurrentProcessId();
#else
    return (int)getpid();
#endif
}

void armExitWatchdog() {
    static std::atomic_bool armed{false};
    if (armed.exchange(true)) {
        return;
    }
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(15));
        setLogTagStatic("sandbox");
        logln("shutdown timed out, forcing exit");
#ifdef JUCE_WINDOWS
        // not ExitProcess, the DLL detach of a hung plugin could block it
        TerminateProcess(GetCurrentProcess(), 1);
#else
        std::_Exit(1);
#endif
    }).detach();
}

SandboxPeer::SandboxPeer(Server& server) : LogTagDelegate(&server), m_server(server) { initAsyncFunctors(); }
SandboxPeer::~SandboxPeer() { stopAsyncFunctors(); }

bool SandboxPeer::send(const SandboxMessage& msg, ResponseCallback callback, bool shouldBlock) {
    traceScope();
    MemoryBlock block;
    msg.serialize(block);
    auto hash = msg.id.hash();
    bool ret = true;
    bool* pret = shouldBlock ? &ret : nullptr;
    auto fn = [this, block, hash, callback, pret] {
        traceScope();
        bool result = sendMessage(block);
        if (result && callback) {
            m_callbacks.set(hash, callback);
        }
        if (nullptr != pret) {
            *pret = result;
        }
    };
    if (shouldBlock) {
        runOnMsgThreadSync(fn);
    } else {
        runOnMsgThreadAsync(fn);
    }
    return ret;
}

void SandboxPeer::read(const MemoryBlock& data) {
    traceScope();
    try {
        auto j = json::parse(data.begin(), data.end());
        SandboxMessage msg(j["type"].get<SandboxMessage::Type>(), j["data"], j["uuid"].get<std::string>());
        auto idhash = msg.id.hash();
        if (m_callbacks.contains(idhash)) {
            m_callbacks[idhash](msg);
            m_callbacks.remove(idhash);
        } else {
            handleMessage(msg);
        }
    } catch (json::parse_error& e) {
        logln("failed to parse json message from sandbox: " << e.what());
    }
}

SandboxMaster::SandboxMaster(Server& server, const String& i) : SandboxPeer(server), id(i) {}

void SandboxMaster::handleConnectionLost() {
    traceScope();
    if (m_terminated) {
        return;
    }
    m_server.handleDisconnectFromSandbox(*this);
}

void SandboxMaster::handleMessage(const SandboxMessage& msg) {
    traceScope();
    if (m_terminated) {
        return;
    }
    if (msg.type == SandboxMessage::SANDBOX_PORT) {
        int port = msg.data["port"].get<int>();
        logln("received port " << port << " from sandbox " << id);
        if (onPortReceived) {
            onPortReceived(port);
        }
    } else {
        m_server.handleMessageFromSandbox(*this, msg);
    }
}

SandboxSlave::SandboxSlave(Server& server) : SandboxPeer(server) {}

void SandboxSlave::handleConnectionLost() {
    if (m_terminated) {
        return;
    }
    m_server.handleDisconnectedFromMaster();
}

void SandboxSlave::handleConnectionMade() {
    if (m_terminated) {
        return;
    }
    m_server.handleConnectedToMaster();
}

void SandboxSlave::handleMessage(const SandboxMessage& msg) {
    if (m_terminated) {
        return;
    }
    m_server.handleMessageFromMaster(msg);
}

}  // namespace e47
