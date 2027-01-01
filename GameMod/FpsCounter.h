#pragma once

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>
#include "ToolkitIni.h"
#include "ToolkitFont.h"
#include "ClientMenu.h"
#include "HudBlur.h"

namespace fpscounter
{
    using StatusLogger = void(*)(const char*, bool);
    using SettingsPoll = void(*)(const std::wstring&);
    constexpr wchar_t kWindowClass[] = L"BedrockToolkit.FpsCounter";
    constexpr BYTE kBackgroundAlpha = 166; // 65% opacity, rounded to an 8-bit alpha.
    constexpr int kDefaultFontSize = 32;
    constexpr int kMinimumFontSize = 12;
    constexpr int kMaximumFontSize = 48;

    inline bool LoadProfileEnabled(const std::wstring& path)
    {
        wchar_t value[16]{};
        const DWORD length = GetPrivateProfileStringW(L"fps_counter", L"enabled", L"",
            value, static_cast<DWORD>(std::size(value)), path.c_str());
        if (!length || length >= std::size(value) - 1) return false;
        const std::wstring text(value, length);
        const size_t first = text.find_first_not_of(L" \t\r\n");
        if (first == std::wstring::npos) return false;
        const size_t last = text.find_last_not_of(L" \t\r\n");
        return _wcsicmp(text.substr(first, last - first + 1).c_str(), L"true") == 0;
    }

    inline int ParseFontSize(const wchar_t* value)
    {
        wchar_t* end = nullptr;
        const long parsed = std::wcstol(value, &end, 10);
        while (end != nullptr && (*end == L' ' || *end == L'\t' || *end == L'\r' || *end == L'\n')) ++end;
        return end == value || end == nullptr || *end != L'\0' ||
            parsed < kMinimumFontSize || parsed > kMaximumFontSize ? kDefaultFontSize : static_cast<int>(parsed);
    }

    inline int LoadProfileFontSize(const std::wstring& path)
    {
        wchar_t value[16]{};
        const DWORD length = GetPrivateProfileStringW(L"fps_counter", L"font_size", L"",
            value, static_cast<DWORD>(std::size(value)), path.c_str());
        if (length == 0 || length >= std::size(value) - 1) return kDefaultFontSize;
        return ParseFontSize(value);
    }

    struct Position
    {
        int x = 0, y = 0;
        bool operator!=(Position other) const { return x != other.x || y != other.y; }
    };

    inline int ReadPosition(const std::wstring& path, const std::wstring& decoded, const wchar_t* key)
    {
        std::wstring text;
        if (decoded.empty())
        {
            wchar_t value[32]{};
            const DWORD length = GetPrivateProfileStringW(L"fps_counter", key, L"", value, std::size(value), path.c_str());
            if (length >= std::size(value) - 1) return 0;
            text = value;
        }
        else toolkitini::ReadDecodedConfigValue(decoded, L"fps_counter", key, text);
        wchar_t* end = nullptr;
        const long parsed = std::wcstol(text.c_str(), &end, 10);
        while (*end == L' ' || *end == L'\t') ++end;
        return !*end && parsed >= 0 && parsed <= 100 ? int(parsed) : 0;
    }

    struct Settings
    {
        bool enabled = false;
        int fontSize = kDefaultFontSize;
        Position position{};
    };

    inline Settings LoadSettings(const std::wstring& path)
    {
        std::wstring decoded;
        if (!toolkitini::ReadUtf8BomConfig(path, decoded))
            return {false, kDefaultFontSize};
        Settings result;
        result.position = {ReadPosition(path, decoded, L"x_position"), ReadPosition(path, decoded, L"y_position")};
        if (decoded.empty())
            return {LoadProfileEnabled(path), LoadProfileFontSize(path), result.position};

        std::wstring value;
        if (toolkitini::ReadDecodedConfigValue(decoded, L"fps_counter", L"enabled", value))
            result.enabled = _wcsicmp(value.c_str(), L"true") == 0;
        if (toolkitini::ReadDecodedConfigValue(decoded, L"fps_counter", L"font_size", value))
            result.fontSize = ParseFontSize(value.c_str());
        return result;
    }

