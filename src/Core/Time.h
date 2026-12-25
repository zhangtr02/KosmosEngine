#pragma once

#include <chrono>

// Seconds from a monotonic clock for frame deltas, profiling and exposure adaptation.
inline double monotonicSeconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
