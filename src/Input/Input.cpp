#include "Input.h"

void Input::accumulate(const Input& frame)
{
    down_ = frame.down_;
    pressed_ |= frame.pressed_;
    released_ |= frame.released_;
    position_ = frame.position_;
    delta_ += frame.delta_;
    scroll_ += frame.scroll_;
}

void Input::clearTransient()
{
    pressed_.reset();
    released_.reset();
    delta_ = {};
    scroll_ = {};
}