    inline int FpsValue(uint64_t frames, ULONGLONG elapsedMs)
    {
        if (elapsedMs == 0) return -1;
        const double fps = static_cast<double>(frames) * 1000.0 / static_cast<double>(elapsedMs);
        return std::isfinite(fps) && fps >= 0.0 ?
            static_cast<int>(std::lround((std::min)(fps, 1000.0))) : -1;
    }

    inline int Dip(int units, UINT dpi) { return MulDiv(units, dpi, USER_DEFAULT_SCREEN_DPI); }

    // Sample the pixel font at high resolution, then average the ink coverage.
    // Fractional stem widths (e.g. 31 DIP at 125%) need not round per stroke.
    constexpr int kSamples = 4;
    inline int RasterHeight(int size, UINT dpi) { return Dip(kSamples * size, dpi); }

    inline RECT PanelRect(const RECT& client, LONG width, LONG height, UINT dpi = USER_DEFAULT_SCREEN_DPI,
        Position position = {}, const RECT* reserved = nullptr)
    {
        const LONG margin = Dip(8, dpi);
        const LONG yRange = (std::max)(0L, client.bottom - client.top - height - 2 * margin);
        const LONG bottom = client.bottom - margin - MulDiv(yRange, std::clamp(position.y, 0, 100), 100);
        LONG right = client.right - margin;
        if (reserved && bottom + margin > reserved->top) right = reserved->left - margin;
        const LONG xRange = (std::max)(0L, right - client.left - margin - width);
        const LONG left = client.left + margin + MulDiv(xRange, std::clamp(position.x, 0, 100), 100);
        return {left, bottom - height, left + width, bottom};
    }

    inline bool IsGameForegroundWindow(HWND foreground, HWND game)
    {
        if (foreground == nullptr || game == nullptr) return false;

        DWORD foregroundProcessId = 0;
        DWORD gameProcessId = 0;
        if (GetWindowThreadProcessId(foreground, &foregroundProcessId) == 0 ||
            GetWindowThreadProcessId(game, &gameProcessId) == 0) return false;
        if (foregroundProcessId == gameProcessId) return true;

        const HWND foregroundRoot = GetAncestor(foreground, GA_ROOTOWNER);
        return foregroundRoot == game || IsChild(foregroundRoot, game) || IsChild(game, foregroundRoot);
    }

    inline uint32_t Pixel(BYTE coverage)
    {
        // White text over a translucent black panel, in premultiplied BGRA.
        const uint32_t alpha = kBackgroundAlpha + (255 - kBackgroundAlpha) * coverage / 255;
        return (alpha << 24) | (uint32_t(coverage) * 0x010101);
    }

    inline RECT InkBounds(const uint32_t* pixels, LONG width, LONG height, LONG stride = 0)
    {
        if (!stride) stride = width;
        RECT ink{width, height, 0, 0};
        for (LONG y = 0; y < height; ++y)
            for (LONG x = 0; x < width; ++x)
                if (pixels[y * stride + x] & 0xFF)
                {
                    ink.left = (std::min)(ink.left, x);
                    ink.top = (std::min)(ink.top, y);
                    ink.right = (std::max)(ink.right, x + 1);
                    ink.bottom = (std::max)(ink.bottom, y + 1);
                }
        return ink;
    }

    inline SIZE PanelSize(const RECT& ink, int samples, LONG padding, LONG vertical)
    {
        return {(ink.right - ink.left + samples - 1) / samples + 2 * padding,
            (ink.bottom - ink.top + samples - 1) / samples + 2 * vertical};
    }

