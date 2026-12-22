/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#include "NewServerWindow.hpp"

#include <JuceHeader.h>

#include "Utils.hpp"

namespace e47 {

NewServerWindow::NewServerWindow(float x, float y) : TopLevelWindow("New Server", true) {
    setBounds((int)lroundf(x), (int)lroundf(y), 196, 70);

    addChildAndSetID(&m_server, "server");
    m_server.setBounds(5, 5, 188, 25);
    m_server.setTitle("Server address");
    m_server.onEscapeKey = [this] { delete this; };

    addChildComponent(m_error);
    m_error.setBounds(0, 65, 196, 30);
    m_error.setFont(Font(11, Font::plain));
    m_error.setColour(Label::textColourId, Colours::red);

    addChildAndSetID(&m_cancel, "cancel");
    m_cancel.setBounds(5, 35, 90, 25);
    m_cancel.setButtonText("Cancel");
    m_cancel.addListener(this);

    addChildAndSetID(&m_ok, "ok");
    m_ok.setBounds(100, 35, 90, 25);
    m_ok.setButtonText("Add");
    m_ok.addListener(this);

    setAlwaysOnTop(true);
    setVisible(true);
    toFront(true);
    m_server.grabKeyboardFocus();
}

NewServerWindow::~NewServerWindow() {}

void NewServerWindow::paint(Graphics& g) {
    g.fillAll(getLookAndFeel().findColour(ResizableWindow::backgroundColourId));  // clear the background
}

void NewServerWindow::buttonClicked(Button* button) {
    if (button == &m_ok) {
        auto input = m_server.getText().trim();
        auto error = getInputError(input);
        if (error.isNotEmpty()) {
            m_error.setText(error, NotificationType::dontSendNotification);
            m_error.setVisible(true);
            setSize(getWidth(), 100);
            return;
        }
        if (m_onOk != nullptr) {
            m_onOk(input);
        }
    }
    delete this;
}

bool NewServerWindow::keyPressed(const KeyPress& key) {
    if (key.isKeyCode(KeyPress::escapeKey)) {
        delete this;
        return true;
    }
    return false;
}

String NewServerWindow::getInputError(const String& input) {
    if (input.isEmpty()) {
        return "Enter a host name or IP address";
    }
    if (input.contains("://")) {
        return "Enter a host name or IP address, not a URL";
    }
    ServerInfo info(input);
    auto& host = info.getHost();
    // "::1" and the like have no first part for the parser
    if (!info.isValid() || (host.isEmpty() && !input.contains("::")) || host.containsAnyOf(" \t\r\n/")) {
        return "This is not a valid server address";
    }
    return {};
}

}  // namespace e47
