/*
 * Copyright (c) 2024 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Kieran Coulter
 */

#include "ScreenCapturingTab.hpp"
#include "FakeDisplay.hpp"
#include "ScreenRecorder.hpp"

namespace e47 {

ScreenCapturingTab::ScreenCapturingTab(CaptureSettings captureSettings) {
    String tooltip;
    int row = 0;

    tooltip << "FFmpeg: Use FFmpeg for screen capturing. This is recommended as it gives best quality at lowest "
               "bandwidth costs."
            << newLine << newLine;
    tooltip << "Legacy: This mode takes screenshots every 50ms. Use this only if FFmpeg does not work for you."
            << newLine << newLine;
    tooltip << "Disabled (Local Mode): If you run AG server and your DAW on the same computer you should enable this "
               "mode. It positions the plugin windows next to the AG plugin window and allows you to open multiple "
               "plugin windows at the same time."
            << newLine << newLine;
    tooltip << "Disabled: No screen capturing.";
    m_screenCapturingModeLbl.setText("Screen Capturing Mode:", NotificationType::dontSendNotification);
    m_screenCapturingModeLbl.setBounds(getLabelBounds(row));
    m_screenCapturingModeLbl.setTooltip(tooltip);
    addAndMakeVisible(m_screenCapturingModeLbl);

    m_screenCapturingMode.setBounds(getWideFieldBounds(row));
    m_screenCapturingMode.setTooltip(tooltip);
    m_screenCapturingMode.addItem("FFmpeg", 1);
    // m_screenCapturingMode.addItem("FFmpeg (mjpeg)", 2);
    m_screenCapturingMode.addItem("Legacy", 3);
    m_screenCapturingMode.addItem("Disabled (Local Mode)", 4);
    m_screenCapturingMode.addItem("Disabled", 5);
    int mode = 1;
    if (captureSettings.capOff) {
        if (captureSettings.localMode) {
            mode = 4;
        } else {
            mode = 5;
        }
    } else if (!captureSettings.capFFmpeg) {
        mode = 3;
    }
    // else {
    //    switch (captureSettings.capFFmpegEncoder) { //TODO: NOTE: This struct element doesn't exist yet
    //        case ScreenRecorder::WEBP:
    //            mode = 1;
    //            break;
    //        case ScreenRecorder::MJPEG:
    //            mode = 2;
    //            break;
    //    }
    //}
    m_screenCapturingMode.setSelectedId(mode, NotificationType::dontSendNotification);
    m_screenCapturingMode.onChange = [this] {
        switch (m_screenCapturingMode.getSelectedId()) {
            case 1:
            case 2:
                m_screenCapturingQualityLbl.setAlpha(1);
                m_screenCapturingQuality.setAlpha(1);
                m_screenCapturingQuality.setEnabled(true);

                m_pluginWindowsOnTopLbl.setAlpha(0.5);
                m_pluginWindowsOnTop.setEnabled(false);
                m_pluginWindowsOnTop.setAlpha(0.5);

                m_screenDiffDetectionLbl.setAlpha(0.5);
                m_screenDiffDetection.setEnabled(false);
                m_screenDiffDetection.setAlpha(0.5);

                m_screenJpgQualityLbl.setAlpha(0.5);
                m_screenJpgQuality.setEnabled(false);
                m_screenJpgQuality.setAlpha(0.5);
                break;
            case 3:
                m_screenDiffDetectionLbl.setAlpha(1);
                m_screenDiffDetection.setEnabled(true);
                m_screenDiffDetection.setAlpha(1);

                m_screenJpgQualityLbl.setAlpha(1);
                m_screenJpgQuality.setEnabled(true);
                m_screenJpgQuality.setAlpha(1);

                m_screenCapturingQualityLbl.setAlpha(0.5);
                m_screenCapturingQuality.setAlpha(0.5);
                m_screenCapturingQuality.setEnabled(false);

                m_pluginWindowsOnTopLbl.setAlpha(0.5);
                m_pluginWindowsOnTop.setEnabled(false);
                m_pluginWindowsOnTop.setAlpha(0.5);

                if (nullptr != m_screenDiffDetection.onClick) {
                    m_screenDiffDetection.onClick();
                }
                break;
            case 4:
            case 5:
                m_screenCapturingQualityLbl.setAlpha(0.5);
                m_screenCapturingQuality.setAlpha(0.5);
                m_screenCapturingQuality.setEnabled(false);

                m_pluginWindowsOnTopLbl.setAlpha(1);
                m_pluginWindowsOnTop.setEnabled(true);
                m_pluginWindowsOnTop.setAlpha(1);

                m_screenDiffDetectionLbl.setAlpha(0.5);
                m_screenDiffDetection.setEnabled(false);
                m_screenDiffDetection.setAlpha(0.5);

                m_screenJpgQualityLbl.setAlpha(0.5);
                m_screenJpgQuality.setEnabled(false);
                m_screenJpgQuality.setAlpha(0.5);
                break;
        }
    };
    m_screenCapturingMode.onChange();
    m_screenCapturingMode.setTitle(m_screenCapturingModeLbl.getText());
    addAndMakeVisible(m_screenCapturingMode);

    tooltip.clear();
    row++;

    m_screenCapturingQualityLbl.setText("Screen Capturing Quality:", NotificationType::dontSendNotification);
    m_screenCapturingQualityLbl.setBounds(getLabelBounds(row));
    addAndMakeVisible(m_screenCapturingQualityLbl);

    m_screenCapturingQuality.setBounds(getWideFieldBounds(row));
    m_screenCapturingQuality.addItem("High", ScreenRecorder::ENC_QUALITY_HIGH + 1);
    m_screenCapturingQuality.addItem("Medium", ScreenRecorder::ENC_QUALITY_MEDIUM + 1);
    m_screenCapturingQuality.addItem("Low", ScreenRecorder::ENC_QUALITY_LOW + 1);
    m_screenCapturingQuality.setSelectedId(captureSettings.FFmpegQuality + 1);
    m_screenCapturingQuality.setTitle(m_screenCapturingQualityLbl.getText());
    addAndMakeVisible(m_screenCapturingQuality);

    row++;

    m_screenDiffDetectionLbl.setText("Legacy Diff Detection:", NotificationType::dontSendNotification);
    m_screenDiffDetectionLbl.setBounds(getLabelBounds(row));
    addAndMakeVisible(m_screenDiffDetectionLbl);

    m_screenDiffDetection.setBounds(getCheckBoxBounds(row));
    m_screenDiffDetection.setToggleState(captureSettings.diffDetect, NotificationType::dontSendNotification);
    m_screenDiffDetection.onClick = [this] {
        if (m_screenCapturingMode.getSelectedId() == 3) {
            if (m_screenDiffDetection.getToggleState()) {
                m_screenJpgQualityLbl.setAlpha(0.5);
                m_screenJpgQuality.setEnabled(false);
                m_screenJpgQuality.setAlpha(0.5);
            } else {
                m_screenJpgQualityLbl.setAlpha(1);
                m_screenJpgQuality.setEnabled(true);
                m_screenJpgQuality.setAlpha(1);
            }
        }
    };
    m_screenDiffDetection.onClick();
    m_screenDiffDetection.setTitle(m_screenDiffDetectionLbl.getText());
    addAndMakeVisible(m_screenDiffDetection);

    row++;

    m_screenJpgQualityLbl.setText("Legacy Quality (0.1-1.0):", NotificationType::dontSendNotification);
    m_screenJpgQualityLbl.setBounds(getLabelBounds(row));
    addAndMakeVisible(m_screenJpgQualityLbl);

    String q;
    q << captureSettings.screenQuality;
    m_screenJpgQuality.setText(q);
    m_screenJpgQuality.setBounds(getFieldBounds(row));
    m_screenJpgQuality.setTitle(m_screenJpgQualityLbl.getText());
    addAndMakeVisible(m_screenJpgQuality);

    row++;

    m_pluginWindowsOnTopLbl.setText("Keep Plugin Windows on Top:", NotificationType::dontSendNotification);
    m_pluginWindowsOnTopLbl.setBounds(getLabelBounds(row));
    addAndMakeVisible(m_pluginWindowsOnTopLbl);

    m_pluginWindowsOnTop.setToggleState(captureSettings.winOnTop, NotificationType::dontSendNotification);
    m_pluginWindowsOnTop.setBounds(getCheckBoxBounds(row));
    m_pluginWindowsOnTop.setTitle(m_pluginWindowsOnTopLbl.getText());
    addAndMakeVisible(m_pluginWindowsOnTop);

    row++;

    m_screenMouseOffsetXYLbl.setText("Mouse Offset Correction:", NotificationType::dontSendNotification);
    m_screenMouseOffsetXYLbl.setBounds(getLabelBounds(row));
    addAndMakeVisible(m_screenMouseOffsetXYLbl);

    m_screenMouseOffsetXY.setBounds(getWideFieldBounds(row));
    m_screenMouseOffsetXY.setText(String(captureSettings.offsetX) + "x" + String(captureSettings.offsetY));
    m_screenMouseOffsetXY.setInputFilter(new TextEditor::LengthAndCharacterRestriction(11, "0123456789x-,"), true);
    m_screenMouseOffsetXY.setTitle(m_screenMouseOffsetXYLbl.getText());
    addAndMakeVisible(m_screenMouseOffsetXY);

    row++;

    tooltip << "Moves plugin windows away from the top left corner of the screen, so that popups that open to the "
               "left of or above the window stay visible. Not used in Local Mode.";
    m_pluginWindowOffsetXYLbl.setText("Plugin Window Offset (XxY):", NotificationType::dontSendNotification);
    m_pluginWindowOffsetXYLbl.setBounds(getLabelBounds(row));
    m_pluginWindowOffsetXYLbl.setTooltip(tooltip);
    addAndMakeVisible(m_pluginWindowOffsetXYLbl);

    m_pluginWindowOffsetXY.setBounds(getWideFieldBounds(row));
    m_pluginWindowOffsetXY.setText(String(captureSettings.windowX) + "x" + String(captureSettings.windowY));
    m_pluginWindowOffsetXY.setInputFilter(new TextEditor::LengthAndCharacterRestriction(11, "0123456789x"), true);
    m_pluginWindowOffsetXY.setTooltip(tooltip);
    m_pluginWindowOffsetXY.setTitle(m_pluginWindowOffsetXYLbl.getText());
    addAndMakeVisible(m_pluginWindowOffsetXY);

    tooltip.clear();
    row++;

    tooltip << "Open the plugin windows on a virtual monitor, so that nobody at the server can see them, and control "
               "them without moving the mouse of the server. This needs a virtual display driver. Plugin windows do "
               "not open while the monitor is missing.";
#ifdef JUCE_WINDOWS
    tooltip
        << newLine << newLine
        << "\"Install virtual monitor...\" installs the bundled driver, which needs admin rights once. Save applies "
           "the new monitor.";
#endif

    m_fakeDisplayLbl.setText("Fake Display:", NotificationType::dontSendNotification);
    m_fakeDisplayLbl.setBounds(getLabelBounds(row));
    m_fakeDisplayLbl.setTooltip(tooltip);
    addAndMakeVisible(m_fakeDisplayLbl);

    fillFakeDisplays(captureSettings.fakeDisplay);
    m_fakeDisplay.onChange = [this] {
        if (m_fakeDisplay.getSelectedId() == INSTALL_MONITOR_ITEM) {
            installVirtualMonitor();
        } else {
            m_fakeDisplayPrevious = getFakeDisplay();
        }
    };
    m_fakeDisplay.setBounds(getWideFieldBounds(row));
    m_fakeDisplay.setTooltip(tooltip);
    m_fakeDisplay.setTitle(m_fakeDisplayLbl.getText());
    addAndMakeVisible(m_fakeDisplay);
}

void ScreenCapturingTab::fillFakeDisplays(const String& selected) {
    m_fakeDisplay.clear(NotificationType::dontSendNotification);
    m_fakeDisplayIds.clear();
    m_fakeDisplayIds.add({});
    m_fakeDisplay.addItem("Off", 1);
    bool hasVirtualMonitor = false;
    for (auto& mon : FakeDisplay::getMonitors()) {
        hasVirtualMonitor = hasVirtualMonitor || mon.id.contains(FakeDisplay::VIRTUAL_MONITOR_ID);
        m_fakeDisplayIds.add(mon.id);
        auto& b = mon.physicalBounds;
        m_fakeDisplay.addItem(mon.name + " (" + String(b.getWidth()) + "x" + String(b.getHeight()) + " at " +
                                  b.getPosition().toString() + ")",
                              m_fakeDisplayIds.size());
    }
    if (!m_fakeDisplayIds.contains(selected)) {
        m_fakeDisplayIds.add(selected);
        m_fakeDisplay.addItem("Configured monitor (not connected)", m_fakeDisplayIds.size());
    }
#ifdef JUCE_WINDOWS
    if (FakeDisplay::isInstalling()) {
        m_fakeDisplay.addItem("Installing virtual monitor...", INSTALL_MONITOR_ITEM);
        m_fakeDisplay.setItemEnabled(INSTALL_MONITOR_ITEM, false);
    } else if (!hasVirtualMonitor) {
        m_fakeDisplay.addItem("Install virtual monitor...", INSTALL_MONITOR_ITEM);
    }
#else
    ignoreUnused(hasVirtualMonitor);
#endif
    m_fakeDisplay.setSelectedId(m_fakeDisplayIds.indexOf(selected) + 1, NotificationType::dontSendNotification);
    m_fakeDisplayPrevious = selected;
}

void ScreenCapturingTab::installVirtualMonitor() {
#ifdef JUCE_WINDOWS
    m_fakeDisplay.setEnabled(false);
    std::thread([tab = Component::SafePointer<ScreenCapturingTab>(this)] {
        String err;
        auto id = FakeDisplay::installVirtualMonitor(err);
        MessageManager::callAsync([tab, id, err] {
            if (nullptr != tab) {
                tab->fillFakeDisplays(id.isNotEmpty() ? id : tab->m_fakeDisplayPrevious);
                tab->m_fakeDisplay.setEnabled(true);
            }
            if (err.isNotEmpty()) {
                AlertWindow::showMessageBoxAsync(AlertWindow::WarningIcon, "Virtual Monitor", err, "OK");
            }
        });
    }).detach();
#endif
}

void ScreenCapturingTab::paint(Graphics& g) {
    auto bgColour = LookAndFeel::getDefaultLookAndFeel().findColour(ResizableWindow::backgroundColourId);
    g.setColour(bgColour);
}

void ScreenCapturingTab::resized() {}

}  // namespace e47