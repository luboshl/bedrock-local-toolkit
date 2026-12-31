#pragma once

#include <algorithm>
#include <functional>
#include <string>
#include <vector>
#include <cmath>

namespace clientmenu
{
    constexpr int kDefaultBlur = 4;
    constexpr int kNoticeBlur = 3;
    constexpr int kMaxBlur = 8;

    constexpr unsigned kDefaultMainColor = 0x00BAFF;

    inline std::wstring ColorLabel(unsigned rgb)
    {
        std::wstring result = L"#000000";
        for (int i = 6; i > 0; --i, rgb >>= 4) result[i] = L"0123456789ABCDEF"[rgb & 15];
        return result;
    }

    inline bool ParseMainColor(const std::wstring& value, unsigned& result)
    {
        if (value.size() != 7 || value.front() != L'#') return false;
        unsigned rgb = 0;
        for (size_t i = 1; i < value.size(); ++i)
        {
            const wchar_t c = value[i];
            rgb <<= 4;
            if (c >= L'0' && c <= L'9') rgb |= c - L'0';
            else if (c >= L'A' && c <= L'F') rgb |= c - L'A' + 10;
            else if (c >= L'a' && c <= L'f') rgb |= c - L'a' + 10;
            else return false;
        }
        result = rgb;
        return true;
    }

    struct Motion
    {
        float from = 0, to = 0;
        double start = 0, duration = 0;

        float Linear(double now) const
        {
            if (duration <= 0 || now >= start + duration) return to;
            return from + (to - from) * std::clamp(float((now - start) / duration), 0.f, 1.f);
        }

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

    // Keep progress with every presented texture and input sample. Opacity
    // reaches one at the peak and cannot identify the settling pose alone.
    inline float OpeningAlpha(float progress)
    {
        return Motion{0, 1, 0, .65}.At(progress);
    }

    inline float MenuScale(float progress)
    {
        if (progress <= .65f) return .5f + .65f * OpeningAlpha(progress);
        return Motion{1.15f, 1, .65, .35}.At(progress);
    }

    inline float CloseProgress(const Motion& motion, double now)
    {
        if (motion.duration <= 0) return 0;
        const float t = std::clamp(float((now - motion.start) / motion.duration), 0.f, 1.f);
        return motion.from * (1 - t * t);
    }

    struct ScalePose
    {
        float from = 0, start = 0, alpha = 0;
        float At(float progress) const
        {
            return from > 0 ? Motion{from, 1, start, 1. - start}.At(progress) : MenuScale(progress);
        }
        float Alpha(float progress) const
        {
            return from > 0 ? Motion{alpha, 1, start, 1. - start}.At(progress) : OpeningAlpha(progress);
        }
    };

    inline float ToMenuCoordinate(int point, int extent, float opacity, ScalePose pose = {})
    {
        const float center = extent * .5f;
        return center + (point - center) / pose.At(opacity);
    }

