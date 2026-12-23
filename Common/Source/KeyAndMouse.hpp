/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef KeyAndMouse_hpp
#define KeyAndMouse_hpp

#include <stdint.h>
#include <string>
#include <unordered_map>

#include "KeyAndMouseCommon.hpp"

namespace e47 {

static inline bool isShiftKey(uint16_t kc) { return kc == 0x38; }
static inline bool isControlKey(uint16_t kc) { return kc == 0x3B; }
static inline bool isAltKey(uint16_t kc) { return kc == 0x3A; }
static inline bool isCommandKey(uint16_t kc) { return kc == 0x37; }
static inline bool isCopyKey(uint16_t kc) { return kc == COPYKEY; }
static inline bool isPasteKey(uint16_t kc) { return kc == PASTEKEY; }
static inline bool isCutKey(uint16_t kc) { return kc == CUTKEY; }
static inline bool isSelectAllKey(uint16_t kc) { return kc == SELECTALLKEY; }

void setShiftKey(uint64_t& flags);
void setControlKey(uint64_t& flags);
void setAltKey(uint64_t& flags);
// Command on macOS, Control elsewhere
void setCommandKey(uint64_t& flags);
void setCopyKeys(uint16_t& key, uint64_t& flags);
void setPasteKeys(uint16_t& key, uint64_t& flags);
void setCutKeys(uint16_t& key, uint64_t& flags);
void setSelectAllKeys(uint16_t& key, uint64_t& flags);

// Turns the key codes of a Key message into a key and modifier flags. Returns false if there is no key to press.
bool decodeKeys(const uint16_t* codes, int num, uint16_t& key, uint64_t& flags);

void mouseEvent(MouseEvType t, float x, float y, uint64_t flags = 0);
void mouseScrollEvent(float x, float y, float deltaX, float deltaY, bool isSmooth, uint64_t flags = 0);
#ifdef JUCE_WINDOWS
// Virtual key code of a client key code, 0 if there is none
uint16_t getVK(uint16_t keyCode);
#endif

void keyEventDown(uint16_t keyCode, uint64_t flags = 0, bool currentProcessOnly = false, void* nativeHandle = nullptr);
void keyEventUp(uint16_t keyCode, uint64_t flags = 0, bool currentProcessOnly = false, void* nativeHandle = nullptr);

}  // namespace e47

#endif /* KeyAndMouse_hpp */
