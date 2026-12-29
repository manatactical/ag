/*
 * Copyright (c) 2021 SyncDNA Inc.
 *
 * Author: Andreas Pohl <andreas.pohl@syncdna.com>
 */

#include <JuceHeader.h>
#include <thread>
#include <signal.h>

#include "Utils.hpp"

#ifdef AG_UNIT_TEST_SERVER
#include "Server/UtilsTest.hpp"  // first: later groups need installed plugins
#include "Server/CornerPositionTest.hpp"
#include "Server/ServerConfigTest.hpp"
#include "Server/ProcessorTest.hpp"
#include "Server/ScanPluginsTest.hpp"
#include "Server/ProcessorChainTest.hpp"
#include "Server/SandboxPluginTest.hpp"
#include "Server/MultiMonoTest.hpp"
#endif

#ifdef AG_UNIT_TEST_PLUGIN_FX
#include "Common/TestsHelperTest.hpp"
#include "Plugin/AudioStreamerTest.hpp"
#include "Plugin/ReusablePrefixTest.hpp"
#include "Plugin/AudioMessageTest.hpp"
#include "Plugin/AudioMidiBufferTest.hpp"
#include "Common/AudioRingBufferTest.hpp"
#include "Common/ChannelMapperTest.hpp"
#include "Common/SpscQueueTest.hpp"
#include "Common/LoggerTest.hpp"
#include "Plugin/KeyAndMouseTest.hpp"
#include "Plugin/ImageReaderTest.hpp"
#include "Plugin/MdnsTest.hpp"
#include "Plugin/ServerInfoTest.hpp"
#include "Plugin/ServerListTest.hpp"
#include "Plugin/PluginButtonTest.hpp"
#include "Plugin/MetricsTest.hpp"
#endif

namespace e47 {

class ConsoleUnitTestRunner : public UnitTestRunner {
    void logMessage(const String& msg) override {
        setLogTagStatic("testrunner");
        logln(msg);
    }
};

class ConsoleApp : public JUCEApplicationBase {
  public:
    ConsoleApp() : testsThread(nullptr, "TestRunner") {}
    ~ConsoleApp() override {}

    void initialise(const String&) override {
        Logger::initialize();
        Tracer::initialize("Tests", "tests_");
        Tracer::setEnabled(true);

        int runs = 1;

        auto args = getCommandLineParameterArray();
        for (int i = 0; i < args.size(); i++) {
            if (args[i] == "-runs" && i + 1 < args.size()) {
                runs = args[i + 1].getIntValue();
                i++;
            }
        }

        testsThread.fn = [this, runs] {
            setLogTagStatic("testrunner");

            int tests = 0;
            int fails = 0;
            int remainingRuns = runs;

            do {
                ConsoleUnitTestRunner runner;
                runner.setAssertOnFailure(true);

                std::mutex mtx;
                std::condition_variable cv;

                FnThread timeoutThread(
                    [&] {
                        while (!Thread::currentThreadShouldExit()) {
                            std::unique_lock<std::mutex> lock(mtx);
                            if (cv.wait_for(lock, 5min) == std::cv_status::timeout) {
                                logln("test timeout");
                                raise(SIGABRT);
                            }
                        }
                    },
                    "TimeoutThread", true);

                auto resetTimeout = [&] {
                    std::lock_guard<std::mutex> lock(mtx);
                    cv.notify_one();
                };

                for (auto& test : UnitTest::getAllTests()) {
                    runner.runTests({test});
                    resetTimeout();
                    int testFails = 0;
                    for (int i = 0; i < runner.getNumResults(); i++) {
                        tests++;
                        if (runner.getResult(i)->failures > 0) {
                            testFails++;
                        }
                    }
                    fails += testFails;
                    if (testFails > 0 && test->getName() == "Scan Plugins") {
                        logln("Stopping: the remaining tests need the plugins from " AG_TESTS_DATA);
                        break;
                    }
                }

                timeoutThread.signalThreadShouldExit();
                resetTimeout();

                logln("Summary: " << (tests - fails) << " / " << tests << " test groups completed successfully");
            } while (--remainingRuns > 0 && fails == 0);

            if (fails > 0) {
                setApplicationReturnValue(1);
            }

            quit();
        };
        testsThread.startThread();
    }

    const String getApplicationName() override { return "sdna_test_runner"; }
    const String getApplicationVersion() override { return ""; }
    // a second instance would quit with exit code 0 without running any test
    bool moreThanOneInstanceAllowed() override { return true; }
    void anotherInstanceStarted(const String&) override {}

    void suspended() override {}
    void resumed() override {}
    void systemRequestedQuit() override {}
    void unhandledException(const std::exception*, const String&, int) override {}

    void shutdown() override {
        testsThread.stopThread(-1);
        Tracer::cleanup();
        Logger::cleanup();
    }

  private:
    FnThread testsThread;
};

}  // namespace e47

START_JUCE_APPLICATION(e47::ConsoleApp)