    constexpr float kPageTravel = .05f;
    inline float PageTravel(float offset)
    {
        return offset * kPageTravel;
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

    // The atlas is storage only. The measured longest status sets the
    // common scale and the current label sets the animated capsule width.
    constexpr int kNoticeSpan = 1024;
    constexpr int kNoticeAvatar = kNoticeSpan + 8;
    constexpr int kNoticeText = kNoticeAvatar + 180;
    constexpr int kNoticeTextLimit = kNoticeSpan - 264 - 48;

    struct NoticeWidths
    {
        float label = 300;
        float widest = 300;
    };

    inline float StartupHeight(float width, float height, float widest = 300)
    {
        // 200 for the circle, 48 for the gap and end padding, 64 for glow.
        return (std::min)(height * .135f, width * .92f * 200 / (312 + widest));
    }

    enum class Notice { None, Started, Closing };

    struct Notification
    {
        // Progress is a reversible clock. The first half moves the portrait
        // down, the second expands the centered capsule and reveals the text.
        static constexpr double kSlideMs = 440;
        static float Arrival(float progress)
        {
            const float t = (std::max)(0.f, 1 - 2 * progress);
            return 1 - t * t * t;
        }
        static float Expansion(float progress)
        {
            const float t = (std::max)(0.f, 2 * progress - 1);
            return t * t * (3 - 2 * t);
        }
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

        double Duration() const { return 2 * kSlideMs + 5000; }

        float Progress(double now) const
        {
            if (kind == Notice::None) return 0;
            const double elapsed = now - start;
            if (outgoing > 0 && elapsed < 0)
                return (std::min)(outgoing, float(-elapsed / kSlideMs));
            return std::clamp(float((std::min)(elapsed, Duration() - elapsed) / kSlideMs), 0.f, 1.f);
        }
    };

    enum class Page { Home, General, Zoom, Nametag, Fps, Sneak, AutoReq, TabList, Favorites };
    enum Control {
        Avatar, MenuZoom, MenuNametag, MenuDay, MenuFps, MenuBright, MenuSneak, MenuAutoReq, MenuTabList, MenuPacks, Settings,
        ActivationKey, MenuFirstFov, MenuThirdFov, MenuMinimumFov, MenuInEnabled, MenuTransition, MenuOutEnabled, MenuZoomOutDuration,
        MenuSensitivity30, MenuSensitivity1, MenuSmoothing, MenuSmoothingStrength, MenuEaseOut, MenuEaseStrength, MenuShowCurrentFov, MenuNametagHud, MenuFpsSize, MenuFpsX, MenuFpsY,
        OpenKey, BlurEnabled, MainColor, UseCustomKey, SneakKey, AutoReqEnabled, RequeueDelay,
        TabKey, TabScale, TabX, TabY, TabOpacity, TabText, TabAvatars, TabAvatar, TabRows, TabTitle, TabCount, BlurStrength,
        PanelEnabled, PanelStrength, BoxEnabled, BoxStrength, ResetSettings
    };

    inline const std::vector<Control>& Controls(Page page)
    {
        static const std::vector<Control> home{Avatar, MenuDay, MenuAutoReq, MenuFps, MenuBright, MenuNametag, MenuPacks, MenuTabList, MenuSneak, MenuZoom};
        static const std::vector<Control> favorites{};
        static const std::vector<Control> tabList{Avatar, TabKey, TabScale, TabX, TabY, TabOpacity,
            TabText, TabAvatars, TabAvatar, TabRows, TabTitle, TabCount, ResetSettings};
        static const std::vector<Control> autoReq{Avatar, AutoReqEnabled, RequeueDelay, ResetSettings};
        static const std::vector<Control> sneak{Avatar, UseCustomKey, SneakKey, ResetSettings};
        static const std::vector<Control> zoom{Avatar, ActivationKey, MenuFirstFov, MenuThirdFov, MenuMinimumFov,
            MenuInEnabled, MenuTransition, MenuOutEnabled, MenuZoomOutDuration,
            MenuSensitivity30, MenuSensitivity1, MenuSmoothing, MenuSmoothingStrength, MenuEaseOut, MenuEaseStrength, MenuShowCurrentFov, ResetSettings};
        static const std::vector<Control> nametag{Avatar, MenuNametagHud, ResetSettings};
        static const std::vector<Control> fps{Avatar, MenuFpsSize, MenuFpsX, MenuFpsY, ResetSettings};
        static const std::vector<Control> general{Avatar, OpenKey, BlurEnabled, BlurStrength,
            PanelEnabled, PanelStrength, BoxEnabled, BoxStrength, MainColor, ResetSettings};
        switch (page)
        {
        case Page::Home: return home;
        case Page::Favorites: return favorites;
        case Page::Zoom: return zoom;
        case Page::Nametag: return nametag;
        case Page::Fps: return fps;
        case Page::Sneak: return sneak;
        case Page::TabList: return tabList;
        case Page::AutoReq: return autoReq;
        default: return general;
        }
    }

    // Paired controls are adjacent in keyboard order and share one visual row.
    inline Control RowSwitch(Control control)
    {
        switch (control)
        {
        case BlurStrength: return BlurEnabled;
        case PanelStrength: return PanelEnabled;
        case BoxStrength: return BoxEnabled;
        case MenuTransition: return MenuInEnabled;
        case MenuZoomOutDuration: return MenuOutEnabled;
        case MenuSmoothingStrength: return MenuSmoothing;
        case MenuEaseStrength: return MenuEaseOut;
        default: return control;
        }
    }

    constexpr Page kTabs[] = {Page::Home, Page::Favorites, Page::General};
    inline bool Grid(Page page) { return page == Page::Home || page == Page::Favorites; }

    inline Control Module(Page page)
    {
        switch (page)
        {
        case Page::Zoom: return MenuZoom;
        case Page::Nametag: return MenuNametag;
        case Page::Fps: return MenuFps;
        case Page::Sneak: return MenuSneak;
        case Page::TabList: return MenuTabList;
        case Page::AutoReq: return MenuAutoReq;
        default: return Settings;
        }
    }

    inline bool Configurable(Control key)
    {
        return key >= MenuZoom && key < MenuPacks && key != MenuDay && key != MenuBright;
    }

    inline Control Dependency(Control control)
    {
        if (control == TabAvatar) return TabAvatars;
        if (control == SneakKey) return UseCustomKey;
        if (control == RequeueDelay) return AutoReqEnabled;
        return RowSwitch(control);
    }

    inline int ActiveTab(Page page)
    {
        return page == Page::General ? 2 : page == Page::Favorites ? 1 : 0;
    }

    struct HomeMotion
    {
        float scale[Settings + 1]{};
        float gear[Settings + 1]{};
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
            for (int i = MenuZoom; i <= Settings; ++i)
                redraw |= scale[i] || gear[i] || (displayed && (displayed->scale[i] || displayed->gear[i]));
            *this = {};
            return redraw;
        }

        bool Advance(int hovered, double now, bool onGear = false)
        {
            if (now - lastFrame < 12) return false;
            const float blend = static_cast<float>((std::min)(now - lastFrame, 25.0) * 1.5 / 55);
            lastFrame = now;
            if (now >= releaseAt) pressed = -1;
            bool changed = false;
            for (int i = MenuZoom; i <= Settings; ++i)
            {
                const float highlight = i == hovered && onGear ? 1.f : 0.f;
                if (gear[i] != highlight)
                {
                    gear[i] = std::abs(highlight - gear[i]) < .002f ? highlight : gear[i] + (highlight - gear[i]) * blend;
                    changed = true;
                }
                const float target = i == pressed ? -.03f : i == hovered ? .032f : 0;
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
        static constexpr int kHomeColumns = 2;
        std::reference_wrapper<const std::vector<Control>> home = Controls(Page::Home);
        Page parent = Page::Home;
        unsigned favorites = 0;
        std::vector<Control> pinned;
        bool Favorite(Control key) const { return (favorites & (1u << key)) != 0; }
        void SetFavorites(unsigned mask)
        {
            favorites = mask;
            pinned.clear();
            for (auto key : home.get())
                if (key != Avatar && Favorite(key))
                {
                    if (pinned.empty()) pinned.push_back(Avatar);
                    pinned.push_back(key);
                }
            if (page == Page::Favorites && index >= int(pinned.size())) index = pinned.empty() ? 0 : 1;
        }
        const std::vector<Control>& Items() const
        {
            if (page == Page::Favorites) return pinned;
            return page == Page::Home ? home.get() : Controls(page);
        }
        Control Selected() const { return Items()[index]; }
        int Tab() const { return ActiveTab(Module(page) == Settings ? page : parent); }

        void Show(Page next)
        {
            if (Grid(page) && !Grid(next)) parent = page;
            page = next;
            index = next == Page::General || Items().size() <= 1 ? 0 : 1;
        }

        bool OpenSettings()
        {
            if (!Grid(page) || Items().empty()) return false;
            switch (Selected())
            {
            case MenuZoom: Show(Page::Zoom); return true;
            case MenuNametag: Show(Page::Nametag); return true;
            case MenuFps: Show(Page::Fps); return true;
            case MenuSneak: Show(Page::Sneak); return true;
            case MenuTabList: Show(Page::TabList); return true;
            case MenuAutoReq: Show(Page::AutoReq); return true;
            default: return false;
            }
        }

        void Move(int horizontal, int vertical)
        {
            if (Items().empty()) return;
            const int last = static_cast<int>(Items().size()) - 1;
            if (Grid(page) && vertical)
            {
                if (index == 0) index = vertical > 0 ? 1 : 1 + (last - 1) / kHomeColumns * kHomeColumns;
                else if (vertical > 0) index = index + kHomeColumns <= last ? index + kHomeColumns : 1;
                else index = index > kHomeColumns ? index - kHomeColumns : 1 + (last - 1) / kHomeColumns * kHomeColumns;
            }
            else
            {
                const int delta = horizontal + vertical;
                index = (index + delta + last + 1) % (last + 1);
                if (Grid(page) && !index && last) index = delta > 0 ? 1 : last;
            }
        }
    };

    inline const wchar_t* Label(Control control)
    {
        static constexpr const wchar_t* labels[] = {
            L"Home", L"Zoom", L"Nametag", L"Always Day", L"FPS", L"Full Bright", L"Toggle Sneak", L"Auto RQ (The Hive)", L"Tab List", L"Pack Switcher", L"Settings",
            L"Activation key", L"First-person FOV", L"Third-person FOV", L"Minimum FOV",
            L"In animation switch", L"In animation time", L"Out animation switch", L"Out animation time",
            L"30 FOV Sensitivity", L"1 FOV Sensitivity", L"Camera smoothing switch", L"Camera smoothing", L"Ease out", L"Ease out", L"Show current FOV",
            L"Show when HUD hidden", L"Font size", L"X position", L"Y position", L"Client Menu Key", L"Background Blur", L"Main Color", L"Use Custom Key", L"Custom Key",
            L"Auto RQ (The Hive)", L"Requeue delay (s)",
            L"Activation key", L"Scale (%)", L"X position", L"Y position", L"Background opacity (%)",
            L"Text size", L"Show avatars", L"Avatar size", L"Rows per column", L"Show server title", L"Show player count",
            L"Background Blur",
            L"Menu Blur", L"Menu Blur", L"Box Blur", L"Box Blur", L"Reset Settings"
        };
        static_assert(sizeof(labels) / sizeof(*labels) == ResetSettings + 1);
        return labels[control];
    }
}
