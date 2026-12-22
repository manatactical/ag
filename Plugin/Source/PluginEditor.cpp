/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#include "PluginEditor.hpp"
#include "Images.hpp"
#include "NewServerWindow.hpp"
#include "PluginProcessor.hpp"
#include "Version.hpp"
#include "PluginSearchWindow.hpp"

namespace e47 {

PluginEditor::PluginEditor(PluginProcessor& p)
    : AudioProcessorEditor(&p), m_processor(p), m_newPluginButton("", "newPlug", false), m_genericEditor(p) {
    setLogTagSource(&m_processor.getClient());
    traceScope();
    initAsyncFunctors();
    logln("creating editor");

    addAndMakeVisible(m_srvIcon);
    m_srvIcon.setTitle("Server menu");
    m_srvIcon.onPress = [this] { showServerMenu(); };
    m_srvIcon.setImage(ImageCache::getFromMemory(Images::server_png, Images::server_pngSize));
    m_srvIcon.setAlpha(0.5);
    m_srvIcon.setBounds(5, 5, 20, 20);
    m_srvIcon.addMouseListener(this, true);

    addAndMakeVisible(m_settingsIcon);
    m_settingsIcon.setTitle("Settings menu");
    m_settingsIcon.onPress = [this] { showSettingsMenu(); };
    m_settingsIcon.setImage(ImageCache::getFromMemory(Images::settings_png, Images::settings_pngSize));
    m_settingsIcon.setAlpha(0.5);
    m_settingsIcon.setBounds(175, 5, 20, 20);
    m_settingsIcon.addMouseListener(this, true);

    addAndMakeVisible(m_srvLabel);
    m_srvLabel.setText("not connected", NotificationType::dontSendNotification);

    m_srvLabel.setBounds(30, 5, 140, 20);
    auto font = m_srvLabel.getFont();
    font.setHeight(font.getHeight() - 2);
    m_srvLabel.setFont(font);

    addAndMakeVisible(m_logo);
    m_logo.setImage(ImageCache::getFromMemory(Images::logo_png, Images::logo_pngSize));
    m_logo.setBounds(0, 89, 16, 16);
    m_logo.setAlpha(0.3f);

    addAndMakeVisible(m_versionLabel);
    String v = "";
    v << AUDIOGRIDDER_VERSION;
#if JucePlugin_IsSynth
    v << " (inst)";
#elif JucePlugin_IsMidiEffect
    v << " (midi)";
#else
    v << " (fx)";
#endif
    m_versionLabel.setText(v, NotificationType::dontSendNotification);
    m_versionLabel.setBounds(16, 89, 190, 10);
    m_versionLabel.setFont(Font(10, Font::plain));
    m_versionLabel.setAlpha(0.4f);

    addAndMakeVisible(m_cpuIcon);
    m_cpuIcon.setTitle("Server CPU load");
    m_cpuIcon.setImage(ImageCache::getFromMemory(Images::cpu_png, Images::cpu_pngSize));
    m_cpuIcon.setBounds(200 - 45, 89, 16, 16);
    m_cpuIcon.setAlpha(0.6f);

    addAndMakeVisible(m_newPluginButton);
    m_newPluginButton.setButtonText("+");
    m_newPluginButton.setTitle("Add plugin");
    m_newPluginButton.setOnClickWithModListener(this);

    addAndMakeVisible(m_cpuLabel);
    m_cpuLabel.setBounds(200 - 45 + 16 - 2, 89, 50, 10);
    m_cpuLabel.setFont(Font(10, Font::plain));
    m_cpuLabel.setAlpha(0.6f);

    addChildComponent(m_pluginScreen);
    m_pluginScreen.setWantsKeyboardFocus(true);
    m_pluginScreen.setTitle("Plugin screen");
    resetPluginScreen();
    m_pluginScreen.setVisible(false);

    addChildComponent(m_genericEditorView);
    m_genericEditorView.setBounds(200, SCREENTOOLS_HEIGHT + SCREENTOOLS_MARGIN * 2, 100, 200);
    m_genericEditor.setBounds(200, SCREENTOOLS_HEIGHT + SCREENTOOLS_MARGIN * 2, 100, 200);
    m_genericEditorView.setViewedComponent(&m_genericEditor, false);
    m_genericEditorView.setVisible(false);

    m_toolsButtonFullscreen.setButtonText("fs");
    m_toolsButtonFullscreen.setTitle("Capture the full screen");
    m_toolsButtonFullscreen.setBounds(201, 1, 1, 1);
    m_toolsButtonFullscreen.setColour(ComboBox::outlineColourId, Colour(Defaults::BUTTON_COLOR));
    m_toolsButtonFullscreen.setConnectedEdges(Button::ConnectedOnLeft | Button::ConnectedOnRight |
                                              Button::ConnectedOnTop | Button::ConnectedOnBottom);
    m_toolsButtonFullscreen.addListener(this);
    addAndMakeVisible(&m_toolsButtonFullscreen);

    m_toolsButtonPlus.setButtonText("+");
    m_toolsButtonPlus.setTitle("Enlarge the captured screen area");
    m_toolsButtonPlus.setBounds(201, 1, 1, 1);
    m_toolsButtonPlus.setColour(ComboBox::outlineColourId, Colour(Defaults::BUTTON_COLOR));
    m_toolsButtonPlus.setConnectedEdges(Button::ConnectedOnLeft | Button::ConnectedOnRight | Button::ConnectedOnTop |
                                        Button::ConnectedOnBottom);
    m_toolsButtonPlus.addListener(this);
    addAndMakeVisible(&m_toolsButtonPlus);

    m_toolsButtonMinus.setButtonText("-");
    m_toolsButtonMinus.setTitle("Shrink the captured screen area");
    m_toolsButtonMinus.setBounds(201, 1, 1, 1);
    m_toolsButtonMinus.setColour(ComboBox::outlineColourId, Colour(Defaults::BUTTON_COLOR));
    m_toolsButtonMinus.setConnectedEdges(Button::ConnectedOnLeft | Button::ConnectedOnRight | Button::ConnectedOnTop |
                                         Button::ConnectedOnBottom);
    m_toolsButtonMinus.addListener(this);
    addAndMakeVisible(&m_toolsButtonMinus);

    m_toolsButtonA.setButtonText("A");
    m_toolsButtonA.setTitle("Plugin settings A");
    m_toolsButtonA.setBounds(201, 1, 1, 1);
    m_toolsButtonA.setConnectedEdges(Button::ConnectedOnLeft | Button::ConnectedOnRight | Button::ConnectedOnTop |
                                     Button::ConnectedOnBottom);
    m_toolsButtonA.addListener(this);
    addAndMakeVisible(&m_toolsButtonA);

    m_toolsButtonB.setButtonText("B");
    m_toolsButtonB.setTitle("Plugin settings B");
    m_toolsButtonB.setBounds(201, 1, 1, 1);
    m_toolsButtonB.setConnectedEdges(Button::ConnectedOnLeft | Button::ConnectedOnRight | Button::ConnectedOnTop |
                                     Button::ConnectedOnBottom);
    m_toolsButtonB.addListener(this);
    addAndMakeVisible(&m_toolsButtonB);

    m_toolsButtonOnOff.setButtonText("onoff");
    m_toolsButtonOnOff.setTitle("Process this channel");
    m_toolsButtonOnOff.setBounds(201, 1, 1, 1);
    m_toolsButtonOnOff.setColour(ComboBox::outlineColourId, Colour(Defaults::BUTTON_COLOR));
    m_toolsButtonOnOff.setConnectedEdges(Button::ConnectedOnLeft | Button::ConnectedOnRight | Button::ConnectedOnTop |
                                         Button::ConnectedOnBottom);
    m_toolsButtonOnOff.addListener(this);
    addAndMakeVisible(&m_toolsButtonOnOff);

    m_toolsButtonChannel.setButtonText("Channel");
    m_toolsButtonChannel.setTitle("Select the channel");
    m_toolsButtonChannel.setBounds(201, 1, 1, 1);
    m_toolsButtonChannel.setColour(ComboBox::outlineColourId, Colour(Defaults::BUTTON_COLOR));
    m_toolsButtonChannel.setConnectedEdges(Button::ConnectedOnLeft | Button::ConnectedOnRight | Button::ConnectedOnTop |
                                           Button::ConnectedOnBottom);
    m_toolsButtonChannel.addListener(this);
    addAndMakeVisible(&m_toolsButtonChannel);

    createPluginButtons();
    initToolsButtons();

    setSize(200, 100);

    if (m_processor.getClient().isServerLocalMode()) {
        m_positionTracker = std::make_unique<PositionTracker>(this);
    }

    logln("setting connected state");
    runOnMsgThreadAsync([this] {
        setConnected(m_processor.getClient().isReadyLockFree());
        setCPULoad(m_processor.getClient().getCPULoad());
    });
    logln("editor created");
}

PluginEditor::~PluginEditor() {
    traceScope();
    // first, the receiver thread calls into this editor until the callback is gone
    m_processor.getClient().setPluginScreenUpdateCallback(nullptr);
    stopAsyncFunctors();
    m_newServerWindow.deleteAndZero();
    logln("destroying editor");
    m_positionTracker.reset();
    m_wantsScreenUpdates = false;
    if (!m_processor.getKeepEditorOpen()) {
        m_processor.hidePlugin();
    }
    logln("editor destroyed");
}

void PluginEditor::paint(Graphics& g) {
    traceScope();
    if (m_shouldExit) {
        return;
    }
    FillType ft;
    auto colBG = getLookAndFeel().findColour(ResizableWindow::backgroundColourId);
    auto tp = m_processor.getTrackProperties();
    Colour trackColour(tp.colourARGB.value_or(0));
    if (!trackColour.isTransparent()) {
        auto gradient = ColourGradient::horizontal(colBG.interpolatedWith(trackColour, 0.05f), 0, colBG, 100);
        g.setGradientFill(gradient);
        g.fillAll();
        g.setColour(trackColour);
        g.fillRect(0, 0, 2, getHeight());
    } else {
        g.fillAll(colBG);
    }
}

void PluginEditor::ToolsButton::paintButton(Graphics& g, bool shouldDrawButtonAsHighlighted,
                                            bool shouldDrawButtonAsDown) {
    auto& lf = getLookAndFeel();
    lf.drawButtonBackground(g, *this, findColour(getToggleState() ? buttonOnColourId : buttonColourId),
                            shouldDrawButtonAsHighlighted, shouldDrawButtonAsDown);
    bool fill = false, stroke = false;
    Path p;
    if (getButtonText() == "+") {
        p.addLineSegment(Line<int>(3, getHeight() / 2 + 1, getWidth() - 2, getHeight() / 2 + 1).toFloat(), 1.5f);
        p.addLineSegment(Line<int>(getWidth() / 2 + 1, 3, getWidth() / 2 + 1, getHeight() - 2).toFloat(), 1.5f);
        fill = true;
    } else if (getButtonText() == "-") {
        p.addLineSegment(Line<int>(2, getHeight() / 2 + 1, getWidth() - 2, getHeight() / 2 + 1).toFloat(), 1.5f);
        fill = true;
    } else if (getButtonText() == "fs") {
        p.addLineSegment(Line<int>(2, 2, 6, 2).toFloat(), 1.5f);
        p.addLineSegment(Line<int>(2, 2, 2, 6).toFloat(), 1.5f);
        p.addLineSegment(Line<int>(getWidth() - 2, 2, getWidth() - 6, 2).toFloat(), 1.5f);
        p.addLineSegment(Line<int>(getWidth() - 2, 2, getWidth() - 2, 6).toFloat(), 1.5f);
        p.addLineSegment(Line<int>(2, getHeight() - 2, 6, getHeight() - 2).toFloat(), 1.5f);
        p.addLineSegment(Line<int>(2, getHeight() - 2, 2, getHeight() - 6).toFloat(), 1.5f);
        p.addLineSegment(Line<int>(getWidth() - 2, getHeight() - 2, getWidth() - 6, getHeight() - 2).toFloat(), 1.5f);
        p.addLineSegment(Line<int>(getWidth() - 2, getHeight() - 2, getWidth() - 2, getHeight() - 6).toFloat(), 1.5f);
        fill = true;
    } else if (getButtonText() == "onoff") {
        auto r = juce::Rectangle<float>(4, 4, (float)getWidth() - 8, (float)getHeight() - 8);
        p.addEllipse(r);
        p.startNewSubPath(r.getCentreX(), r.getY());
        p.lineTo(r.getCentreX(), r.getY() + 4);
        stroke = true;
    }
    g.setColour(findColour(textColourOffId).withAlpha(0.8f));
    if (fill) {
        g.fillPath(p);
    }
    if (stroke) {
        g.strokePath(p, PathStrokeType(1.0f));
    }
}

void PluginEditor::resized() {
    traceScope();
    if (m_shouldExit) {
        return;
    }
    int buttonWidth = 196;
    int buttonHeight = 20;
    int logoHeight = m_logo.getHeight();
    int num = 0;
    int top = 30;
    for (auto& b : m_pluginButtons) {
        b->setBounds(2, top, buttonWidth, buttonHeight);
        top += buttonHeight + 2;
        num++;
    }
    m_newPluginButton.setBounds(2, top, buttonWidth, buttonHeight);
    top += buttonHeight + logoHeight + 6;
    int windowHeight = jmax(100, top);
    int leftBarWidth = 200;
    int windowWidth = leftBarWidth;

    int active = m_processor.getActivePlugin();
    if (active > -1) {
        if (!genericEditorEnabled() && !m_pluginScreenEmpty) {
            m_toolsButtonMinus.setVisible(true);
            m_toolsButtonPlus.setVisible(true);
            m_toolsButtonFullscreen.setVisible(true);
        } else {
            m_toolsButtonMinus.setVisible(false);
            m_toolsButtonPlus.setVisible(false);
            m_toolsButtonFullscreen.setVisible(false);
        }
        m_toolsButtonA.setVisible(true);
        m_toolsButtonB.setVisible(true);

        const auto& loadedPlug = m_processor.getLoadedPlugin(active);
        if (loadedPlug.layout == "Multi-Mono") {
            m_toolsButtonOnOff.setVisible(true);
            m_toolsButtonChannel.setVisible(true);
        } else {
            m_toolsButtonOnOff.setVisible(false);
            m_toolsButtonChannel.setVisible(false);
        }
    } else {
        m_toolsButtonMinus.setVisible(false);
        m_toolsButtonPlus.setVisible(false);
        m_toolsButtonFullscreen.setVisible(false);
        m_toolsButtonA.setVisible(false);
        m_toolsButtonB.setVisible(false);
        m_toolsButtonOnOff.setVisible(false);
        m_toolsButtonChannel.setVisible(false);
    }
    if (genericEditorEnabled() && m_processor.getActivePlugin() > -1) {
        m_genericEditorView.setVisible(true);
        m_pluginScreen.setVisible(false);
        int screenHeight = m_genericEditor.getHeight() + SCREENTOOLS_HEIGHT;
        bool showScrollBar = false;
        if (screenHeight > 600) {
            screenHeight = 600;
            showScrollBar = true;
        }
        m_genericEditorView.setSize(m_genericEditor.getWidth(), screenHeight - SCREENTOOLS_HEIGHT);
        m_genericEditorView.setScrollBarsShown(showScrollBar, false);
        windowHeight = jmax(windowHeight, screenHeight);
        windowWidth += m_genericEditor.getWidth();
    } else {
        m_genericEditorView.setVisible(false);
        m_pluginScreen.setVisible(true);
        int screenHeight = m_pluginScreen.getHeight() + SCREENTOOLS_HEIGHT + 5;
        windowHeight = jmax(windowHeight, screenHeight);
        windowWidth += m_pluginScreen.getWidth();
        m_toolsButtonMinus.setBounds(windowWidth - SCREENTOOLS_HEIGHT - SCREENTOOLS_MARGIN * 2, SCREENTOOLS_MARGIN,
                                     SCREENTOOLS_HEIGHT, SCREENTOOLS_HEIGHT);
        m_toolsButtonPlus.setBounds(windowWidth - SCREENTOOLS_HEIGHT * 2 - SCREENTOOLS_MARGIN * 3, SCREENTOOLS_MARGIN,
                                    SCREENTOOLS_HEIGHT, SCREENTOOLS_HEIGHT);
        m_toolsButtonFullscreen.setBounds(windowWidth - SCREENTOOLS_HEIGHT * 3 - SCREENTOOLS_MARGIN * 4,
                                          SCREENTOOLS_MARGIN, SCREENTOOLS_HEIGHT, SCREENTOOLS_HEIGHT);
    }
    m_toolsButtonA.setBounds(leftBarWidth + SCREENTOOLS_MARGIN, SCREENTOOLS_MARGIN, SCREENTOOLS_AB_WIDTH,
                             SCREENTOOLS_HEIGHT);
    m_toolsButtonB.setBounds(leftBarWidth + SCREENTOOLS_MARGIN + SCREENTOOLS_AB_WIDTH, SCREENTOOLS_MARGIN,
                             SCREENTOOLS_AB_WIDTH, SCREENTOOLS_HEIGHT);
    m_toolsButtonOnOff.setBounds(leftBarWidth + SCREENTOOLS_MARGIN * 2 + SCREENTOOLS_AB_WIDTH * 2, SCREENTOOLS_MARGIN,
                                 SCREENTOOLS_HEIGHT, SCREENTOOLS_HEIGHT);
    m_toolsButtonChannel.setBounds(
        leftBarWidth + SCREENTOOLS_MARGIN * 3 + SCREENTOOLS_AB_WIDTH * 2 + SCREENTOOLS_HEIGHT, SCREENTOOLS_MARGIN,
        SCREENTOOLS_CHANNEL_WIDTH, SCREENTOOLS_HEIGHT);
    if (m_currentActiveAB != m_processor.getActivePlugin()) {
        initToolsButtons();
    }
    if (getWidth() != windowWidth || getHeight() != windowHeight) {
        setSize(windowWidth, windowHeight);
    }
    m_logo.setBounds(4, windowHeight - logoHeight - 4, m_logo.getWidth(), m_logo.getHeight());
    m_versionLabel.setBounds(logoHeight + 3, windowHeight - 15, m_versionLabel.getWidth(), m_versionLabel.getHeight());
    m_cpuIcon.setBounds(200 - 45, windowHeight - logoHeight - 3, m_cpuIcon.getWidth(), m_cpuIcon.getHeight());
    m_cpuLabel.setBounds(200 - 45 + logoHeight - 2, windowHeight - 15, m_cpuLabel.getWidth(), m_cpuLabel.getHeight());
}

void PluginEditor::buttonClicked(Button* button, const ModifierKeys& modifiers, PluginButton::AreaType area) {
    traceScope();
    if (m_shouldExit) {
        return;
    }
    if (!button->getName().compare("newPlug")) {
        auto addFn = [this](const ServerPlugin& plug, const String& layout) {
            traceScope();
            String err;
            bool success = m_processor.loadPlugin(plug, layout, 0, err);
            if (!success) {
                AlertWindow::showMessageBoxAsync(AlertWindow::WarningIcon, "Error",
                                                 "Failed to add " + plug.getName() + " plugin!\n\nError: " + err, "OK");
            }
            auto* b = addPluginButton(plug.getId(), plug.getName());
            if (success) {
                editPlugin((int)m_pluginButtons.size() - 1);
            } else {
                setPluginButtonStatus(b, false, err, false);
            }
#if JucePlugin_IsSynth
            m_newPluginButton.setEnabled(false);
#endif
            resized();
        };

        auto bounds = button->getScreenBounds().toFloat();
        auto searchWin = std::make_unique<PluginSearchWindow>(bounds.getX(), bounds.getBottom(), m_processor);
        searchWin->onClick([this, addFn](ServerPlugin plugin, String layout) {
            traceScope();
            addFn(plugin, layout);
        });
        searchWin->runModalLoop();
    } else {
        int idx = getPluginIndex(button->getName());
        int active = m_processor.getActivePlugin();
        // a failed slot has no plugin on the server, it can only be moved or deleted
        bool failed = !m_processor.getLoadedPlugin(idx).ok;
        auto editFn = [this, idx] { editPlugin(idx); };
        auto bypassFn = [this, idx, button] {
            traceScope();
            m_processor.bypassPlugin(idx);
            button->setButtonText("( " + m_processor.getLoadedPlugin(idx).name + " )");
            button->setColour(PluginButton::textColourOffId, Colours::grey);
        };
        auto unBypassFn = [this, idx, active, button] {
            traceScope();
            m_processor.unbypassPlugin(idx);
            button->setButtonText(m_processor.getLoadedPlugin(idx).name);
            if (idx == active) {
                button->setColour(PluginButton::textColourOffId, Colour(Defaults::ACTIVE_COLOR));
            } else {
                button->setColour(PluginButton::textColourOffId, Colours::white);
            }
        };
        auto moveUpFn = [this, idx] {
            traceScope();
            if (idx > 0) {
                m_processor.exchangePlugins(idx, idx - 1);
                std::swap(m_pluginButtons[(size_t)idx], m_pluginButtons[(size_t)idx - 1]);
                resized();
            }
        };
        auto moveDownFn = [this, idx] {
            traceScope();
            if ((size_t)(idx) < m_pluginButtons.size() - 1) {
                m_processor.exchangePlugins(idx, idx + 1);
                std::swap(m_pluginButtons[(size_t)idx], m_pluginButtons[(size_t)idx + 1]);
                resized();
            }
        };
        auto deleteFn = [this, idx, active] {
            traceScope();
            Component::SafePointer<PluginEditor> self(this);
            if (!m_processor.getConfirmDelete() ||
                (AlertWindow::showOkCancelBox(
                     AlertWindow::QuestionIcon, "Delete",
                     "Are you sure to delete >" + m_processor.getLoadedPlugin(idx).name + "< ?", "Yes", "No") &&
                 self != nullptr)) {
                m_processor.unloadPlugin(idx);
                // the next plugin can take over this index, it must not get the A/B state of the deleted one
                initToolsButtons();
                int i = 0;
                for (auto it = m_pluginButtons.begin(); it < m_pluginButtons.end(); it++) {
                    if (i++ == idx) {
                        m_pluginButtons.erase(it);
                        break;
                    }
                }
                if (idx == active) {
                    int newactive = idx;
                    if (newactive >= (int)m_pluginButtons.size()) {
                        newactive--;
                    }
                    if (newactive > -1) {
                        if (m_processor.getLoadedPlugin(newactive).ok) {
                            editPlugin(newactive);
                        } else {
                            m_wantsScreenUpdates = false;
                            m_processor.getClient().setPluginScreenUpdateCallback(nullptr);
                            resetPluginScreen();
                        }
                    }
                }
                if (m_pluginButtons.size() == 0) {
                    m_wantsScreenUpdates = false;
                    m_processor.getClient().setPluginScreenUpdateCallback(nullptr);
                    resetPluginScreen();
                }
#if JucePlugin_IsSynth
                m_newPluginButton.setEnabled(true);
#endif
                resized();
            }
        };
        // keyboard and accessibility activation come without a mouse button and are the main action
        if (!modifiers.isAnyMouseButtonDown() || modifiers.isLeftButtonDown()) {
            switch (area) {
                case PluginButton::MAIN: {
                    if (failed) {
                        break;
                    }
                    if (idx != active) {
                        editFn();
                    } else if (!m_processor.isEditAlways()) {
                        m_wantsScreenUpdates = false;
                        m_processor.getClient().setPluginScreenUpdateCallback(nullptr);
                        m_processor.hidePlugin();
                        unhighlightPluginButton(active);
                        resetPluginScreen();
                        resized();
                    }
                    break;
                }
                case PluginButton::BYPASS:
                    if (failed) {
                        break;
                    }
                    if (m_processor.isBypassed(idx)) {
                        unBypassFn();
                    } else {
                        bypassFn();
                    }
                    break;
                case PluginButton::MOVE_DOWN:
                    moveDownFn();
                    break;
                case PluginButton::MOVE_UP:
                    moveUpFn();
                    break;
                case PluginButton::DELETE:
                    deleteFn();
                    break;
                default:
                    break;
            }
        } else {
            bool usable = !failed && static_cast<PluginButton*>(button)->isEnabled();
            Component::SafePointer<Button> safeButton(button);
            // same code path as the symbols on the button
            auto addAreaItem = [this, safeButton](PopupMenu& menu, const String& name, PluginButton::AreaType a) {
                menu.addItem(name, [this, safeButton, a] {
                    if (safeButton != nullptr) {
                        buttonClicked(safeButton.getComponent(), ModifierKeys(ModifierKeys::leftButtonModifier), a);
                    }
                });
            };
            // a failed or disconnected slot has no presets and parameters
            if (!usable) {
                PopupMenu m;
                addAreaItem(m, "Delete", PluginButton::DELETE);
                m.showAt(button);
                return;
            }

            auto& loadedPlug = m_processor.getLoadedPlugin(idx);
            auto& params = loadedPlug.getActiveParams();
            int channel = loadedPlug.activeChannel;
            // the chain can change while the menu is open
            auto samePlugin = [this, idx, id = loadedPlug.id] { return m_processor.getLoadedPlugin(idx).id == id; };

            PopupMenu m;
            PopupMenu mPresets;
            int preset = 0;
            for (auto& p : loadedPlug.presets) {
                mPresets.addItem(p, [this, idx, channel, preset, samePlugin] {
                    traceScope();
                    if (!samePlugin()) {
                        return;
                    }
                    m_processor.getClient().setPreset(idx, channel, preset);
                });
                preset++;
            }
            m.addSubMenu("Presets", mPresets);
            m.addSeparator();

            PopupMenu mParams;
            // the parameters can change as well, look them up again on click
            auto forEachParam = [this, idx, channel, samePlugin](std::function<bool(const Client::Parameter&)> fn) {
                auto& plug = m_processor.getLoadedPlugin(idx);
                if (!samePlugin() || channel < 0 || (size_t)channel >= plug.params.size()) {
                    return;
                }
                for (auto& p : plug.params[(size_t)channel]) {
                    if (!fn(p)) {
                        break;
                    }
                }
            };
            mParams.addItem("Assign all", [this, idx, channel, forEachParam] {
                forEachParam([&](const Client::Parameter& p) {
                    return p.automationSlot != -1 || m_processor.enableParamAutomation(idx, channel, p.idx);
                });
            });
            mParams.addItem("Unassign all", [this, idx, channel, forEachParam] {
                forEachParam([&](const Client::Parameter& p) {
                    if (p.automationSlot > -1) {
                        m_processor.disableParamAutomation(idx, channel, p.idx);
                    }
                    return true;
                });
            });
            mParams.addSeparator();

            for (auto& p : params) {
                String name = p.name;
                bool enabled = false;
                if (p.automationSlot > -1) {
                    name << " -> [" << p.automationSlot << "]";
                    enabled = true;
                }
                mParams.addItem(name, true, enabled, [this, idx, channel, paramIdx = p.idx, enabled, samePlugin] {
                    traceScope();
                    if (!samePlugin()) {
                        return;
                    }
                    if (enabled) {
                        m_processor.disableParamAutomation(idx, channel, paramIdx);
                    } else {
                        m_processor.enableParamAutomation(idx, channel, paramIdx);
                    }
                });
            }
            m.addSubMenu("Automation", mParams);
            m.addSeparator();
            addAreaItem(m, m_processor.isBypassed(idx) ? "Unbypass" : "Bypass", PluginButton::BYPASS);
            addAreaItem(m, "Delete", PluginButton::DELETE);
            m.showAt(button);
        }
    }
}

void PluginEditor::buttonClicked(Button* button) {
    traceScope();
    if (m_shouldExit) {
        return;
    }
    TextButton* tb = reinterpret_cast<TextButton*>(button);
    if (tb == &m_toolsButtonPlus) {
        m_processor.increaseSCArea();
    } else if (tb == &m_toolsButtonMinus) {
        m_processor.decreaseSCArea();
    } else if (tb == &m_toolsButtonFullscreen) {
        m_processor.toggleFullscreenSCArea();
    } else if (tb == &m_toolsButtonA || tb == &m_toolsButtonB) {
        m_currentActiveAB = m_processor.getActivePlugin();
        if (isHilightedToolsButton(&m_toolsButtonB)) {
            m_processor.storeSettingsB();
            m_processor.restoreSettingsA();
            hilightToolsButton(&m_toolsButtonA);
            unhilightToolsButton(&m_toolsButtonB);
            enableToolsButton(&m_toolsButtonB);
        } else {
            m_processor.storeSettingsA();
            m_processor.restoreSettingsB();
            hilightToolsButton(&m_toolsButtonB);
            unhilightToolsButton(&m_toolsButtonA);
            enableToolsButton(&m_toolsButtonA);
        }
    } else if (tb == &m_toolsButtonChannel) {
        auto current = m_processor.getActivePluginChannelName();
        auto names = m_processor.getOutputChannelNames();
        int ch = 0;
        PopupMenu m;
        for (auto& name : names) {
            if (name == current) {
                m.addItem(name, false, true, [] {});
            } else {
                m.addItem(name, [this, ch] { editPlugin(-1, ch); });
            }
            ch++;
        }
        m.showAt(tb);
    } else if (tb == &m_toolsButtonOnOff) {
        if (isHilightedToolsButton(tb)) {
            m_processor.disableMonoChannel(m_processor.getActivePlugin(), m_processor.getActivePluginChannel());
            unhilightToolsButton(tb);
        } else {
            m_processor.enableMonoChannel(m_processor.getActivePlugin(), m_processor.getActivePluginChannel());
            hilightToolsButton(tb);
        }
    }
}

void PluginEditor::createPluginButtons() {
    traceScope();
    for (auto& b : m_pluginButtons) {
        removeChildComponent(b.get());
    }
    m_pluginButtons.clear();
    for (int idx = 0; idx < m_processor.getNumOfLoadedPlugins(); idx++) {
        auto& plug = m_processor.getLoadedPlugin(idx);
        if (plug.id.isNotEmpty()) {
            auto* b = addPluginButton(plug.id, plug.name);
            if (plug.bypassed) {
                b->setButtonText("( " + m_processor.getLoadedPlugin(idx).name + " )");
                b->setColour(PluginButton::textColourOffId, Colours::grey);
            }
            setPluginButtonStatus(b, plug.ok, plug.error, plug.bypassed);
#if JucePlugin_IsSynth
            m_newPluginButton.setEnabled(false);
#endif
        }
    }
}

void PluginEditor::setPluginButtonStatus(PluginButton* b, bool ok, const String& err, bool bypassed) {
    b->setTooltip(err);
    auto text = b->getButtonText();
    if (!ok) {
        if (!text.startsWith("! ")) {
            b->setButtonText("! " + text);
        }
        b->setColour(PluginButton::textColourOffId, Colours::red);
    } else if (text.startsWith("! ")) {
        b->setButtonText(text.substring(2));
        b->setColour(PluginButton::textColourOffId, bypassed ? Colours::grey : Colours::white);
    }
}

PluginButton* PluginEditor::addPluginButton(const String& id, const String& name) {
    traceScope();
    int num = 0;
    for (auto& plug : m_pluginButtons) {
        if (!id.compare(plug->getPluginId()) || !name.compare(plug->getButtonText())) {
            num++;
        }
    }
    String suffix;
    if (num > 0) {
        suffix << " (" << num + 1 << ")";
    }
    auto but = std::make_unique<PluginButton>(id, name + suffix);
    auto* ret = but.get();
    but->setOnClickWithModListener(this);
    addAndMakeVisible(*but);
    m_pluginButtons.push_back(std::move(but));
    return ret;
}

std::vector<PluginButton*> PluginEditor::getPluginButtons(const String& id) {
    traceScope();
    std::vector<PluginButton*> ret;
    for (auto& b : m_pluginButtons) {
        if (b->getPluginId() == id) {
            ret.push_back(b.get());
        }
    }
    return ret;
}

int PluginEditor::getPluginIndex(const String& name) {
    traceScope();
    int idx = 0;
    for (auto& plug : m_pluginButtons) {
        if (!name.compare(plug->getName())) {
            return idx;
        }
        idx++;
    }
    return -1;
}

void PluginEditor::focusOfChildComponentChanged(FocusChangeType cause) {
    traceScope();
    if (m_shouldExit) {
        return;
    }
    bool focus = hasKeyboardFocus(true);
    if (focus) {
        // reactivate the plugin screen
        int active = m_processor.getActivePlugin();
        if (active > -1) {
            auto p = getLocalModePosition();
            logln("focus change: cause is " << cause);
            m_processor.editPlugin(active, m_processor.getActivePluginChannel(), p.x, p.y);
        }
    }
}

void PluginEditor::setConnected(bool connected) {
    traceScope();
    m_connected = connected;
    if (connected) {
        String srvTxt = m_processor.getActiveServerName();
        srvTxt << " (+" << m_processor.getLatencyMillis() << "ms)";
        m_srvLabel.setText(srvTxt, NotificationType::dontSendNotification);
        for (size_t i = 0; i < m_pluginButtons.size(); i++) {
            auto& plug = m_processor.getLoadedPlugin((int)i);
            auto* b = m_pluginButtons[i].get();
            setPluginButtonStatus(b, plug.ok, plug.error, plug.bypassed);
        }
        auto active = m_processor.getActivePlugin();
        if (active > -1) {
            editPlugin();
        } else if (m_processor.isEditAlways()) {
            auto lastActive = m_processor.getLastActivePlugin();
            if (lastActive < 0) {
                lastActive = 0;
            }
            editPlugin(lastActive);
        }
        if (m_processor.getClient().isServerLocalMode() && nullptr == m_positionTracker) {
            m_positionTracker = std::make_unique<PositionTracker>(this);
        }
    } else {
        m_srvLabel.setText("not connected", NotificationType::dontSendNotification);
        setCPULoad(0.0f);
        for (auto& b : m_pluginButtons) {
            b->setEnabled(false);
            b->setTooltip("");
        }
        resetPluginScreen();
        resized();
    }
}

void PluginEditor::setCPULoad(float load) {
    traceScope();
    m_cpuLabel.setText(String(lround(load)) + "%", NotificationType::dontSendNotification);
    uint32 col;
    if (!m_connected) {
        col = Colours::white.getARGB();
    } else if (load < 50.0f) {
        col = Defaults::CPU_LOW_COLOR;
    } else if (load < 90.0f) {
        col = Defaults::CPU_MEDIUM_COLOR;
    } else {
        col = Defaults::CPU_HIGH_COLOR;
    }
    m_cpuLabel.setColour(Label::textColourId, Colour(col));
}

void PluginEditor::updateState() {
    createPluginButtons();
    initToolsButtons();
    resetPluginScreen();
    resized();
}

void PluginEditor::mouseUp(const MouseEvent& event) {
    traceScope();
    if (m_shouldExit) {
        return;
    }
    if (event.eventComponent == &m_srvIcon) {
        showServerMenu();
    } else if (event.eventComponent == &m_settingsIcon) {
        showSettingsMenu();
    }
}

// Checks the servers on a background thread (a connect can take up to the timeout each) and reports on the message
// thread. Only copies are used, as the editor might be gone by then.
static void testServerConnections(Array<ServerInfo> mdns, StringArray manual) {
    struct Entry {
        ServerInfo info;
        bool seen;
    };
    std::vector<Entry> entries;
    for (auto& s : mdns) {
        entries.push_back({s, true});
    }
    for (auto& s : manual) {
        bool listed = false;
        for (auto& s2 : mdns) {
            if (s == s2.getNameAndID() || s == s2.getHostAndID()) {
                listed = true;
                break;
            }
        }
        if (!listed) {
            entries.push_back({ServerInfo(s), false});
        }
    }

    std::thread([entries] {
        String report;
        for (auto& e : entries) {
            auto& srv = e.info;
            // same port and local socket logic as Client::init
            int port = Defaults::SERVER_PORT + srv.getID();
            bool reachable = false;
            String via = "TCP port " + String(port);
            if (srv.getLocalMode() && Defaults::unixDomainSocketsSupported()) {
                StreamingSocket sock;
                if (sock.connect(Defaults::getSocketPath(Defaults::SERVER_SOCK, {{"id", String(srv.getID())}}), 1000)) {
                    reachable = true;
                    via = "local socket";
                }
            }
            if (!reachable) {
                // closed right away, the server drops a connection without a handshake silently
                StreamingSocket sock;
                reachable = sock.connect(srv.getHost(), port, 1000);
            }
            report << srv.getNameAndID() << " (" << srv.getHost() << ":" << port << "): mDNS "
                   << (e.seen ? "seen" : "not seen") << ", " << via << (reachable ? " reachable" : " not reachable")
                   << newLine;
            if (!reachable || !e.seen) {
                if (e.seen) {
                    report << "    -> a firewall blocks the port or the server ID differs" << newLine;
                } else if (reachable) {
                    report << "    -> mDNS discovery is blocked, add the server by IP" << newLine;
                } else {
                    report << "    -> the server is not running or is not reachable from this network" << newLine;
                }
            }
        }
        if (report.isEmpty()) {
            report = "No servers known.";
        }
        MessageManager::callAsync([report] {
            AlertWindow::showMessageBoxAsync(AlertWindow::InfoIcon, "Test Connections", report, "OK");
        });
    }).detach();
}

void PluginEditor::showServerMenu() {
    PopupMenu m;

    if (m_processor.getClient().isReadyLockFree()) {
        m.addItem("Reload", [this] {
            traceScope();
            m_processor.reconnectByUser();
        });
        m.addSeparator();
    }

    PopupMenu subm;
    double sampleRate = m_processor.getSampleRate();
    int customBlockSize = m_processor.getCustomBlockSize();
    auto getName = [sampleRate, customBlockSize](int blocks) -> String {
        String n;
        n << blocks << " Blocks (" << blocks * customBlockSize << " samples / +"
          << (int)lround(blocks * customBlockSize * 1000 / sampleRate) << "ms)";
        return n;
    };

    subm.addItem("Same buffer size for all plugins", true, !m_processor.getBufferSizeByPlugin(), [this] {
        traceScope();
        m_processor.setBufferSizeByPlugin(!m_processor.getBufferSizeByPlugin());
        m_processor.saveConfig();
    });

    if (m_processor.getBufferSizeByPlugin()) {
        subm.addItem("Save current settings as default", true, false, [this] {
            traceScope();
            m_processor.saveConfig(-1, true);
        });
    }

    subm.addItem("Use fixed size outbound buffers", true, m_processor.getFixedOutboundBuffer(), [this] {
        traceScope();
        m_processor.setFixedOutboundBuffer(!m_processor.getFixedOutboundBuffer());
    });

    subm.addSeparator();

    PopupMenu subsubm;
    int hostBlockSize = m_processor.getBlockSize();
    int blockSize = 0;
    int step = 1;
    do {
        blockSize = step * hostBlockSize;
        subsubm.addItem(String(blockSize) + " samples" + (step == 1 ? String(" (Host)") : String()),
                        blockSize != customBlockSize, blockSize == customBlockSize, [this, blockSize] {
                            traceScope();
                            m_processor.setCustomBlockSize(blockSize);
                        });
        step++;
    } while (blockSize < 4096);

    subm.addSubMenu("Block Size", subsubm);
    subsubm.clear();

    subm.addSeparator();

    subm.addItem("Disabled", true, m_processor.getNumBuffers() == 0, [this] {
        traceScope();
        m_processor.setNumBuffers(0);
    });
    if (sampleRate > 0.0) {
        subm.addItem(getName(1), true, m_processor.getNumBuffers() == 1, [this] {
            traceScope();
            m_processor.setNumBuffers(1);
        });
        subm.addItem(getName(2), true, m_processor.getNumBuffers() == 2, [this] {
            traceScope();
            m_processor.setNumBuffers(2);
        });
        subm.addItem(getName(4), true, m_processor.getNumBuffers() == 4, [this] {
            traceScope();
            m_processor.setNumBuffers(4);
        });
        subm.addItem(getName(8), true, m_processor.getNumBuffers() == 8, [this] {
            traceScope();
            m_processor.setNumBuffers(8);
        });
        subm.addItem(getName(12), true, m_processor.getNumBuffers() == 12, [this] {
            traceScope();
            m_processor.setNumBuffers(12);
        });
        subm.addItem(getName(16), true, m_processor.getNumBuffers() == 16, [this] {
            traceScope();
            m_processor.setNumBuffers(16);
        });
        subm.addItem(getName(20), true, m_processor.getNumBuffers() == 20, [this] {
            traceScope();
            m_processor.setNumBuffers(20);
        });
        subm.addItem(getName(24), true, m_processor.getNumBuffers() == 24, [this] {
            traceScope();
            m_processor.setNumBuffers(24);
        });
        subm.addItem(getName(28), true, m_processor.getNumBuffers() == 28, [this] {
            traceScope();
            m_processor.setNumBuffers(28);
        });
        subm.addItem(getName(30), true, m_processor.getNumBuffers() == 30, [this] {
            traceScope();
            m_processor.setNumBuffers(30);
        });
    }
    m.addSubMenu("Buffer Size", subm);
    subm.clear();

    auto active = m_processor.getActiveServerHost();

    auto serversMDNS = m_processor.getServersMDNS();
    if (serversMDNS.size() > 0) {
        bool showIp = false;
        std::set<String> names;
        for (auto& s : serversMDNS) {
            if (names.find(s.getNameAndID()) != names.end()) {
                showIp = true;
                break;
            } else {
                names.insert(s.getNameAndID());
            }
        }
        for (auto& s : serversMDNS) {
            String name = s.getNameAndID();
            if (showIp) {
                name << " (" << s.getHost() << ")";
            }
            name << " [load: " << lround(s.getLoad()) << "%]";
            if (s.getHostAndID() == active) {
                PopupMenu srvMenu;
                srvMenu.addItem("Rescan", [this] {
                    traceScope();
                    m_processor.getClient().rescan();
                });
                srvMenu.addItem("Wipe Cache & Rescan", [this] {
                    traceScope();
                    m_processor.getClient().rescan(true);
                });
                srvMenu.addItem("Reconnect", [this] {
                    traceScope();
                    m_processor.reconnectByUser();
                });
                subm.addSubMenu(name, srvMenu, true, nullptr, true, 0);
            } else {
                subm.addItem(name, [this, s] {
                    traceScope();
                    m_processor.setActiveServer(s);
                    m_processor.saveConfig();
                });
            }
        }
    }

    auto servers = m_processor.getServers();
    for (auto s : servers) {
        bool skip = false;
        for (auto& s2 : serversMDNS) {
            if (s == s2.getNameAndID() || s == s2.getHostAndID()) {
                skip = true;
                break;
            }
        }
        if (skip) {
            continue;
        }
        if (s == active) {
            PopupMenu srvMenu;
            srvMenu.addItem("Rescan", [this] {
                traceScope();
                m_processor.getClient().rescan();
            });
            srvMenu.addItem("Wipe Cache & Rescan", [this] {
                traceScope();
                m_processor.getClient().rescan(true);
            });
            srvMenu.addItem("Reconnect", [this] {
                traceScope();
                m_processor.reconnectByUser();
            });
            subm.addSubMenu(s, srvMenu, true, nullptr, true, 0);
        } else {
            PopupMenu srvMenu;
            srvMenu.addItem("Connect", [this, s] {
                traceScope();
                m_processor.setActiveServer(s);
                m_processor.saveConfig();
            });
            srvMenu.addItem("Remove", [this, s] {
                traceScope();
                auto options = MessageBoxOptions()
                                   .withIconType(MessageBoxIconType::QuestionIcon)
                                   .withTitle("Remove Server")
                                   .withMessage("Are you sure to remove >" + ServerInfo(s).getNameAndID() + "< ?")
                                   .withButton("Yes", 1)
                                   .withButton("No", 0)
                                   .withAssociatedComponent(this);
                // the box goes away with the editor, so the callback can't outlive it
                m_messageBox = AlertWindow::showScopedAsync(options, [this, s](int result) {
                    if (result == 1) {
                        m_processor.delServer(s);
                    }
                });
            });
            subm.addSubMenu(s, srvMenu);
        }
    }

    subm.addSeparator();

    subm.addItem("Add", [this] {
        traceScope();
        m_newServerWindow.deleteAndZero();
        // deletes itself when it gets closed
        auto w = new NewServerWindow((float)(getScreenX() + 2), (float)(getScreenY() + 30));
        m_newServerWindow = w;
        w->onOk([this, self = Component::SafePointer<PluginEditor>(this)](String server) {
            traceScope();
            if (self == nullptr) {
                return;
            }
            m_processor.addServer(server);
            m_processor.setActiveServer(server);
            m_processor.saveConfig();
        });
    });

    subm.addItem("Test Connections...", [this] {
        traceScope();
        testServerConnections(m_processor.getServersMDNS(), m_processor.getServers());
    });

    m.addSubMenu("Servers", subm);
    subm.clear();

    m.showAt(&m_srvIcon);
}

void PluginEditor::showSettingsMenu() {
    PopupMenu m, subm, subsubm;
#if !JucePlugin_IsSynth && !JucePlugin_IsMidiEffect
    subm.addItem("Make Default", [this] {
        traceScope();
        if (m_processor.hasDefaultPreset()) {
            // the editor can be closed while the modal loop runs
            Component::SafePointer<PluginEditor> self(this);
            if (!AlertWindow::showOkCancelBox(AlertWindow::QuestionIcon, "Replace",
                                              "Are you sure you want to replace your existing default preset?", "Yes",
                                              "No") ||
                self == nullptr) {
                return;
            }
        }
        if (!m_processor.storePresetDefault()) {
            AlertWindow::showMessageBoxAsync(AlertWindow::WarningIcon, "Error", "Failed to store the default preset!",
                                             "OK");
        }
    });
    subm.addItem("Reset Default", m_processor.hasDefaultPreset(), false, [this] {
        traceScope();
        Component::SafePointer<PluginEditor> self(this);
        if (AlertWindow::showOkCancelBox(AlertWindow::QuestionIcon, "Reset",
                                         "Are you sure you want to delete your default settings?", "Yes", "No") &&
            self != nullptr) {
            m_processor.resetPresetDefault();
        }
    });
    subm.addSeparator();
#endif
    subm.addItem("Create New...", [this] {
        traceScope();
        File d(m_processor.getPresetDir());
        if (!d.exists()) {
            d.createDirectory();
        }
        // start where the last preset was saved, the presets dir otherwise
        auto start = m_processor.getLastPresetSaveDir();
        if (!start.isDirectory()) {
            start = d;
        }
        FileChooser fc("Create New Preset", start, "*.preset");
        if (fc.browseForFileToSave(true)) {
            auto file = fc.getResult();
            if (file.getFileExtension() != ".preset") {
                file = file.withFileExtension(".preset");
            }
            // the native dialog already asked to overwrite
            if (m_processor.storePreset(file)) {
                m_processor.setLastPresetSaveDir(file.getParentDirectory());
            } else {
                AlertWindow::showMessageBoxAsync(AlertWindow::WarningIcon, "Error",
                                                 "Failed to store preset " + file.getFullPathName() + "!", "OK");
            }
        }
    });
    subm.addItem("Choose Preset Directory...", [this] {
        traceScope();
        File d(m_processor.getPresetDir());
        if (!d.exists()) {
            d.createDirectory();
        }
        FileChooser fc("Presets Directory", d);
        if (fc.browseForDirectory()) {
            d = fc.getResult();
            logln("setting presets dir to " << d.getFullPathName());
            m_processor.setPresetDir(d.getFullPathName());
            m_processor.saveConfig();
        }
    });
    subm.addItem("Manage...", [this] {
        traceScope();
        StringArray cmd;
#if defined(JUCE_MAC)
        cmd.add("open");
#elif defined(JUCE_WINDOWS)
        cmd.add("explorer.exe");
#elif defined(JUCE_LINUX)
        cmd.add("xdg-open");
#endif
        if (!cmd.isEmpty()) {
            File d(m_processor.getPresetDir());
            if (!d.exists()) {
                d.createDirectory();
            }
            cmd.add(d.getFullPathName());
            logln("spawning child proc: " << cmd[0] << " " << cmd[1]);
            ChildProcess proc;
            if (!proc.start(cmd, 0)) {
                logln("failed to open presets dir");
            }
        }
    });
    subm.addSeparator();
    getPresetsMenu(subm, m_processor.getPresetDir());
    m.addSubMenu("Presets", subm);
    subm.clear();

    m.addSeparator();
    m.addItem("Generic Editor", true, m_processor.getGenericEditor(), [this] {
        traceScope();
        m_processor.setGenericEditor(!m_processor.getGenericEditor());
        m_processor.saveConfig();
        resized();
        editPlugin();
    });

#if !JucePlugin_IsMidiEffect
    m.addSeparator();

    auto addBusChannelItems = [&](AudioProcessor::Bus* bus, size_t& ch) {
        if (bus->isEnabled()) {
            auto& layout = bus->getCurrentLayout();
            bool isInput = bus->isInput();
            if (bus->getNumberOfChannels() == 1) {
                subm.addItem(bus->getName(), true, m_processor.getActiveChannels().isActive(ch, isInput),
                             [this, ch, isInput] {
                                 m_processor.getActiveChannels().setActive(
                                     ch, isInput, !m_processor.getActiveChannels().isActive(ch, isInput));
                                 m_processor.updateChannelMapping();
                                 m_processor.getClient().reconnect();
                             });
                ch++;
            } else {
                PopupMenu busm;
                bool allActive = true;
                size_t numChannels = (size_t)bus->getNumberOfChannels();
                size_t numActive = 0;

                for (size_t i = 0; i < numChannels; i++) {
                    if (m_processor.getActiveChannels().isActive(ch + i, isInput)) {
                        numActive++;
                    }
                }

                allActive = numActive == numChannels;

                busm.addItem("All channels", true, allActive, [this, ch, numChannels, isInput, allActive] {
                    for (size_t i = 0; i < numChannels; i++) {
                        m_processor.getActiveChannels().setActive(ch + i, isInput, !allActive);
                    }
                    m_processor.updateChannelMapping();
                    m_processor.getClient().reconnect();
                });

                busm.addSeparator();

                for (size_t i = 0; i < numChannels; i++) {
                    auto name = layout.getChannelTypeName(layout.getTypeOfChannel((int)i));
                    busm.addItem(name, true, m_processor.getActiveChannels().isActive(ch + i, isInput),
                                 [this, ch, i, isInput] {
                                     m_processor.getActiveChannels().setActive(
                                         ch + i, isInput, !m_processor.getActiveChannels().isActive(ch + i, isInput));
                                     m_processor.updateChannelMapping();
                                     m_processor.getClient().reconnect();
                                 });
                }

                String name = bus->getName();
                name << " (" << numActive << "/" << numChannels << ")";
                subm.addSubMenu(name, busm, true, nullptr, allActive, 0);
                ch += numChannels;
            }
        }
    };

    size_t ch;

#if JucePlugin_IsSynth
    if (m_processor.getBusCount(false) > 1) {
        subm.addItem("Enable all channels...", [this] {
            m_processor.getActiveChannels().setOutputRangeActive(true);
            m_processor.updateChannelMapping();
            m_processor.getClient().reconnect();
        });
        subm.addItem("Enable Main channels only...", [this] {
            m_processor.getActiveChannels().setOutputRangeActive(false);
            for (int c = 0; c < m_processor.getMainBusNumOutputChannels(); c++) {
                m_processor.getActiveChannels().setOutputActive(c);
            }
            m_processor.updateChannelMapping();
            m_processor.getClient().reconnect();
        });
        subm.addSeparator();
    }

    ch = 0;
    for (int busIdx = 0; busIdx < m_processor.getBusCount(false); busIdx++) {
        addBusChannelItems(m_processor.getBus(false, busIdx), ch);
    }
    m.addSubMenu("Instrument Outputs...", subm);
#else
    subm.addSectionHeader("Inputs");
    subm.addItem("Enable all channels...", [this] {
        m_processor.getActiveChannels().setInputRangeActive(true);
        m_processor.updateChannelMapping();
        m_processor.getClient().reconnect();
    });
    subm.addItem("Disable all channels...", [this] {
        m_processor.getActiveChannels().setInputRangeActive(false);
        m_processor.updateChannelMapping();
        m_processor.getClient().reconnect();
    });
    subm.addSeparator();
    ch = 0;
    for (int busIdx = 0; busIdx < m_processor.getBusCount(true); busIdx++) {
        addBusChannelItems(m_processor.getBus(true, busIdx), ch);
    }

    subm.addSectionHeader("Outputs");
    subm.addItem("Enable all channels...", [this] {
        m_processor.getActiveChannels().setOutputRangeActive(true);
        m_processor.updateChannelMapping();
        m_processor.getClient().reconnect();
    });
    subm.addItem("Disable all channels...", [this] {
        m_processor.getActiveChannels().setOutputRangeActive(false);
        m_processor.updateChannelMapping();
        m_processor.getClient().reconnect();
    });
    subm.addSeparator();
    ch = 0;
    for (int busIdx = 0; busIdx < m_processor.getBusCount(false); busIdx++) {
        addBusChannelItems(m_processor.getBus(false, busIdx), ch);
    }

    m.addSubMenu("Active Channels...", subm);
#endif
    subm.clear();
#endif

    subm.addItem("Always", true, m_processor.getTransferMode() == PluginProcessor::TM_ALWAYS, [this] {
        traceScope();
        m_processor.setTransferMode(PluginProcessor::TM_ALWAYS);
        m_processor.saveConfig();
    });
    subm.addItem("Only when Playing/Recording", true, m_processor.getTransferMode() == PluginProcessor::TM_WHEN_PLAYING,
                 [this] {
                     traceScope();
                     m_processor.setTransferMode(PluginProcessor::TM_WHEN_PLAYING);
                     m_processor.saveConfig();
                 });
#if JucePlugin_IsSynth || JucePlugin_IsMidiEffect
    subm.addItem("Only when MIDI is playing", true, m_processor.getTransferMode() == PluginProcessor::TM_WITH_MIDI,
                 [this] {
                     traceScope();
                     m_processor.setTransferMode(PluginProcessor::TM_WITH_MIDI);
                     m_processor.saveConfig();
                 });
#endif

    subm.addSeparator();

    subm.addItem("Bypass when not ready", true, m_processor.getBypassWhenNotConnected(), [this] {
        traceScope();
        m_processor.setBypassWhenNotConnected(!m_processor.getBypassWhenNotConnected());
        m_processor.saveConfig();
    });
    subm.addItem("RealTime Mode", true, m_processor.getClient().LIVE_MODE, [this] {
        traceScope();
        m_processor.getClient().LIVE_MODE = !m_processor.getClient().LIVE_MODE;
        m_processor.saveConfig();
    });

    m.addSubMenu("Transfer Audio/MIDI", subm);
    subm.clear();

    int latencyManual = m_processor.getClient().getLatencySamplesManual();
    int latency = m_processor.getClient().getLatencySamples() - latencyManual;
    int blockSize = m_processor.getClient().getSamplesPerBlock();
    double sampleRate = m_processor.getSampleRate();

    auto addLatencyItem = [&](int l, bool withBlocks) {
        if (l + latency >= 0 && blockSize > 0 && sampleRate > 0.0) {
            String name;
            if (withBlocks) {
                name = String(l / blockSize) + " blocks / ";
            }
            name << l << " samples / " << lround(l * 1000 / sampleRate) << "ms";

            subsubm.addItem(name, latencyManual != l, latencyManual == l, [this, l] {
                m_processor.getClient().setLatencySamplesManual(l);
                m_processor.updateLatency();
            });
        }
    };

    for (int i = -80; i <= +80; i++) {
        addLatencyItem(i * 128, false);
    }
    subm.addSubMenu("by Samples", subsubm);
    subsubm.clear();

    for (int i = -30; i <= +30; i++) {
        addLatencyItem(i * blockSize, true);
    }
    subm.addSubMenu("by Blocks", subsubm);
    subsubm.clear();

    m.addSubMenu("Manual Delay", subm);
    subm.clear();

    m.addSeparator();

    subsubm.addItem("Show Plugin Format", true, m_processor.getMenuShowType(), [this] {
        traceScope();
        m_processor.setMenuShowType(!m_processor.getMenuShowType());
        m_processor.saveConfig();
    });
    subsubm.addItem("Show Category", true, m_processor.getMenuShowCategory(), [this] {
        traceScope();
        m_processor.setMenuShowCategory(!m_processor.getMenuShowCategory());
        m_processor.saveConfig();
    });
    subsubm.addItem("Show Company", true, m_processor.getMenuShowCompany(), [this] {
        traceScope();
        m_processor.setMenuShowCompany(!m_processor.getMenuShowCompany());
        m_processor.saveConfig();
    });
    subsubm.addItem("Disable Recents", true, m_processor.getDisableRecents(), [this] {
        traceScope();
        m_processor.setDisableRecents(!m_processor.getDisableRecents());
        m_processor.saveConfig();
    });
    subsubm.addItem("Disable Server Filter", true, m_processor.getNoSrvPluginListFilter(), [this] {
        traceScope();
        m_processor.setNoSrvPluginListFilter(!m_processor.getNoSrvPluginListFilter());
        m_processor.saveConfig();
        m_processor.getClient().reconnect();
    });

    subm.addSubMenu("Plugin Menu", subsubm);
    subsubm.clear();

    float sf = Desktop::getInstance().getGlobalScaleFactor();
    auto updateZoom = [this, sf](float f) -> std::function<void()> {
        traceScope();
        return [this, sf, f] {
            if (f != sf) {
                logln("updating scale factor to " << f);
                Desktop::getInstance().setGlobalScaleFactor(f);
                m_processor.setScaleFactor(f);
                m_processor.saveConfig();
            }
        };
    };
    subsubm.addItem("50%", true, sf == 0.5f, updateZoom(0.5f));
    subsubm.addItem("75%", true, sf == 0.75f, updateZoom(0.75f));
    subsubm.addItem("100%", true, sf == 1.0f, updateZoom(1.0f));
    subsubm.addItem("125%", true, sf == 1.25f, updateZoom(1.25f));
    subsubm.addItem("150%", true, sf == 1.5f, updateZoom(1.5f));
    subsubm.addItem("175%", true, sf == 1.75f, updateZoom(1.75f));
    subsubm.addItem("200%", true, sf == 2.0f, updateZoom(2.0f));
    subm.addSubMenu("Zoom", subsubm);
    subsubm.clear();

    subm.addSeparator();

    subm.addItem("Confirm Delete", true, m_processor.getConfirmDelete(), [this] {
        traceScope();
        m_processor.setConfirmDelete(!m_processor.getConfirmDelete());
        m_processor.saveConfig();
    });
    subm.addItem("Keep Plugin UI Open", true, m_processor.isEditAlways(), [this] {
        traceScope();
        m_processor.setEditAlways(!m_processor.isEditAlways());
        m_processor.saveConfig();
    });
    subm.addItem("Don't close the Plugin Window on the Server", true, m_processor.getKeepEditorOpen(), [this] {
        traceScope();
        m_processor.setKeepEditorOpen(!m_processor.getKeepEditorOpen());
        m_processor.saveConfig();
    });
#if JucePlugin_IsSynth
    subm.addItem("Activate All Output Channels by Default", true, m_processor.getAllOutputsActive(), [this] {
        traceScope();
        m_processor.setAllOutputsActive(!m_processor.getAllOutputsActive());
        m_processor.saveConfig();
    });
#endif
    subm.addItem("Show Sidechain-Disabled Info", true, m_processor.getShowSidechainDisabledInfo(), [this] {
        traceScope();
        m_processor.setShowSidechainDisabledInfo(!m_processor.getShowSidechainDisabledInfo());
        m_processor.saveConfig();
    });
    subm.addItem("Disable Tray App", true, m_processor.getDisableTray(), [this] {
        traceScope();
        m_processor.setDisableTray(!m_processor.getDisableTray());
        m_processor.saveConfig();
    });
    m.addSubMenu("User Interface", subm);
    subm.clear();

    subm.addItem("Always (every 10s)", true, m_processor.getSyncRemoteMode() == PluginProcessor::SYNC_ALWAYS, [this] {
        m_processor.setSyncRemoteMode(PluginProcessor::SYNC_ALWAYS);
        m_processor.saveConfig();
    });
    subm.addItem("When an editor is active (every 10s)", true,
                 m_processor.getSyncRemoteMode() == PluginProcessor::SYNC_WITH_EDITOR, [this] {
                     m_processor.setSyncRemoteMode(PluginProcessor::SYNC_WITH_EDITOR);
                     m_processor.saveConfig();
                 });
    subm.addItem("When saving the project", true, m_processor.getSyncRemoteMode() == PluginProcessor::SYNC_DISABLED,
                 [this] {
                     m_processor.setSyncRemoteMode(PluginProcessor::SYNC_DISABLED);
                     m_processor.saveConfig();
                 });
    m.addSubMenu("Remote Sync Frequency", subm);
    subm.clear();

    m.addSeparator();

    m.addItem("Show Monitor...", [this] { m_processor.showMonitor(); });

    m.addItem("Show Statistics...", [this] {
        traceScope();
        StatisticsWindow::show();
    });

    subm.addItem("Logging", true, Logger::isEnabled(), [this] {
        traceScope();
        Logger::setEnabled(!Logger::isEnabled());
        m_processor.saveConfig();
    });
    subm.addItem("Tracing", true, Tracer::isEnabled(), [this] {
        traceScope();
        Tracer::setEnabled(!Tracer::isEnabled());
        m_processor.saveConfig();
    });
    if (m_processor.supportsCrashReporting()) {
        subm.addItem("Send Crash Reports", true, m_processor.getCrashReporting(), [this] {
            traceScope();
            m_processor.setCrashReporting(!m_processor.getCrashReporting());
            m_processor.saveConfig();
        });
        subm.addItem("Reports include log and trace files, which can contain host names and paths", false, false,
                     nullptr);
    }
    m.addSubMenu("Diagnostics", subm);
    subm.clear();

    m.showAt(&m_settingsIcon);
}

void PluginEditor::initToolsButtons() {
    traceScope();
    enableToolsButton(&m_toolsButtonA);
    disableToolsButton(&m_toolsButtonB);
    m_processor.resetSettingsAB();
    m_hilightedToolsButtons.clear();
    updateToolsOnOffButton();
}

void PluginEditor::enableToolsButton(TextButton* b) {
    traceScope();
    b->setColour(PluginButton::textColourOffId, Colours::white);
    b->setColour(ComboBox::outlineColourId, Colour(Defaults::BUTTON_COLOR));
}

void PluginEditor::disableToolsButton(TextButton* b) {
    traceScope();
    b->setColour(PluginButton::textColourOffId, Colours::grey);
    b->setColour(ComboBox::outlineColourId, Colour(Defaults::BUTTON_COLOR));
}

void PluginEditor::hilightToolsButton(TextButton* b) {
    traceScope();
    b->setColour(PluginButton::textColourOffId, Colour(Defaults::ACTIVE_COLOR));
    b->setColour(ComboBox::outlineColourId, Colour(Defaults::ACTIVE_COLOR));
    m_hilightedToolsButtons.insert(b);
}

void PluginEditor::unhilightToolsButton(TextButton* b) {
    traceScope();
    b->setColour(PluginButton::textColourOffId, Colour(Colours::white));
    b->setColour(ComboBox::outlineColourId, Colour(Defaults::BUTTON_COLOR));
    m_hilightedToolsButtons.erase(b);
}

bool PluginEditor::isHilightedToolsButton(TextButton* b) {
    traceScope();
    return m_hilightedToolsButtons.count(b) > 0;
}

void PluginEditor::updateToolsOnOffButton() {
    int active = m_processor.getActivePlugin();
    if (active > -1) {
        auto& loadedPlug = m_processor.getLoadedPlugin(active);
        if (loadedPlug.monoChannels.isOutputActive(loadedPlug.activeChannel)) {
            hilightToolsButton(&m_toolsButtonOnOff);
        } else {
            unhilightToolsButton(&m_toolsButtonOnOff);
        }
    }
}

void PluginEditor::editPlugin(int idx, int channel) {
    traceScope();
    int active = m_processor.getActivePlugin();

    if (idx == -1) {
        idx = active;
    }
    if (idx < 0 || (size_t)idx >= m_pluginButtons.size() || m_processor.isBypassed(idx) ||
        !m_processor.getLoadedPlugin(idx).ok) {
        return;
    }

    if (channel < 0) {
        channel = m_processor.getLoadedPlugin(idx).activeChannel;
    }

    highlightPluginButton(idx);
    m_toolsButtonA.setVisible(true);
    m_toolsButtonB.setVisible(true);

    auto pos = getLocalModePosition();
    m_processor.editPlugin(idx, channel, pos.x, pos.y);

    auto& loadedPlug = m_processor.getLoadedPlugin(idx);
    if (loadedPlug.layout == "Multi-Mono") {
        updateToolsOnOffButton();
        m_toolsButtonOnOff.setVisible(true);
        m_toolsButtonChannel.setButtonText(m_processor.getPluginChannelName(channel));
        m_toolsButtonChannel.setVisible(true);
    }

    if (genericEditorEnabled()) {
        m_wantsScreenUpdates = false;
        m_processor.getClient().setPluginScreenUpdateCallback(nullptr);
        resetPluginScreen();
        m_genericEditor.resized();
        resized();
        if (active > -1) {
            m_processor.getClient().hidePlugin();
        }
    } else {
        auto* p_processor = &m_processor;
        m_wantsScreenUpdates = true;
        // latest frame not yet picked up by the message thread, shared so that neither thread reaches it through this
        struct FrameSlot {
            std::mutex mtx;
            std::shared_ptr<Image> image;
            int width = 0, height = 0;
            bool pending = false;
        };
        auto slot = std::make_shared<FrameSlot>();
        m_processor.getClient().setPluginScreenUpdateCallback(
            [this, idx, p_processor, slot](std::shared_ptr<Image> img, int width, int height) {
                traceScope();
                if (nullptr != img) {
                    {
                        std::lock_guard<std::mutex> lock(slot->mtx);
                        slot->image = img;
                        slot->width = width;
                        slot->height = height;
                        // one pending update only: a busy message thread just picks up the latest frame
                        if (std::exchange(slot->pending, true)) {
                            return;
                        }
                    }
                    runOnMsgThreadAsync([this, p_processor, slot] {
                        traceScope();
                        std::shared_ptr<Image> frame;
                        int w, h;
                        {
                            std::lock_guard<std::mutex> lock(slot->mtx);
                            frame = std::move(slot->image);
                            w = slot->width;
                            h = slot->height;
                            slot->pending = false;
                        }
                        auto p = dynamic_cast<PluginEditor*>(p_processor->getActiveEditor());
                        if (this == p && m_wantsScreenUpdates) {  // make sure the editor hasn't been closed
                            // relayout only when the screen size changed (or on the first frame)
                            bool relayout = m_pluginScreenEmpty || m_pluginScreen.getWidth() != w ||
                                            m_pluginScreen.getHeight() != h;
                            setPluginScreen(*frame, w, h);
                            if (relayout) {
                                resized();
                            }
                        }
                    });
                } else {
                    runOnMsgThreadAsync([this, idx, p_processor] {
                        traceScope();
                        auto p = dynamic_cast<PluginEditor*>(p_processor->getActiveEditor());
                        if (this == p && m_pluginButtons.size() > (size_t)idx) {
                            m_processor.hidePlugin(false);
                            m_pluginButtons[(size_t)idx]->setActive(false);
                            resetPluginScreen();
                            resized();
                        }
                    });
                }
            });
    }

    if (active > -1 && idx != active && (size_t)active < m_pluginButtons.size()) {
        unhighlightPluginButton(active);
        resized();
    }
}

void PluginEditor::highlightPluginButton(int idx) {
    m_pluginButtons[(size_t)idx]->setActive(true);
    m_pluginButtons[(size_t)idx]->setColour(PluginButton::textColourOffId, Colour(Defaults::ACTIVE_COLOR));
}

void PluginEditor::unhighlightPluginButton(int idx) {
    m_pluginButtons[(size_t)idx]->setActive(false);
    m_pluginButtons[(size_t)idx]->setColour(PluginButton::textColourOffId, Colours::white);
}

Point<int> PluginEditor::getLocalModePosition(juce::Rectangle<int> bounds) {
    if (m_processor.getClient().isServerLocalMode()) {
        if (bounds.isEmpty()) {
            bounds = WindowHelper::getWindowScreenBounds(this);
        }
        if (!bounds.isEmpty()) {
            return {bounds.getRight() + 10, bounds.getY()};
        }
    }
    return {};
}

void PluginEditor::getPresetsMenu(PopupMenu& menu, const File& dir) {
    traceScope();

    if (!dir.exists()) {
        return;
    }

    auto files = dir.findChildFiles(File::findFiles | File::findDirectories, false);
    files.sort();
    for (auto file : files) {
        if (file.isDirectory()) {
            PopupMenu subm;
            getPresetsMenu(subm, file);
            menu.addSubMenu(file.getFileName(), subm);
        } else if (file.getFileExtension() == ".preset") {
            auto& cached = m_presetModeCache[file.getFullPathName()];
            auto mtime = file.getLastModificationTime();
            if (cached.first != mtime) {
                cached = {mtime, jsonGetValue(configParseFile(file.getFullPathName()), "Mode", String())};
            }
            auto& mode = cached.second;
            if (mode.isNotEmpty() && mode != m_processor.getMode()) {
                continue;
            }
            menu.addItem(file.getFileNameWithoutExtension(), [this, file] {
                traceScope();
                m_processor.loadPreset(file);
            });
        }
    }
}

void PluginEditor::resetPluginScreen() {
    m_pluginScreen.setImage(ImageCache::getFromMemory(Images::pluginlogo_png, Images::pluginlogo_pngSize));
    m_pluginScreen.setBounds(200, SCREENTOOLS_HEIGHT + SCREENTOOLS_MARGIN * 2, PLUGINSCREEN_DEFAULT_W,
                             PLUGINSCREEN_DEFAULT_H);
    m_pluginScreen.removeMouseListener(&m_processor.getClient());
    m_pluginScreen.removeKeyListener(&m_processor.getClient());
    m_pluginScreenEmpty = true;
}

void PluginEditor::setPluginScreen(const Image& img, int w, int h) {
    if (m_pluginScreenEmpty) {
        m_pluginScreenEmpty = false;
        m_pluginScreen.addMouseListener(&m_processor.getClient(), true);
        m_pluginScreen.addKeyListener(&m_processor.getClient());
    }
    m_pluginScreen.setSize(w, h);
    m_pluginScreen.setImage(img);
}

bool PluginEditor::genericEditorEnabled() const {
    bool ret = m_processor.getGenericEditor();
    if (!ret) {
        int active = m_processor.getActivePlugin();
        if (active > -1 && m_processor.getLoadedPlugin(active).ok) {
            ret = !m_processor.getLoadedPlugin(active).hasEditor;
        }
    }
    return ret;
}

void PluginEditor::updateParamValue(int paramIdx) {
    if (genericEditorEnabled()) {
        m_genericEditor.updateParamValue(paramIdx);
    }
}

void PluginEditor::updatePluginStatus(int idx, bool ok, const String& err) {
    if (idx > -1 && (size_t)idx < m_pluginButtons.size()) {
        auto* b = m_pluginButtons[(size_t)idx].get();
        setPluginButtonStatus(b, ok, err, m_processor.isBypassed(idx));
        if (idx == m_processor.getActivePlugin()) {
            resetPluginScreen();
        }
    }
}

void PluginEditor::hidePluginFromServer(int idx) {
    int active = m_processor.getActivePlugin();
    if (active == idx) {
        m_wantsScreenUpdates = false;
        m_processor.getClient().setPluginScreenUpdateCallback(nullptr);
        unhighlightPluginButton(idx);
        resetPluginScreen();
        resized();
    }
}

}  // namespace e47
