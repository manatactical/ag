/*
 * Copyright (c) 2026 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _SERVERCONFIGTEST_HPP_
#define _SERVERCONFIGTEST_HPP_

#include <JuceHeader.h>

#include "Server.hpp"
#include "MouseButtonsTest.hpp"

namespace e47 {

class ServerConfigTest : UnitTest {
  public:
    ServerConfigTest() : UnitTest("Server Config") {}

    void runTest() override {
        beginTest("every setting survives a reload");
        {
            File file(Defaults::getConfigFileName(Defaults::ConfigServer, {{"id", "999"}}));
            bool tracer = Tracer::isEnabled();
            bool logger = Logger::isEnabled();

            // every key saveConfig writes, none with its default value
            json cfg = {{"Tracer", !tracer},
                        {"Logger", !logger},
                        {"ID", 999},
                        {"NAME", "test"},
                        {"UUID", Uuid().toDashedString().toStdString()},
#ifdef JUCE_MAC
                        {"AU", false},
#endif
                        {"VST", false},
                        {"VST3Folders", {"/vst3"}},
                        {"VST2", false},
                        {"VST2Folders", {"/vst2"}},
                        {"LV2", true},
                        {"LV2Folders", {"/lv2"}},
                        {"VSTNoStandardFolders", true},
                        {"ScreenCapturingFFmpeg", false},
                        {"ScreenCapturingFFmpegEncoder", "webp"},
                        {"ScreenCapturingOff", true},
                        {"ScreenCapturingFFmpegQual", 2},
                        {"ScreenQuality", 0.5},
                        {"ScreenDiffDetection", false},
                        {"ScreenLocalMode", true},
                        {"ScreenMouseOffsetX", 3},
                        {"ScreenMouseOffsetY", 4},
                        {"PluginWindowsOnTop", true},
                        {"PluginWindowX", 5},
                        {"PluginWindowY", 6},
                    {"FakeDisplay", "monitor-id"},
                        {"BindAddress", "10.0.0.1"},
                        {"AllowedHosts", {"192.168.1.*", "10.0.0.2"}},
                        {"ExcludePlugins", {"some plugin"}},
                        {"ScanForPlugins", false},
                        {"CrashReporting", false},
                        {"ClipboardSync", false},
                        {"SandboxMode", Server::SANDBOX_PLUGIN},
                        {"SandboxLogAutoclean", false},
                        {"ProcessingTraceTresholdMs", 7.0},
                        {"LoadPluginTimeoutMS", 60000}};
            configWriteFile(file.getFullPathName(), cfg);

            {
                Server srv(json{{"ID", 999}});
                srv.loadConfig();
                file.deleteFile();
                srv.saveConfig();
            }

            auto saved = configParseFile(file.getFullPathName());
            expectEquals(String(saved.dump()), String(cfg.dump()));

            Tracer::setEnabled(tracer);
            Logger::setEnabled(logger);

            beginTest("a wrong AllowedHosts type does not allow everyone");

            for (auto& value : {json(5), json("10.0.0.2"), json({1, 2})}) {
                configWriteFile(file.getFullPathName(), {{"ScreenCapturingOff", true}, {"AllowedHosts", value}});
                Server srv(json{{"ID", 999}});
                srv.loadConfig();
                expect(!Server::isHostAllowed("10.0.0.3", srv.getAllowedHosts()));
            }

            beginTest("a too small plugin load timeout is raised");

            configWriteFile(file.getFullPathName(), {{"ScreenCapturingOff", true}, {"LoadPluginTimeoutMS", 1}});
            {
                Server srv(json{{"ID", 999}});
                srv.loadConfig();
                expectEquals(srv.getLoadPluginTimeout(), 5000);
            }

            beginTest("entries that are not strings and an out of range quality do not break the config");

            configWriteFile(file.getFullPathName(), {{"ScreenCapturingOff", true},
                                                     {"ScreenCapturingFFmpegQual", 17},
                                                     {"VST3Folders", {1, "/vst3", nullptr}},
                                                     {"VST2Folders", {true}},
                                                     {"LV2Folders", {json::object()}},
                                                     {"ExcludePlugins", {2, "some plugin"}}});
            {
                Server srv(json{{"ID", 999}});
                srv.loadConfig();
                expectEquals((int)srv.getScreenCapturingFFmpegQuality(), (int)ScreenRecorder::ENC_QUALITY_HIGH);
                expect(srv.getExcludeList() == std::set<String>{"some plugin"});
            }

            beginTest("a re-enabled plugin that fails stays excluded after a reload");

            // no formats, so no installed plugin gets scanned
            configWriteFile(file.getFullPathName(), {{"ScreenCapturingOff", true},
                                                     {"AU", false},
                                                     {"VST", false},
                                                     {"VST2", false},
                                                     {"LV2", false},
                                                     {"ExcludePlugins", {"/broken.vst3"}}});
            {
                Server srv(json{{"ID", 999}});
                srv.loadConfig();
                srv.setPluginExcluded("/broken.vst3", false);
                srv.saveConfig();
                srv.addPlugins({"/broken.vst3"}, nullptr);
                // a second call while the first one runs
                srv.addPlugins({"/broken.vst3"}, nullptr);
                for (int i = 0; i < 500 && srv.getExcludeList().empty(); i++) {
                    Thread::sleep(10);
                }
            }
            {
                Server srv(json{{"ID", 999}});
                srv.loadConfig();
                expect(srv.getExcludeList().count("/broken.vst3") == 1);

                // quitting during the scan must not exclude it again
                srv.setPluginExcluded("/broken.vst3", false);
                srv.saveConfig();
                srv.signalThreadShouldExit();
                srv.addPlugins({"/broken.vst3"}, nullptr);
                Thread::sleep(500);
                expect(srv.getExcludeList().empty());
            }

            file.deleteFile();
        }

        beginTest("config migration");
        {
            TemporaryFile tmp;
            auto dir = tmp.getFile();
            dir.createDirectory();
            auto from = dir.getChildFile("old");
            auto to = dir.getChildFile("new/cfg");

            from.replaceWithText("old");
            Defaults::migrateConfigFile(from, to);
            expectEquals(to.loadFileAsString(), String("old"));
            expect(!from.exists());

            from.replaceWithText("older");
            Defaults::migrateConfigFile(from, to);
            expectEquals(to.loadFileAsString(), String("old"));
            expect(from.existsAsFile());

            // the target directory is a file, the copy fails
            Defaults::migrateConfigFile(from, to.getChildFile("cfg"));
            expectEquals(from.loadFileAsString(), String("older"));

            dir.deleteRecursively();

            // only server 0 takes over the old file, never touch files the user has
            File oldCfg(Defaults::SERVER_CONFIG_FILE_OLD);
            File cfg0(String(Defaults::SERVER_CONFIG_FILE).replace("{id}", ""));
            if (!oldCfg.exists() && !cfg0.exists()) {
                oldCfg.replaceWithText("old");
                Defaults::getConfigFileName(Defaults::ConfigServer, {{"id", "999"}});
                expect(oldCfg.existsAsFile());
                Defaults::getConfigFileName(Defaults::ConfigServer, {{"id", "0"}});
                expectEquals(cfg0.loadFileAsString(), String("old"));
                expect(!oldCfg.exists());
                cfg0.deleteFile();
            }
        }

        beginTest("sandbox socket paths differ per server ID");
        {
            auto path = [](const String& id) {
                return Defaults::getSocketPath(Defaults::SANDBOX_PLUGIN_SOCK, {{"id", id}, {"n", "65055"}})
                    .getFullPathName();
            };

            expect(path("998") != path("999"));
            // sun_path holds 104 bytes on macOS, including the terminating null
            expectLessThan((int)path("999").getNumBytesAsUTF8(), 104);
        }

        beginTest("a plugin that does not load fails the scan and gets blacklisted");
        {
            File cache(Defaults::getConfigFileName(Defaults::ConfigPluginCache, {{"id", "999"}}));
            File layouts(Defaults::getConfigFileName(Defaults::PluginLayouts, {{"id", "999"}}));
            cache.getParentDirectory().createDirectory();

            expect(!Server::scanPlugin("/nonexistent/broken.vst3", "VST3", 999));

            KnownPluginList plist;
            json playouts;
            Server::loadKnownPluginList(plist, playouts, 999);
            expect(plist.getBlacklistedFiles().contains("/nonexistent/broken.vst3"));
            // no layouts are known, but excluding a plugin erases from them
            expect(playouts.is_object());

            cache.deleteFile();
            layouts.deleteFile();
        }

        beginTest("allowed hosts");
        {
            StringArray allowed = {"192.168.1.*", "10.0.0.2", "fe80::1"};

            expect(Server::isHostAllowed("8.8.8.8", {}));
            expect(Server::isHostAllowed("192.168.1.20", allowed));
            expect(Server::isHostAllowed("::ffff:192.168.1.20", allowed));
            expect(Server::isHostAllowed("::FFFF:10.0.0.2", allowed));
            expect(Server::isHostAllowed("fe80::1", allowed));
            expect(Server::isHostAllowed("127.0.0.1", allowed));
            expect(Server::isHostAllowed("::ffff:127.0.0.1", allowed));
            expect(Server::isHostAllowed("::1", allowed));
            expect(!Server::isHostAllowed("192.168.2.20", allowed));
            expect(!Server::isHostAllowed("::ffff:10.0.0.20", allowed));
            expect(!Server::isHostAllowed("", allowed));
            for (auto& own : IPAddress::getAllAddresses()) {
                expect(Server::isHostAllowed("::ffff:" + own.toString(), allowed));
            }
        }

        beginTest("bind address");
        {
            String bindHost;

            expect(!Server::parseBindHost("192.168.1.999", bindHost));
            expectEquals(bindHost, String("::ffff:127.0.0.1"));
            expect(!Server::parseBindHost("localhost", bindHost));
            expectEquals(bindHost, String("::ffff:127.0.0.1"));
            expect(Server::parseBindHost("", bindHost));
            expectEquals(bindHost, String());
            expect(Server::parseBindHost("192.168.1.2", bindHost));
            expectEquals(bindHost, String("::ffff:192.168.1.2"));
        }
    }
};

static ServerConfigTest serverConfigTest;

}  // namespace e47

#endif  // _SERVERCONFIGTEST_HPP_