    inline bool CenterText(uint32_t* pixels, LONG width, LONG height, SIZE& panel,
        LONG padding, int samples = 1, LONG vertical = -1, RECT ink = {}, LONG labelEnd = 0,
        unsigned mainColor = clientmenu::kDefaultMainColor)
    {
        if (IsRectEmpty(&ink)) ink = InkBounds(pixels, width, height);
        if (IsRectEmpty(&ink)) return false;
        const LONG inkWidth = ink.right - ink.left;
        const LONG inkHeight = ink.bottom - ink.top;
        if (vertical < 0) vertical = padding;
        panel = PanelSize(ink, samples, padding, vertical);
        LONG w = panel.cx - 2 * padding;
        LONG h = panel.cy - 2 * vertical;
        if (panel.cx > width || panel.cy > height) return false;
        // Reduce into the top-left corner before shifting the smaller mask
        // down and right. No output overwrites an unread source pixel.
        for (LONG y = 0; y < h; ++y)
            for (LONG x = 0; x < w; ++x)
            {
                unsigned total = 0;
                for (int dy = 0; dy < samples && y * samples + dy < inkHeight; ++dy)
                    for (int dx = 0; dx < samples && x * samples + dx < inkWidth; ++dx)
                        total += pixels[(ink.top + y * samples + dy) * width + ink.left + x * samples + dx] & 255;
                // Snap the pixel font to the device grid. Keep whole strokes
                // opaque instead of blending a supersampled edge into the panel.
                const BYTE coverage = samples == 1 ? BYTE(total) :
                    BYTE(total * 2 >= 255u * samples * samples ? 255 : 0);
                pixels[y * width + x] = Pixel(coverage);
            }
        if (samples > 1)
        {
            // Thresholding a constrained raster can erase an outer column
            // or row. Crop that empty fringe before applying the same inset.
            const RECT visible = InkBounds(pixels, w, h, width);
            if (IsRectEmpty(&visible)) return false;
            ink.left += visible.left * samples;
            w = visible.right - visible.left;
            h = visible.bottom - visible.top;
            panel = PanelSize(visible, 1, padding, vertical);
            for (LONG y = 0; y < h; ++y)
                std::memmove(pixels + y * width, pixels + (y + visible.top) * width + visible.left, w * sizeof(*pixels));
        }
        // Find the final bounds on the monochrome mask first. An accent
        // with no blue component must not be mistaken for empty pixels.
        for (LONG y = 0; y < h; ++y)
            for (LONG x = 0; x < w && ink.left + x * samples < labelEnd; ++x)
            {
                auto& pixel = pixels[y * width + x];
                const auto channel = [&](unsigned shift) {
                    return (((mainColor >> shift) & 255) * (pixel & 255) / 255) << shift;
                };
                pixel = (pixel & 0xff000000u) | channel(16) | channel(8) | channel(0);
            }
        for (LONG y = h; y-- > 0;)
            std::memmove(pixels + (vertical + y) * width + padding, pixels + y * width, w * sizeof(*pixels));

        for (LONG y = 0; y < panel.cy; ++y)
            for (LONG x = 0; x < panel.cx; ++x)
                if (x < padding || x >= padding + w || y < vertical || y >= vertical + h)
                    pixels[y * width + x] = Pixel(0);
        return true;
    }

    inline BYTE HudAlpha(float menuOpacity)
    {
        return BYTE(std::lround(255 * (1.f - std::clamp(menuOpacity, 0.f, 1.f))));
    }

    struct Labels
    {
        std::wstring fps, fov;
        bool empty() const { return fps.empty() && fov.empty(); }
        bool operator!=(const Labels& other) const { return fps != other.fps || fov != other.fov; }
    };

    inline Labels HudLabel(bool showFps, int fps, float fov)
    {
        Labels labels;
        if (showFps) labels.fps = fps < 0 ? L"FPS: --" : L"FPS: " + std::to_wstring(fps);
        if (fov > 0 && std::isfinite(fov))
        {
            wchar_t number[24]{};
            swprintf_s(number, L"FOV: %.2f", double(fov));
            labels.fov = number;
        }
        return labels;
    }

