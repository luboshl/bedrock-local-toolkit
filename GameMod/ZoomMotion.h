#pragma once

#include <algorithm>
#include <cmath>

namespace zoom::motion
{
    constexpr int kDefaultStrength = 7;
    constexpr float kWheelDegrees = 10.f;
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

    // Blend linear travel with cubic ease-out, 1 - (1 - t)^3.
    // Strength weights the curve and its derivative on the same normalized clock.
    inline Sample KeyCurve(double t, double strength = kDefaultStrength)
    {
        const double amount = .04 + .96 * (std::clamp(strength, 1., 10.) - 1) / 9;
        const double remaining = 1 - t;
        // Preserve the established blend through strength 5. Gradually
        // replace its cubic component with quartic travel at higher strengths.
        const double extra = std::clamp((strength - 5) / 5, 0., 1.);
        const double square = remaining * remaining;
        return {t + amount * t * remaining * ((2 - t) + extra * square),
            1 - amount + amount * square * (3 + extra * (4 * remaining - 3))};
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

    // On a continuing burst, match the incoming projection velocity at the
    // splice and return to the selected curve by the first quarter.
    inline Sample WheelCurve(double t, double strength, double initialSlope)
    {
        auto sample = KeyCurve(t, strength);
        // Taper only the residual linear speed to zero over the last tenth.
        // Integrate 1 - smoothstep(u) and normalize its area (0.95), so the
        // existing deadline and nonlinear part of the curve stay unchanged.
        const double linear = KeyCurve(1, strength).slope;
        const double uTail = (std::max)(0., 1 - 10 * (1 - t));
        const double square = uTail * uTail;
        sample.progress += linear * (.05 * t - .1 * square * uTail * (1 - .5 * uTail)) / .95;
        sample.slope += linear * ((.05 - square * (3 - 2 * uTail)) / .95);
        if (initialSlope <= 0 || t >= .25) return sample;
        const double delta = initialSlope - (KeyCurve(0, strength).slope + linear * .05 / .95);
        const double u = 1 - 4 * t;
        sample.progress += delta * t * u * u * u;
        sample.slope += delta * u * u * (1 - 16 * t);
        return sample;
    }

    inline double ReleaseDuration(float current, float preset, float minimum, double inMs, double outMs)
    {
        if (preset <= minimum) return inMs;
        const double depth = std::clamp((double(preset) - current) / (preset - minimum), 0., 1.);
        return inMs + (outMs - inMs) * depth;
    }

    // Above 25 degrees use angular distance. Below it use projection distance
    // so the deep end stays controllable. One unit spans three old notch caps.
    inline float WheelTarget(float from, float limit, long steps)
    {
        constexpr float pivot = 25.f;
        constexpr double degrees = kWheelDegrees;
        const double projection = LogFovProjection(pivot);
        const double unit = 3 * (projection - LogFovProjection(pivot - float(degrees / 3)));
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
