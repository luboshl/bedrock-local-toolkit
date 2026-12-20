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

    // Start at the linear speed for every strength. A gentle run-up over
    // the first 60% pays for the deceleration over the remaining 40%.
    // Integrating the two linear speed segments gives unit area at every
    // strength. Sample the tail backwards to land exactly on the target.
    inline Sample KeyCurve(double t, double strength = 5)
    {
        constexpr double tail = .4, start = 1 - tail;
        const double amount = .04 + .96 * (std::clamp(strength, 1., 10.) - 1) / 9;
        if (t <= start)
        {
            const double gain = amount * tail * t / start;
            return {t * (1 + gain / 2), 1 + gain};
        }
        const double remaining = 1 - t;
        const double gain = amount * (1 + tail) * remaining / tail;
        return {1 - remaining * (1 - amount + gain / 2), 1 - amount + gain};
    }

    // Interrupted gameplay retains its fixed restoration profile, independently
    // of changes to key easing.
    inline Sample ForcedRestoreCurve(double t)
    {
        constexpr double bias = .5 * 4 / 9;
        constexpr double tail = .015 + .235 * 4 / 9;
        constexpr double area = 1 - .5 * tail * (1 - bias);
        if (t <= 1 - tail)
            return {t * (1 + bias * (1 - t)) / area, (1 + bias * (1 - 2 * t)) / area};
        const double speed = (1 - t) * (1 - bias + 2 * bias * tail) / (tail * area);
        return {1 - .5 * speed * (1 - t), speed};
    }

    // Retargeting a held preset through the INI keeps the original fixed
    // curve. It is independent of the selected key and wheel interpolation.
    inline Sample LivePresetCurve(double t)
    {
        const double remaining = 1 - t;
        const double fourth = remaining * remaining * remaining * remaining;
        return {1 - fourth * remaining * (1 + 5 * t), 30 * t * fourth};
    }

    // Wheel bursts always retain the original velocity-aware cubic tail.
    inline Sample WheelCurve(double t, double slope)
    {
        const double remaining = 1 - t;
        return {
            1 - remaining * remaining * remaining * (1 + (3 - slope) * t),
            remaining * remaining * (slope + (12 - 4 * slope) * t)
        };
    }
}
