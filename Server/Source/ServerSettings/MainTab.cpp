/*
 * Copyright (c) 2024 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Kieran Coulter
 */

#include "MainTab.hpp"

namespace e47 {

MainTab::MainTab(MainSettings mainSettings) {
    int row = 0;

    m_nameLabel.setText("Server Name:", NotificationType::dontSendNotification);
    m_nameLabel.setBounds(getLabelBounds(row));
    addAndMakeVisible(m_nameLabel);

    m_nameText.setText(mainSettings.name);
    m_nameText.setBounds(getWideFieldBounds(row));
    m_nameText.setTitle(m_nameLabel.getText());
    addAndMakeVisible(m_nameText);

    row++;

    m_idLabel.setText("Server ID:", NotificationType::dontSendNotification);
    m_idLabel.setBounds(getLabelBounds(row));
    addAndMakeVisible(m_idLabel);

    String idStr(mainSettings.id);
    m_idTextLabel.setText(idStr, NotificationType::dontSendNotification);
    m_idTextLabel.setBounds(getFieldBounds(row));
    m_idTextLabel.setJustificationType(Justification::right);
    addAndMakeVisible(m_idTextLabel);

    row++;

    String tooltip;
    tooltip << "Chain Isolation: Each AG plugin chain created by an AG plugin will run in a dedicated process."
            << newLine << newLine
            << "Plugin Isolation: Each plugin loaded into an AG plugin chain will run in a dedicated process.";
    m_sandboxLabel.setText("Sandbox Mode:", NotificationType::dontSendNotification);
    m_sandboxLabel.setBounds(getLabelBounds(row));
    m_sandboxLabel.setTooltip(tooltip);
    addAndMakeVisible(m_sandboxLabel);

    m_sandboxMode.setBounds(getWideFieldBounds(row));
    m_sandboxMode.addItem("Disabled", 1);
    m_sandboxMode.addItem("Chain Isolation", 2);
    m_sandboxMode.addItem("Plugin Isolation", 3);
    m_sandboxMode.setSelectedItemIndex(mainSettings.mode);
    m_sandboxMode.setTooltip(tooltip);
    m_sandboxMode.setTitle(m_sandboxLabel.getText());
    addAndMakeVisible(m_sandboxMode);

    row++;

    tooltip.clear();
    tooltip << "The IP address the server listens on. Leave empty to listen on all network interfaces. An invalid "
               "address makes the server listen on 127.0.0.1 only.";
    m_bindAddressLabel.setText("Bind Address:", NotificationType::dontSendNotification);
    m_bindAddressLabel.setBounds(getLabelBounds(row));
    m_bindAddressLabel.setTooltip(tooltip);
    addAndMakeVisible(m_bindAddressLabel);

    m_bindAddressText.setText(mainSettings.bindAddress);
    m_bindAddressText.setBounds(getWideFieldBounds(row));
    m_bindAddressText.setTooltip(tooltip);
    m_bindAddressText.setTitle(m_bindAddressLabel.getText());
    addAndMakeVisible(m_bindAddressText);

    row++;

    tooltip.clear();
    tooltip << "Comma separated IP addresses that may connect, wildcards are allowed (e.g. 192.168.1.*). Leave empty "
               "to allow everyone. This computer is always allowed.";
    m_allowedHostsLabel.setText("Allowed Hosts:", NotificationType::dontSendNotification);
    m_allowedHostsLabel.setBounds(getLabelBounds(row));
    m_allowedHostsLabel.setTooltip(tooltip);
    addAndMakeVisible(m_allowedHostsLabel);

    m_allowedHostsText.setText(mainSettings.allowedHosts.joinIntoString(", "));
    m_allowedHostsText.setBounds(getWideFieldBounds(row));
    m_allowedHostsText.setTooltip(tooltip);
    m_allowedHostsText.setTitle(m_allowedHostsLabel.getText());
    addAndMakeVisible(m_allowedHostsText);

    row++;

    tooltip.clear();
    tooltip << "Send text copied on this computer to the connected client while a plugin editor is open.";
    m_clipboardSyncLabel.setText("Send Clipboard to Client:", NotificationType::dontSendNotification);
    m_clipboardSyncLabel.setBounds(getLabelBounds(row));
    m_clipboardSyncLabel.setTooltip(tooltip);
    addAndMakeVisible(m_clipboardSyncLabel);

    m_clipboardSync.setBounds(getCheckBoxBounds(row));
    m_clipboardSync.setToggleState(mainSettings.clipboardSync, NotificationType::dontSendNotification);
    m_clipboardSync.setTooltip(tooltip);
    m_clipboardSync.setTitle(m_clipboardSyncLabel.getText());
    addAndMakeVisible(m_clipboardSync);
}

void MainTab::paint(Graphics& g) {
    auto bgColour = LookAndFeel::getDefaultLookAndFeel().findColour(ResizableWindow::backgroundColourId);
    g.setColour(bgColour);
}

void MainTab::resized() {}

}  // namespace e47