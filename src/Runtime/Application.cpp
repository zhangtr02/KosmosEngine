#include "Application.h"
#include "Core/Time.h"
#include <algorithm>

bool Application::waitForWindow(Window& window)
{
    while (window.minimized() && !window.shouldClose())
    {
        window.waitEvents();
        previousTime_ = 0;
    }
    return !window.shouldClose();
}

float Application::nextFrame()
{
    const double now = monotonicSeconds();
    // Exclude startup and limit movement after long stalls.
    const double delta = previousTime_ ? std::min(now - previousTime_, 0.1) : 0.0;
    previousTime_ = now;
    return static_cast<float>(delta);
}
