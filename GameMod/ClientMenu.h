#pragma once

#include <algorithm>
#include <string>
#include <vector>
#include <cmath>

namespace clientmenu
{
    constexpr int kDefaultBlur = 3;
    constexpr int kMaxBlur = 8;

    struct Motion
    {
        float from = 0, to = 0;
        double start = 0, duration = 0;

        float At(double now, bool easeOut = false) const
        {
            if (duration <= 0 || now >= start + duration) return to;
            const float t = std::clamp(float((now - start) / duration), 0.f, 1.f);
            const float eased = easeOut ? 1 - (1 - t) * (1 - t) * (1 - t) : t * t * (3 - 2 * t);
            return from + (to - from) * eased;
        }

        void Animate(float target, double now, double milliseconds, bool easeOut = false)
        {
            if (target == to) return;
            from = At(now, easeOut);
            to = target;
            start = now;
            duration = milliseconds * std::abs(to - from);
        }
    };

    inline float MenuScale(float opacity) { return .9f + .1f * opacity; }

    inline float ToMenuCoordinate(int point, int extent, float opacity)
    {
        const float center = extent * .5f;
        return center + (point - center) / MenuScale(opacity);
    }

    constexpr float kPageTravel = .1f;
    inline float PageTravel(float offset)
    {
        // Keep the return to Home unchanged.
        return offset * (offset < 0 ? .2f : kPageTravel);
    }

    inline float Fade(float distance, float width)
    {
        const float t = std::clamp(distance / width, 0.f, 1.f);
        return 1.f - t * t * (3.f - 2.f * t);
    }

    inline float GlowProfile(float distance, float width)
    {
        return (.20f * Fade(distance, width * .4f) + .195f * Fade(distance, width)) / .395f;
    }

    inline float PageOffset(const Motion& slide, double now)
    {
        return slide.At(now, true);
    }

    inline unsigned DurationUnits(unsigned ms)
    {
        // Old INIs can specify individual milliseconds. Keep that timing until
        // edited and display the nearest selectable ten-millisecond unit.
        return std::clamp((ms + 5) / 10, 1u, 50u);
    }

    inline std::wstring DurationLabel(unsigned ms)
    {
        return std::to_wstring(DurationUnits(ms));
    }

    inline float StartupHeight(float width, float height)
    {
        // The capsule is 2.74 heights wide with a 0.16-height glow on each side.
        return (std::min)(height * .135f, width * .92f / 3.06f);
    }

    enum class Notice { None, Started, Closing };

    struct Notification
    {
        static constexpr double kSlideMs = 220;
        Notice kind = Notice::None;
        double start = 0;
        bool announced = false;
        float outgoing = 0;

        void Update(bool ready, bool closing, double now, float displayed = -1)
        {
            if (closing && kind != Notice::Closing)
            {
                outgoing = kind == Notice::Started && announced ? (displayed < 0 ? Progress(now) : displayed) : 0;
                kind = Notice::Closing;
                start = now + kSlideMs * outgoing;
            }
            else if (kind == Notice::None && !announced && ready)
            {
                kind = Notice::Started;
                start = now;
            }
        }

        double Duration() const { return 2 * kSlideMs + (kind == Notice::Closing ? 600 : 5000); }

        float Progress(double now) const
        {
            if (kind == Notice::None) return 0;
            if (outgoing > 0 && now < start)
            {
                const float t = std::clamp(float((start - now) / (kSlideMs * outgoing)), 0.f, 1.f);
                return outgoing * (1 - (1 - t) * (1 - t) * (1 - t));
            }
            const double elapsed = now - start;
            const float t = std::clamp(float((std::min)(elapsed, Duration() - elapsed) / kSlideMs), 0.f, 1.f);
            return 1 - (1 - t) * (1 - t) * (1 - t);
        }
    };

    enum class Page { Home, General, Zoom, Nametag, Fps };
    enum Control {
        Avatar, MenuZoom, MenuNametag, MenuDay, MenuFps, MenuBright, Settings,
        ActivationKey, MenuFirstFov, MenuThirdFov, MenuInEnabled, MenuTransition, MenuOutEnabled, MenuZoomOutDuration,
        MenuSensitivity100, MenuSensitivity30, MenuSensitivity1, MenuSmoothing, MenuSmoothingStrength, MenuEaseOut, MenuEaseStrength, MenuShowCurrentFov, MenuNametagHud, MenuFpsSize, MenuFpsX, MenuFpsY,
        OpenKey, CloseKeys, BlurStrength
    };

