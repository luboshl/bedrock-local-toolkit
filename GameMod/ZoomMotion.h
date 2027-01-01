#pragma once

#include <algorithm>
#include <cmath>

namespace zoom::motion
{
    constexpr int kDefaultStrength = 7;
    constexpr float kWheelDegrees = 5.f;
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

    // Integrate a positive, strictly decreasing angular speed. Both
    // endpoints are exact and every strength reaches zero speed at t=1.
    inline Sample KeyCurve(double t, double strength = kDefaultStrength)
    {
        const double exponent = 2 + 2 * (std::clamp(strength, 1., 10.) - 1) / 9;
        const double speed = std::pow(1 - t, exponent - 1);
        return {1 - (1 - t) * speed, exponent * speed};
    }

    inline Sample ForcedRestoreCurve(double t) { return KeyCurve(t); }
    inline Sample LivePresetCurve(double t) { return KeyCurve(t); }

    // A longer destination at the same deadline can require more speed
    // than is left in the old curve. Start the new notch at no less than
    // the quadratic slope instead of accelerating later in the segment.
    inline Sample WheelCurve(double t, double strength, double initialSlope)
    {
        if (initialSlope <= 0) return KeyCurve(t, strength);
        const double exponent = std::clamp(initialSlope, 2., KeyCurve(0, strength).slope);
        const double speed = std::pow(1 - t, exponent - 1);
        return {1 - (1 - t) * speed, exponent * speed};
    }

    inline float AngularFov(float from, float to, double progress)
    {
        return static_cast<float>(from + (double(to) - from) * progress);
    }

    inline double ReleaseDuration(float current, float preset, float minimum, double inMs, double outMs)
    {
        if (preset <= minimum || current >= preset) return inMs;
        if (current <= minimum) return outMs;
        // Keep both differences in degrees at the same precision, including
        // fractional presets and minima at the far ends of the supported range.
        const double depth = (double(preset) - current) / (double(preset) - minimum);
        return inMs + (outMs - inMs) * depth;
    }

    // Above 25 degrees use angular distance. Below it use projection distance
    // so the deep end stays controllable. Eight equal steps span 25 to 5 degrees.
    inline float WheelTarget(float from, float limit, long steps)
    {
        constexpr float pivot = 25.f;
        constexpr double degrees = kWheelDegrees;
        const double projection = LogFovProjection(pivot);
        const double unit = (projection - LogFovProjection(5)) / 8;
        const auto position = [&](float fov) {
            return fov >= pivot ? (fov - pivot) / degrees : (LogFovProjection(fov) - projection) / unit;
        };
        // Divide the remaining range into whole, equal steps. Recompute on
        // reversal to avoid a short final notch even from an off-grid sample.
        const double end = position(limit);
        while (steps)
        {
            const double start = position(from);
            const double distance = end - start;
            const double count = std::round(std::abs(distance));
            if (count <= 1) return limit;
            const double next = start + distance / count;
            // Each notch has a float target, including in a coalesced batch.
            from = static_cast<float>(next >= 0 ? pivot + next * degrees :
                std::atan(std::exp(projection + next * unit)) / kFovHalfAngleRadians);
            steps += steps < 0 ? 1 : -1;
        }
        return from;
    }
}
