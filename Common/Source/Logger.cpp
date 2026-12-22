/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#include "Logger.hpp"
#include "Defaults.hpp"
#include "json.hpp"

#if defined(JUCE_DEBUG) && defined(JUCE_WINDOWS)
#include <windows.h>
#endif

using json = nlohmann::json;

namespace e47 {

std::shared_ptr<Logger> Logger::m_inst;
std::mutex Logger::m_instMtx;
std::mutex Logger::m_instPtrMtx;
size_t Logger::m_instRefCount = 0;

std::atomic_bool Logger::m_enabled{true};

static void openStream(std::ofstream& stream, const File& file) {
#ifdef JUCE_WINDOWS
    stream.open(file.getFullPathName().toWideCharPointer());  // the narrow overload takes the ANSI code page
#else
    stream.open(file.getFullPathName().toRawUTF8());
#endif
}

Logger::Logger(const String& appName, const String& filePrefix, bool linkLatest) : Thread("Logger") {
#ifdef JUCE_DEBUG
    m_logToErr = juce_isRunningUnderDebugger();
#endif
    if (appName.isNotEmpty()) {
        m_file = File(Defaults::getLogFileName(appName, filePrefix, ".log")).getNonexistentSibling();
        // create dir if needed
        auto d = m_file.getParentDirectory();
        if (!d.exists()) {
            d.createDirectory();
        }
        if (linkLatest) {
            // create a latest link
            auto latestLnk = File(Defaults::getLogFileName(appName, filePrefix, ".log", true));
            latestLnk.deleteFile();
            m_file.createSymbolicLink(latestLnk, true);
        }
        // cleanup
        cleanDirectory(d.getFullPathName(), filePrefix, ".log", 5);
    }
}

Logger::~Logger() {
    if (isThreadRunning()) {
        stopThread(3000);
    }
    if (m_outstream.is_open()) {
        m_outstream.close();
    }
    if (m_deleteFile) {
        m_file.deleteFile();
    }
}

void Logger::run() {
    while (!threadShouldExit()) {
        size_t idx;
        {
            std::unique_lock<std::mutex> lock(m_mtx);
            m_cv.wait(lock, [this] { return m_msgQ[m_msgQIdx].size() > 0 || threadShouldExit(); });
            idx = m_msgQIdx;
            m_msgQIdx = m_msgQIdx ? 0 : 1;
        }
        while (m_msgQ[idx].size() > 0) {
            auto& msg = m_msgQ[idx].front();
            logMsg(msg, false);
            m_msgQ[idx].pop();
        }
        // one flush per batch, the lines of a batch are all a crash can lose
        std::lock_guard<std::mutex> lock(m_outMtx);
        m_outstream.flush();
    }
}

void Logger::log(String msg) {
    if (m_enabled) {
        auto inst = getInstance();
        if (nullptr != inst) {
            if (inst->m_logDirectly) {
                inst->logMsg(msg, true);
            } else {
                inst->logToQueue(std::move(msg));
            }
        }
    }
}

void Logger::logMsg(const String& msg, bool flush) {
    std::lock_guard<std::mutex> lock(m_outMtx);
    if (m_outstream.is_open()) {
        auto line = msg.toStdString();
        m_outstream << line << '\n';
        if (flush) {
            m_outstream.flush();
        }
        // counted here, asking the stream for its position would flush it
        m_fileSize += (int64)line.size() + 1;
        if (m_fileSize >= m_maxFileSize) {
            m_fileSize = 0;
            m_outstream.close();
            m_file.moveFileTo(m_file.getSiblingFile(m_file.getFileNameWithoutExtension() + "_old.log"));
            openStream(m_outstream, m_file);
        }
    }
    if (m_logToErr) {
#ifdef JUCE_WINDOWS
#if JUCE_DEBUG
        if (m_debugger) {
            OutputDebugStringA((msg + "\n").getCharPointer());
        }
#endif
        if (!m_debugger) {
            std::cerr << msg.toStdString() << std::endl;
        }
#else
        ignoreUnused(m_debugger);
        std::cerr << msg.toStdString() << std::endl;
#endif
    }
}

void Logger::logToQueue(String msg) {
    std::lock_guard<std::mutex> lock(m_mtx);
    m_msgQ[m_msgQIdx].push(std::move(msg));
    m_cv.notify_one();
}

void Logger::initialize(const String& appName, const String& filePrefix, const String& configFile, bool linkLatest,
                        bool logDirectly) {
    bool checkConfig = false;
    {
        std::lock_guard<std::mutex> lock(m_instMtx);
        if (nullptr == m_inst) {
            auto inst = std::make_shared<Logger>(appName, filePrefix, linkLatest);
            inst->m_logDirectly = logDirectly;
            {
                std::lock_guard<std::mutex> ptrLock(m_instPtrMtx);
                m_inst = std::move(inst);
            }
            checkConfig = true;
        }
        m_instRefCount++;
    }
    if (checkConfig) {
        bool enable = jsonGetValue(configParseFile(configFile), "Logger", m_enabled.load());
        setEnabled(enable);
    }
}

std::shared_ptr<Logger> Logger::getInstance() {
    std::lock_guard<std::mutex> lock(m_instPtrMtx);
    return m_inst;
}

void Logger::deleteFileAtFinish() {
    std::lock_guard<std::mutex> lock(m_instMtx);
    if (nullptr != m_inst) {
        m_inst->m_deleteFile = true;
    }
}

void Logger::cleanup() {
    std::lock_guard<std::mutex> lock(m_instMtx);
    if (m_instRefCount > 0) {
        m_instRefCount--;
        if (m_instRefCount == 0) {
            if (nullptr != m_inst && m_inst->isThreadRunning()) {
                m_inst->signalThreadShouldExit();
                m_inst->logToQueue("");
            }
            std::shared_ptr<Logger> last;
            {
                std::lock_guard<std::mutex> ptrLock(m_instPtrMtx);
                last = std::move(m_inst);
            }
        }
    }
}

void Logger::setEnabled(bool b) {
    if (b) {
        std::lock_guard<std::mutex> lock(m_instMtx);
        if (nullptr != m_inst && !m_inst->m_outstream.is_open()) {
            if (m_inst->m_file.getFileName().isNotEmpty()) {
                if (!m_inst->m_file.exists()) {
                    m_inst->m_file.create();
                }
                openStream(m_inst->m_outstream, m_inst->m_file);
            }
            if (!m_inst->m_logDirectly) {
                m_inst->startThread();
            }
        }
    }
    m_enabled = b;
}

File Logger::getLogFile() {
    std::lock_guard<std::mutex> lock(m_instMtx);
    if (nullptr != m_inst) {
        return m_inst->m_file;
    }
    return {};
}

void Logger::setLogToErr(bool b) {
    std::lock_guard<std::mutex> lock(m_instMtx);
    if (nullptr != m_inst) {
        m_inst->m_logToErr = b;
    }
}

void Logger::setLogDirectly(bool b) {
    std::lock_guard<std::mutex> lock(m_instMtx);
    if (nullptr != m_inst) {
        m_inst->m_logDirectly = b;
    }
}

}  // namespace e47
