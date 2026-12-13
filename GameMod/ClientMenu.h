#pragma once

#include <algorithm>
#include <vector>
#include <cmath>

namespace clientmenu
{
    constexpr int kDefaultBlur = 3;
    constexpr int kMaxBlur = 8;

    enum class Page { Home, General, Zoom, Nametag, Fps };
    enum Control {
        Avatar, MenuZoom, MenuNametag, MenuDay, MenuFps, MenuBright, Settings,
        ActivationKey, MenuFirstFov, MenuThirdFov, MenuTransition, MenuZoomOutDuration,
        MenuSensitivity100, MenuSensitivity45, MenuSensitivity1, MenuSmoothing, MenuSmoothingStrength, MenuNametagHud, MenuFpsSize,
        OpenKey, CloseKeys, BlurStrength
    };

    inline const std::vector<Control>& Controls(Page page)
    {
        static const std::vector<Control> home{Avatar, MenuZoom, MenuNametag, MenuDay, MenuFps, MenuBright, Settings};
        static const std::vector<Control> zoom{Avatar, ActivationKey, MenuFirstFov, MenuThirdFov, MenuTransition,
            MenuZoomOutDuration, MenuSensitivity100, MenuSensitivity45, MenuSensitivity1, MenuSmoothing, MenuSmoothingStrength};
        static const std::vector<Control> nametag{Avatar, MenuNametagHud};
        static const std::vector<Control> fps{Avatar, MenuFpsSize};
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

    struct HomeMotion
    {
        float scale[Settings + 1]{};
        int pressed = -1;
        double releaseAt = 0;
        double lastFrame = 0;

        void Press(Control control, double now)
        {
            pressed = control;
            releaseAt = now + 85;
        }

        bool Advance(int hovered, double now)
        {
            if (now - lastFrame < 12) return false;
            const float blend = static_cast<float>((std::min)(now - lastFrame, 25.0) / 55);
            lastFrame = now;
            if (now >= releaseAt) pressed = -1;
            bool changed = false;
            for (int i = MenuZoom; i <= Settings; ++i)
            {
                const float target = i == pressed ? -.065f : i == hovered ? .065f : 0;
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
            case Settings: Show(Page::General); return true;
            default: return false;
            }
        }

        void Move(int horizontal, int vertical)
        {
            const int last = static_cast<int>(Controls(page).size()) - 1;
            if (page == Page::Home && vertical)
            {
                if (index == 0) index = vertical > 0 ? 1 : 4;
                else if (vertical > 0) index = index <= 3 ? index + 3 : 0;
                else index = index > 3 ? index - 3 : 0;
            }
            else
            {
                const int delta = horizontal + vertical;
                index = (index + delta + last + 1) % (last + 1);
                if (Selected() == CloseKeys) index += delta;
            }
        }
    };

    inline const wchar_t* Label(Control control)
    {
        static constexpr const wchar_t* labels[] = {
            L"Home", L"Zoom", L"Nametag", L"Always Day", L"FPS", L"Full Bright", L"Settings",
            L"Activation key", L"First-person FOV", L"Third-person FOV", L"In animation time",
            L"Out animation time", L"100 FOV Sensitivity (%)", L"45 FOV Sensitivity (%)", L"1 FOV Sensitivity (%)", L"Camera smoothing", L"Camera smoothing strength",
            L"Show when HUD hidden", L"Font size (px)", L"Open Client Menu Key", L"Close keys", L"Background Blur Strength"
        };
        static_assert(sizeof(labels) / sizeof(*labels) == BlurStrength + 1);
        return labels[control];
    }
}
