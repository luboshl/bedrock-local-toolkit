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

    inline double ReleaseDuration(float original, float current, float preset, float minimum,
        double inMs, double outMs, bool afterWheel = false)
    {
        if (original == current) return 0;
        // A wheel retarget must never replace the perspective preset as the
        // reference for the release. Interpolate in degrees, not projection.
        // With a wider preset the same FOV can occur on entry or after a
        // wheel adjustment. Only the former gets partial-press timing.
        if (current < preset && preset > minimum && (afterWheel || current < original))
        {
            const double depth = std::clamp(double(preset - current) / (preset - minimum), 0., 1.);
            return inMs + (outMs - inMs) * depth;
        }
        // Partial presses (including wider presets) travel only part of the way.
        const double full = std::abs(original - preset);
        return full ? inMs * (std::min)(1., std::abs(original - current) / full) : inMs;
    }
}