    template<typename Present>
    inline bool PaintHud(HDC dc, HFONT font, HFONT fpsFont, const RECT& client, const Labels& labels, Present present,
        UINT dpi = USER_DEFAULT_SCREEN_DPI, Position position = {},
        unsigned mainColor = clientmenu::kDefaultMainColor)
    {
        if (labels.empty()) return false;
        HGDIOBJ oldFont = SelectObject(dc, font);
        const LONG margin = Dip(8, dpi), padding = Dip(8, dpi), vertical = padding;
        const bool both = !labels.fov.empty() && !labels.fps.empty();
        SIZE fps{}, fov{};
        const auto measure = [&](const std::wstring& text, SIZE& extent)
        {
            return text.empty() || GetTextExtentPoint32W(dc, text.data(), int(text.size()), &extent);
        };
        if (!measure(labels.fps, fps) || !measure(labels.fov, fov))
        {
            SelectObject(dc, oldFont);
            return false;
        }
        // Keep both masks until layout is known. Each popup is still presented
        // from the top left of this small DIB, with FOV consumed first.
        const LONG width = (std::max)(fps.cx, fov.cx) + 2 * padding;
        const LONG rows = (std::max)(fps.cy, fov.cy) + 2 * vertical;
        const LONG height = both ? 2 * rows : rows;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        bool drawn = false;
        if (bitmap != nullptr)
        {
            HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            auto* pixels = static_cast<uint32_t*>(bits);
            const auto render = [&]()
            {
                const LONG fpsOffset = both ? rows : 0;
                if (!PatBlt(dc, 0, 0, width, height, BLACKNESS)) return false;
                RECT fovInk{}, fpsInk{};
                LONG fpsX = padding, fpsY = vertical, fovX = padding, fovY = vertical;
                // Both counters use the native FPS glyph raster, DrawText
                // metrics and symmetric padding at the configured size.
                const auto paint = [&](const std::wstring& label, LONG offset, RECT& ink, LONG& x, LONG& y)
                {
                    if (label.empty()) return true;
                    const auto previous = SelectObject(dc, fpsFont);
                    RECT extent{};
                    constexpr UINT flags = DT_NOPREFIX | DT_LEFT;
                    const bool measured = DrawTextW(dc, label.c_str(), -1, &extent, flags | DT_CALCRECT) != 0;
                    OffsetRect(&extent, padding, offset + vertical);
                    const bool painted = measured && DrawTextW(dc, label.c_str(), -1, &extent, flags) != 0;
                    SelectObject(dc, previous);
                    if (!painted || !GdiFlush()) return false;
                    ink = InkBounds(pixels + offset * width, width, rows);
                    if (IsRectEmpty(&ink)) return false;
                    OffsetRect(&ink, 0, offset);
                    x += (extent.right - extent.left - (ink.right - ink.left)) / 2;
                    // Preserve the horizontal bearing. Ignore the font's
                    // line spacing and mirror the actual inset vertically.
                    y = x;
                    return true;
                };
                if (!paint(labels.fov, 0, fovInk, fovX, fovY) ||
                    !paint(labels.fps, fpsOffset, fpsInk, fpsX, fpsY)) return false;

                // Use the configured size whenever the actual pair fits. A
                // raised FPS panel can use the full width above the FOV panel.
                const auto fits = [&](const RECT& panel)
                {
                    return panel.left >= client.left + margin && panel.right <= client.right - margin &&
                        panel.top >= client.top + margin && panel.bottom <= client.bottom - margin;
                };
                const LONG limit = (std::max)(fps.cy, fov.cy);
                for (int samples = kSamples; samples <= limit; ++samples)
                {
                    // Only a constrained viewport needs a shared reduction.
                    if (samples == kSamples + 1)
                    {
                        if (!PatBlt(dc, 0, 0, width, height, BLACKNESS)) return false;
                        const auto mask = [&](const std::wstring& label, LONG offset, RECT& ink)
                        {
                            if (label.empty()) return true;
                            if (!TextOutW(dc, padding, offset + vertical, label.data(), int(label.size())) ||
                                !GdiFlush()) return false;
                            ink = InkBounds(pixels + offset * width, width, rows);
                            if (IsRectEmpty(&ink)) return false;
                            OffsetRect(&ink, 0, offset);
                            return true;
                        };
                        if (!mask(labels.fov, 0, fovInk) || !mask(labels.fps, fpsOffset, fpsInk)) return false;
                        fpsX = fovX = padding;
                        fpsY = fovY = vertical;
                    }
                    const int scale = samples == kSamples ? 1 : samples;
                    auto right = PanelSize(fovInk, scale, fovX, fovY);
                    auto left = PanelSize(fpsInk, scale, fpsX, fpsY);
                    const auto fovPanel = PanelRect(client, right.cx, right.cy, dpi, {100, 0});
                    const auto fpsPanel = PanelRect(client, left.cx, left.cy, dpi, position, both ? &fovPanel : nullptr);
                    if ((!labels.fov.empty() && !fits(fovPanel)) || (!labels.fps.empty() && !fits(fpsPanel)) ||
                        (both && fpsPanel.bottom + margin > fovPanel.top && fpsPanel.right + margin > fovPanel.left))
                        continue;
                    RECT reserved{};
                    if (!labels.fov.empty())
                    {
                        if (!CenterText(pixels, width, rows, right, fovX, scale, fovY, fovInk)) return false;
                        reserved = PanelRect(client, right.cx, right.cy, dpi, {100, 0});
                        if (!present(reserved, right, pixels, width, true)) return false;
                    }
                    if (labels.fps.empty()) return true;
                    // Preserve the single glyph run and all of its bearings.
                    // Measure through the colon in the font used for this mask.
                    const auto previous = SelectObject(dc, scale == 1 ? fpsFont : font);
                    SIZE prefix{};
                    const bool measured = GetTextExtentPoint32W(dc, L"FPS:", 4, &prefix) != FALSE;
                    SelectObject(dc, previous);
                    if (!measured || !CenterText(pixels, width, rows, left, fpsX, scale, fpsY, fpsInk,
                        padding + prefix.cx, mainColor)) return false;
                    return present(PanelRect(client, left.cx, left.cy, dpi, position, both ? &reserved : nullptr),
                        left, pixels, width, false);
                }
                return false;
            };
            drawn = render();
            SelectObject(dc, oldBitmap);
            DeleteObject(bitmap);
        }
        SelectObject(dc, oldFont);
        return drawn;
    }

