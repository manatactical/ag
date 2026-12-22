/*
* Copyright (c) 2024 Andreas Pohl
* Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
*
* Author: Kieran Coulter
*/

#pragma once

#include <JuceHeader.h>
#include "TabCommon.h"
#include "Utils.hpp"

namespace e47 {

class MainTab : public juce::Component {
  public:
    MainTab(MainSettings mainSettings);
    void paint(Graphics& g) override;
    void resized() override;
    String getNameText() { return m_nameText.getText(); }
    int getSandboxSelectedIndex() { return m_sandboxMode.getSelectedItemIndex(); }
    String getBindAddressText() { return m_bindAddressText.getText(); }
    String getAllowedHostsText() { return m_allowedHostsText.getText(); }

  private:
    Label m_nameLabel, m_idLabel, m_sandboxLabel, m_idTextLabel, m_bindAddressLabel,
        m_allowedHostsLabel;
    TextEditor m_nameText, m_bindAddressText, m_allowedHostsText;
    ComboBox m_sandboxMode;
};

}  // namespace e47
