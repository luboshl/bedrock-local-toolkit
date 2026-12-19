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

    // Strength 5 preserves the original key and wheel curves. At higher
    // strengths more travel happens early, followed by a longer settling tail.
    inline Sample EaseCurve(double t, double exponent, double slope = 0)
    {
        const double tail = std::pow(1 - t, exponent - 1);
        return {1 - tail * (1 - t) * (1 + (exponent - slope) * t),
            tail * (slope + (exponent + 1) * (exponent - slope) * t)};
    }

    inline Sample KeyCurve(double t, double strength = 5)
    {
        if (strength != 5) return EaseCurve(t, 2.5 + .5 * strength);
        // Original v1.5.14 key motion, with no general power evaluation.
        const double remaining = 1 - t;
        const double fourth = remaining * remaining * remaining * remaining;
        return {1 - fourth * remaining * (1 + 5 * t), 30 * t * fourth};
    }

    inline double WheelExponent(double strength)
    {
        // Terminal acceleration decays as (1 - t)^(exponent - 2).
        // Keep the weakest curve above two and preserve strength 5 and up.
        return 3 + (strength - 5) * (strength < 5 ? .125 : .25);
    }

    inline Sample WheelCurve(double t, double strength, double slope)
    {
        if (strength != 5) return EaseCurve(t, WheelExponent(strength), slope);
        const double remaining = 1 - t;
        return {
            1 - remaining * remaining * remaining * (1 + (3 - slope) * t),
            remaining * remaining * (slope + (12 - 4 * slope) * t)
        };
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
