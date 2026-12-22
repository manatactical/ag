/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef NewServerWindow_hpp
#define NewServerWindow_hpp

#include <JuceHeader.h>

namespace e47 {

class NewServerWindow : public TopLevelWindow, public TextButton::Listener {
  public:
    NewServerWindow(float x, float y);
    ~NewServerWindow() override;

    void paint(Graphics&) override;

    virtual void buttonClicked(Button* button) override;

    using OkFuction = std::function<void(String s)>;
    void onOk(OkFuction f) { m_onOk = f; }

    bool keyPressed(const KeyPress& key) override;

    // why the (trimmed) input can't be a server, empty if it can
    static String getInputError(const String& input);

  private:
    TextEditor m_server;
    Label m_error;
    TextButton m_ok;
    TextButton m_cancel;

    OkFuction m_onOk;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NewServerWindow)
};

}  // namespace e47

#endif  // NewServerWindow_hpp
