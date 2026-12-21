#ifndef _KEYANDMOUSETEST_HPP_
#define _KEYANDMOUSETEST_HPP_

#include <JuceHeader.h>

#include "KeyAndMouse.hpp"

namespace e47 {

class KeyAndMouseTest : public UnitTest {
  public:
    KeyAndMouseTest() : UnitTest("KeyAndMouse") {}

    void runTest() override {
        uint16_t key = 0;
        uint64_t flags = 0, expected = 0;

        beginTest("modifiers only or no keys press nothing");
        const uint16_t mods[] = {getKeyCode("Shift"), getKeyCode("Command")};
        expect(!decodeKeys(mods, 2, key, flags));
        expect(!decodeKeys(nullptr, 0, key, flags));

        beginTest("Command is a modifier");
        const uint16_t undo[] = {getKeyCode("Command"), getKeyCode("Z")};
        setCommandKey(expected);
        expect(decodeKeys(undo, 2, key, flags));
        expectEquals((int)key, (int)getKeyCode("Z"));
        expect(flags == expected);

        beginTest("A has key code 0 and is still a key");
        const uint16_t a[] = {getKeyCode("A")};
        expect(decodeKeys(a, 1, key, flags));
        expectEquals((int)key, 0);

        beginTest("shifted symbols arrive as shift and their base key");
        const std::pair<const char*, const char*> shifted[] = {
            {"!", "1"}, {"@", "2"}, {"#", "3"}, {"$", "4"},  {"%", "5"}, {"^", "6"}, {"&", "7"},
            {"*", "8"}, {"(", "9"}, {")", "0"}, {"_", "-"},  {"+", "="}, {"{", "["}, {"}", "]"},
            {"|", "\\"}, {":", ";"}, {"\"", "'"}, {"<", ","}, {">", "."}, {"?", "/"}, {"~", "`"}};
        for (auto& [symbol, base] : shifted) {
            expect(isShiftedSymbol(symbol), symbol);
            expect(!isShiftedSymbol(base), base);
            const uint16_t codes[] = {getKeyCode("Shift"), getKeyCode(symbol)};
            expected = 0;
            setShiftKey(expected);
            expect(decodeKeys(codes, 2, key, flags), symbol);
            expectEquals((int)key, (int)getKeyCode(base), symbol);
            expect(flags == expected, symbol);
        }

        beginTest("key map");
        expectEquals((int)getKeyCode("["), 0x21);
        expectEquals((int)getKeyCode("{"), 0x21);
        expectEquals((int)getKeyCode("]"), 0x1E);
        expectEquals((int)getKeyCode("}"), 0x1E);
        for (auto& k : VKeyMap) {
            expectEquals(String(getKeyName((uint16_t)k.second)), String(k.first), "duplicate key code");
        }
    }
};

static KeyAndMouseTest keyAndMouseTest;

}  // namespace e47

#endif  // _KEYANDMOUSETEST_HPP_
