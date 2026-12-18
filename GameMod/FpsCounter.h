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
        if (length == 0)
        {
            wchar_t keys[128]{};
            const DWORD keyLength = GetPrivateProfileStringW(L"fps_counter", nullptr, L"",
                keys, static_cast<DWORD>(std::size(keys)), path.c_str());
            for (const wchar_t* key = keys; key < keys + keyLength; key += lstrlenW(key) + 1)
                if (_wcsicmp(key, L"enabled") == 0) return false;
            return true;
        }
        if (length >= std::size(value) - 1) return false;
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

    struct Settings
    {
        bool enabled = true;
        int fontSize = kDefaultFontSize;
    };

    inline Settings LoadSettings(const std::wstring& path)
    {
        std::wstring decoded;
        if (!toolkitini::ReadUtf8BomConfig(path, decoded))
            return {false, kDefaultFontSize};
        if (decoded.empty())
            return {LoadProfileEnabled(path), LoadProfileFontSize(path)};

        Settings result;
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

    inline RECT PanelRect(const RECT& client, SIZE_T width, SIZE_T height, UINT dpi = USER_DEFAULT_SCREEN_DPI)
    {
        const LONG margin = Dip(8, dpi);
        const LONG left = client.left + margin;
        const LONG bottom = client.bottom - margin;
        return {left, bottom - static_cast<LONG>(height), left + static_cast<LONG>(width), bottom};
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

    inline bool CenterText(uint32_t* pixels, LONG width, LONG height, SIZE& panel,
        LONG padding, int samples = 1)
    {
        RECT ink{width, height, 0, 0};
        for (LONG y = 0; y < height; ++y)
            for (LONG x = 0; x < width; ++x)
                if (pixels[y * width + x] & 0xFF)
                {
                    ink.left = (std::min)(ink.left, x);
                    ink.top = (std::min)(ink.top, y);
                    ink.right = (std::max)(ink.right, x + 1);
                    ink.bottom = (std::max)(ink.bottom, y + 1);
                }
        if (IsRectEmpty(&ink)) return false;
        const LONG inkWidth = ink.right - ink.left;
        const LONG inkHeight = ink.bottom - ink.top;
        const LONG w = (inkWidth + samples - 1) / samples;
        const LONG h = (inkHeight + samples - 1) / samples;
        panel = {w + 2 * padding, h + 2 * padding};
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
                pixels[y * width + x] = Pixel(BYTE((total + samples * samples / 2) / (samples * samples)));
            }
        for (LONG y = h; y-- > 0;)
            std::memmove(pixels + (padding + y) * width + padding, pixels + y * width, w * sizeof(*pixels));

        const LONG radius = padding / 2;
        for (LONG y = 0; y < panel.cy; ++y)
            for (LONG x = 0; x < panel.cx; ++x)
            {
                if (x >= padding && x < padding + w && y >= padding && y < padding + h) continue;
                const LONG dx = (std::max)(0L, radius - (std::min)(x, panel.cx - 1 - x));
                const LONG dy = (std::max)(0L, radius - (std::min)(y, panel.cy - 1 - y));
                pixels[y * width + x] = dx * dx + dy * dy > radius * radius ? 0 : Pixel(0);
            }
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
    inline bool PaintHud(HDC dc, HFONT font, const RECT& client, const Labels& labels, Present present,
        UINT dpi = USER_DEFAULT_SCREEN_DPI)
    {
        if (labels.empty()) return false;
        HGDIOBJ oldFont = SelectObject(dc, font);
        SIZE fps{}, fov{}, longest{};
        const auto measure = [&](const std::wstring& text, SIZE& size)
        {
            return text.empty() || GetTextExtentPoint32W(dc, text.data(), int(text.size()), &size);
        };
        if (!measure(labels.fps, fps) || !measure(labels.fov, fov) || !measure(L"FOV: 110.00", longest))
        {
            SelectObject(dc, oldFont);
            return false;
        }
        const LONG padding = Dip(8, dpi);
        const LONG gap = Dip(16, dpi);
        // On very small clients at high DPI, fit the longest reading without
        // clipping either panel or changing the requested edge margin.
        const LONG available = client.right - client.left - 4 * padding;
        if (available <= 0)
        {
            SelectObject(dc, oldFont);
            return false;
        }
        const int samples = (std::max)(kSamples, int((longest.cx + available - 1) / available));
        const LONG width = (std::max)(fps.cx, fov.cx) + 2 * padding;
        const LONG height = fps.cy + fov.cy + 4 * padding + gap;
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
            PatBlt(dc, 0, 0, width, height, BLACKNESS);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            auto* pixels = static_cast<uint32_t*>(bits);
            // Compose two independently sized rounded panels on one transparent
            // surface. FOV occupies its own slot even with FPS switched off.
            const auto render = [&](const std::wstring& text, LONG y, SIZE& size)
            {
                if (text.empty()) return true;
                return TextOutW(dc, padding, y + padding, text.data(), int(text.size())) && GdiFlush() &&
                    CenterText(pixels + y * width, width, size.cy + 2 * padding, size, padding, samples);
            };
            const LONG fpsSource = fov.cy + 2 * padding + gap;
            if (render(labels.fov, 0, fov) && render(labels.fps, fpsSource, fps))
            {
                const LONG fpsTop = fov.cy ? fov.cy + gap : 0;
                SIZE size{(std::max)(fov.cx, fps.cx), fpsTop + (fps.cy ? fps.cy : fov.cy)};
                for (LONG y = 0; y < size.cy; ++y)
                {
                    auto* row = pixels + y * width;
                    const LONG used = y < fov.cy ? fov.cx : y >= fpsTop ? fps.cx : 0;
                    if (y >= fpsTop && fps.cx)
                        std::memmove(row, pixels + (fpsSource + y - fpsTop) * width, fps.cx * sizeof(*row));
                    std::fill(row + used, row + size.cx, 0);
                }
                const auto panel = PanelRect(client, size.cx, size.cy, dpi);
                drawn = panel.top >= client.top && panel.right <= client.right &&
                    present(panel, size, pixels, width);
            }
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
            SettingsPoll settingsPoll = nullptr)
        {
            module_ = module;
            configPath_ = configPath;
            logger_ = logger;
            settingsPoll_ = settingsPoll;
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

        void NoteFrame()
        {
            frames_.fetch_add(1, std::memory_order_relaxed);
        }

        void Publish(HWND gameWindow, bool showCounter, bool frameSourceReady,
            float menuOpacity = 0, float currentFov = 0)
        {
            gameWindow_.store(gameWindow);
            fov_.store(currentFov);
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
            if (window == nullptr)
            {
                ReportStatus("fps-overlay-window-failed", true);
                UnregisterClassW(kWindowClass, module_);
                SetThreadDpiAwarenessContext(previousDpiContext);
                return;
            }
            window_.store(window);
            HDC dc = CreateCompatibleDC(nullptr);
            if (dc == nullptr) ReportStatus("fps-overlay-device-context-failed", true);
            HFONT font = nullptr;
            ULONGLONG lastConfigRead = 0;
            ULONGLONG lastFrameSample = 0;
            uint64_t previousFrameCount = 0;
            int fontSize = kDefaultFontSize;
            bool fontConfigurationRead = false;
            RECT lastClient{};
            RECT panel{};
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
                if (lastConfigRead == 0 || now - lastConfigRead >= 500 || windowDpi != dpi)
                {
                    if (settingsPoll_) settingsPoll_(configPath_);
                    const auto settings = LoadSettings(configPath_);
                    enabled_.store(settings.enabled);
                    const int nextFontSize = settings.fontSize;
                    if (!fontConfigurationRead || nextFontSize != fontSize || windowDpi != dpi)
                    {
                        dpi = windowDpi;
                        if (font != nullptr) DeleteObject(font);
                        font = nullptr;
                        fontSize = nextFontSize;
                        fontConfigurationRead = true;
                        lastClient = {};
                    }
                    if (font == nullptr)
                    {
                        if (fontPath_.empty()) toolkitfont::LoadGameFont(fontPath_);
                        font = createFont_(dc, RasterHeight(fontSize, dpi));
                    }
                    const bool fontAvailable = font != nullptr;
                    if (settings.enabled && (!fontStatusKnown || fontAvailable != fontWasAvailable))
                    {
                        ReportStatus(fontAvailable ? "fps-font-ready" : "fps-font-unavailable", !fontAvailable);
                        fontWasAvailable = fontAvailable;
                        fontStatusKnown = true;
                    }
                    lastConfigRead = now;
                }
                const HWND game = initialGameWindow;
                const BYTE alpha = alpha_.load();
                const bool showFps = frameSource_.load() && enabled_.load();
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
                const bool visible = alpha && !label.empty() && font != nullptr &&
                    IsWindowVisible(game) && !IsIconic(game) &&
                    IsGameForegroundWindow(foreground, game) &&
                    GetClientRect(game, &client) &&
                    ClientToScreen(game, &origin);
                if (visible)
                {
                    OffsetRect(&client, origin.x, origin.y);
                    // Windows can move or demote a visible layered popup during
                    // display changes without changing the game's client rect.
                    RECT actual{};
                    const bool shown = IsWindowVisible(window) != FALSE;
                    if (!shown || label != lastLabel || alpha != lastAlpha || !EqualRect(&client, &lastClient) ||
                        !GetWindowRect(window, &actual) || !EqualRect(&actual, &panel))
                    {
                        const bool drawn = PaintHud(dc, font, client, label,
                            [&](RECT bounds, SIZE size, const uint32_t*, LONG)
                            {
                                panel = bounds;
                                POINT destination{panel.left, panel.top};
                                POINT source{};
                                BLENDFUNCTION blend{AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
                                return UpdateLayeredWindow(window, nullptr, &destination, &size,
                                    dc, &source, 0, &blend, ULW_ALPHA) != FALSE;
                            }, dpi);
                        if (!drawn)
                        {
                            if (!drawFailureReported)
                            {
                                ReportStatus("fps-overlay-draw-failed", true);
                                drawFailureReported = true;
                            }
                            ShowWindow(window, SW_HIDE);
                            lastClient = {};
                            continue;
                        }
                        lastLabel = label;
                        lastAlpha = alpha;
                        lastClient = client;
                    }
                    if (!shown || !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST))
                        SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0,
                            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
                }
                else ShowWindow(window, SW_HIDE);
            }
            enabled_.store(false);
            if (window != nullptr) DestroyWindow(window);
            window_.store(nullptr);
            if (font != nullptr) DeleteObject(font);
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
        std::atomic<bool> enabled_{false};
        std::atomic<bool> frameSource_{false};
        std::atomic<BYTE> alpha_{0};
        std::atomic<float> fov_{0};
        std::atomic<HWND> gameWindow_{nullptr};
        std::atomic<HWND> window_{nullptr};
        std::atomic<uint64_t> frames_{0};
    };
}
