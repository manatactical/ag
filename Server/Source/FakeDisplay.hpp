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
// Everything here has to be called on the message thread, except installDriver() (runs in its own elevated process) and
// installVirtualMonitor() (blocks, call it on a background thread).
namespace e47::FakeDisplay {

struct Monitor {
    String id;  // stable device interface path
    String name;
    juce::Rectangle<int> physicalBounds;
};

// Part of the id of the monitor of the bundled driver
static constexpr const char* VIRTUAL_MONITOR_ID = "MTT1337";

// The connected monitors that can be used: never the primary one or one that is duplicated with another monitor.
std::vector<Monitor> getMonitors();

// True if rect neither overlaps one of the displays nor shares more than a single corner point with it, so that the
// mouse does not slide over.
bool touchesInPointsOnly(juce::Rectangle<int> rect, const std::vector<juce::Rectangle<int>>& displays);

// Top left corners for a virtual monitor of the given size that touch a display diagonally, best one first: at the
// primary display, JUCE derives the positions of all displays from it.
std::vector<juce::Point<int>> getCornerPositions(const std::vector<juce::Rectangle<int>>& displays, int width,
                                                 int height);

// Where a window with the wanted bounds goes in the area without overlapping the others: the wanted position if it is
// free, else the first free spot from top to bottom and left to right. Empty if there is none.
std::optional<juce::Point<int>> getFreePosition(juce::Rectangle<int> area, juce::Rectangle<int> wanted,
                                                const std::vector<juce::Rectangle<int>>& others);

// Marks own (a HWND) as a plugin window and returns the logical bounds of the other visible plugin windows on the
// display, of all processes.
std::vector<juce::Rectangle<int>> getOtherPluginWindows(const Displays::Display& disp, void* own);

// Checks of a plugin window (a HWND) by its real position
bool isWindowInside(void* hwnd, const Displays::Display& disp);
bool isWindowOnOtherDisplay(void* hwnd, const Displays::Display& disp);
// True while a posted mouse button is held down in this process
bool isButtonHeld();

// Moves the virtual monitor, and only that one, back to a corner if the display layout has changed.
void keepInCorner(const String& id);

#ifdef JUCE_WINDOWS
// The part of the installation that needs admin rights. Returns 0 or a Windows error code.
int installDriver();

// Installs the bundled driver if needed, places its monitor and sets its scaling to 100%, which takes an undocumented
// Windows API. Returns the monitor id, or an empty string and err.
String installVirtualMonitor(String& err);
bool isInstalling();
#endif

// Returns nullptr if the monitor is not connected (or not usable anymore).
const Displays::Display* find(const String& id);
// The same, but up to a second old: for every mouse move
const Displays::Display* findCached(const String& id);

// Lets the plugins of this process see the posted input instead of the real mouse and keyboard.
void installHooks();

// Go back to the real mouse and keyboard until the next posted input arrives.
void useRealInput();

// The position is in logical screen coordinates. Input outside of the monitor is dropped. Buttons and keys are tracked
// per client, any value that is unique for it.
void mouseEvent(const String& id, const void* client, MouseEvType t, Point<float> pos, uint64_t flags = 0);
void mouseScrollEvent(const String& id, const void* client, Point<float> pos, float deltaX, float deltaY,
                      uint64_t flags = 0);
void keyEvent(const String& id, const void* client, uint16_t keyCode, uint64_t flags = 0);
void removeClient(const void* client);

}  // namespace e47::FakeDisplay

#endif /* FakeDisplay_hpp */
