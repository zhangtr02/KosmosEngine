#pragma once

// Wall times in milliseconds, accumulated over all simulation ticks of a rendered frame.
struct SceneTimings
{
    double animationMs{};
    double transformMs{};
    double extractionMs{};
};
