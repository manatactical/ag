/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef MouseButtons_hpp
#define MouseButtons_hpp

#include <JuceHeader.h>

#include "KeyAndMouseCommon.hpp"

namespace e47 {

// Mouse buttons a client holds down on the server desktop. Not thread safe, used on the message thread only.
struct MouseButtons {
    bool down[3] = {};
    Point<float> pos;

    void track(MouseEvType t, Point<float> p) {
        pos = p;
        if (t == LEFT_DOWN || t == LEFT_UP) {
            down[0] = t == LEFT_DOWN;
        } else if (t == RIGHT_DOWN || t == RIGHT_UP) {
            down[1] = t == RIGHT_DOWN;
        } else if (t == OTHER_DOWN || t == OTHER_UP) {
            down[2] = t == OTHER_DOWN;
        }
    }

    bool isReleaseOfPressed(MouseEvType t) const {
        return (t == LEFT_UP && down[0]) || (t == RIGHT_UP && down[1]) || (t == OTHER_UP && down[2]);
    }

    // calls send(type, position) with an up event for every pressed button
    template <typename F>
    void releaseAll(F send) {
        const MouseEvType up[] = {LEFT_UP, RIGHT_UP, OTHER_UP};
        for (int i = 0; i < 3; i++) {
            if (down[i]) {
                down[i] = false;
                send(up[i], pos);
            }
        }
    }
};

}  // namespace e47

#endif /* MouseButtons_hpp */
