/*
 * Copyright (c) 2026 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef FakeDisplay_hpp
#define FakeDisplay_hpp

#include <JuceHeader.h>

#include "KeyAndMouseCommon.hpp"

// Shows and controls plugin windows on a virtual monitor nobody at the server can see. Input is posted to the windows
// as messages, so the real mouse cursor and the real keyboard focus are never touched. Windows only.
//
// Everything here has to be called on the message thread.
namespace e47::FakeDisplay {

struct Monitor {
    String id;  // stable device interface path
    String name;
    juce::Rectangle<int> physicalBounds;
};

// The connected monitors that can be used: never the primary one or one that is duplicated with another monitor.
std::vector<Monitor> getMonitors();

// Returns nullptr if the monitor is not connected (or not usable anymore).
const Displays::Display* find(const String& id);
// The same, but up to a second old: for every mouse move
const Displays::Display* findCached(const String& id);

// Lets the plugins of this process see the posted input instead of the real mouse and keyboard.
void installHooks();

// Go back to the real mouse and keyboard until the next posted input arrives.
void useRealInput();

// The position is in logical screen coordinates. Input outside of the monitor is dropped.
void mouseEvent(const String& id, MouseEvType t, Point<float> pos, uint64_t flags = 0);
void mouseScrollEvent(const String& id, Point<float> pos, float deltaX, float deltaY, uint64_t flags = 0);
void keyEvent(const String& id, uint16_t keyCode, uint64_t flags = 0);

}  // namespace e47::FakeDisplay

#endif /* FakeDisplay_hpp */
