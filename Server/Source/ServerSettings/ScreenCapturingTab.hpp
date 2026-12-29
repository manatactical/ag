/*
* Copyright (c) 2024 Andreas Pohl
* Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
*
* Author: Kieran Coulter
*/

#pragma once

#include <JuceHeader.h>
#include "TabCommon.h"

namespace e47 {

class ScreenCapturingTab : public juce::Component
{
  public:
    ScreenCapturingTab(CaptureSettings captureSettings);
    void paint (Graphics& g) override;
    void resized() override;
    int getModeSelectedId() { return m_screenCapturingMode.getSelectedId(); }
    int getQualitySelectedId() { return m_screenCapturingQuality.getSelectedId(); }
    bool getWindowsOnTopEnabled() { return m_pluginWindowsOnTop.getToggleState(); }
    bool getDiffDetectionEnabled() { return m_screenDiffDetection.getToggleState(); }
    String getJpgQualityText() { return m_screenJpgQuality.getText(); }
    String getMouseOffsetXYText() { return m_screenMouseOffsetXY.getText(); }
    String getWindowOffsetXYText() { return m_pluginWindowOffsetXY.getText(); }
    String getFakeDisplay() {
        auto i = m_fakeDisplay.getSelectedId() - 1;
        return isPositiveAndBelow(i, m_fakeDisplayIds.size()) ? m_fakeDisplayIds[i] : m_fakeDisplayPrevious;
    }
  private:
    static constexpr int INSTALL_MONITOR_ITEM = 10000;

    void fillFakeDisplays(const String& selected);
    void installVirtualMonitor();

    ComboBox m_screenCapturingMode, m_screenCapturingQuality, m_fakeDisplay;
    StringArray m_fakeDisplayIds;
    String m_fakeDisplayPrevious;
    ToggleButton m_pluginWindowsOnTop, m_screenDiffDetection;
    TextEditor m_screenJpgQuality, m_screenMouseOffsetXY, m_pluginWindowOffsetXY;
    Label m_screenCapturingModeLbl, m_screenCapturingQualityLbl, m_pluginWindowsOnTopLbl,
          m_screenDiffDetectionLbl, m_screenJpgQualityLbl, m_screenMouseOffsetXYLbl, m_pluginWindowOffsetXYLbl,
          m_fakeDisplayLbl;
};

}  // namespace e47
