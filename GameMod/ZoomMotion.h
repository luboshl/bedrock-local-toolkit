#pragma once

#include <algorithm>
#include <cmath>

namespace zoom::motion
{
    constexpr unsigned kDefaultInMs = 200;
    constexpr unsigned kDefaultOutMs = 300;
    constexpr double kFovHalfAngleRadians = 0.0087266462599716478846;

    inline double LogFovProjection(float fov)
    {
        return std::log(std::tan(fov * kFovHalfAngleRadians));
    }

    inline float ProjectedFov(double start, double end, double progress)
    {
        return static_cast<float>(std::atan(std::exp(start + (end - start) * progress)) / kFovHalfAngleRadians);
    }

    struct Sample
    {
        double progress;
        double slope;
    };

    inline Sample KeyCurve(double t)
    {
        // A short acceleration followed by a long tail, sampled by elapsed time.
        const double remaining = 1 - t;
        const double fourth = remaining * remaining * remaining * remaining;
        return {1 - fourth * remaining * (1 + 5 * t), 30 * t * fourth};
    }

    inline double ReleaseFraction(float original, float current, float target)
    {
        const double distance = std::abs(original - current);
        const double full = target > 0 ? std::abs(original - target) : 0;
        if (distance == 0) return 0;
        if (full == 0) return 1;
        return (std::min)(1., distance / full);
    }
}