    class Counter
    {
    public:
        explicit Counter(decltype(&GetForegroundWindow) foregroundWindow = GetForegroundWindow,
            decltype(&toolkitfont::Create) createFont = toolkitfont::Create)
            : foregroundWindow_(foregroundWindow), createFont_(createFont) {}

        bool Start(HMODULE module, const std::wstring& configPath, StatusLogger logger = nullptr,
            SettingsPoll settingsPoll = nullptr, SettingsPoll settingsTick = nullptr)
        {
            module_ = module;
            configPath_ = configPath;
            logger_ = logger;
            settingsPoll_ = settingsPoll;
            settingsTick_ = settingsTick;
            stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (stop_ == nullptr)
            {
                ReportStatus("fps-overlay-stop-event-failed", true);
                return false;
            }
            thread_ = CreateThread(nullptr, 0, Run, this, 0, nullptr);
            if (thread_ != nullptr) return true;
            ReportStatus("fps-overlay-thread-failed", true);
            CloseHandle(stop_);
            stop_ = nullptr;
            return false;
        }

        bool Enabled() const { return enabled_.load(); }
        HWND Window() const { return window_.load(); }
        HWND FovWindow() const { return fovWindow_.load(); }

        // The background reader checks this on its next overlay tick.
        void RequestSettingsPoll() { pollRequested_.store(true); }

        void NoteFrame()
        {
            frames_.fetch_add(1, std::memory_order_relaxed);
        }

        void Publish(HWND gameWindow, bool showCounter, bool frameSourceReady,
            float menuOpacity = 0, float currentFov = 0, Position position = {},
            unsigned mainColor = clientmenu::kDefaultMainColor, bool preview = false)
        {
            gameWindow_.store(gameWindow);
            fov_.store(currentFov);
            position_.store(position);
            mainColor_.store(mainColor);
            preview_.store(preview);
            frameSource_.store(frameSourceReady);
            alpha_.store(showCounter ? HudAlpha(menuOpacity) : 0);
        }

        void BeginShutdown()
        {
            enabled_.store(false);
            if (stop_ != nullptr) SetEvent(stop_);
        }

