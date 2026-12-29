/*
 * Copyright (c) 2026 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _CORNERPOSITIONTEST_HPP_
#define _CORNERPOSITIONTEST_HPP_

#include <JuceHeader.h>

#include "FakeDisplay.hpp"

namespace e47 {

class CornerPositionTest : UnitTest {
  public:
    CornerPositionTest() : UnitTest("Virtual Monitor Position") {}

    void runTest() override {
        beginTest("the virtual monitor touches the real ones in points only");
        // next to the primary display first
        check({{0, 0, 1920, 1080}}, {1920, 1080});
        check({{1920, 0, 2560, 1440}, {0, 0, 1920, 1080}}, {-3840, 1080});
        check({{0, 0, 1920, 1080}, {-1280, -200, 1280, 1024}}, {1920, 1080});
        check({{0, 0, 1920, 1080}, {0, 1080, 1920, 1200}}, {1920, -2160});
        expect(!FakeDisplay::touchesInPointsOnly({1920, 1079, 100, 100}, {{0, 0, 1920, 1080}}));
        expect(!FakeDisplay::touchesInPointsOnly({1919, 1080, 100, 100}, {{0, 0, 1920, 1080}}));
        expect(FakeDisplay::touchesInPointsOnly({1920, 1080, 100, 100}, {{0, 0, 1920, 1080}}));

        beginTest("plugin windows do not overlap");
        juce::Rectangle<int> area(-1000, -500, 1000, 500), wanted(-1000, -500, 400, 300);
        checkFree(area, wanted, {}, wanted.getPosition());
        checkFree(area, wanted.translated(-50, 900), {}, juce::Point<int>(-1000, -300));
        // touching edges is not an overlap
        checkFree(area, wanted, {{-600, -500, 400, 300}}, wanted.getPosition());
        checkFree(area, wanted, {wanted}, juce::Point<int>(-600, -500));
        // the row is full
        checkFree(area, wanted.withHeight(200), {{-1000, -500, 400, 200}, {-600, -500, 400, 200}},
                  juce::Point<int>(-1000, -300));
        checkFree(area, wanted, {{-1000, -500, 700, 500}}, std::nullopt);
        checkFree(area, wanted.withWidth(1001), {}, std::nullopt);
        checkFree(area, wanted.withHeight(501), {}, std::nullopt);
    }

  private:
    void checkFree(juce::Rectangle<int> area, juce::Rectangle<int> wanted,
                   const std::vector<juce::Rectangle<int>>& others, std::optional<juce::Point<int>> expected) {
        auto pos = FakeDisplay::getFreePosition(area, wanted, others);
        expect(pos == expected, pos ? pos->toString() : "none");
    }

    void check(const std::vector<juce::Rectangle<int>>& displays, juce::Point<int> expected) {
        auto positions = FakeDisplay::getCornerPositions(displays, 3840, 2160);
        expect(!positions.empty() && positions[0] == expected, positions.empty() ? "none" : positions[0].toString());
        for (auto& pos : positions) {
            juce::Rectangle<int> fake(pos.x, pos.y, 3840, 2160);
            for (auto& d : displays) {
                expect(!d.intersects(fake));
                bool sideBySide = (d.getRight() == fake.getX() || d.getX() == fake.getRight()) &&
                                  d.getY() < fake.getBottom() && fake.getY() < d.getBottom();
                bool stacked = (d.getBottom() == fake.getY() || d.getY() == fake.getBottom()) &&
                               d.getX() < fake.getRight() && fake.getX() < d.getRight();
                expect(!sideBySide && !stacked);
            }
        }
    }
};

static CornerPositionTest cornerPositionTest;

}  // namespace e47

#endif  // _CORNERPOSITIONTEST_HPP_
