#pragma once

#include <bitset>
#include <cstddef>
#include <glm/vec2.hpp>

enum class Key
{
    A,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,
    Space,
    Escape,
    Tab,
    Enter,
    Left,
    Right,
    Up,
    Down,
    LeftShift,
    RightShift,
    LeftControl,
    RightControl,
    LeftAlt,
    RightAlt,
    Count
};

enum class MouseButton
{
    Left,
    Right,
    Middle,
    Count
};

// A snapshot can cover one platform frame or multiple frames before a simulation tick.
class Input
{
  public:
    template <class Button> bool isDown(Button button) const { return down_[index(button)]; }
    template <class Button> bool isPressed(Button button) const { return pressed_[index(button)]; }
    template <class Button> bool isReleased(Button button) const
    {
        return released_[index(button)];
    }

    template <class Button> void setDown(Button button, bool down)
    {
        const auto i = index(button);
        if (down_[i] == down)
            return;
        down_[i] = down;
        (down ? pressed_ : released_).set(i);
    }

    glm::vec2 mousePosition() const { return position_; }
    glm::vec2 mouseDelta() const { return delta_; }
    glm::vec2 scrollDelta() const { return scroll_; }
    void setMouse(glm::vec2 position, glm::vec2 delta)
    {
        position_ = position;
        delta_ = delta;
    }
    void scroll(glm::vec2 delta) { scroll_ += delta; }
    void accumulate(const Input& frame);
    void clearTransient();

  private:
    static constexpr size_t keyCount = static_cast<size_t>(Key::Count);
    static size_t index(Key key) { return static_cast<size_t>(key); }
    static size_t index(MouseButton button) { return keyCount + static_cast<size_t>(button); }

    std::bitset<keyCount + static_cast<size_t>(MouseButton::Count)> down_, pressed_, released_;
    glm::vec2 position_{}, delta_{}, scroll_{};
};