    inline const std::vector<Control>& Controls(Page page)
    {
        static const std::vector<Control> home{Avatar, MenuZoom, MenuNametag, MenuDay, MenuFps, MenuBright};
        static const std::vector<Control> zoom{Avatar, ActivationKey, MenuFirstFov, MenuThirdFov,
            MenuInEnabled, MenuTransition, MenuOutEnabled, MenuZoomOutDuration,
            MenuSensitivity100, MenuSensitivity30, MenuSensitivity1, MenuSmoothing, MenuSmoothingStrength, MenuEaseOut, MenuEaseStrength, MenuShowCurrentFov};
        static const std::vector<Control> nametag{Avatar, MenuNametagHud};
        static const std::vector<Control> fps{Avatar, MenuFpsSize, MenuFpsX, MenuFpsY};
        static const std::vector<Control> general{Avatar, OpenKey, CloseKeys, BlurStrength};
        switch (page)
        {
        case Page::Home: return home;
        case Page::Zoom: return zoom;
        case Page::Nametag: return nametag;
        case Page::Fps: return fps;
        default: return general;
        }
    }

    // Paired controls are adjacent in keyboard order and share one visual row.
    inline Control RowSwitch(Control control)
    {
        switch (control)
        {
        case MenuTransition: return MenuInEnabled;
        case MenuZoomOutDuration: return MenuOutEnabled;
        case MenuSmoothingStrength: return MenuSmoothing;
        case MenuEaseStrength: return MenuEaseOut;
        default: return control;
        }
    }

    struct HomeMotion
    {
        float scale[MenuBright + 1]{};
        int pressed = -1;
        double releaseAt = 0;
        double lastFrame = 0;

        void Press(Control control, double now)
        {
            pressed = control;
            releaseAt = now + 85.0 / 1.5;
        }

        bool Suspend(const HomeMotion* displayed)
        {
            // The last committed tile may still be scaled even when the
            // worker has already prepared a neutral replacement.
            bool redraw = pressed >= 0;
            for (int i = MenuZoom; i <= MenuBright; ++i)
                redraw |= scale[i] != 0 || (displayed && displayed->scale[i] != 0);
            *this = {};
            return redraw;
        }

        bool Advance(int hovered, double now)
        {
            if (now - lastFrame < 12) return false;
            const float blend = static_cast<float>((std::min)(now - lastFrame, 25.0) * 1.5 / 55);
            lastFrame = now;
            if (now >= releaseAt) pressed = -1;
            bool changed = false;
            for (int i = MenuZoom; i <= MenuBright; ++i)
            {
                const float target = i == pressed ? -.03f : i == hovered ? .065f : 0;
                const float delta = target - scale[i];
                if (!delta) continue;
                scale[i] = std::abs(delta) < .002f ? target : scale[i] + delta * blend;
                changed = true;
            }
            return changed;
        }
    };

    struct Navigation
    {
        Page page = Page::Home;
        int index = 1;
        Control Selected() const { return Controls(page)[index]; }

        void Show(Page next)
        {
            page = next;
            index = next == Page::General ? 0 : 1;
        }

        bool OpenSettings()
        {
            switch (Selected())
            {
            case MenuZoom: Show(Page::Zoom); return true;
            case MenuNametag: Show(Page::Nametag); return true;
            case MenuFps: Show(Page::Fps); return true;
            case Avatar: if (page == Page::Home) { Show(Page::General); return true; } return false;
            default: return false;
            }
        }

        void Move(int horizontal, int vertical)
        {
            const int last = static_cast<int>(Controls(page).size()) - 1;
            if (page == Page::Home && vertical)
            {
                if (index == 0) index = vertical > 0 ? 1 : 4;
                else if (vertical > 0) index = index <= 2 ? index + 3 : 0;
                else index = index > 3 ? index - 3 : 0;
            }
            else
            {
                const int delta = horizontal + vertical;
                index = (index + delta + last + 1) % (last + 1);
                if (Selected() == CloseKeys) index = (index + delta + last + 1) % (last + 1);
            }
        }
    };

    inline const wchar_t* Label(Control control)
    {
        static constexpr const wchar_t* labels[] = {
            L"Home", L"Zoom", L"Nametag", L"Always Day", L"FPS", L"Full Bright", L"Settings",
            L"Activation key", L"First-person FOV", L"Third-person FOV",
            L"In animation switch", L"In animation time", L"Out animation switch", L"Out animation time",
            L"100 FOV Sensitivity", L"30 FOV Sensitivity", L"1 FOV Sensitivity", L"Camera smoothing switch", L"Camera smoothing", L"Ease out", L"Ease out", L"Show current FOV",
            L"Show when HUD hidden", L"Font size", L"X position", L"Y position", L"Open Client menu key", L"Close Client menu keys", L"Background blur"
        };
        static_assert(sizeof(labels) / sizeof(*labels) == BlurStrength + 1);
        return labels[control];
    }
}
