/*
 * Copyright (c) 2022 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#include "ProcessorWindow.hpp"
#include "App.hpp"
#include "FakeDisplay.hpp"
#include "Server.hpp"
#include "Processor.hpp"
#include "Screen.h"

namespace e47 {

// Held while a free spot on the fake display is searched and taken, the plugin windows can be in several processes
struct PlacementLock {
    static InterProcessLock s_lock;
    const bool locked = s_lock.enter(2000);

    PlacementLock() {
        if (!locked) {
            setLogTagStatic("procwindow");
            logln("failed to lock the window placement, windows on the fake display could overlap");
        }
    }
    ~PlacementLock() {
        if (locked) {
            s_lock.exit();
        }
    }
};
InterProcessLock PlacementLock::s_lock("AudioGridderFakeDisplayPlacement");

static String getFakeDisplaySetting() {
    auto srv = getApp()->getServer();
    return nullptr != srv ? srv->getFakeDisplay() : String();
}

ProcessorWindow::ProcessorWindow(std::shared_ptr<Processor> proc, Thread::ThreadID tid, CaptureCallbackNative func,
                                 std::function<void()> onHide, int x, int y)
    : DocumentWindow(proc->getName(), Colours::lightgrey, DocumentWindow::closeButton),
      LogTag("procwindow"),
      m_processor(proc),
      m_tid(tid),
      m_callbackNative(func),
      m_callbackFFmpeg(nullptr),
      m_onHide(onHide),
      m_fakeDisplay(getFakeDisplaySetting()) {
    traceScope();
    initAsyncFunctors();
    if (m_fakeDisplay.isNotEmpty()) {
        // the base class could not see our style flags yet
        Component::addToDesktop(getDesktopWindowStyleFlags());
    }
    setBounds(x, y, 100, 100);
    logln("creating processor window for " << m_processor->getName() << "(channel=" << proc->getActiveWindowChannel()
                                           << ") at " << x << "x" << y);
    if (m_processor->hasEditor()) {
        createEditor();
    }
}

ProcessorWindow::ProcessorWindow(std::shared_ptr<Processor> proc, Thread::ThreadID tid, CaptureCallbackFFmpeg func,
                                 std::function<void()> onHide, int x, int y)
    : DocumentWindow(proc->getName(), Colours::lightgrey, DocumentWindow::closeButton),
      LogTag("procwindow"),
      m_processor(proc),
      m_tid(tid),
      m_callbackNative(nullptr),
      m_callbackFFmpeg(func),
      m_onHide(onHide),
      m_fakeDisplay(getFakeDisplaySetting()) {
    traceScope();
    initAsyncFunctors();
    if (m_fakeDisplay.isNotEmpty()) {
        // the base class could not see our style flags yet
        Component::addToDesktop(getDesktopWindowStyleFlags());
    }
    setBounds(x, y, 100, 100);
    logln("creating processor window for " << m_processor->getName() << " (channel=" << proc->getActiveWindowChannel()
                                           << ") at " << x << "x" << y);
    if (m_processor->hasEditor()) {
        createEditor();
    }
}

ProcessorWindow::~ProcessorWindow() {
    traceScope();
    logln("destroying processor window for " << m_processor->getName()
                                             << " (channel=" << m_processor->getActiveWindowChannel() << ")");
    stopAsyncFunctors();
    stopCapturing();
    if (m_editor != nullptr) {
        delete m_editor;
        m_editor = nullptr;
    } else if (m_processor->isClient()) {
        m_processor->hideEditor();
    }
    m_processor->setLastPosition(getPosition());
    FakeDisplay::useRealInput();
}

void ProcessorWindow::closeButtonPressed() {
    getApp()->hideEditor(m_tid);
    if (nullptr != m_onHide) {
        m_onHide();
    }
}

void ProcessorWindow::forgetEditor() {
    traceScope();
    // Allow a processor to delete his editor, so we should not delete it again
    m_editor = nullptr;
    stopCapturing();
}

juce::Rectangle<int> ProcessorWindow::getScreenCaptureRect() {
    traceScope();
    if (nullptr != m_processor) {
        bool fs = m_processor->isFullscreen();
        auto rect = fs ? m_totalRect : m_processor->getScreenBounds();
        if (!fs && m_processor->getAdditionalScreenCapturingSpace() > 0) {
            rect.setSize(rect.getWidth() + m_processor->getAdditionalScreenCapturingSpace(),
                         rect.getHeight() + m_processor->getAdditionalScreenCapturingSpace());
            if (rect.getRight() > m_totalRect.getRight()) {
                rect.setRight(m_totalRect.getRight());
            }
            if (rect.getBottom() > m_totalRect.getBottom()) {
                rect.setBottom(m_totalRect.getBottom());
            }
        }
        return rect;
    } else {
        logln("getScreenCaptureRect failed: no processor");
    }
    traceln("m_editor=" << (uint64)m_editor << " m_processor=" << String::toHexString((uint64)m_processor.get()));
    return m_screenCaptureRect;
}

bool ProcessorWindow::isFullyVisible() const {
    return m_totalRect.contains(m_screenCaptureRect);
}

void ProcessorWindow::updateScreenCaptureArea() {
    traceScope();
    // the display can be gone or duplicated without any change to the window
    if (m_isShowing && !keepOnFakeDisplay()) {
        leftFakeDisplay();
        return;
    }
    auto rect = getScreenCaptureRect();
    if (!rect.isEmpty()) {
        if (ScreenRecorder::isAvailable()) {
            if (nullptr != m_recorder && m_screenCaptureRect != rect &&
                (m_processor->isClient() || (m_processor->hasEditor() && nullptr != m_editor))) {
                traceln("updating area");
                m_screenCaptureRect = rect;
                m_recorder->stop();

                if (isFullyVisible()) {
                    record();
                } else {
                    if (auto onErr = getApp()->getWorkerErrorCallback(m_tid)) {
                        onErr(
                            "Screen capturing failed: The plugin window must be fully visible to be captured! "
                            "Move it fully onto the server's screen, or switch the capture mode in Settings.");
                    }
                    logln("error: can't resume capturing when plugin window not fully visible");
                }
            } else if (m_isShowing && !m_callbackNative && nullptr == m_recorder && m_screenCaptureRect != rect) {
                // the window was not fully visible when it was opened, so capturing has never been started
                startCapturing();
            }
        }
    } else {
        logln("error: can't update screen capture area with empty rect");
    }
}

void ProcessorWindow::startCapturing() {
    traceScope();
    if (auto srv = getApp()->getServer()) {
        if (!srv->getScreenCapturingOff()) {
            if (m_callbackNative) {
                startTimer(50);
            } else {
                m_screenCaptureRect = getScreenCaptureRect();
                if (!m_screenCaptureRect.isEmpty()) {
                    if (isFullyVisible()) {
                        if (ScreenRecorder::isAvailable()) {
                            record();
                        } else {
                            logln("error: no screen recorder");
                        }
                    } else {
                        if (auto onErr = getApp()->getWorkerErrorCallback(m_tid)) {
                            onErr(
                                "Screen capturing failed: The plugin window must be fully visible to be captured! "
                                "Move it fully onto the server's screen, or switch the capture mode in Settings.");
                        }
                        logln("error: can't start capturing when plugin window not fully visible");
                    }
                } else {
                    // when launching a plugin sandbox, it might take a little bit to ramp up the plugin editor, so we
                    // retry
                    bool retry = ++m_startCapturingRetry < 100;
                    logln("error: can't start screen capturing with empty rect ("
                          << (retry ? "retrying in 100ms" : "giving up") << ")");
                    if (retry) {
                        // skip if the window got hidden in the meantime
                        Timer::callAfterDelay(100, safeLambda([this] {
                                                  if (m_isShowing) {
                                                      startCapturing();
                                                  }
                                              }));
                    }
                }
            }
        }
    }
}

void ProcessorWindow::record() {
    if (nullptr != m_recorder) {
        m_recorder->stop();
    }
    m_recorder = std::make_shared<ScreenRecorder>();
    m_recorder->start(
        m_screenCaptureRect, m_callbackFFmpeg,
        [tid = m_tid](const String& err) {
            if (auto onErr = getApp()->getWorkerErrorCallback(tid)) {
                onErr("Screen capturing failed: " + err);
            }
        },
        m_fakeDisplay.isNotEmpty());
}

void ProcessorWindow::stopCapturing() {
    traceScope();
    if (m_callbackNative) {
        stopTimer();
    } else if (nullptr != m_recorder) {
        m_recorder->stop();
        m_recorder.reset();
    }
}

void ProcessorWindow::resized() {
    traceScope();
    DocumentWindow::resized();
    if (isVisible() && !keepOnFakeDisplay()) {
        leftFakeDisplay();
        return;
    }
    pushScreenBounds();
    updateScreenCaptureArea();
}

void ProcessorWindow::moved() {
    DocumentWindow::moved();
    // Windows moves the window to another monitor when the virtual one goes away
    if (isVisible() && !keepOnFakeDisplay()) {
        leftFakeDisplay();
        return;
    }
    pushScreenBounds();
    // don't record the old position until the next regular check, the real screen could be there now
    if (m_isShowing && m_fakeDisplay.isNotEmpty()) {
        updateScreenCaptureArea();
    }
}

void ProcessorWindow::parentSizeChanged() {
    DocumentWindow::parentSizeChanged();
    // the display setup has changed
    if (m_isShowing && m_fakeDisplay.isNotEmpty()) {
        // the same logical area can be somewhere else in physical pixels now, so restart the recorder in any case
        m_screenCaptureRect = {};
        updateScreenCaptureArea();
    }
}

int ProcessorWindow::getDesktopWindowStyleFlags() const {
    auto flags = DocumentWindow::getDesktopWindowStyleFlags();
    // the taskbar and Alt-Tab would show a preview of the window on the real screen
    return m_fakeDisplay.isEmpty() ? flags : flags & ~ComponentPeer::windowAppearsOnTaskbar;
}

bool ProcessorWindow::keepOnFakeDisplay() {
    if (m_fakeDisplay.isEmpty() || m_placing) {
        return true;
    }
    auto* disp = FakeDisplay::find(m_fakeDisplay);
    if (nullptr == disp) {
        return false;
    }
    m_totalRect = disp->totalArea;
    if (m_processor->isClient()) {
        // the sandbox process places the window
        return true;
    }
    bool visible = isVisible();
    // not under the pointer of a drag, the periodic check moves it after the release
    if (visible && FakeDisplay::isButtonHeld()) {
        return !FakeDisplay::isWindowOnOtherDisplay(getWindowHandle(), *disp);
    }
    // stay off the taskbar, unless the window only fits without it
    auto area = disp->userArea;
    if (getWidth() > area.getWidth() || getHeight() > area.getHeight()) {
        area = m_totalRect;
    }
    auto findSpot = [&] {
        return FakeDisplay::getFreePosition(area, getBounds(),
                                            FakeDisplay::getOtherPluginWindows(*disp, getWindowHandle()));
    };
    auto pos = findSpot();
    if (!visible || (pos && *pos != getPosition())) {
        const PlacementLock lock;
        pos = findSpot();
        if (pos && *pos != getPosition()) {
            const ScopedValueSetter<bool> placing(m_placing, true);
            setTopLeftPosition(*pos);
        }
    }
    // the logical position can be on another display than expected
    bool inside = FakeDisplay::isWindowInside(getWindowHandle(), *disp);
    if (!pos && visible && inside) {
        // it has grown, closing it would be worse than overlapping another one
        if (!m_noSpaceLogged) {
            logln("no free space on the fake display, the plugin window overlaps another one");
            m_noSpaceLogged = true;
        }
        return true;
    }
    m_noSpaceLogged = false;
    return pos && inside;
}

void ProcessorWindow::pushScreenBounds() {
    if (m_fakeDisplay.isEmpty() || !isVisible() || nullptr == m_editor) {
        return;
    }
    if (auto fn = getApp()->getWorkerBoundsCallback(m_tid)) {
        fn(m_processor->getScreenBounds());
    }
}

void ProcessorWindow::leftFakeDisplay() {
    Component::setVisible(false);
    m_isShowing = false;
    stopCapturing();
    if (m_processor->isClient()) {
        m_processor->hideEditor();
    }
    logln("error: the plugin window has no free space on the fake display or the display is gone");
    if (auto onErr = getApp()->getWorkerErrorCallback(m_tid)) {
        onErr("The plugin window was closed: the fake display is not connected or has no free space for it.");
    }
    MessageManager::callAsync([window = Component::SafePointer<ProcessorWindow>(this)] {
        if (nullptr != window) {
            window->closeButtonPressed();
        }
    });
}

void ProcessorWindow::bringToFront() {
    if (m_fakeDisplay.isEmpty()) {
        windowToFront(this);
    } else {
        // don't take the focus from the user of the server
        toFront(false);
    }
}

void ProcessorWindow::setVisible(bool b) {
    traceScope();
    // no other process may take the spot before this window is visible
    std::optional<PlacementLock> lock;
    if (b && m_fakeDisplay.isNotEmpty() && !m_processor->isClient()) {
        lock.emplace();
    }
    if (!b) {
        stopCapturing();
        if (m_processor->isClient()) {
            m_processor->hideEditor();
        }
        FakeDisplay::useRealInput();
    } else if (!keepOnFakeDisplay()) {
        leftFakeDisplay();
        return;
    }
    bool wasVisible = false;
    if (!m_processor->isClient()) {
        wasVisible = isVisible();
        Component::setVisible(b);
        if (b && !isVisible()) {
            // closed by leftFakeDisplay()
            return;
        }
    }
    lock.reset();
    if (b && !wasVisible) {
        if (m_processor->isClient()) {
            m_processor->showEditor(getX(), getY());
        } else {
            bringToFront();
        }
        m_startCapturingRetry = 0;
        logln("starting to capture from set visible");
        startCapturing();
    }
    m_isShowing = b;
    pushScreenBounds();
}

void ProcessorWindow::move(int x, int y) {
    setBounds(x, y, getWidth(), getHeight());
    if (m_processor->isClient() && m_isShowing) {
        m_processor->showEditor(x, y);
    }
}

void ProcessorWindow::toTop() {
    if (!m_isShowing) {
        // closed in the meantime, a sandbox would open it again
        return;
    }
    if (m_processor->isClient()) {
        m_processor->showEditor(getX(), getY());
    } else {
        bringToFront();
    }
}

void ProcessorWindow::captureWindow() {
    traceScope();
    if (m_editor == nullptr || m_processor->isClient()) {
        traceln("no editor");
        return;
    }
    // about once a second the whole check, there is no other periodic one in this capture mode
    if (m_isShowing && m_fakeDisplay.isNotEmpty() &&
        (nullptr == FakeDisplay::findCached(m_fakeDisplay) || (++m_captureTicks % 20 == 0 && !keepOnFakeDisplay()))) {
        leftFakeDisplay();
        return;
    }
    if (m_callbackNative) {
        m_screenCaptureRect = getScreenCaptureRect();
        // captureScreenNative returns null when the OS capture failed
        if (auto img = captureScreenNative(m_screenCaptureRect)) {
            m_callbackNative(img, m_screenCaptureRect.getWidth(), m_screenCaptureRect.getHeight());
        }
    } else {
        traceln("no callback");
    }
}

void ProcessorWindow::createEditor() {
    traceScope();

    juce::Rectangle<int> userRect;

    auto* disp = FakeDisplay::find(m_fakeDisplay);
    if (nullptr == disp) {
        // with a fake display setVisible() refuses to show the window here
        disp = Desktop::getInstance().getDisplays().getPrimaryDisplay();
    }
    if (nullptr != disp) {
        m_totalRect = disp->totalArea;
        userRect = disp->userArea;
    }

    if (m_processor->isClient()) {
        m_processor->showEditor(getX(), getY());
        m_startCapturingRetry = 0;
        startCapturing();
    } else {
        if (m_fakeDisplay.isNotEmpty()) {
            FakeDisplay::installHooks();
        }
        m_editor = m_processor->createEditorIfNeeded();
        if (nullptr != m_editor) {
            setContentNonOwned(m_editor, true);
            bool slm = false;
            bool wot = false;
            int offX = 0, offY = 0;
            if (auto srv = getApp()->getServer()) {
                slm = srv->getScreenLocalMode();
                wot = srv->getPluginWindowsOnTop();
                offX = srv->getPluginWindowX();
                offY = srv->getPluginWindowY();
            }
            if (slm) {
                setTopLeftPosition({getX(), getY()});
            } else {
                // keep the window inside the user area, the capture rect follows the window position
                auto maxX = jmax(userRect.getX(), userRect.getRight() - getWidth());
                auto maxY = jmax(userRect.getY(), userRect.getBottom() - getHeight());
                setTopLeftPosition(jlimit(userRect.getX(), maxX, userRect.getX() + offX),
                                   jlimit(userRect.getY(), maxY, userRect.getY() + offY));
            }
            if (wot) {
                setAlwaysOnTop(true);
            }
        } else {
            logln("failed to create editor");
        }
    }
}

}  // namespace e47
