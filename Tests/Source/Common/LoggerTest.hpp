/*
 * Copyright (c) 2022 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _LOGGERTEST_HPP_
#define _LOGGERTEST_HPP_

#include <JuceHeader.h>

#include "Logger.hpp"

namespace e47 {

class LoggerTest : UnitTest {
  public:
    LoggerTest() : UnitTest("Logger") {}

    void runTest() override {
        TemporaryFile tmp(".log");
        auto file = tmp.getFile();
        auto old = file.getSiblingFile(file.getFileNameWithoutExtension() + "_old.log");

        Logger logger({}, {}, false);
        logger.m_file = file;
        logger.m_logToErr = false;
        logger.m_maxFileSize = 100;
        logger.m_outstream.open(file.getFullPathName().getCharPointer());

        beginTest("a flushed line is on disk");
        logger.logMsg("first", true);
        expectEquals(file.loadFileAsString(), String("first\n"));

        beginTest("a full file is kept and a new one started");
        logger.logMsg(String::repeatedString("x", 100), false);
        logger.logMsg("last", true);
        expectEquals(file.loadFileAsString(), String("last\n"));
        expect(old.loadFileAsString().startsWith("first\n"));

        old.deleteFile();
    }
};

static LoggerTest loggerTest;

}  // namespace e47

#endif  // _LOGGERTEST_HPP_
