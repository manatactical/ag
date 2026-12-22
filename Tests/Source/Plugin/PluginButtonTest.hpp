/*
 * Copyright (c) 2022 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _PLUGINBUTTONTEST_HPP_
#define _PLUGINBUTTONTEST_HPP_

#include <JuceHeader.h>

#include "PluginButton.hpp"

namespace e47 {

class PluginButtonTest : public UnitTest {
  public:
    PluginButtonTest() : UnitTest("PluginButton") {}

    void runTest() override {
        beginTest("Only a mouse click acts on the area under the mouse");
        for (auto area : {PluginButton::MAIN, PluginButton::BYPASS, PluginButton::MOVE_DOWN, PluginButton::MOVE_UP,
                          PluginButton::DELETE}) {
            expect(PluginButton::getActivationArea({}, area) == PluginButton::MAIN);
            expect(PluginButton::getActivationArea(ModifierKeys(ModifierKeys::shiftModifier), area) ==
                   PluginButton::MAIN);
            expect(PluginButton::getActivationArea(ModifierKeys(ModifierKeys::leftButtonModifier), area) == area);
            expect(PluginButton::getActivationArea(ModifierKeys(ModifierKeys::rightButtonModifier), area) == area);
        }

        beginTest("The accessible name includes the state");
        PluginButton b("id", "name");
        expectEquals(b.getAccessibleName(), String("name"));
        b.setButtonText("! ( name )");
        expectEquals(b.getAccessibleName(), String("name, failed, bypassed"));
        b.setButtonText("name");
        b.setActive(true);
        b.setEnabled(false);
        expectEquals(b.getAccessibleName(), String("name, open, not connected"));
        b.setTitle("Add plugin");
        expectEquals(b.getAccessibleName(), String("Add plugin"));
    }
};

static PluginButtonTest pluginButtonTest;

}  // namespace e47

#endif  // _PLUGINBUTTONTEST_HPP_