        bool FinishShutdown()
        {
            if (thread_ == nullptr) return true;
            if (WaitForSingleObject(thread_, 0) != WAIT_OBJECT_0) return false;
            CloseHandle(thread_);
            CloseHandle(stop_);
            thread_ = nullptr;
            stop_ = nullptr;
            return true;
        }

    private:
        void ReportStatus(const char* event, bool error = false)
        {
            if (logger_ != nullptr) logger_(event, error);
        }

        static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
        {
            if (message == WM_NCHITTEST) return HTTRANSPARENT;
            if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
            if (message == WM_CLOSE) return 0;
            return DefWindowProcW(window, message, wParam, lParam);
        }

        static DWORD WINAPI Run(void* context)
        {
            static_cast<Counter*>(context)->Run();
            return 0;
        }

        void Run()
        {
            do
            {
                if (settingsPoll_) settingsPoll_(configPath_);
                if (settingsTick_) settingsTick_(configPath_);
                const HWND game = gameWindow_.load();
                if (IsWindow(game)) RunOverlay(game);
            } while (WaitForSingleObject(stop_, 100) == WAIT_TIMEOUT);
        }

        void RunOverlay(HWND initialGameWindow)
        {
            // The counter has its own thread, so it does not inherit the game
            // window's thread DPI context. Use the target window's context
            // before creating the popup and converting client coordinates to
            // screen coordinates; otherwise Windows may virtualize those
            // coordinates and place the layered window away from the game.
            const DPI_AWARENESS_CONTEXT gameDpiContext = GetWindowDpiAwarenessContext(initialGameWindow);
            if (gameDpiContext == nullptr)
            {
                ReportStatus("fps-overlay-dpi-context-failed", true);
                return;
            }
            const DPI_AWARENESS_CONTEXT previousDpiContext =
                SetThreadDpiAwarenessContext(gameDpiContext);
            if (previousDpiContext == nullptr)
            {
                ReportStatus("fps-overlay-dpi-context-failed", true);
                return;
            }

            WNDCLASSEXW windowClass{};
            windowClass.cbSize = sizeof(windowClass);
            windowClass.hInstance = module_;
            windowClass.lpfnWndProc = WindowProc;
            windowClass.lpszClassName = kWindowClass;
            if (RegisterClassExW(&windowClass) == 0)
            {
                ReportStatus("fps-overlay-window-class-failed", true);
                SetThreadDpiAwarenessContext(previousDpiContext);
                return;
            }
            // During an F11 transition Windows can leave an unowned popup behind
            // Minecraft even after a request for HWND_TOPMOST. An owned popup
            // stays above this game window without activating or moving it.
            HWND window = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                kWindowClass, L"FPS counter", WS_POPUP, 0, 0, 0, 0, initialGameWindow, nullptr, module_, nullptr);
            HWND fovWindow = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                kWindowClass, L"FOV counter", WS_POPUP, 0, 0, 0, 0, initialGameWindow, nullptr, module_, nullptr);
            if (!window || !fovWindow)
            {
                if (window) DestroyWindow(window);
                if (fovWindow) DestroyWindow(fovWindow);
                ReportStatus("fps-overlay-window-failed", true);
                UnregisterClassW(kWindowClass, module_);
                SetThreadDpiAwarenessContext(previousDpiContext);
                return;
            }
            window_.store(window);
            fovWindow_.store(fovWindow);
            HDC dc = CreateCompatibleDC(nullptr);
            if (dc == nullptr) ReportStatus("fps-overlay-device-context-failed", true);
            HFONT font = nullptr, fpsFont = nullptr;
            ULONGLONG lastConfigRead = 0;
            ULONGLONG lastFrameSample = 0;
            uint64_t previousFrameCount = 0;
            int fontSize = kDefaultFontSize;
            bool fontConfigurationRead = false;
            RECT lastClient{};
            RECT fpsPanel{}, fovPanel{};
            Position lastPosition{};
            unsigned lastColor = 0;
            Labels lastLabel;
            UINT dpi = 0;
            BYTE lastAlpha = 0;
            int value = -1;
            bool fontStatusKnown = false;
            bool fontWasAvailable = false;
            bool sampleStatusReported = false;
            bool drawFailureReported = false;
            while (dc != nullptr && WaitForSingleObject(stop_, 16) == WAIT_TIMEOUT)
            {
                if (gameWindow_.load() != initialGameWindow || !IsWindow(initialGameWindow)) break;
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                const ULONGLONG now = GetTickCount64();
                const UINT windowDpi = GetDpiForWindow(initialGameWindow);
                if (!windowDpi) break;
                if (pollRequested_.exchange(false) || lastConfigRead == 0 || now - lastConfigRead >= 500 || windowDpi != dpi)
                {
                    if (settingsPoll_) settingsPoll_(configPath_);
                    const auto settings = LoadSettings(configPath_);
                    enabled_.store(settings.enabled);
                    const int nextFontSize = settings.fontSize;
                    if (!fontConfigurationRead || nextFontSize != fontSize || windowDpi != dpi)
                    {
                        dpi = windowDpi;
                        if (font != nullptr) DeleteObject(font);
                        if (fpsFont) DeleteObject(fpsFont);
                        font = fpsFont = nullptr;
                        fontSize = nextFontSize;
                        fontConfigurationRead = true;
                        lastClient = {};
                    }
                    if (!font || !fpsFont)
                    {
                        if (fontPath_.empty()) toolkitfont::LoadGameFont(fontPath_);
                        if (!font) font = createFont_(dc, RasterHeight(fontSize, dpi));
                        if (!fpsFont) fpsFont = createFont_(dc, Dip(fontSize, dpi));
                    }
                    const bool fontAvailable = font && fpsFont;
                    if (settings.enabled && (!fontStatusKnown || fontAvailable != fontWasAvailable))
                    {
                        ReportStatus(fontAvailable ? "fps-font-ready" : "fps-font-unavailable", !fontAvailable);
                        fontWasAvailable = fontAvailable;
                        fontStatusKnown = true;
                    }
                    lastConfigRead = now;
                }
                // Service time-sensitive reads after the ordinary settings
                // work, even on ticks that don't need a full reload.
                if (settingsTick_) settingsTick_(configPath_);
                const HWND game = initialGameWindow;
                const BYTE alpha = alpha_.load();
                const bool showFps = frameSource_.load() && (enabled_.load() || preview_.load());
                const uint64_t frameCount = frames_.load(std::memory_order_relaxed);
                if (!showFps)
                {
                    lastFrameSample = 0;
                    value = -1;
                }
                else if (lastFrameSample == 0)
                {
                    previousFrameCount = frameCount;
                    lastFrameSample = now;
                }
                else if (now - lastFrameSample >= 1'000)
                {
                    value = FpsValue(frameCount - previousFrameCount, now - lastFrameSample);
                    if (value >= 0 && !sampleStatusReported)
                    {
                        ReportStatus("fps-sample-ready");
                        sampleStatusReported = true;
                    }
                    previousFrameCount = frameCount;
                    lastFrameSample = now;
                }
                const HWND foreground = foregroundWindow_();
                RECT client{};
                POINT origin{};
                const auto label = HudLabel(showFps, value, fov_.load());
                const bool visible = alpha && !label.empty() && font && (!showFps || fpsFont) &&
                    IsWindowVisible(game) && !IsIconic(game) &&
                    IsGameForegroundWindow(foreground, game) &&
                    GetClientRect(game, &client) &&
                    ClientToScreen(game, &origin);
                if (visible)
                {
                    OffsetRect(&client, origin.x, origin.y);
                    // Windows can move or demote a visible layered popup during
                    // display changes without changing the game's client rect.
                    const auto displaced = [](HWND popup, const RECT& panel)
                    {
                        RECT actual{};
                        return !IsWindowVisible(popup) || !GetWindowRect(popup, &actual) || !EqualRect(&actual, &panel);
                    };
                    const auto position = position_.load();
                    const auto mainColor = mainColor_.load();
                    if (mainColor != lastColor || label != lastLabel || alpha != lastAlpha || !EqualRect(&client, &lastClient) ||
                        position != lastPosition || (!label.fps.empty() && displaced(window, fpsPanel)) ||
                        (!label.fov.empty() && displaced(fovWindow, fovPanel)))
                    {
                        const bool drawn = PaintHud(dc, font, fpsFont, client, label,
                            [&](RECT bounds, SIZE size, const uint32_t*, LONG, bool fov)
                            {
                                (fov ? fovPanel : fpsPanel) = bounds;
                                POINT destination{bounds.left, bounds.top};
                                POINT source{};
                                BLENDFUNCTION blend{AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
                                return UpdateLayeredWindow(fov ? fovWindow : window, nullptr, &destination, &size,
                                    dc, &source, 0, &blend, ULW_ALPHA) != FALSE;
                            }, dpi, position, mainColor);
                        if (!drawn)
                        {
                            if (!drawFailureReported)
                            {
                                ReportStatus("fps-overlay-draw-failed", true);
                                drawFailureReported = true;
                            }
                            ShowWindow(window, SW_HIDE);
                            ShowWindow(fovWindow, SW_HIDE);
                            background.Set({});
                            lastClient = {};
                            continue;
                        }
                        lastLabel = label;
                        lastColor = mainColor;
                        lastPosition = position;
                        lastAlpha = alpha;
                        lastClient = client;
                    }
                    const auto show = [](HWND popup, bool enabled)
                    {
                        if (!enabled) ShowWindow(popup, SW_HIDE);
                        else if (!IsWindowVisible(popup) || !(GetWindowLongPtrW(popup, GWL_EXSTYLE) & WS_EX_TOPMOST))
                            SetWindowPos(popup, HWND_TOPMOST, 0, 0, 0, 0,
                                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
                    };
                    show(window, !label.fps.empty());
                    show(fovWindow, !label.fov.empty());
                    RECT local = fpsPanel;
                    OffsetRect(&local, -origin.x, -origin.y);
                    background.Set(!label.fps.empty() && IsWindowVisible(window) ?
                        Background{game, client.right - client.left, client.bottom - client.top, local, alpha} :
                        Background{});
                }
                else
                {
                    background.Set({});
                    ShowWindow(window, SW_HIDE);
                    ShowWindow(fovWindow, SW_HIDE);
                }
            }
            background.Set({});
            enabled_.store(false);
            if (window != nullptr) DestroyWindow(window);
            DestroyWindow(fovWindow);
            fovWindow_.store(nullptr);
            window_.store(nullptr);
            if (font != nullptr) DeleteObject(font);
            if (fpsFont) DeleteObject(fpsFont);
            if (dc != nullptr) DeleteDC(dc);
            if (!fontPath_.empty()) RemoveFontResourceExW(fontPath_.c_str(), FR_PRIVATE, nullptr);
            fontPath_.clear();
            UnregisterClassW(kWindowClass, module_);
            SetThreadDpiAwarenessContext(previousDpiContext);
        }

        const decltype(&GetForegroundWindow) foregroundWindow_;
        const decltype(&toolkitfont::Create) createFont_;
        HMODULE module_ = nullptr;
        HANDLE stop_ = nullptr;
        HANDLE thread_ = nullptr;
        std::wstring configPath_;
        std::wstring fontPath_;
        StatusLogger logger_ = nullptr;
        SettingsPoll settingsPoll_ = nullptr;
        SettingsPoll settingsTick_ = nullptr;
        std::atomic<bool> pollRequested_{false};
        std::atomic<unsigned> mainColor_{clientmenu::kDefaultMainColor};
        std::atomic<bool> preview_{false};
        std::atomic<bool> enabled_{false};
        std::atomic<bool> frameSource_{false};
        std::atomic<BYTE> alpha_{0};
        std::atomic<float> fov_{0};
        std::atomic<HWND> gameWindow_{nullptr};
        std::atomic<HWND> window_{nullptr}, fovWindow_{nullptr};
        std::atomic<Position> position_{};
        std::atomic<uint64_t> frames_{0};
    };
}
