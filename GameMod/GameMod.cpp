#include <windows.h>
#include <winioctl.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <fstream>
#include <functional>
#include <deque>
#include <iterator>
#include <sstream>
#include <intrin.h>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <appmodel.h>
#include <tlhelp32.h>
#include <GameInput.h>
#include "vendor/minhook/include/MinHook.h"
#include "FovDiscovery.h"
#include "ZoomMotion.h"
#include "Nametag.h"
#include "AlwaysDay.h"
#include "FullBright.h"
#include "ScreenInput.h"
#include "SneakBinding.h"
#include "AutoReqEvents.h"
#include "PackSelection.h"
#include "PackSwitcher.h"
#include "NativePackSettings.h"
#include "DiagnosticWriter.h"
#include "ToolkitIni.h"
#include "FpsCounter.h"
#include "ClientMenuPainter.h"
#include "TabListSource.h"
#include "ClientMenuPresent.h"
#include "ClientMenuOverlay.h"
#include "ToolkitVersion.h"
#include "FpsProfile.h"
#include "CameraRotationProfile.h"
#include "CameraRotationSmoothing.h"

namespace
{
    using toolkitini::ReadDecodedConfigValue;
    using toolkitini::ReadUtf8BomConfig;
    using toolkitini::TrimWhitespace;

    constexpr COLORREF kPanelColor = RGB(20, 34, 30);
    constexpr wchar_t kExpectedGameModuleName[] = L"Minecraft.Windows.exe";
    constexpr float kDefaultFirstPersonZoomFov = 25.0f;
    constexpr float kDefaultThirdPersonZoomFov = 29.0f;
    constexpr float kZoomMinimumFov = fov::kMinimumZoomFov;
    constexpr float kZoomMaximumFov = fov::kMaximumZoomFov;
    using zoom::motion::LogFovProjection;

    double PerformanceTimeMs(LARGE_INTEGER counter)
    {
        static const double ticksPerMs = []
        {
            LARGE_INTEGER frequency{};
            QueryPerformanceFrequency(&frequency);
            return static_cast<double>(frequency.QuadPart) / 1000.0;
        }();
        return static_cast<double>(counter.QuadPart) / ticksPerMs;
    }

    double ZoomTimeMs()
    {
        LARGE_INTEGER counter{};
        QueryPerformanceCounter(&counter);
        return PerformanceTimeMs(counter);
    }

    void WaitForWorkerInput(HANDLE timer, DWORD delayMs)
    {
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>(delayMs) * 10'000;
        if (timer != nullptr && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
            MsgWaitForMultipleObjectsEx(1, &timer, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        else
            MsgWaitForMultipleObjectsEx(0, nullptr, delayMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }

    struct ZoomConfig
    {
        float minimumFov = kZoomMinimumFov;
        bool useCustomKey = true;
        float firstPersonFov = kDefaultFirstPersonZoomFov;
        float thirdPersonFov = kDefaultThirdPersonZoomFov;
        ULONGLONG transitionDurationMs = zoom::motion::kDefaultInMs;
        ULONGLONG zoomOutDurationMs = zoom::motion::kDefaultOutMs;
        bool easeOut = true;
        float easeOutStrength = zoom::motion::kDefaultStrength;
        bool showCurrentFov = false;
        bool zoomInEnabled = true;
        bool zoomOutEnabled = true;
        float sensitivityAtFov30 = -10.0f;
        float sensitivityAtFov1 = -45.0f;
        bool cameraSmoothingEnabled = false;
        float cameraSmoothingStrength = 5.0f;
        bool showNametagWhenHudHidden = true;
        int zoomKey = 'T';
        int menuKey = '2';
        int sneakKey = 'V';
        int nametagKey = VK_F7;
        int alwaysDayKey = VK_F6;
        int fullBrightKey = VK_F8;
        int exitKey = VK_F10;
        bool allowUnsupportedGameVersion = false;
        autoreq::Settings autoReq;
        tablist::Settings tabList;
    };
    ZoomConfig g_zoomConfig;
    std::atomic<int> g_liveZoomKey{'T'};
    std::atomic<int> g_liveDetachKey{VK_F10};
    std::atomic<float> g_liveSmoothingStrength{0};
    std::atomic<float> g_cameraTurnScale{1.0f};

    bool ZoomFovForPerspective(const ZoomConfig& config, int perspective, float& target)
    {
        if (perspective == 0)
        {
            target = config.firstPersonFov;
            return true;
        }
        if (perspective == 1 || perspective == 2)
        {
            target = config.thirdPersonFov;
            return true;
        }
        return false;
    }

    constexpr float kFovMatchTolerance = fov::kTolerance;
    constexpr SIZE_T kFovScanChunkBytes = 4 * 1024 * 1024;
    constexpr SIZE_T kFovPatternBytes = sizeof(float) * 5;
    constexpr ULONGLONG kFovScanTimeoutMs = 15'000;
    constexpr ULONGLONG kFovRetryDelayMs = 2'000;
    constexpr ULONGLONG kFovVerifyDelayMs = 100;

    enum class FovScanResult
    {
        Idle,
        Running,
        Verifying,
        Unique,
        None,
        Multiple,
        TimedOut,
        ReadFailure,
        QueryFailure
    };

    enum class FovRestoreResult
    {
        NotActive,
        Restored,
        ValueChanged,
        Failed
    };

    enum class ZoomTransition { Preset, Wheel, Restore, ForcedRestore, LivePreset };

    struct FovZoomState
    {
        fov::Target target;
        float originalValue = 0.0f;
        bool active = false;
        float originalMinimumValue = 30.0f;
        float originalMaximumValue = fov::kNativeMaximumFov;
        float displayedValue = 0.0f;
        float presetValue = kZoomMaximumFov;
        float minimumValue = kZoomMinimumFov;
        float Maximum() const { return originalValue > 0 ? originalValue : kZoomMaximumFov; }
        float startScale = 1;
        bool easeOut = true;
        bool projectedKey = false;
        float easeOutStrength = zoom::motion::kDefaultStrength;
        float transitionStartValue = 0.0f;
        float transitionTargetValue = 0.0f;
        double transitionStartProjection = 0.0;
        double transitionTargetProjection = 0.0;
        double transitionStartedAt = 0;
        double transitionDurationMs = 0;
        double initialSlope = 0;
        ZoomTransition transition = ZoomTransition::Preset;
        bool firstWritePending = false;
        bool transitionActive = false;
        bool restoring = false;
    };

    bool ZoomBoundsActive(const float* values)
    {
        return std::fabs(values[0] - kZoomMinimumFov) < kFovMatchTolerance &&
            std::fabs(values[1] - fov::kNativeMaximumFov) < kFovMatchTolerance;
    }

    float ConfiguredTurnScale(float fov, const ZoomConfig& config)
    {
        const double depth = std::clamp((30. - fov) / 29., 0., 1.);
        const double offset = config.sensitivityAtFov30 +
            (config.sensitivityAtFov1 - config.sensitivityAtFov30) * depth;
        return static_cast<float>((offset + 50) / 100.);
    }

    float TurnScaleAtFov(const FovZoomState& zoom, const ZoomConfig& config, float shown)
    {
        const float native = zoom.originalValue;
        if (!native) return ConfiguredTurnScale(shown, config);
        if (shown >= native) return 1;

        // A capped preset has no entry interval. Reserve the final half
        // angular step for native sensitivity, inside the last wheel notch.
        const float preset = zoom.presetValue < native ? zoom.presetValue :
            native - zoom::motion::kWheelDegrees / 2;
        if (shown <= preset) return ConfiguredTurnScale(shown, config);

        // Entry, wheel travel and restoration share the same scale at each
        // displayed angle. Crossing the preset cannot leave a pending blend.
        const double start = LogFovProjection(preset);
        const double fraction = (LogFovProjection(shown) - start) / (LogFovProjection(native) - start);
        const double scale = ConfiguredTurnScale(preset, config);
        return static_cast<float>(scale + (1 - scale) * fraction);
    }

    float ZoomCameraScale(const FovZoomState& zoom, const ZoomConfig& config)
    {
        const auto scaleAt = [&](float angle) { return TurnScaleAtFov(zoom, config, angle); };
        const float shown = zoom.displayedValue;
        const float from = zoom.transitionStartValue;
        if (!zoom.transitionActive || zoom.startScale == scaleAt(from))
            return scaleAt(shown);

        // A live edit can change the mapping under the last published
        // sample. Join the new mapping by the preset, even if a wheel
        // adjustment interrupts the edit and targets a deeper angle.
        float join = zoom.transitionTargetValue;
        if ((from > zoom.presetValue && join < zoom.presetValue) ||
            (from < zoom.presetValue && join > zoom.presetValue)) join = zoom.presetValue;
        if (join == from) return scaleAt(shown);
        const double progress = (double(shown) - from) / (join - from);
        if (progress >= 1) return scaleAt(shown);
        return static_cast<float>(zoom.startScale + (scaleAt(join) - double(zoom.startScale)) * (std::max)(0., progress));
    }

    zoom::motion::Sample SampleZoomCurve(const FovZoomState& zoom, double t)
    {
        // v1.5.17 used unmodified elapsed time in logarithmic projection space.
        if (!zoom.easeOut) return {t, 1};
        if (zoom.transition == ZoomTransition::ForcedRestore) return zoom::motion::ForcedRestoreCurve(t);
        if (zoom.transition == ZoomTransition::LivePreset) return zoom::motion::LivePresetCurve(t);
        return zoom.transition == ZoomTransition::Wheel ?
            zoom::motion::WheelCurve(t, zoom.easeOutStrength, zoom.initialSlope) :
            zoom::motion::KeyCurve(t, zoom.easeOutStrength);
    }

    void StartZoomTransition(FovZoomState& zoom, float target, double startedAt,
        ZoomTransition transition = ZoomTransition::Preset)
    {
        const bool wheel = transition == ZoomTransition::Wheel;
        double velocity = 0;
        if (wheel && zoom.transition == ZoomTransition::Wheel && zoom.transitionActive && zoom.transitionDurationMs > 0)
        {
            const double t = std::clamp((startedAt - zoom.transitionStartedAt) / zoom.transitionDurationMs, 0., 1.);
            velocity = (double(zoom.transitionTargetValue) - zoom.transitionStartValue) *
                SampleZoomCurve(zoom, t).slope / zoom.transitionDurationMs;
        }
        const bool restoring = transition == ZoomTransition::Restore || transition == ZoomTransition::ForcedRestore;
        // A queued tap can write the turnaround FOV before this worker
        // iteration publishes a camera sample. Capture its matching scale
        // before replacing the outgoing transition or perspective preset.
        const bool press = transition == ZoomTransition::Preset;
        if (restoring || (press && zoom.restoring))
            zoom.startScale = ZoomCameraScale(zoom, g_zoomConfig);
        else
            zoom.startScale = press ? 1.f : g_cameraTurnScale.load();
        if (!wheel && !restoring)
        {
            zoom.minimumValue = (std::min)(g_zoomConfig.minimumFov, zoom.Maximum());
            target = std::clamp(target, zoom.minimumValue, zoom.Maximum());
            zoom.presetValue = target;
        }
        const bool configurable = wheel || transition == ZoomTransition::Restore || press;
        zoom.easeOut = !configurable || g_zoomConfig.easeOut;
        zoom.easeOutStrength = g_zoomConfig.easeOutStrength;
        zoom.transitionStartValue = zoom.displayedValue;
        zoom.transitionTargetValue = target;
        zoom.transitionStartProjection = LogFovProjection(zoom.transitionStartValue);
        zoom.transitionTargetProjection = LogFovProjection(zoom.transitionTargetValue);
        // The Out switch still controls restoration, regardless of its depth.
        const bool outward = restoring ||
            ((wheel || transition == ZoomTransition::LivePreset) && target > zoom.displayedValue);
        const bool enabled = outward ? g_zoomConfig.zoomOutEnabled : g_zoomConfig.zoomInEnabled;
        const double inMs = static_cast<double>(g_zoomConfig.transitionDurationMs);
        const double outMs = static_cast<double>(g_zoomConfig.zoomOutDurationMs);
        zoom.transitionDurationMs = !enabled || zoom.transitionTargetValue == zoom.transitionStartValue ? 0. :
            transition == ZoomTransition::Restore ? zoom::motion::ReleaseDuration(zoom.transitionStartValue,
                zoom.presetValue, zoom.minimumValue, inMs, outMs) : outward ? outMs : inMs;
        const double range = double(zoom.transitionTargetValue) - zoom.transitionStartValue;
        zoom.initialSlope = !wheel || range == 0 ? 0 :
            std::clamp(velocity * zoom.transitionDurationMs / range, 0., 4.);
        // Equal angular steps near the narrower endpoint move the image
        // farther. Pair key presses and their releases in log magnification.
        zoom.projectedKey = press || (transition == ZoomTransition::Restore && zoom.transition == ZoomTransition::Preset);
        zoom.transition = transition;
        zoom.firstWritePending = true;
        zoom.transitionStartedAt = startedAt;
        zoom.transitionActive = true;
        zoom.restoring = restoring;
    }

    float InterpolateZoomFov(const FovZoomState& zoom, double elapsedMs)
    {
        if (elapsedMs >= zoom.transitionDurationMs) return zoom.transitionTargetValue;
        if (elapsedMs <= 0) return zoom.transitionStartValue;

        const double eased = SampleZoomCurve(zoom, elapsedMs / zoom.transitionDurationMs).progress;
        const float sample = zoom.easeOut && !zoom.projectedKey ?
            zoom::motion::AngularFov(zoom.transitionStartValue, zoom.transitionTargetValue, eased) :
            zoom::motion::ProjectedFov(zoom.transitionStartProjection, zoom.transitionTargetProjection, eased);
        // Keep the exact endpoint for the deadline, even when the last
        // samples of a strong ease would round to it in float precision.
        return sample == zoom.transitionTargetValue ?
            std::nextafter(sample, zoom.transitionStartValue) : sample;
    }

    bool ScheduleZoomWheelTransition(FovZoomState& zoom, LONG steps, double startedAt, bool reversed = false)
    {
        if (!steps || zoom.restoring || zoom.minimumValue >= zoom.Maximum()) return false;
        const float direction = steps < 0 ? 1.f : -1.f;
        const float limit = steps < 0 ? zoom.Maximum() : zoom.minimumValue;
        if ((limit - zoom.displayedValue) * direction <= 0) return false;
        if (reversed) zoom.transitionActive = false;
        // Retarget from the last successful write. Only unspent travel from
        // live wheel input in the same direction survives a new notch. Never
        // inherit a preset, a completed step or motion in the other direction.
        float nextValue = zoom.displayedValue;
        if (zoom.transitionActive && zoom.transition == ZoomTransition::Wheel &&
            (zoom.transitionTargetValue - zoom.displayedValue) * direction > 0)
            nextValue = zoom.transitionTargetValue;
        // On key entry an inward notch continues below the selected preset.
        // On reversal or while widening, always use the displayed angle.
        if (steps > 0 && zoom.transitionActive && (zoom.transition == ZoomTransition::Preset || zoom.transition == ZoomTransition::LivePreset))
            nextValue = (std::min)(nextValue, zoom.presetValue);
        nextValue = zoom::motion::WheelTarget(nextValue, limit, steps);
        if (nextValue == zoom.displayedValue) return false;
        if (zoom.transitionActive && zoom.transition == ZoomTransition::Wheel && nextValue == zoom.transitionTargetValue)
            return false; // Repeated input near a limit must not restart its ease-out.
        StartZoomTransition(zoom, nextValue, startedAt, ZoomTransition::Wheel);
        return true;
    }

    struct FovPointerConfig
    {
        std::wstring packageFullName;
        std::wstring moduleName;
        uintptr_t moduleRva = 0;
        std::vector<uintptr_t> offsets;
        uintptr_t targetOffset = 0;
        bool valid = false;
    };

    struct FovScanState
    {
        FovScanResult result = FovScanResult::Idle;
        uintptr_t cursor = 0;
        uintptr_t maxAddressExclusive = 0;
        fov::Target foundTarget;
        unsigned int matches = 0;
        ULONGLONG startedAt = 0;
        SIZE_T bytesScanned = 0;
        ULONGLONG finishedAt = 0;
        std::vector<unsigned char> buffer;
    };

    HMODULE g_module = nullptr;
    fpscounter::Counter g_fpsCounter;
    std::wstring g_toolkitConfigPath;
    std::atomic<HWND> g_trackedGameWindow{nullptr};
    // Input callbacks never consult the worker's mutable animation state.
    std::atomic<bool> g_captureZoomWheel{false};
    std::atomic<HHOOK> g_zoomKeyboardHook{nullptr};
    volatile LONG g_zoomKeyDown = 0;
    // Both the low-level hook and the consumer run on the Zoom worker.
    struct ZoomPress
    {
        HWND window = nullptr;
        double pressedAt = 0.0;
        std::optional<double> releasedAfterMs;
        std::optional<double> previousReleaseAt;

        void Observe(HWND gameWindow, bool down, bool allowed, double now)
        {
            if (!allowed || (!down && window != gameWindow)) *this = {};
            if (down)
            {
                if (allowed) *this = {gameWindow, now, std::nullopt, previousReleaseAt};
            }
            else if (window) releasedAfterMs = now - pressedAt;
            else previousReleaseAt = now;
        }
    };
    ZoomPress g_pendingZoomPress;
    bool g_pendingDetach = false; // Written by the keyboard hook on the owning worker.
    struct GameInputHook
    {
        DWORD threadId = 0;
        HHOOK handle = nullptr;
    };
    std::vector<GameInputHook> g_gameInputHooks;
    volatile LONG g_stopRequested = 0;
    std::atomic<bool> g_menuOpen{false};
    std::atomic<bool> g_zoomEnabled{true};
    using namespace clientmenu;
    Navigation g_menuNavigation;
    menupresent::GraphicsStorage<Painter> g_menuPainterStorage;
    menupresent::GraphicsStorage<MenuOverlay> g_menuOverlayStorage;
    auto& g_menuPainter = g_menuPainterStorage.value;
    auto& g_menuOverlay = g_menuOverlayStorage.value;
    Motion g_menuVisibility;
    int g_menuOpenMs = kDefaultMenuOpenMs, g_menuCloseMs = kDefaultMenuCloseMs;
    std::wstring g_toast;
    double g_toastStart = 0;
    Motion g_toastFade;
    bool g_toastPending = false;

    bool g_menuOpeningPending = false;
    SwitchMotion g_switchMotion;
    bool g_switchesMoving = false;
    std::optional<MenuPage> g_displayedPage, g_outgoingPage;
    std::optional<Navigation> g_pendingNavigation;
    Motion g_pageSlide;
    double g_menuFrameTime = 0;
    uint64_t g_menuSession = 0;
    float g_menuScroll = 0;
    float g_menuScrollVelocity = 0;
    float g_menuScrollTarget = 0;
    double g_menuScrollPaintedAt = 0;
    uint64_t g_menuScrollRevision = 0;
    bool g_menuScrollResumePending = false;

    void SetMenuScroll(float position)
    {
        // Navigation, editing and layout changes supersede any older frame.
        ++g_menuScrollRevision;
        g_menuScrollResumePending = false;
        g_menuScroll = position;
        g_menuScrollTarget = position;
        g_menuScrollVelocity = 0;
    }
    bool g_menuDirty = false;
    bool g_menuSuspended = false;
    ULONGLONG g_menuResumeDeadline = 0;
    SIZE g_menuSize{};
    struct MenuCursorClip
    {
        HWND window = nullptr;
        POINT anchor{};
        RECT released{};

        bool Release(HWND game)
        {
            if (window != game) window = nullptr;
            RECT clip{};
            if (GetForegroundWindow() != game || !GetClipCursor(&clip)) return false;
            // Bedrock grabs the cursor with a zero-area clip at its current
            // location. Preserve normal cursor confinement in other modes.
            if (clip.left != clip.right || clip.top != clip.bottom) return true;
            POINT point{clip.left, clip.top};
            RECT client{};
            if (!ScreenToClient(game, &point) || !GetClientRect(game, &client) || !PtInRect(&client, point))
                return false;
            if (!screens::AllowsShortcuts() || !ClipCursor(nullptr)) return false;
            if (!GetClipCursor(&released))
            {
                if (GetForegroundWindow() == game) ClipCursor(&clip);
                return false;
            }
            anchor = point;
            window = game;
            return true;
        }

        void Restore()
        {
            const HWND game = std::exchange(window, nullptr);
            if (!game || GetForegroundWindow() != game || !screens::AllowsShortcuts()) return;
            RECT current{}, client{};
            if (!GetClipCursor(&current) || !EqualRect(&current, &released) || !GetClientRect(game, &client) ||
                client.right <= 0 || client.bottom <= 0) return;
            POINT point{std::clamp(anchor.x, 0L, client.right - 1), std::clamp(anchor.y, 0L, client.bottom - 1)};
            if (!ClientToScreen(game, &point)) return;
            const RECT clip{point.x, point.y, point.x, point.y};
            if (GetForegroundWindow() == game) ClipCursor(&clip);
        }
    };
    MenuCursorClip g_menuCursorClip;
    std::atomic<bool> g_menuInputReady{false};
    // SetCursor and ShowCursor belong to the window's input thread. The worker
    // wakes its existing message hook even when the mouse is stationary.
    class MenuPointer
    {
    public:
        void Request(HWND window)
        {
            std::lock_guard lock(mutex_);
            const HWND previous = std::exchange(wanted_, window);
            if (const HWND wake = window ? window : previous) PostMessageW(wake, WM_NULL, 0, 0);
        }

        void OnMessage(const MenuInput& input)
        {
            std::lock_guard lock(mutex_);
            const DWORD thread = GetCurrentThreadId();
            if (!wanted_ || GetForegroundWindow() != wanted_ ||
                GetWindowThreadProcessId(wanted_, nullptr) != thread || !screens::AllowsShortcuts())
            {
                if (owner_ == thread)
                {
                    if (GetCursor() == arrow_ || GetCursor() == hand_) SetCursor(previous_);
                    while (showCalls_ > 0) { ShowCursor(FALSE); --showCalls_; }
                    if (releasedCapture_ && !GetCapture() && GetForegroundWindow() == releasedCapture_ &&
                        screens::AllowsShortcuts()) SetCapture(releasedCapture_);
                    releasedCapture_ = nullptr;
                    owner_ = 0;
                }
                return;
            }

            if (owner_ && owner_ != thread) return;
            if (!owner_)
            {
                arrow_ = LoadCursorW(nullptr, IDC_ARROW);
                hand_ = LoadCursorW(nullptr, IDC_HAND);
                if (!arrow_) return;
                previous_ = SetCursor(arrow_);
                owner_ = thread;
                CURSORINFO info{sizeof(info)};
                if (GetCursorInfo(&info) && info.flags == 0)
                {
                    do { ++showCalls_; } while (ShowCursor(TRUE) < 0);
                }
            }
            {
                POINT point{};
                RECT client{};
                const bool inside = GetCursorPos(&point) && ScreenToClient(wanted_, &point) &&
                    GetClientRect(wanted_, &client) && PtInRect(&client, point);
                // Windows selects caption and sizing cursors in the nonclient area.
                const bool clickable = inside && hand_ &&
                    (input.ScrollAt(point.x, point.y, client.right, client.bottom) ||
                     input.FavoriteAt(point.x, point.y, client.right, client.bottom) ||
                     input.Hit(point.x, point.y, client.right, client.bottom) >= 0 ||
                     input.TabAt(point.x, point.y, client.right, client.bottom) >= 0);
                const auto cursor = clickable ? hand_ : arrow_;
                if (!GetCursor() || (inside && GetCursor() != cursor)) SetCursor(cursor);
            }
            // Minecraft can reacquire capture after its focus-in notification.
            if (GetCapture() == wanted_ && ReleaseCapture()) releasedCapture_ = wanted_;
        }

        bool ReadyToUnhook(DWORD thread)
        {
            std::lock_guard lock(mutex_);
            if (wanted_ && GetWindowThreadProcessId(wanted_, nullptr) == thread) wanted_ = nullptr;
            if (owner_ != thread) return true;
            if (PostThreadMessageW(thread, WM_NULL, 0, 0) || GetLastError() != ERROR_INVALID_THREAD_ID)
                return false;
            // Windows has already discarded the exited thread's cursor state.
            owner_ = 0;
            showCalls_ = 0;
            return true;
        }

        bool Active() const { return owner_.load() != 0; }

    private:
        std::mutex mutex_;
        HWND wanted_ = nullptr;
        HWND releasedCapture_ = nullptr;
        std::atomic<DWORD> owner_{0};
        HCURSOR arrow_ = nullptr, hand_ = nullptr, previous_ = nullptr;
        int showCalls_ = 0;
    };
    MenuPointer g_menuPointer;
    struct MenuMouseEvent
    {
        enum Kind { Left, LeftUp, Right, Wheel, OtherPress } kind;
        int x;
        int y;
        int delta = 0;
        MenuInput input;
    };
    std::mutex g_menuMouseMutex;
    std::array<MenuMouseEvent, 512> g_menuMouseEvents;
    size_t g_menuMouseCount = 0;
    std::atomic<uint64_t> g_menuMouseSerial{0};
    GraphicsHook g_menuButtonDispatchHook, g_menuPauseHook, g_menuCrosshairHook;
    using PauseRequest = void(__fastcall*)(void*);
    using CrosshairRender = void(__fastcall*)(void*, void*, void*, void*);
    PauseRequest g_originalPauseRequest = nullptr;
    CrosshairRender g_originalCrosshairRender = nullptr;
    using MouseButtonDispatch = void(__fastcall*)(int, int);
    MouseButtonDispatch g_originalMenuButtonDispatch = nullptr;

    bool MenuHostReady()
    {
        const auto frame = menupresent::lastFrame.load();
        return g_menuPainter.Ready() && g_menuInputReady.load() && frame &&
            GetTickCount64() - frame < 1000;
    }
    bool g_menuEditing = false;
    std::wstring g_menuEditValue;
    struct QueuedMenuKey
    {
        int key;
        uint64_t mouseThrough = g_menuMouseSerial.load();
        bool control = false, shift = false;
        DWORD scanCode = 0;
        HKL layout = nullptr;
        MenuInput input;

        QueuedMenuKey(int value) : key(value)
        {
            if (key == 'F' || key == VK_RETURN || key == VK_APPS || key == VK_TAB ||
                key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN)
                input = menupresent::presentedMenu.Read();
        }
    };
    std::deque<QueuedMenuKey> g_menuKeysPending;
    std::array<bool, 256> g_menuKeysDown{};
    std::array<bool, 256> g_menuKeysCaptured{};
    std::wstring g_menuFeedback;
    enum WorkerState : LONG { WorkerIdle, WorkerActive, WorkerClosing };
    volatile LONG g_workerState = WorkerIdle;
    HANDLE g_workerActive = nullptr;

    // Keep these fresh-start results in sync with ModuleStartup.ConfirmStart.
    constexpr DWORD kWorkerStartFailed = 0, kBuildRejected = 4;

    constexpr bool RejectedFreshStart(DWORD result)
    {
        return result == kWorkerStartFailed || result == kBuildRejected;
    }

    DWORD ClaimWorker()
    {
        const auto previous = InterlockedCompareExchange(&g_workerState, WorkerActive, WorkerIdle);
        return previous == WorkerIdle ? 1 : previous == WorkerActive ? 2 : 3;
    }

    void MarkWorkerClosing();

    struct MenuStartup
    {
        ULONGLONG deadline;
        ULONGLONG retryAt = 0;
        HRESULT composition = S_FALSE;
        bool confirmed = false;

        // Only a supported session with working input and a committed
        // composition target is reusable. Optional features have their own
        // readiness gates, as does the foreground-only startup notice.
        template<typename Prepare>
        bool Poll(ULONGLONG now, bool essentials, bool input, bool prepared, Prepare prepare)
        {
            if (confirmed)
            {
                if (essentials && input && prepared) return true;
                ResetEvent(g_workerActive);
                confirmed = false;
                deadline = now + 10'000;
                retryAt = 0;
            }
            if (essentials && now < deadline)
            {
                if (!input || now < retryAt) return true;
                retryAt = now + 250;
                composition = prepare();
                if (composition != S_OK) return true;
                if (SetEvent(g_workerActive))
                {
                    confirmed = true;
                    return true;
                }
            }
            MarkWorkerClosing();
            return false;
        }
    };

    bool StartupComplete(HANDLE startup, DWORD timeout)
    {
        return WaitForSingleObject(startup, timeout) == WAIT_OBJECT_0;
    }

    HANDLE StartupThread()
    {
        HANDLE startup = nullptr;
        return DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &startup,
            SYNCHRONIZE, FALSE, 0) ? startup : nullptr;
    }

    FovZoomState g_zoom;

    struct ZoomWheelInput
    {
        LONG steps = 0;
        double receivedAt = 0;
        bool reversed = false;

        bool Schedule(FovZoomState& zoom) const
        {
            // A completed reversal cancels all unpainted travel, even when
            // another reversal returns to the original direction before drain.
            return ScheduleZoomWheelTransition(zoom, steps, receivedAt, reversed);
        }
    };
    ZoomWheelInput g_pendingZoomWheel;
    LONG g_zoomWheelRemainder = 0;
    LONG g_blockedWheelDirection = 0;
    bool g_approachingWheelLimit = false;
    std::mutex g_zoomWheelMutex;

    LONG WheelLimitDirection(float fov, const FovZoomState& zoom)
    {
        return fov <= zoom.minimumValue ? 1 : fov >= zoom.Maximum() ? -1 : 0;
    }

    bool QueuedReversalLocked(LONG direction)
    {
        return g_pendingZoomWheel.reversed || static_cast<long long>(direction) * g_pendingZoomWheel.steps < 0;
    }

    void PublishWheelLimitLocked(const FovZoomState& zoom)
    {
        // Discard input into a stop until a successful departure write.
        LONG blocked = WheelLimitDirection(zoom.displayedValue, zoom);
        const bool atStop = blocked != 0;
        if (!atStop && zoom.transitionActive && zoom.transition == ZoomTransition::Wheel)
            blocked = WheelLimitDirection(zoom.transitionTargetValue, zoom);
        g_approachingWheelLimit = !atStop && blocked;
        const auto pendingDirection = static_cast<long long>(blocked) * g_pendingZoomWheel.steps;
        if (g_approachingWheelLimit && QueuedReversalLocked(blocked))
        {
            g_blockedWheelDirection = 0;
            return;
        }
        g_blockedWheelDirection = blocked;
        if (blocked * g_zoomWheelRemainder > 0) g_zoomWheelRemainder = 0;
        if (pendingDirection > 0) g_pendingZoomWheel = {};
    }

    void PublishWheelLimit(const FovZoomState& zoom)
    {
        std::lock_guard lock(g_zoomWheelMutex);
        PublishWheelLimitLocked(zoom);
    }

    ZoomWheelInput TakeZoomWheelInput()
    {
        std::lock_guard lock(g_zoomWheelMutex);
        return std::exchange(g_pendingZoomWheel, {});
    }

    void ClearZoomWheelInput(const FovZoomState* zoom = nullptr)
    {
        std::lock_guard lock(g_zoomWheelMutex);
        g_pendingZoomWheel = {};
        g_zoomWheelRemainder = 0;
        g_blockedWheelDirection = 0;
        g_approachingWheelLimit = false;
        if (zoom) PublishWheelLimitLocked(*zoom);
    }

    volatile LONG g_rawWheelEventLogged = 0;
    volatile LONG g_pointerWheelEventLogged = 0;
    volatile LONG g_messageWheelEventLogged = 0;
    using GetRawInputDataFunction = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
    using GetRawInputBufferFunction = UINT(WINAPI*)(PRAWINPUT, PUINT, UINT);
    using GameInputCreateFunction = HRESULT(WINAPI*)(IGameInput**);
    using GameInputGetMouseStateFunction = bool(STDMETHODCALLTYPE*)(IGameInputReading*, GameInputMouseState*);
    using GameInputGetKeyStateFunction = uint32_t(STDMETHODCALLTYPE*)(IGameInputReading*, uint32_t, GameInputKeyState*);
    using GetKeyboardKeyStateFunction = SHORT(WINAPI*)(int);
    using GetKeyboardStateFunction = BOOL(WINAPI*)(PBYTE);
    struct GameInputMouseStateV2Compat
    {
        uint32_t buttons;
        uint32_t positions;
        int64_t positionX;
        int64_t positionY;
        int64_t absolutePositionX;
        int64_t absolutePositionY;
        int64_t wheelX;
        int64_t wheelY;
    };
    static_assert(sizeof(GameInputMouseStateV2Compat) == 0x38);
    static_assert(offsetof(GameInputMouseStateV2Compat, wheelY) == 0x30);
    using NativeMouseWheelFunction = void(__fastcall*)(float);
    using NativeMouseEventFunction = void(__fastcall*)(void*, int, int, int, int, int, int, uint32_t, bool);
    NativeMouseWheelFunction g_originalNativeMouseWheel = nullptr;
    NativeMouseEventFunction g_originalNativeMouseEvent = nullptr;
    void* g_nativeMouseWheelTarget = nullptr;
    void* g_nativeMouseEventTarget = nullptr;
    volatile LONG g_nativeMouseCallbacks = 0;
    nametag::Patch g_cameraPatch{};
    unsigned char* g_cameraRelay = nullptr;
    volatile LONG g_cameraCallbacks = 0;
    volatile LONG g_cameraSession = 0;
    PVOID volatile g_cameraZoomWindow = nullptr;
    constexpr unsigned char kNativeMouseEntries[2][16] = {
        {0x55, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x60, 0x48, 0x8D, 0x6C, 0x24, 0x60, 0x0F, 0x29, 0x75, 0xF0},
        {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x48},
    };
    struct NativeMouseHookState
    {
        std::array<unsigned char, 16> replacement{};
        bool replacementVerified = false;
        bool disabled = false;
    };
    NativeMouseHookState g_nativeMouseHookStates[2]{};
    using GameInputV2GetMouseStateFunction = bool(STDMETHODCALLTYPE*)(void*, GameInputMouseStateV2Compat*);
    using GameInputV2GetKeyStateFunction = uint32_t(STDMETHODCALLTYPE*)(void*, uint32_t, GameInputKeyState*);
    GetRawInputDataFunction g_originalGetRawInputData = nullptr;
    GetRawInputBufferFunction g_originalGetRawInputBuffer = nullptr;
    GetKeyboardKeyStateFunction g_originalGetAsyncKeyState = nullptr;
    GetKeyboardKeyStateFunction g_originalGetKeyState = nullptr;
    GetKeyboardStateFunction g_originalGetKeyboardState = nullptr;
    GameInputGetMouseStateFunction g_originalGameInputGetMouseState = nullptr;
    GameInputV2GetMouseStateFunction g_originalGameInputV2GetMouseState = nullptr;
    GameInputGetKeyStateFunction g_originalGameInputGetKeyState = nullptr;
    GameInputV2GetKeyStateFunction g_originalGameInputV2GetKeyState = nullptr;
    // A GameInput call can leave the module for a COM lookup or release.
    // Keep the method's runtime and trampoline alive through that whole call.
    struct InputHook
    {
        GraphicsHook entry;
        HMODULE runtime = nullptr;
        std::array<BYTE, 5> aboveBefore{}, aboveInstalled{};

        bool Ready() const { return entry.enabled && entry.verified; }

        template<typename Method>
        bool Remove(Method& original)
        {
            if (!entry.Remove()) return false;
            original = nullptr;
            if (runtime) FreeLibrary(std::exchange(runtime, nullptr));
            return true;
        }

        // User32 can expose these two APIs as six-byte import thunks.
        // Verify the exact named forwarding destination and retain the
        // original user32 entry as the only target we modify.
        static FARPROC ExpectedForwarder(void* target, HMODULE owner)
        {
            if (!owner || owner != GetModuleHandleW(L"user32.dll")) return nullptr;
            HMODULE native = GetModuleHandleW(L"win32u.dll");
            if (!native) return nullptr;
            if (target == reinterpret_cast<void*>(GetProcAddress(owner, "GetRawInputData")))
                return GetProcAddress(native, "NtUserGetRawInputData");
            if (target == reinterpret_cast<void*>(GetProcAddress(owner, "GetKeyboardState")))
                return GetProcAddress(native, "NtUserGetKeyboardState");
            return nullptr;
        }

        template<typename Method>
        bool Install(void* target, void* detour, Method& original)
        {
            if (entry.target || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(target), &runtime)) return false;
            // MinHook may place a five-byte jump above a short entry.
            const auto above = reinterpret_cast<uintptr_t>(target) - aboveBefore.size();
            if (nametag::Read(above, aboveBefore.data(), aboveBefore.size()) &&
                entry.Install(target, runtime, detour, original, ExpectedForwarder(target, runtime)))
            {
                if (entry.installed[0] == 0xeb)
                    entry.verified = nametag::Read(above, aboveInstalled.data(), aboveInstalled.size());
                return Ready();
            }
            // Never clear a published original on an uncertain enable or a
            // failed removal. The normal restoration loop owns that retry.
            if (!entry.enabled) Remove(original);
            return false;
        }

        bool Disable()
        {
            if (!entry.target) return true;
            const auto above = reinterpret_cast<uintptr_t>(entry.target) - aboveBefore.size();
            const bool hotPatch = entry.installed[0] == 0xeb;
            if (hotPatch && entry.enabled && !nametag::Matches(above, aboveInstalled.data(),
                aboveInstalled.size())) return false;
            return entry.Disable() && (!hotPatch || nametag::Matches(above, aboveBefore.data(), aboveBefore.size()));
        }
    };
    InputHook g_mouseReadingV0, g_mouseReadingV2;
    volatile LONG g_inputCallbacks = 0;
    struct InputCallback
    {
        InputCallback() { InterlockedIncrement(&g_inputCallbacks); }
        ~InputCallback() { InterlockedDecrement(&g_inputCallbacks); }
    };
    InputHook g_keysV0, g_keysV2;
    InputHook g_rawData, g_rawBuffer, g_asyncKey, g_keyState, g_keyboardState;
    bool g_minHookInitializedByUs = false;
    using MinecraftGameUpdateFunction = void(__fastcall*)(void*);
    MinecraftGameUpdateFunction g_originalMinecraftGameUpdate = nullptr;
    void* g_minecraftGameUpdateTarget = nullptr;
    std::array<unsigned char, 16> g_minecraftGameUpdateReplacement{};
    bool g_minecraftGameUpdateReplacementVerified = false;
    bool g_minecraftGameUpdateDisabled = false;
    volatile LONG g_fpsHookCallbacks = 0;
    struct ImportAddressPatch
    {
        uintptr_t* slot = nullptr;
        uintptr_t original = 0;
        void* replacement = nullptr;
        DWORD pendingProtection = 0;
        HMODULE owner = nullptr;
        bool installed = false;
    };
    ImportAddressPatch g_inputImportPatches[256];
    unsigned int g_inputImportPatchCount = 0;
    bool g_zoomRestorePending = false;
    std::atomic<DWORD> g_zoomWorkerThread{0};

    void WakeZoomWorker()
    {
        const DWORD thread = g_zoomWorkerThread.load();
        if (thread) PostThreadMessageW(thread, WM_NULL, 0, 0);
    }

    FovPointerConfig g_fovPointerConfig;
    FovScanState g_fovScan;
    screens::Discovery g_screenDiscovery;
    volatile LONG g_shortcutNeedsRelease[256]{};
    constexpr LONG kZoomReleasePassRawInput = 1;
    constexpr LONG kZoomReleasePassMessage = 2;
    constexpr LONG kZoomReleasePassAll = kZoomReleasePassRawInput | kZoomReleasePassMessage;
    volatile LONG g_zoomReleasePassPending = 0;
    uintptr_t g_gameModuleBase = 0;
    bool g_tabListReady = false;
    bool g_supportedBuild = false;
    bool g_autoReqExactBuild = false;
    void WriteAutoReqTrace(std::string_view line) noexcept;
    constexpr autoreq::Trace kAutoReqTrace{WriteAutoReqTrace};
    std::wstring g_autoReqLogPath;
    std::atomic<bool> g_autoReqLogging{false};
    std::atomic<unsigned> g_autoReqLines{0};
    std::atomic<unsigned int> g_settingsRevision{1};
    bool g_versionMismatchBypassed = false;
    volatile LONG g_zoomReadiness = 0; // 0 starting, 1 searching, 2 ready, 3 refused
    std::wstring g_statusLogPath;
    std::wstring g_nametagLogPath;
    std::wstring g_alwaysDayLogPath;
    std::wstring g_fullBrightLogPath;
    const wchar_t* g_overlayMessage = L"Local world: Zoom | Full Bright | Always day | Nametag | exit (see bedrock-toolkit.ini)";
    COLORREF g_overlayTextColor = RGB(135, 255, 170);

    void SetOverlayMessage(const wchar_t* message, COLORREF color)
    {
        if (g_overlayMessage != message)
        {
            g_overlayMessage = message;
            g_overlayTextColor = color;
        }
    }

    struct GameWindowLifetime
    {
        HWND last = nullptr;
        ULONGLONG missingSince = 0;

        bool Ended(HWND current, ULONGLONG now)
        {
            if (current) last = current;
            DWORD process = 0;
            if (!last || (GetWindowThreadProcessId(last, &process) && process == GetCurrentProcessId()))
            {
                missingSince = 0;
                return false;
            }
            // Minimized and temporarily hidden windows are still valid.
            // Allow the game to replace a destroyed HWND during a mode change.
            if (!missingSince) missingSince = now;
            return now - missingSince >= 750;
        }
    };

    BOOL CALLBACK FindGameWindow(HWND window, LPARAM result)
    {
        DWORD processId = 0;
        GetWindowThreadProcessId(window, &processId);
        if (processId == GetCurrentProcessId() && window != g_fpsCounter.Window() && window != g_fpsCounter.FovWindow() &&
            window != g_menuOverlay.Window() && IsWindowVisible(window) &&
            !GetWindow(window, GW_OWNER) && !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
        {
            *reinterpret_cast<HWND*>(result) = window;
            return FALSE;
        }

        return TRUE;
    }

    HWND GetGameWindow()
    {
        // Keep the swap chain's window across minimization and temporary
        // visibility changes. EnumWindows can otherwise pick a different
        // window in this process, or find no visible window at all.
        if (g_menuOpen.load())
        {
            const HWND game = menupresent::window.load();
            DWORD process = 0;
            if (game && GetWindowThreadProcessId(game, &process) && process == GetCurrentProcessId())
                return game;
            return nullptr;
        }
        // Avoid enumerating every desktop window at the Zoom timer rate.
        // Keep only the known foreground game window, never a toolkit popup.
        const auto tracked = g_trackedGameWindow.load();
        DWORD process = 0;
        if (tracked && tracked == GetForegroundWindow() && IsWindowVisible(tracked) &&
            GetWindowThreadProcessId(tracked, &process) && process == GetCurrentProcessId())
            return tracked;
        HWND window = nullptr;
        EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&window));
        return window;
    }

    bool IsGameForeground(HWND gameWindow)
    {
        const HWND foreground = GetForegroundWindow();
        if (foreground == nullptr || gameWindow == nullptr)
        {
            return false;
        }

        DWORD foregroundProcessId = 0;
        GetWindowThreadProcessId(foreground, &foregroundProcessId);
        if (foregroundProcessId == GetCurrentProcessId())
        {
            return true;
        }

        const HWND foregroundRoot = GetAncestor(foreground, GA_ROOTOWNER);
        return foregroundRoot == gameWindow ||
            IsChild(foregroundRoot, gameWindow) ||
            IsChild(gameWindow, foregroundRoot);
    }

    bool IsGameActive(HWND gameWindow)
    {
        return gameWindow != nullptr && IsWindowVisible(gameWindow) &&
            !IsIconic(gameWindow) && IsGameForeground(gameWindow);
    }

    bool ModuleShortcutsAllowed(HWND gameWindow)
    {
        return !g_menuOpen.load() && IsGameActive(gameWindow) && screens::AllowsShortcuts();
    }

    bool MenuFocused(HWND game)
    {
        // Match DXGI and cursor ownership. A related foreground window
        // belonging to Minecraft is not necessarily the presenting window.
        return game && IsWindowVisible(game) && !IsIconic(game) && GetForegroundWindow() == game;
    }

    bool MenuCapturesInput()
    {
        // On return, keep the activation click away from gameplay while
        // waiting for a fresh frame. QueueMenuMouse still requires drawing.
        return g_menuOpen.load() && MenuFocused(menupresent::window.load()) && screens::AllowsShortcuts();
    }

    bool MenuCapturesGameCall(uintptr_t caller)
    {
        return caller >= g_gameModuleBase && caller - g_gameModuleBase < fov::kImageSize &&
            MenuCapturesInput();
    }

    void QueueMenuMouse(MenuMouseEvent event)
    {
        std::lock_guard lock(g_menuMouseMutex);
        if (g_menuOpen.load() && menupresent::drawing.load() && g_menuMouseCount < g_menuMouseEvents.size())
        {
            g_menuMouseEvents[g_menuMouseCount++] = std::move(event);
            ++g_menuMouseSerial;
        }
    }

    bool MayDetachUnsupportedBuild(bool diagnosticMode, bool gameForeground, bool keyDown, bool keyWasDown)
    {
        return diagnosticMode && gameForeground && keyDown && !keyWasDown;
    }

    bool ShortcutNeedsRelease(int key)
    {
        return key > 0 && key < 256 && InterlockedCompareExchange(&g_shortcutNeedsRelease[key], 0, 0) != 0;
    }

    void ObserveShortcut(int key, bool down, bool allowed)
    {
        if (key <= 0 || key >= 256) return;
        if (!down) InterlockedExchange(&g_shortcutNeedsRelease[key], 0);
        else if (!allowed) InterlockedExchange(&g_shortcutNeedsRelease[key], 1);
    }

    bool AcknowledgeZoomKeyReleasePass(LONG inputPath)
    {
        LONG pending = InterlockedCompareExchange(&g_zoomReleasePassPending, 0, 0);
        while ((pending & inputPath) != 0)
        {
            const LONG remaining = pending & ~inputPath;
            const LONG previous = InterlockedCompareExchange(&g_zoomReleasePassPending, remaining, pending);
            if (previous == pending) return true;
            pending = previous;
        }
        return false;
    }

    bool IsZoomKeyDown()
    {
        return InterlockedCompareExchange(&g_zoomKeyDown, 0, 0) != 0 ||
            (g_zoomKeyboardHook == nullptr && (GetAsyncKeyState(g_liveZoomKey.load()) & 0x8000) != 0);
    }

    bool IsFovPattern(const float values[5])
    {
        return fov::IsPattern(values);
    }

    bool ReadPrivateMemory(uintptr_t address, void* output, SIZE_T size)
    {
        MEMORY_BASIC_INFORMATION memory{};
        if (address == 0 || VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof(memory)) == 0 ||
            memory.State != MEM_COMMIT || memory.Type != MEM_PRIVATE ||
            (memory.Protect & 0xFF) != PAGE_READWRITE ||
            (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
        {
            return false;
        }

        const uintptr_t regionBase = reinterpret_cast<uintptr_t>(memory.BaseAddress);
        if (address < regionBase || address - regionBase > memory.RegionSize ||
            memory.RegionSize - (address - regionBase) < size)
        {
            return false;
        }

        SIZE_T bytesRead = 0;
        return ReadProcessMemory(
            GetCurrentProcess(),
            reinterpret_cast<const void*>(address), output, size,
            &bytesRead) != FALSE && bytesRead == size;
    }

    bool ReadFovPattern(uintptr_t patternBase, float values[5])
    {
        return ReadPrivateMemory(patternBase, values, kFovPatternBytes);
    }

    bool MatchOptionString(uintptr_t address, const char* expected, size_t length)
    {
        // MSVC std::string layout used by this exact build, including SSO.
        unsigned char text[32]{};
        if (!ReadPrivateMemory(address, text, sizeof(text))) return false;
        uintptr_t size = 0, capacity = 0;
        std::memcpy(&size, text + 16, 8);
        std::memcpy(&capacity, text + 24, 8);
        if (size != length || capacity < size || capacity > 4096) return false;
        char external[64]{};
        if (capacity >= 16)
        {
            uintptr_t pointer = 0;
            std::memcpy(&pointer, text, 8);
            if (length + 1 > sizeof(external) || !ReadPrivateMemory(pointer, external, length + 1)) return false;
            return std::memcmp(external, expected, length + 1) == 0;
        }
        return length < 16 && std::memcmp(text, expected, length + 1) == 0;
    }

    bool ReadVerifiedTarget(uintptr_t options, fov::Target& target, float values[5])
    {
        if (!g_supportedBuild || options == 0 || (options & 7) != 0 ||
            options > (std::numeric_limits<uintptr_t>::max)() - fov::kFovOptionOffset) return false;
        uintptr_t vtable = 0, wrapper = 0;
        if (!ReadPrivateMemory(options, &vtable, 8) || vtable != g_gameModuleBase + fov::kOptionsVtableRva ||
            !ReadPrivateMemory(options + fov::kFovOptionOffset, &wrapper, 8) ||
            wrapper == 0 || (wrapper & 7) != 0 ||
            wrapper > (std::numeric_limits<uintptr_t>::max)() - fov::kPatternOffset) return false;
        uintptr_t header[2]{};
        if (!ReadPrivateMemory(wrapper, header, sizeof(header)) ||
            header[0] != g_gameModuleBase + fov::kValueVtableRva || header[1] == 0 ||
            (header[1] & 7) != 0 || header[1] > (std::numeric_limits<uintptr_t>::max)() - 0x200 ||
            !MatchOptionString(header[1] + fov::kKeyOffset, "gfx_field_of_view", 17) ||
            !MatchOptionString(header[1] + fov::kDisplayNameOffset, "fieldOfView", 11) ||
            !MatchOptionString(header[1] + fov::kCaptionOffset, "options.fov", 11) ||
            !ReadFovPattern(wrapper + fov::kPatternOffset, values) || !IsFovPattern(values)) return false;
        target = {options, wrapper + fov::kPatternOffset, header[1]};
        return true;
    }

    // Input callbacks never wait for disk or a diagnostic lock. The worker
    // formats copied events and forwards snapshots to the file writer.
    diagnostics::Writer g_diagnosticWriter;

    void WriteAutoReqTrace(std::string_view line) noexcept
    {
        if (!g_autoReqLogging.load()) return;
        // Bound the entire module session, including repeated menu activations.
        constexpr unsigned limit = 512;
        if (g_autoReqLines.load() >= limit || line.empty() || line.size() >= 192) return;
        const unsigned sequence = g_autoReqLines.fetch_add(1);
        if (sequence >= limit) return;
        char record[224];
        const int length = std::snprintf(record, sizeof(record), "record=%u %.*s", sequence + 1,
            static_cast<int>(line.size()), line.data());
        if (length > 0 && static_cast<size_t>(length) < sizeof(record))
            g_diagnosticWriter.Submit(g_autoReqLogPath.c_str(), record, static_cast<size_t>(length));
    }

    void SetAutoReqLogging(autoreq::Settings settings)
    {
        if (g_autoReqLogging.exchange(settings.detailedLogging) || !settings.detailedLogging) return;
        if (!g_autoReqExactBuild) kAutoReqTrace.Note("stage=startup decision=unsupported-build");
        else if (settings.invalidDelay) kAutoReqTrace.Note("stage=startup decision=invalid-delay");
        else if (settings.enabled) kAutoReqTrace.Note("stage=startup decision=enabled");
        else kAutoReqTrace.Note("stage=startup decision=disabled");
    }

    bool g_verboseDiagnostics = false; // Set before starting workers and callbacks.
    std::set<std::string> g_reportedZoomErrors;
    SRWLOCK g_zoomLogLock = SRWLOCK_INIT;
    struct ZoomLogEvent
    {
        char name[96];
        double timeMs;
        bool error;
    };
    std::array<ZoomLogEvent, 64> g_zoomLogEvents{};
    size_t g_zoomLogEventCount = 0;

    void LogZoomStatus(const char* event, bool error = false)
    {
        if (!error && !g_verboseDiagnostics) return;
        if (!TryAcquireSRWLockExclusive(&g_zoomLogLock)) return;
        if (g_zoomLogEventCount < g_zoomLogEvents.size())
        {
            auto& record = g_zoomLogEvents[g_zoomLogEventCount++];
            strncpy_s(record.name, event, _TRUNCATE);
            record.timeMs = ZoomTimeMs();
            record.error = error;
        }
        ReleaseSRWLockExclusive(&g_zoomLogLock);
    }

    void WriteZoomStatus(const ZoomLogEvent& event)
    {
        if (g_statusLogPath.empty() ||
            (event.error && !g_verboseDiagnostics && g_reportedZoomErrors.count(event.name))) return;
        char line[512]{};
        const int length = sprintf_s(line,
            "pid=%lu event=%s result=%d elapsed_ms=%llu bytes=%llu matches=%u options=0x%llX pattern=0x%llX owner=0x%llX screen_profile=%d screen_client=0x%llX time_ms=%.3f\r\n",
            GetCurrentProcessId(), event.name, static_cast<int>(g_fovScan.result),
            GetTickCount64() - g_fovScan.startedAt, static_cast<unsigned long long>(g_fovScan.bytesScanned),
            g_fovScan.matches, static_cast<unsigned long long>(g_fovScan.foundTarget.options),
            static_cast<unsigned long long>(g_fovScan.foundTarget.pattern),
            static_cast<unsigned long long>(g_fovScan.foundTarget.owner), screens::profileValid ? 1 : 0,
            static_cast<unsigned long long>(screens::client.load()), event.timeMs);
        if (length > 0 && g_diagnosticWriter.Submit(g_statusLogPath.c_str(), line, static_cast<size_t>(length)) &&
            event.error && !g_verboseDiagnostics) g_reportedZoomErrors.insert(event.name);
    }

    void FlushZoomStatusLogs()
    {
        decltype(g_zoomLogEvents) events{};
        AcquireSRWLockExclusive(&g_zoomLogLock);
        const size_t count = g_zoomLogEventCount;
        std::copy_n(g_zoomLogEvents.begin(), count, events.begin());
        g_zoomLogEventCount = 0;
        ReleaseSRWLockExclusive(&g_zoomLogLock);
        for (size_t i = 0; i < count; ++i) WriteZoomStatus(events[i]);
    }

    struct RestoreDelay
    {
        ULONGLONG startedAt = GetTickCount64();
        bool reported = false;

        void Report(const char* event)
        {
            // Waiting briefly for render/input callbacks to drain is normal.
            if (reported || (!g_verboseDiagnostics && GetTickCount64() - startedAt < 5'000)) return;
            LogZoomStatus(event, true);
            FlushZoomStatusLogs();
            reported = true;
        }
    };

    void UpdateZoomDiagnostics()
    {
        // A failed CAS can leave transitionActive set while animation is
        // blocked. Its restoration diagnostics must still be submitted.
        if (!g_zoom.transitionActive || g_zoomRestorePending) FlushZoomStatusLogs();
    }

    void LogNametagStatus(const char* event, bool error = false)
    {
        if (g_nametagLogPath.empty() || (!error && !g_verboseDiagnostics)) return;
        char line[512]{};
        const int length = sprintf_s(line,
            "pid=%lu event=%s status=%s ready=%ld enabled=%ld own_checks=%lld rear=%lld front=%lld depth=%lld show_when_hud_hidden=%ld hud_overrides=%lld names_mask_overrides=%lld name_refreshes=%lld\r\n",
            GetCurrentProcessId(), event, nametag::status,
            InterlockedCompareExchange(&nametag::readiness, 0, 0),
            InterlockedCompareExchange(&nametag::enabled, 0, 0),
            InterlockedCompareExchange64(&nametag::ownChecks, 0, 0),
            InterlockedCompareExchange64(&nametag::shownRear, 0, 0),
            InterlockedCompareExchange64(&nametag::shownFront, 0, 0),
            InterlockedCompareExchange64(&nametag::depthSelections, 0, 0),
            InterlockedCompareExchange(&nametag::showWhenHudHidden, 0, 0),
            InterlockedCompareExchange64(&nametag::hudOverrides, 0, 0),
            InterlockedCompareExchange64(&nametag::namesMaskOverrides, 0, 0),
            InterlockedCompareExchange64(&nametag::nameRefreshes, 0, 0));
        if (length > 0) g_diagnosticWriter.Submit(g_nametagLogPath.c_str(), line, static_cast<size_t>(length));
    }

    // Atomic value comparison prevents overwriting a setting changed between
    // verification and the write. SEH handles an allocation disappearing then.
    bool CompareExchangeFloat(uintptr_t address, float expected, float replacement)
    {
        LONG expectedBits = 0, replacementBits = 0;
        std::memcpy(&expectedBits, &expected, sizeof(expected));
        std::memcpy(&replacementBits, &replacement, sizeof(replacement));
        __try
        {
            return InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(address), replacementBits, expectedBits) == expectedBits;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool SameFloatBits(float left, float right)
    {
        uint32_t leftBits = 0, rightBits = 0;
        std::memcpy(&leftBits, &left, sizeof(leftBits));
        std::memcpy(&rightBits, &right, sizeof(rightBits));
        return leftBits == rightBits;
    }

    FovRestoreResult CompleteZoomRestore(FovRestoreResult fovResult)
    {
        g_zoom.active = false;
        g_zoomRestorePending = false;
        g_zoom.transitionActive = false;
        g_zoom.restoring = false;
        if (fovResult == FovRestoreResult::ValueChanged)
            return FovRestoreResult::ValueChanged;

        LogZoomStatus("restored");
        return FovRestoreResult::Restored;
    }

    FovRestoreResult FailZoomRestore()
    {
        // A failed checked write cannot resume interpolation. Leave the last
        // owned sample intact for retry, including shutdown without a window.
        g_captureZoomWheel.store(false);
        g_zoom.transitionActive = false;
        g_zoomRestorePending = true;
        return FovRestoreResult::Failed;
    }

    bool ParseUnsignedValue(const std::wstring& text, uintptr_t& value)
    {
        if (text.empty() || text[0] < L'0' || text[0] > L'9')
        {
            return false;
        }

        errno = 0;
        wchar_t* end = nullptr;
        const unsigned long long parsed = std::wcstoull(text.c_str(), &end, 0);
        if (errno == ERANGE || end == text.c_str() || *end != L'\0' ||
            parsed > (std::numeric_limits<uintptr_t>::max)())
        {
            return false;
        }

        value = static_cast<uintptr_t>(parsed);
        return true;
    }

    bool ReadConfigValue(const wchar_t* key, std::wstring& value, const std::wstring& configPath)
    {
        wchar_t buffer[1024]{};
        const DWORD length = GetPrivateProfileStringW(
            L"PointerChain", key, L"", buffer, static_cast<DWORD>(std::size(buffer)), configPath.c_str());
        if (length == 0 || length >= std::size(buffer) - 1)
        {
            return false;
        }

        value.assign(buffer, length);
        return true;
    }

    bool ReadToolkitConfigValue(const wchar_t* section, const wchar_t* key, std::wstring& value, const std::wstring& configPath)
    {
        wchar_t buffer[128]{};
        const DWORD length = GetPrivateProfileStringW(
            section, key, L"", buffer, static_cast<DWORD>(std::size(buffer)), configPath.c_str());
        if (length == 0 || length >= std::size(buffer) - 1) return false;
        value.assign(buffer, length);
        return true;
    }

    bool ParseVirtualKey(std::wstring value, int& key)
    {
        value = TrimWhitespace(value);
        for (wchar_t& character : value) character = static_cast<wchar_t>(std::towupper(character));
        if (value.size() >= 2 && value[0] == L'F')
        {
            wchar_t* end = nullptr;
            const long number = std::wcstol(value.c_str() + 1, &end, 10);
            if (end != value.c_str() + 1 && *end == L'\0' && number >= 1 && number <= 24)
            {
                key = VK_F1 + static_cast<int>(number) - 1;
                return true;
            }
        }
        if (value.size() == 1 && ((value[0] >= L'A' && value[0] <= L'Z') ||
            (value[0] >= L'0' && value[0] <= L'9')))
        {
            key = static_cast<int>(value[0]);
            return true;
        }
        if (value == L"SPACE") key = VK_SPACE;
        else if (value == L"TAB") key = VK_TAB;
        else if (value == L"INSERT") key = VK_INSERT;
        else if (value == L"HOME") key = VK_HOME;
        else if (value == L"END") key = VK_END;
        else if (value == L"PAGEUP") key = VK_PRIOR;
        else if (value == L"PAGEDOWN") key = VK_NEXT;
        else if (value == L"DELETE") key = VK_DELETE;
        else if (value == L"BACKSPACE") key = VK_BACK;
        else return false;
        return true;
    }

    void LogAlwaysDayStatus(const char* event, bool error = false)
    {
        if (g_alwaysDayLogPath.empty() || (!error && !g_verboseDiagnostics)) return;
        for (size_t i = 0; i < alwaysday::kCallerCount; ++i)
        {
            char line[256]{};
            const int length = sprintf_s(line,
                "pid=%lu event=%s status=%s ready=%ld enabled=%ld profile=5 source=%s return_rva=0x%llX noon_overrides=%lld\r\n",
                GetCurrentProcessId(), event, alwaysday::status,
                InterlockedCompareExchange(&alwaysday::readiness, 0, 0),
                InterlockedCompareExchange(&alwaysday::enabled, 0, 0),
                alwaysday::kRenderCallers[i].returnRva == alwaysday::kBrightnessReturnRva ? "render-brightness" :
                alwaysday::kRenderCallers[i].returnRva == alwaysday::kSunriseReturnRva ? "sunrise-colour" :
                alwaysday::kRenderCallers[i].returnRva == alwaysday::kSkyColourReturnRva ? "sky-colour" : "render-time",
                static_cast<unsigned long long>(alwaysday::kRenderCallers[i].returnRva), alwaysday::OverrideCount(i));
            if (length > 0) g_diagnosticWriter.Submit(g_alwaysDayLogPath.c_str(), line, static_cast<size_t>(length));
        }
        char line[256]{};
        const int length = sprintf_s(line,
            "pid=%lu event=%s status=%s profile=5 stars_overrides=%lld cloud_overrides=%lld celestial_overrides=%lld\r\n",
            GetCurrentProcessId(), event, alwaysday::status,
            alwaysday::StarsOverrideCount(), alwaysday::CloudOverrideCount(), alwaysday::CelestialOverrideCount());
        if (length > 0) g_diagnosticWriter.Submit(g_alwaysDayLogPath.c_str(), line, static_cast<size_t>(length));
    }

    void LogFullBrightStatus(const char* event, bool error = false)
    {
        if (g_fullBrightLogPath.empty() || (!error && !g_verboseDiagnostics)) return;
        char line[256]{};
        const int length = sprintf_s(line,
            "pid=%lu event=%s status=%s ready=%ld enabled=%ld profile=1 source=light-image brightness_overrides=%lld\r\n",
            GetCurrentProcessId(), event, fullbright::status,
            InterlockedCompareExchange(&fullbright::readiness, 0, 0),
            InterlockedCompareExchange(&fullbright::enabled, 0, 0), fullbright::OverrideCount());
        if (length > 0) g_diagnosticWriter.Submit(g_fullBrightLogPath.c_str(), line, static_cast<size_t>(length));
    }

    bool DistinctShortcuts(const ZoomConfig& config)
    {
        const int keys[] = {config.zoomKey, config.nametagKey, config.alwaysDayKey,
            config.fullBrightKey, config.menuKey, config.exitKey, config.sneakKey, config.tabList.key};
        for (size_t i = 0; i < std::size(keys); ++i)
            for (size_t j = i + 1; j < std::size(keys); ++j)
                if (keys[i] == keys[j]) return false;
        return true;
    }

    autoreq::Settings ReadAutoReqSettings(const std::wstring& path, const std::wstring& decoded)
    {
        const auto read = [&](const wchar_t* key, const std::wstring& fallback)
        {
            constexpr DWORD capacity = 128;
            std::wstring value;
            if (!decoded.empty())
            {
                if (!ReadDecodedConfigValue(decoded, L"AutoReq", key, value)) return fallback;
                // The Windows profile reader already removes one matching pair.
                if (value.size() >= 2 && value.front() == value.back() &&
                    (value.front() == L'"' || value.front() == L'\''))
                    value = value.substr(1, value.size() - 2);
            }
            else
            {
                wchar_t buffer[capacity]{};
                const DWORD size = GetPrivateProfileStringW(L"AutoReq", key, fallback.c_str(), buffer,
                    capacity, path.c_str());
                value.assign(buffer, size);
            }
            // Reject possible truncation before trimming whitespace inside quotes.
            return value.size() >= capacity - 1 ? std::wstring{} : TrimWhitespace(value);
        };
        autoreq::Settings settings;
        const auto logging = read(L"DetailedLogging", L"false");
        settings.detailedLogging = logging.size() == 4 && _wcsicmp(logging.c_str(), L"true") == 0;
        settings.invalidDelay = true;
        const auto delay = read(L"RequeueDelaySeconds", std::to_wstring(settings.delaySeconds));
        if (delay.empty() || delay.size() > 2 || delay.find_first_not_of(L"0123456789") != std::wstring::npos)
            return settings;
        const auto seconds = std::wcstoul(delay.c_str(), nullptr, 10);
        if (seconds > autoreq::kMaxDelaySeconds) return settings;
        settings.invalidDelay = false;
        settings.delaySeconds = seconds;
        const auto enabled = read(L"Enabled", L"false");
        settings.enabled = enabled.size() == 4 && _wcsicmp(enabled.c_str(), L"true") == 0;
        return settings;
    }

    bool ReadZoomConfig(const std::wstring& configPath, ZoomConfig& config)
    {
        std::wstring decoded;
        if (!ReadUtf8BomConfig(configPath, decoded)) return false;
        const auto readValue = [&](const wchar_t* section, const wchar_t* key, std::wstring& value)
        {
            if (!decoded.empty()) return ReadDecodedConfigValue(decoded, section, key, value);
            return ReadToolkitConfigValue(section, key, value, configPath);
        };
        ZoomConfig loaded;
        std::wstring value;
        const auto parseFloat = [](const std::wstring& value, float minimum, float maximum, float& target)
        {
            const auto text = TrimWhitespace(value);
            wchar_t* end = nullptr;
            const float parsed = std::wcstof(text.c_str(), &end);
            if (end == text.c_str() || *end != L'\0' || !std::isfinite(parsed) ||
                parsed < minimum || parsed > maximum) return false;
            target = parsed;
            return true;
        };
        // Preserve other settings in older INIs containing reachable option
        // values that lie beyond the camera's useful projection range.
        const auto readPreset = [&](float& target)
        {
            if (!parseFloat(value, .5f, 140.f, target)) return false;
            target = std::clamp(target, kZoomMinimumFov, kZoomMaximumFov);
            return true;
        };
        if (readValue(L"Zoom", L"Fov", value))
        {
            if (!readPreset(loaded.firstPersonFov)) return false;
            loaded.thirdPersonFov = loaded.firstPersonFov;
        }
        const auto readZoomFloat = [&](const wchar_t* key, float minimum, float maximum, float& target)
        {
            return !readValue(L"Zoom", key, value) || parseFloat(value, minimum, maximum, target);
        };
        if ((readValue(L"Zoom", L"FirstPersonFov", value) && !readPreset(loaded.firstPersonFov)) ||
            (readValue(L"Zoom", L"ThirdPersonFov", value) && !readPreset(loaded.thirdPersonFov)) ||
            !readZoomFloat(L"MinimumFov", kZoomMinimumFov, kZoomMaximumFov, loaded.minimumFov) ||
            !readZoomFloat(L"EaseOutStrength", 1, 10, loaded.easeOutStrength) ||
            loaded.easeOutStrength != std::trunc(loaded.easeOutStrength) ||
            !readZoomFloat(L"CameraSmoothingStrength", 1.0f, 10.0f, loaded.cameraSmoothingStrength)) return false;
        // Distinct keys disambiguate signed values from old positive percentages.
        // Each control can migrate independently, without rewriting the user's INI.
        const auto sensitivity = [&](const wchar_t* key, const wchar_t* legacy, float& target)
        {
            if (readValue(L"Zoom", key, value)) return parseFloat(value, -50, 50, target);
            if (!readValue(L"Zoom", legacy, value)) return true;
            if (!parseFloat(value, 0, 100, target)) return false;
            target -= 50;
            return true;
        };
        // The old midpoint capped the implicit deep value. Keep that fallback
        // independent of subsequent edits to either signed setting.
        if (readValue(L"Zoom", L"SensitivityAtFov45", value) || readValue(L"Zoom", L"SensitivityAtFov25", value))
        {
            float percent;
            if (parseFloat(value, 0, 100, percent))
            {
                loaded.sensitivityAtFov30 = percent - 50;
                loaded.sensitivityAtFov1 = (std::min)(loaded.sensitivityAtFov1, loaded.sensitivityAtFov30);
            }
            else if (!readValue(L"Zoom", L"SensitivityOffsetAtFov30", value)) return false;
        }
        if (!readZoomFloat(L"SensitivityOffsetAtFov30", -50, 50, loaded.sensitivityAtFov30) ||
            !sensitivity(L"SensitivityOffsetAtFov1", L"SensitivityAtFov1", loaded.sensitivityAtFov1)) return false;
        const auto readDuration = [&](const wchar_t* key, const wchar_t* legacy, ULONGLONG& target)
        {
            const bool current = readValue(L"Zoom", key, value);
            if (!current && !readValue(L"Zoom", legacy, value)) return true;
            value = TrimWhitespace(value);
            wchar_t* end = nullptr;
            errno = 0;
            const long parsed = std::wcstol(value.c_str(), &end, 10);
            if (errno == ERANGE || end == value.c_str() || *end != L'\0' ||
                (current ? parsed < 0 || parsed > 500 : parsed < 1 || parsed > 10'000))
                return false;
            target = (std::min)(parsed, 500L);
            return true;
        };
        if (!readDuration(L"ZoomInDurationMs", L"TransitionDurationMs", loaded.transitionDurationMs) ||
            !readDuration(L"ZoomOutDurationMs", L"ZoomOutDurationAtFov1Ms", loaded.zoomOutDurationMs)) return false;
        const auto readKey = [&readValue](const wchar_t* name, int& target)
        {
            std::wstring keyName;
            return !readValue(L"Shortcuts", name, keyName) || ParseVirtualKey(keyName, target);
        };
        const auto readBoolean = [&](const wchar_t* section, const wchar_t* key, bool& target)
        {
            if (!readValue(section, key, value)) return true;
            value = TrimWhitespace(value);
            if (_wcsicmp(value.c_str(), L"true") == 0) target = true;
            else if (_wcsicmp(value.c_str(), L"false") == 0) target = false;
            else return false;
            return true;
        };
        if (!readBoolean(L"ToggleSneak", L"UseCustomKey", loaded.useCustomKey) ||
            !readBoolean(L"Zoom", L"EaseOut", loaded.easeOut) ||
            !readBoolean(L"Zoom", L"ShowCurrentFov", loaded.showCurrentFov) ||
            !readBoolean(L"Zoom", L"ZoomInAnimationEnabled", loaded.zoomInEnabled) ||
            !readBoolean(L"Zoom", L"ZoomOutAnimationEnabled", loaded.zoomOutEnabled) ||
            !readBoolean(L"Zoom", L"CameraSmoothingEnabled", loaded.cameraSmoothingEnabled) ||
            !readBoolean(L"nametag", L"show_when_hud_hidden", loaded.showNametagWhenHudHidden)) return false;
        auto& tab = loaded.tabList;
        const auto readTabNumber = [&](const wchar_t* key, int minimum, int maximum, int& target)
        {
            if (!readValue(L"TabList", key, value)) return true;
            float number = 0;
            if (!parseFloat(value, float(minimum), float(maximum), number) || number != std::trunc(number)) return false;
            target = int(number);
            return true;
        };
        if (!readBoolean(L"TabList", L"Enabled", tab.enabled) || !readBoolean(L"TabList", L"ShowAvatars", tab.avatars) ||
            !readBoolean(L"TabList", L"ShowTitle", tab.title) || !readBoolean(L"TabList", L"ShowCount", tab.count) ||
            !readTabNumber(L"Scale", 50, 200, tab.scale) || !readTabNumber(L"X", 0, 100, tab.x) ||
            !readTabNumber(L"Y", 0, 100, tab.y) || !readTabNumber(L"Opacity", 0, 100, tab.opacity) ||
            !readTabNumber(L"BlurStrength", 0, kMaxBlur, tab.blur) ||
            !readTabNumber(L"TextSize", 12, 48, tab.text) || !readTabNumber(L"AvatarSize", 12, 64, tab.avatar) ||
            !readTabNumber(L"RowsPerColumn", 1, 8, tab.rows)) return false;
        loaded.autoReq = ReadAutoReqSettings(configPath, decoded);
        if (readValue(L"Compatibility", L"AllowUnsupportedGameVersion", value))
        {
            value = TrimWhitespace(value);
            if (_wcsicmp(value.c_str(), L"true") == 0) loaded.allowUnsupportedGameVersion = true;
            else loaded.allowUnsupportedGameVersion = false;
        }
        if (!readKey(L"Zoom", loaded.zoomKey) || !readKey(L"Nametag", loaded.nametagKey) ||
            !readKey(L"AlwaysDay", loaded.alwaysDayKey) || !readKey(L"FullBright", loaded.fullBrightKey) ||
            !readKey(L"ClientMenu", loaded.menuKey) || !readKey(L"SafeDetach", loaded.exitKey)) return false;
        // A missing menu key must not steal an explicitly saved shortcut.
        if (!readValue(L"Shortcuts", L"ClientMenu", value))
        {
            int sneak = 0, roster = 0;
            if (!readKey(L"ToggleSneak", sneak) || !readKey(L"TabList", roster)) return false;
            const auto used = [&](int key) {
                return key == loaded.zoomKey || key == loaded.nametagKey || key == loaded.alwaysDayKey ||
                    key == loaded.fullBrightKey || key == loaded.exitKey || key == sneak || key == roster;
            };
            if (used('2')) loaded.menuKey = used('6') ? 'K' : '6';
        }
        tab.key = 0; // Choose the new implicit default after all legacy keys.
        if (readValue(L"Shortcuts", L"ToggleSneak", value))
        {
            if (!ParseVirtualKey(value, loaded.sneakKey)) return false;
        }
        else
        {
            // Reserve a free default without invalidating older shortcut sets.
            for (const int candidate : {'V', 'B', 'N', 'M', 'J', 'H', 'G'})
            {
                loaded.sneakKey = candidate;
                if (DistinctShortcuts(loaded)) break;
            }
        }
        if (readValue(L"Shortcuts", L"TabList", value))
        {
            if (!ParseVirtualKey(value, tab.key)) return false;
        }
        else
        {
            for (const int candidate : {int('Y'), VK_TAB, VK_F4, VK_F5, VK_F9, VK_F11, VK_F12, VK_F13, VK_F14})
            {
                tab.key = candidate;
                if (DistinctShortcuts(loaded)) break;
            }
        }
        if (!DistinctShortcuts(loaded)) return false;
        config = loaded;
        return true;
    }

    bool LoadZoomConfigFromPath(const std::wstring& configPath)
    {
        if (!ReadZoomConfig(configPath, g_zoomConfig)) return false;
        g_liveZoomKey.store(g_zoomConfig.zoomKey);
        g_liveDetachKey.store(g_zoomConfig.exitKey);
        g_liveSmoothingStrength.store(g_zoomConfig.cameraSmoothingEnabled ? g_zoomConfig.cameraSmoothingStrength : 0);
        return true;
    }

    bool LoadZoomConfig()
    {
        wchar_t modulePath[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(g_module, modulePath, static_cast<DWORD>(std::size(modulePath)));
        if (length == 0 || length >= std::size(modulePath)) return false;
        std::wstring configPath(modulePath, length);
        const size_t separator = configPath.find_last_of(L"\\/");
        if (separator == std::wstring::npos) return false;
        configPath.resize(separator + 1);
        configPath += L"bedrock-toolkit.ini";
        g_toolkitConfigPath = configPath;
        return LoadZoomConfigFromPath(configPath);
    }

    void ConfigureDiagnostics()
    {
        std::wstring decoded, value;
        const auto& path = g_toolkitConfigPath;
        const bool found = ReadUtf8BomConfig(path, decoded) && (decoded.empty()
            ? ReadToolkitConfigValue(L"Diagnostics", L"Enabled", value, path)
            : ReadDecodedConfigValue(decoded, L"Diagnostics", L"Enabled", value));
        g_verboseDiagnostics = found && _wcsicmp(TrimWhitespace(value).c_str(), L"true") == 0;
        g_reportedZoomErrors.clear();

        const auto separator = path.find_last_of(L"\\/");
        if (separator == std::wstring::npos) return;
        const auto folder = path.substr(0, separator + 1) + L"logs\\";
        const auto suffix = L"-status-" + std::to_wstring(GetCurrentProcessId()) + L".log";
        g_autoReqLogPath = folder + L"auto-req" + suffix;
        g_statusLogPath = folder + L"zoom" + suffix;
        g_nametagLogPath = folder + L"nametag" + suffix;
        g_alwaysDayLogPath = folder + L"always-day" + suffix;
        g_fullBrightLogPath = folder + L"full-bright" + suffix;
    }

    bool LoadFovPointerConfig()
    {
        wchar_t modulePath[MAX_PATH]{};
        const DWORD modulePathLength = GetModuleFileNameW(g_module, modulePath, static_cast<DWORD>(std::size(modulePath)));
        if (modulePathLength == 0 || modulePathLength >= std::size(modulePath))
        {
            return false;
        }

        std::wstring configPath(modulePath, modulePathLength);
        const size_t separator = configPath.find_last_of(L"\\/");
        if (separator == std::wstring::npos)
        {
            return false;
        }
        configPath.resize(separator + 1);
        configPath += L"zoom-pointer.ini";

        std::wstring packageFullName;
        std::wstring moduleName;
        std::wstring moduleRvaText;
        std::wstring offsetsText;
        std::wstring targetOffsetText;
        if (!ReadConfigValue(L"PackageFullName", packageFullName, configPath) ||
            !ReadConfigValue(L"ModuleName", moduleName, configPath) ||
            !ReadConfigValue(L"ModuleRva", moduleRvaText, configPath) ||
            !ReadConfigValue(L"PointerOffsets", offsetsText, configPath) ||
            !ReadConfigValue(L"TargetOffset", targetOffsetText, configPath))
        {
            return false;
        }
        if (moduleName != kExpectedGameModuleName)
        {
            return false;
        }

        uintptr_t moduleRva = 0;
        if (!ParseUnsignedValue(TrimWhitespace(moduleRvaText), moduleRva) || moduleRva == 0)
        {
            return false;
        }

        uintptr_t targetOffset = 0;
        if (!ParseUnsignedValue(TrimWhitespace(targetOffsetText), targetOffset) || targetOffset > 0x1000)
        {
            return false;
        }

        std::vector<uintptr_t> offsets;
        size_t tokenStart = 0;
        while (tokenStart <= offsetsText.size())
        {
            const size_t comma = offsetsText.find(L',', tokenStart);
            const size_t tokenEnd = comma == std::wstring::npos ? offsetsText.size() : comma;
            const std::wstring token = TrimWhitespace(offsetsText.substr(tokenStart, tokenEnd - tokenStart));
            uintptr_t offset = 0;
            if (!ParseUnsignedValue(token, offset) || offset > 0x1000000 || offsets.size() >= 8)
            {
                return false;
            }
            offsets.push_back(offset);

            if (comma == std::wstring::npos)
            {
                break;
            }
            tokenStart = comma + 1;
        }

        if (offsets.empty())
        {
            return false;
        }

        g_fovPointerConfig.packageFullName = std::move(packageFullName);
        g_fovPointerConfig.moduleName = std::move(moduleName);
        g_fovPointerConfig.moduleRva = moduleRva;
        g_fovPointerConfig.offsets = std::move(offsets);
        g_fovPointerConfig.targetOffset = targetOffset;
        g_fovPointerConfig.valid = true;
        return true;
    }

    bool ReadCurrentPackageFullName(std::wstring& packageFullName)
    {
        UINT32 bufferLength = 0;
        const LONG firstResult = GetPackageFullName(GetCurrentProcess(), &bufferLength, nullptr);
        if (firstResult != ERROR_INSUFFICIENT_BUFFER || bufferLength == 0)
        {
            return false;
        }

        std::vector<wchar_t> buffer(bufferLength);
        const LONG result = GetPackageFullName(GetCurrentProcess(), &bufferLength, buffer.data());
        if (result != ERROR_SUCCESS)
        {
            return false;
        }

        packageFullName.assign(buffer.data());
        return true;
    }

    bool ReadPointer(uintptr_t address, uintptr_t& value)
    {
        MEMORY_BASIC_INFORMATION memory{};
        if (VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof(memory)) == 0 ||
            memory.State != MEM_COMMIT || (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
        {
            return false;
        }

        const DWORD protection = memory.Protect & 0xFF;
        const bool readable = protection == PAGE_READONLY || protection == PAGE_READWRITE ||
            protection == PAGE_WRITECOPY || protection == PAGE_EXECUTE_READ ||
            protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY;
        const uintptr_t regionBase = reinterpret_cast<uintptr_t>(memory.BaseAddress);
        if (!readable || address < regionBase || address - regionBase > memory.RegionSize ||
            memory.RegionSize - (address - regionBase) < sizeof(value))
        {
            return false;
        }

        SIZE_T bytesRead = 0;
        return ReadProcessMemory(
            GetCurrentProcess(), reinterpret_cast<const void*>(address), &value, sizeof(value), &bytesRead) != FALSE &&
            bytesRead == sizeof(value);
    }

    enum class BuildStartupMode
    {
        Rejected,
        Supported,
        Diagnostic
    };

    struct BuildIdentity
    {
        std::wstring packageFullName;
        bool gameModulePresent = false;
        bool peHeadersValid = false;
        WORD machine = IMAGE_FILE_MACHINE_UNKNOWN;
        WORD optionalMagic = 0;
        DWORD timestamp = 0;
        DWORD imageSize = 0;
    };

    BuildStartupMode EvaluateBuildStartup(const BuildIdentity& identity, bool allowUnsupportedGameVersion)
    {
        constexpr wchar_t packagePrefix[] = L"Microsoft.MinecraftUWP_";
        constexpr wchar_t packageFamilySuffix[] = L"_x64__8wekyb3d8bbwe";
        const size_t prefixLength = std::size(packagePrefix) - 1;
        const size_t suffixLength = std::size(packageFamilySuffix) - 1;
        const bool expectedPackageFamily =
            identity.packageFullName.rfind(packagePrefix, 0) == 0 &&
            identity.packageFullName.size() > prefixLength + suffixLength &&
            identity.packageFullName.compare(identity.packageFullName.size() - suffixLength,
                suffixLength, packageFamilySuffix) == 0;
        if (!expectedPackageFamily || !identity.gameModulePresent || !identity.peHeadersValid ||
            identity.machine != IMAGE_FILE_MACHINE_AMD64 ||
            identity.optionalMagic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
            return BuildStartupMode::Rejected;

        const bool expectedPackageVersion = identity.packageFullName == fov::kPackage;
        const bool expectedPeIdentity = identity.timestamp == fov::kImageTimestamp &&
            identity.imageSize == fov::kImageSize;
        if (!allowUnsupportedGameVersion && (!expectedPackageVersion || !expectedPeIdentity))
            return BuildStartupMode::Rejected;
        return expectedPeIdentity ? BuildStartupMode::Supported : BuildStartupMode::Diagnostic;
    }

    bool AllowsBuildFeatureInitialization(BuildStartupMode mode)
    {
        return mode == BuildStartupMode::Supported;
    }

    bool InitializeFovBuild()
    {
        g_autoReqExactBuild = false;
        std::wstring package;
        if (!ReadCurrentPackageFullName(package)) return false;
        const HMODULE module = GetModuleHandleW(kExpectedGameModuleName);
        if (module == nullptr) return false;
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 4096) return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(reinterpret_cast<uintptr_t>(module) + dos->e_lfanew);
        const BuildIdentity identity{package, true, nt->Signature == IMAGE_NT_SIGNATURE,
            nt->FileHeader.Machine, nt->OptionalHeader.Magic,
            nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage};
        const BuildStartupMode startupMode =
            EvaluateBuildStartup(identity, g_zoomConfig.allowUnsupportedGameVersion);
        if (startupMode == BuildStartupMode::Rejected) return false;
        g_gameModuleBase = reinterpret_cast<uintptr_t>(module);
        g_tabListReady = false;
        g_supportedBuild = false;
        if (startupMode == BuildStartupMode::Diagnostic)
        {
            // The opt-in permits module startup only. Feature initializers still reject unverified profiles.
            g_versionMismatchBypassed = true;
            InterlockedExchange(&g_zoomReadiness, 3);
            return true;
        }
        for (const uintptr_t rva : {fov::kOptionsVtableRva, fov::kValueVtableRva})
        {
            uintptr_t method = 0;
            MEMORY_BASIC_INFORMATION memory{};
            if (!ReadPointer(g_gameModuleBase + rva, method) ||
                VirtualQuery(reinterpret_cast<const void*>(method), &memory, sizeof(memory)) == 0 ||
                memory.Type != MEM_IMAGE || memory.AllocationBase != module ||
                (memory.Protect & 0xFF) != PAGE_EXECUTE_READ) return false;
        }
        // Verify both consumers and their exact GameInput call sites before
        // installing any hooks. These are local mouse-input paths only.
        const auto matchesCode = [module](uintptr_t rva, const auto& expected)
        {
            const uintptr_t address = reinterpret_cast<uintptr_t>(module) + rva;
            MEMORY_BASIC_INFORMATION memory{};
            unsigned char actual[32]{};
            SIZE_T read = 0;
            return sizeof(expected) <= sizeof(actual) &&
                VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof(memory)) != 0 &&
                memory.Type == MEM_IMAGE && memory.AllocationBase == module &&
                (memory.Protect & 0xFF) == PAGE_EXECUTE_READ &&
                ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                    actual, sizeof(expected), &read) && read == sizeof(expected) &&
                std::memcmp(actual, expected, sizeof(expected)) == 0;
        };
        constexpr unsigned char wheelCall[] = {0xE8, 0x0D, 0x71, 0x26, 0x00};
        constexpr unsigned char eventCall[] = {0xE8, 0x5C, 0x49, 0x66, 0x00};
        constexpr unsigned char wheelDelta[] = {
            0x8B, 0x9D, 0x20, 0x01, 0x00, 0x00, 0x48, 0x8B, 0x85, 0xE8, 0x00, 0x00, 0x00, 0x2B, 0x58, 0x40,
            0x66, 0x85, 0xDB,
        };
        // The native event now takes a 32-bit field before its final flag.
        constexpr unsigned char eventDataLoad[] = {0x44, 0x8B, 0xB4, 0x24, 0xC8, 0x00, 0x00, 0x00};
        constexpr unsigned char eventFlagLoad[] = {0x0F, 0xB6, 0x84, 0x24, 0xD0, 0x00, 0x00, 0x00};
        if (!matchesCode(0xF4A64B, eventDataLoad) || !matchesCode(0xF4A66E, eventFlagLoad) ||
            !matchesCode(0xB4CDA0, kNativeMouseEntries[0]) || !matchesCode(0xF4A630, kNativeMouseEntries[1]) ||
            !matchesCode(0x8E5C8E, wheelCall) || !matchesCode(0x8E5CCF, eventCall) ||
            !matchesCode(0x8E5C11, wheelDelta)) return false;
        if (!screens::Initialize(g_gameModuleBase, true))
        {
            LogZoomStatus("screen-profile-rejected", true);
            return false;
        }
        g_supportedBuild = true;
        g_autoReqExactBuild = EvaluateBuildStartup(identity, false) == BuildStartupMode::Supported;
        g_tabListReady = g_autoReqExactBuild && tablist::profile::Matches(g_gameModuleBase);
        return true;
    }

    enum class FovResolveResult
    {
        Resolved,
        ConfigUnavailable,
        VersionMismatch,
        ModuleUnavailable,
        InvalidChain,
        PatternMismatch
    };

    FovResolveResult ResolveFovTarget(fov::Target& target)
    {
        if (!g_fovPointerConfig.valid)
        {
            return FovResolveResult::ConfigUnavailable;
        }

        std::wstring currentPackage;
        if (!ReadCurrentPackageFullName(currentPackage) || currentPackage != g_fovPointerConfig.packageFullName)
        {
            return FovResolveResult::VersionMismatch;
        }

        HMODULE gameModule = GetModuleHandleW(g_fovPointerConfig.moduleName.c_str());
        if (gameModule == nullptr)
        {
            return FovResolveResult::ModuleUnavailable;
        }

        const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(gameModule);
        const auto* dosHeader = reinterpret_cast<const IMAGE_DOS_HEADER*>(gameModule);
        if (dosHeader->e_magic != IMAGE_DOS_SIGNATURE || dosHeader->e_lfanew <= 0)
        {
            return FovResolveResult::InvalidChain;
        }

        const auto* ntHeaders = reinterpret_cast<const IMAGE_NT_HEADERS64*>(moduleBase + dosHeader->e_lfanew);
        if (ntHeaders->Signature != IMAGE_NT_SIGNATURE || ntHeaders->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
            g_fovPointerConfig.moduleRva > ntHeaders->OptionalHeader.SizeOfImage ||
            ntHeaders->OptionalHeader.SizeOfImage - g_fovPointerConfig.moduleRva < sizeof(uintptr_t))
        {
            return FovResolveResult::InvalidChain;
        }

        uintptr_t cursor = moduleBase + g_fovPointerConfig.moduleRva;
        MEMORY_BASIC_INFORMATION rootMemory{};
        if (VirtualQuery(reinterpret_cast<const void*>(cursor), &rootMemory, sizeof(rootMemory)) == 0 ||
            rootMemory.State != MEM_COMMIT || rootMemory.Type != MEM_IMAGE || rootMemory.AllocationBase != gameModule)
        {
            return FovResolveResult::InvalidChain;
        }

        uintptr_t finalParent = 0;
        for (const uintptr_t offset : g_fovPointerConfig.offsets)
        {
            if (cursor > (std::numeric_limits<uintptr_t>::max)() - offset)
            {
                return FovResolveResult::InvalidChain;
            }

            uintptr_t next = 0;
            if (!ReadPointer(cursor + offset, next) || next == 0 || (next & (alignof(uintptr_t) - 1)) != 0)
            {
                return FovResolveResult::InvalidChain;
            }
            finalParent = cursor;
            cursor = next;
        }

        if (cursor > (std::numeric_limits<uintptr_t>::max)() - g_fovPointerConfig.targetOffset)
        {
            return FovResolveResult::InvalidChain;
        }

        float values[5]{};
        if (g_fovPointerConfig.offsets.back() != fov::kFovOptionOffset ||
            g_fovPointerConfig.targetOffset != fov::kPatternOffset ||
            !ReadVerifiedTarget(finalParent, target, values) ||
            target.pattern != cursor + g_fovPointerConfig.targetOffset)
        {
            return FovResolveResult::PatternMismatch;
        }

        return FovResolveResult::Resolved;
    }

    FovRestoreResult RestoreZoom()
    {
        g_captureZoomWheel.store(false);
        if (!g_zoom.active)
        {
            g_zoomRestorePending = false;
            g_zoom.transitionActive = false;
            g_zoom.restoring = false;
            return FovRestoreResult::NotActive;
        }

        float values[5]{};
        if (!ReadFovPattern(g_zoom.target.pattern, values))
        {
            return FailZoomRestore();
        }

        fov::Target current;
        if (!ReadVerifiedTarget(g_zoom.target.options, current, values) || !fov::SameTarget(current, g_zoom.target))
        {
            return CompleteZoomRestore(FovRestoreResult::ValueChanged);
        }

        const uintptr_t minimumAddress = g_zoom.target.pattern;
        const uintptr_t valueAddress = minimumAddress + 2 * sizeof(float);
        const bool valueIsZoomed = std::fabs(values[2] - g_zoom.displayedValue) < kFovMatchTolerance;
        const bool valueIsOriginal = std::fabs(values[2] - g_zoom.originalValue) < kFovMatchTolerance;
        if (valueIsZoomed)
        {
            if (!CompareExchangeFloat(valueAddress, g_zoom.displayedValue, g_zoom.originalValue))
            {
                return FailZoomRestore();
            }
        }
        // A foreign FOV value stays intact while the minimum we still own is restored.
        if (SameFloatBits(values[0], kZoomMinimumFov) &&
            !CompareExchangeFloat(minimumAddress, kZoomMinimumFov, g_zoom.originalMinimumValue))
        {
            return FailZoomRestore();
        }
        if (!valueIsZoomed && !valueIsOriginal)
            return CompleteZoomRestore(FovRestoreResult::ValueChanged);

        float verify[5]{};
        if (ReadVerifiedTarget(g_zoom.target.options, current, verify) && fov::SameTarget(current, g_zoom.target) &&
            std::fabs(verify[0] - g_zoom.originalMinimumValue) < kFovMatchTolerance &&
            std::fabs(verify[1] - g_zoom.originalMaximumValue) < kFovMatchTolerance &&
            std::fabs(verify[2] - g_zoom.originalValue) < kFovMatchTolerance)
        {
            return CompleteZoomRestore(FovRestoreResult::Restored);
        }

        return FailZoomRestore();
    }

    bool StartFovScan();

    bool CanStartZoom(HWND gameWindow, bool releasedTap)
    {
        return fov::MayActivate(g_zoomEnabled.load() && ModuleShortcutsAllowed(gameWindow), releasedTap || IsZoomKeyDown(),
            (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0, ShortcutNeedsRelease(g_zoomConfig.zoomKey),
            g_zoomRestorePending, InterlockedCompareExchange(&g_stopRequested, 0, 0) != 0, true);
    }

    void FinishReleasedZoomPress(std::optional<double> releasedAfterMs);

    void StartZoomPreset(float target, double startedAt)
    {
        StartZoomTransition(g_zoom, target, startedAt);
        ClearZoomWheelInput(&g_zoom);
        g_captureZoomWheel.store(true);
    }

    void ApplyZoomAtTarget(HWND gameWindow, const fov::Target& target, double pressedAt, std::optional<double> releasedAfterMs)
    {
        if (g_zoomKeyboardHook == nullptr || g_nativeMouseWheelTarget == nullptr ||
            g_nativeMouseEventTarget == nullptr || !g_nativeMouseHookStates[0].replacementVerified ||
            !g_nativeMouseHookStates[1].replacementVerified)
        {
            SetOverlayMessage(L"Zoom unavailable; input capture could not be installed", RGB(255, 170, 110));
            return;
        }
        if (!CanStartZoom(gameWindow, releasedAfterMs.has_value()))
        {
            SetOverlayMessage(L"Zoom input context changed; no memory changed", RGB(255, 170, 110));
            return;
        }

        fov::Target current;
        float values[5]{};
        if (g_fovScan.result != FovScanResult::Unique || !fov::SameTarget(target, g_fovScan.foundTarget) ||
            !ReadVerifiedTarget(target.options, current, values) || !fov::SameTarget(current, target))
        {
            InterlockedExchange(&g_zoomReadiness, 1);
            g_fovScan.result = FovScanResult::Idle;
            SetOverlayMessage(L"FOV target changed; no memory changed", RGB(255, 170, 110));
            return;
        }
        float zoomFov = 0.0f;
        if (!ZoomFovForPerspective(g_zoomConfig, nametag::Perspective(target.options), zoomFov))
        {
            SetOverlayMessage(L"Camera perspective could not be verified; Zoom refused", RGB(255, 170, 110));
            return;
        }
        if (g_zoom.active)
        {
            if (g_zoom.restoring && fov::SameTarget(target, g_zoom.target) &&
                ZoomBoundsActive(values) && SameFloatBits(values[2], g_zoom.displayedValue))
            {
                StartZoomPreset(zoomFov, pressedAt);
                LogZoomStatus("zoom-restarted-during-restore");
                FinishReleasedZoomPress(releasedAfterMs);
            }
            return;
        }
        if (ZoomBoundsActive(values) &&
            std::fabs(values[2] - zoomFov) < kFovMatchTolerance)
        {
            SetOverlayMessage(L"FOV already matches the configured Zoom level", RGB(255, 220, 120));
            return;
        }

        // Only the minimum needs widening. Keep the native maximum untouched.
        if (!SameFloatBits(values[0], 30.0f) || !SameFloatBits(values[1], fov::kNativeMaximumFov))
        {
            SetOverlayMessage(L"FOV bounds changed; Zoom refused", RGB(255, 170, 110));
            return;
        }

        g_zoom.target = target;
        g_zoom.originalMinimumValue = values[0];
        g_zoom.originalMaximumValue = values[1];
        g_zoom.originalValue = values[2];
        g_zoom.displayedValue = values[2];
        g_zoom.transitionActive = true;
        g_zoom.restoring = false;
        g_zoom.active = true;
        g_zoomRestorePending = true;

        if (!CompareExchangeFloat(target.pattern, values[0], kZoomMinimumFov))
        {
            g_zoom.transitionActive = false;
            const FovRestoreResult restore = RestoreZoom();
            SetOverlayMessage(restore == FovRestoreResult::Failed ?
                L"FOV changed during validation; restore pending" :
                L"FOV changed during validation; Zoom refused", RGB(255, 170, 110));
            return;
        }
        float verify[5]{};
        if (ReadVerifiedTarget(target.options, current, verify) && fov::SameTarget(current, target) &&
            ZoomBoundsActive(verify) &&
            std::fabs(verify[2] - values[2]) < kFovMatchTolerance)
        {
            g_zoomRestorePending = false;
            StartZoomPreset(zoomFov, pressedAt);
            LogZoomStatus("zoom-started");
            SetOverlayMessage(L"Zooming; release Zoom key to restore", RGB(135, 255, 170));
            FinishReleasedZoomPress(releasedAfterMs);
            return;
        }

        const FovRestoreResult restore = RestoreZoom();
        g_zoomRestorePending = restore == FovRestoreResult::Failed;
        if (restore == FovRestoreResult::Failed)
        {
            SetOverlayMessage(L"Zoom write check failed; restore still pending", RGB(255, 170, 110));
        }
        else if (restore == FovRestoreResult::ValueChanged)
        {
            SetOverlayMessage(L"FOV changed elsewhere; value left untouched", RGB(255, 220, 120));
        }
        else
        {
            SetOverlayMessage(L"Zoom write check failed; original value restored", RGB(255, 170, 110));
        }
    }

    void ApplyZoom(HWND gameWindow, double pressedAt = ZoomTimeMs(), std::optional<double> releasedAfterMs = std::nullopt)
    {
        if (!g_supportedBuild)
        {
            SetOverlayMessage(L"Unsupported Minecraft build; no memory changed", RGB(255, 170, 110));
        }
        else if (g_fovScan.result == FovScanResult::Unique)
        {
            ApplyZoomAtTarget(gameWindow, g_fovScan.foundTarget, pressedAt, releasedAfterMs);
        }
        else
        {
            SetOverlayMessage(L"Verifying FOV automatically; Zoom waits for a unique target", RGB(255, 220, 120));
        }
    }

    void ApplyZoomWheel(HWND gameWindow, bool f6Down)
    {
        if (!g_zoom.active || g_zoom.restoring || g_zoomRestorePending || !f6Down ||
            ShortcutNeedsRelease(g_zoomConfig.zoomKey))
        {
            ClearZoomWheelInput();
            return;
        }

        const auto pending = TakeZoomWheelInput();
        if (!pending.steps) return;
        if (!ModuleShortcutsAllowed(gameWindow))
        {
            ClearZoomWheelInput();
            return;
        }

        fov::Target current;
        float values[5]{};
        if (!ReadVerifiedTarget(g_zoom.target.options, current, values) ||
            !fov::SameTarget(current, g_zoom.target) ||
            !ZoomBoundsActive(values) ||
            std::fabs(values[2] - g_zoom.displayedValue) >= kFovMatchTolerance)
        {
            const FovRestoreResult restore = RestoreZoom();
            SetOverlayMessage(restore == FovRestoreResult::Failed ?
                L"Zoom restore pending; mouse wheel paused" : L"FOV changed elsewhere; value left untouched",
                restore == FovRestoreResult::Failed ? RGB(255, 120, 120) : RGB(255, 220, 120));
            ClearZoomWheelInput();
            return;
        }

        float liveValues[5]{};
        if (!ReadFovPattern(g_zoom.target.pattern, liveValues) ||
            std::fabs(liveValues[2] - g_zoom.displayedValue) >= kFovMatchTolerance)
        {
            const FovRestoreResult restore = RestoreZoom();
            SetOverlayMessage(restore == FovRestoreResult::Failed ?
                L"Zoom restore pending; mouse wheel paused" : L"FOV changed elsewhere; value left untouched",
                restore == FovRestoreResult::Failed ? RGB(255, 120, 120) : RGB(255, 220, 120));
            ClearZoomWheelInput();
            return;
        }

        const bool moved = pending.Schedule(g_zoom);
        PublishWheelLimit(g_zoom);
        if (!moved) return;
        float verify[5]{};
        if (!ReadVerifiedTarget(g_zoom.target.options, current, verify) ||
            !fov::SameTarget(current, g_zoom.target) ||
            !ZoomBoundsActive(verify) ||
            std::fabs(verify[2] - g_zoom.displayedValue) >= kFovMatchTolerance)
        {
            FailZoomRestore();
            SetOverlayMessage(L"Zoom update check failed; restore pending", RGB(255, 120, 120));
            return;
        }

        LogZoomStatus("zoom-wheel");
        SetOverlayMessage(L"Zoom adjusted; scroll to tune, release Zoom key to restore", RGB(135, 255, 170));
    }

    bool ShouldCaptureZoomWheel()
    {
        const HWND game = g_trackedGameWindow.load();
        return g_captureZoomWheel.load() && game && IsZoomKeyDown() &&
            (GetAsyncKeyState(VK_ESCAPE) & 0x8000) == 0 && ModuleShortcutsAllowed(game) &&
            !ShortcutNeedsRelease(g_liveZoomKey.load());
    }

    zoom::TurnDelta ScaleZoomTurn(zoom::TurnDelta delta, float scale)
    {
        return {delta.yaw * scale, delta.pitch * scale};
    }

    class CameraTurnFilter
    {
    public:
        void Reset() { active = false; }

        zoom::TurnDelta Update(void* player, LONG session, zoom::TurnDelta delta, double nowMs, double strength)
        {
            const bool starting = !active || session != lastSession || player != lastPlayer;
            if (starting) filter.Reset();
            // The first callback has no interval from this stream. Use a nominal
            // 120 Hz step and measure actual intervals on subsequent callbacks.
            const double elapsed = starting ? 1.0 / 120.0 : (nowMs - lastTimeMs) / 1000.0;
            active = true;
            lastSession = session;
            lastPlayer = player;
            lastTimeMs = nowMs;
            return filter.Update(delta, elapsed, strength);
        }

    private:
        zoom::CameraRotationSmoothing filter;
        bool active = false;
        LONG lastSession = 0;
        void* lastPlayer = nullptr;
        double lastTimeMs = 0;
    };

    void __fastcall ApplyZoomCameraTurn(void* player, const float* delta, unsigned int inputMode)
    {
        const LONG callbacks = InterlockedIncrement(&g_cameraCallbacks);
        const auto original = reinterpret_cast<void(__fastcall*)(void*, const float*)>(
            g_gameModuleBase + zoom::camera::kTargetRva);
        float filtered[2]{};
        if (callbacks == 1)
        {
            static CameraTurnFilter filter;
            const auto window = static_cast<HWND>(InterlockedCompareExchangePointer(&g_cameraZoomWindow, nullptr, nullptr));
            const LONG session = InterlockedCompareExchange(&g_cameraSession, 0, 0);
            if (inputMode != zoom::camera::kMouseAndKeyboard || !window || !ModuleShortcutsAllowed(window))
            {
                filter.Reset();
            }
            else
            {
                const float scale = g_cameraTurnScale.load();
                auto output = ScaleZoomTurn({delta[1], delta[0]}, scale);
                const float strength = g_liveSmoothingStrength.load();
                if (strength > 0) output = filter.Update(player, session, output, ZoomTimeMs(), strength);
                else filter.Reset();
                filtered[0] = static_cast<float>(output.pitch);
                filtered[1] = static_cast<float>(output.yaw);
                delta = filtered;
            }
        }
        original(player, delta);
        InterlockedDecrement(&g_cameraCallbacks);
    }

    bool InstallCameraRotationHook()
    {
        if (!g_supportedBuild || !zoom::camera::Matches(g_gameModuleBase)) return false;
        const uintptr_t site = g_gameModuleBase + zoom::camera::kCallRva;
        g_cameraRelay = nametag::AllocateNear(site);
        if (!g_cameraRelay) return false;
        const auto relay = zoom::camera::Relay(reinterpret_cast<uintptr_t>(&ApplyZoomCameraTurn));
        std::memcpy(g_cameraRelay, relay.data(), relay.size());
        DWORD previous = 0;
        if (!VirtualProtect(g_cameraRelay, nametag::kDataOffset, PAGE_EXECUTE_READ, &previous) ||
            !FlushInstructionCache(GetCurrentProcess(), g_cameraRelay, relay.size()) ||
            !nametag::Jump(g_cameraPatch, site, zoom::camera::kCall, sizeof(zoom::camera::kCall),
                reinterpret_cast<uintptr_t>(g_cameraRelay))) return false;
        g_cameraPatch.replacement[0] = 0xE8;
        nametag::FrozenThreads frozen;
        return frozen.Freeze() && frozen.Outside(site, g_cameraPatch.size) &&
            zoom::camera::Matches(g_gameModuleBase) && nametag::WritePatch(g_cameraPatch, true);
    }

    bool RestoreCameraRotationHook()
    {
        InterlockedExchangePointer(&g_cameraZoomWindow, nullptr);
        if (!g_cameraRelay) return true;
        nametag::FrozenThreads frozen;
        if (!frozen.Freeze() || !frozen.Outside(g_cameraPatch.address, g_cameraPatch.size)) return false;
        if (g_cameraPatch.installed && !nametag::WritePatch(g_cameraPatch, false)) return false;
        if (g_cameraPatch.originalProtection && !nametag::Matches(g_cameraPatch.address,
            g_cameraPatch.original.data(), g_cameraPatch.size)) return false;
        if (g_cameraPatch.protectionPending)
        {
            DWORD previous = 0;
            if (!VirtualProtect(reinterpret_cast<void*>(g_cameraPatch.address), g_cameraPatch.size,
                g_cameraPatch.originalProtection, &previous)) return false;
            g_cameraPatch.protectionPending = false;
        }
        if (g_cameraPatch.cachePending)
        {
            if (!FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(g_cameraPatch.address),
                g_cameraPatch.size)) return false;
            g_cameraPatch.cachePending = false;
        }
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_module);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(reinterpret_cast<uintptr_t>(g_module) + dos->e_lfanew);
        if (!frozen.Outside(reinterpret_cast<uintptr_t>(g_module), nt->OptionalHeader.SizeOfImage) ||
            !frozen.Outside(reinterpret_cast<uintptr_t>(g_cameraRelay), nametag::kAllocationSize) ||
            InterlockedCompareExchange(&g_cameraCallbacks, 0, 0) != 0 ||
            !VirtualFree(g_cameraRelay, 0, MEM_RELEASE)) return false;
        g_cameraRelay = nullptr;
        g_cameraPatch = {};
        return true;
    }

    void QueueZoomWheel(SHORT delta)
    {
        std::unique_lock lock(g_zoomWheelMutex);
        // A callback can have passed the capture check before shutdown drained the queue.
        if (InterlockedCompareExchange(&g_workerState, 0, 0) == WorkerClosing) return;
        if (g_blockedWheelDirection * delta > 0) return;
        // Discard only unfinished travel on reversal. Complete notches keep
        // their order and completion time, even across worker drains.
        if ((delta > 0 && g_zoomWheelRemainder < 0) || (delta < 0 && g_zoomWheelRemainder > 0))
            g_zoomWheelRemainder = 0;
        const LONG accumulated = g_zoomWheelRemainder + delta;
        g_zoomWheelRemainder = accumulated % WHEEL_DELTA;
        const LONG steps = accumulated / WHEEL_DELTA;
        if (!steps) return;
        // Only a complete notch away makes travel back toward a pending
        // target meaningful. At the actual stop, excess input stays inert.
        if (g_approachingWheelLimit) g_blockedWheelDirection = 0;
        const bool wake = !g_pendingZoomWheel.steps;
        if (!wake && (steps < 0) != (g_pendingZoomWheel.steps < 0))
        {
            g_pendingZoomWheel.reversed = true;
            g_pendingZoomWheel.steps = 0;
        }
        // Coalescing more notches must not postpone motion already requested.
        if (!g_pendingZoomWheel.steps) g_pendingZoomWheel.receivedAt = ZoomTimeMs();
        g_pendingZoomWheel.steps = static_cast<LONG>(std::clamp<long long>(
            static_cast<long long>(g_pendingZoomWheel.steps) + steps, LONG_MIN, LONG_MAX));
        lock.unlock();
        if (wake) WakeZoomWorker();
    }

    UINT ZoomWheelMessageType(const RAWINPUTDEVICE* devices, UINT count, bool mouseInPointer)
    {
        for (UINT i = 0; i < count; ++i)
        {
            const auto& device = devices[i];
            if (device.usUsagePage == 1 && device.usUsage == 2 &&
                (device.dwFlags & RIDEV_NOLEGACY) == RIDEV_NOLEGACY)
                return WM_INPUT;
        }
        return mouseInPointer ? WM_POINTERWHEEL : WM_MOUSEWHEEL;
    }

    UINT ZoomWheelMessageType()
    {
        // Windows suppresses legacy mouse input when the application's mouse
        // collection is registered with RIDEV_NOLEGACY. Read that routing
        // choice without depending on the timing or magnitude of prior events.
        RAWINPUTDEVICE devices[32]{};
        UINT capacity = static_cast<UINT>(std::size(devices));
        const UINT count = GetRegisteredRawInputDevices(devices, &capacity, sizeof(RAWINPUTDEVICE));
        return ZoomWheelMessageType(devices, count <= std::size(devices) ? count : 0,
            IsMouseInPointerEnabled() != FALSE);
    }

    void ConsumeRawZoomWheel(RAWMOUSE& mouse, UINT messageType)
    {
        const SHORT delta = static_cast<SHORT>(mouse.usButtonData);
        if (delta == 0) return;
        if (messageType == WM_INPUT) QueueZoomWheel(delta);
        if (InterlockedCompareExchange(&g_rawWheelEventLogged, 1, 0) == 0)
            LogZoomStatus("raw-wheel-filtered");
        mouse.usButtonFlags = static_cast<USHORT>(mouse.usButtonFlags & ~RI_MOUSE_WHEEL);
        mouse.usButtonData = 0;
    }

    void FilterRawInputWheel(RAWINPUT& input)
    {
        if (input.header.dwType == RIM_TYPEMOUSE && (input.data.mouse.usButtonFlags & RI_MOUSE_WHEEL) != 0 &&
            ShouldCaptureZoomWheel())
            ConsumeRawZoomWheel(input.data.mouse, ZoomWheelMessageType());
    }

    void FilterRawInputZoomKey(RAWINPUT& input, bool shortcutsAllowed)
    {
        static volatile LONG suppressedLogged = 0;
        if (input.header.dwType != RIM_TYPEKEYBOARD) return;

        const int zoomKey = g_liveZoomKey.load();
        RAWKEYBOARD& keyboard = input.data.keyboard;
        if (keyboard.VKey != static_cast<USHORT>(zoomKey)) return;
        if ((keyboard.Flags & RI_KEY_BREAK) != 0 &&
            AcknowledgeZoomKeyReleasePass(kZoomReleasePassRawInput)) return;
        if (!g_zoomEnabled.load() || !shortcutsAllowed || ShortcutNeedsRelease(zoomKey)) return;
        keyboard.MakeCode = 0;
        keyboard.Flags = RI_KEY_BREAK;
        keyboard.VKey = 0;
        keyboard.Message = WM_KEYUP;
        keyboard.ExtraInformation = 0;
        if (InterlockedCompareExchange(&suppressedLogged, 1, 0) == 0)
        {
            LogZoomStatus("rawinput-zoom-key-suppressed");
        }
    }

    void FilterRawInputZoomKey(RAWINPUT& input)
    {
        // High-rate mouse movement also arrives through both Raw Input
        // APIs. It never needs a keyboard-specific screen stack read.
        if (input.header.dwType == RIM_TYPEKEYBOARD && input.data.keyboard.VKey == g_liveZoomKey.load())
            FilterRawInputZoomKey(input, ModuleShortcutsAllowed(g_trackedGameWindow));
    }

    UINT WINAPI FilteredGetRawInputData(HRAWINPUT rawInput, UINT command, LPVOID data,
        PUINT size, UINT headerSize)
    {
        InputCallback callback;
        if (g_originalGetRawInputData == nullptr)
        {
            SetLastError(ERROR_PROC_NOT_FOUND);
            return static_cast<UINT>(-1);
        }

        const UINT result = g_originalGetRawInputData(rawInput, command, data, size, headerSize);
        if (command == RID_INPUT && data != nullptr && result != static_cast<UINT>(-1) &&
            result >= sizeof(RAWINPUTHEADER))
        {
            auto* input = static_cast<RAWINPUT*>(data);
            if (input->header.dwSize <= result)
            {
                FilterRawInputWheel(*input);
                FilterRawInputZoomKey(*input);
            }
        }
        return result;
    }

    UINT WINAPI FilteredGetRawInputBuffer(PRAWINPUT data, PUINT size, UINT headerSize)
    {
        InputCallback callback;
        if (g_originalGetRawInputBuffer == nullptr)
        {
            SetLastError(ERROR_PROC_NOT_FOUND);
            return static_cast<UINT>(-1);
        }

        const UINT bufferSize = size != nullptr ? *size : 0;
        const UINT count = g_originalGetRawInputBuffer(data, size, headerSize);
        if (data == nullptr || count == static_cast<UINT>(-1) || count == 0) return count;

        auto* cursor = reinterpret_cast<BYTE*>(data);
        SIZE_T remaining = bufferSize;
        for (UINT index = 0; index < count; ++index)
        {
            if (remaining < sizeof(RAWINPUTHEADER)) break;
            auto* input = reinterpret_cast<PRAWINPUT>(cursor);
            if (input->header.dwSize < sizeof(RAWINPUTHEADER) || input->header.dwSize > remaining) break;
            FilterRawInputWheel(*input);
            FilterRawInputZoomKey(*input);

            const SIZE_T alignment = sizeof(ULONG_PTR);
            const SIZE_T advance = (input->header.dwSize + alignment - 1) & ~(alignment - 1);
            if (advance == 0 || advance > remaining) break;
            cursor += advance;
            remaining -= advance;
        }
        return count;
    }

    bool InputImportPage(uintptr_t* slot, HMODULE owner, MEMORY_BASIC_INFORMATION& memory)
    {
        return VirtualQuery(slot, &memory, sizeof(memory)) && memory.State == MEM_COMMIT &&
            memory.Type == MEM_IMAGE && memory.AllocationBase == owner &&
            (memory.Protect == PAGE_READWRITE || memory.Protect == PAGE_READONLY || memory.Protect == PAGE_WRITECOPY);
    }

    bool RestoreInputProtection(ImportAddressPatch& patch)
    {
        if (!patch.pendingProtection) return true;
        MEMORY_BASIC_INFORMATION memory{};
        DWORD ignored = 0;
        if (!InputImportPage(patch.slot, patch.owner, memory) || memory.Protect != PAGE_READWRITE ||
            !VirtualProtect(patch.slot, sizeof(*patch.slot), patch.pendingProtection, &ignored)) return false;
        patch.pendingProtection = 0;
        return true;
    }

    bool RecordInputImport(ImportAddressPatch patch)
    {
        // A lost pointer comparison does not cancel our temporary change
        // to the page. Keep the module alive for a protection-only retry.
        if (!RestoreInputProtection(patch) || patch.installed)
            g_inputImportPatches[g_inputImportPatchCount++] = patch;
        else FreeLibrary(patch.owner);
        return patch.installed;
    }

    bool ReplaceImportAddress(uintptr_t* address, uintptr_t original, void* replacement)
    {
        if (address == nullptr || !original || *address != original ||
            g_inputImportPatchCount >= _countof(g_inputImportPatches)) return false;
        HMODULE owner = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(address), &owner))
            return false;
        MEMORY_BASIC_INFORMATION memory{};
        DWORD oldProtection = 0;
        if (!InputImportPage(address, owner, memory) ||
            !VirtualProtect(address, sizeof(*address), PAGE_READWRITE, &oldProtection))
        {
            FreeLibrary(owner);
            return false;
        }
        const auto prior = oldProtection == memory.Protect ?
            InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(address),
                replacement, reinterpret_cast<void*>(original)) : nullptr;
        return RecordInputImport({ address, original, replacement,
            oldProtection == PAGE_READWRITE ? 0 : oldProtection, owner,
            prior == reinterpret_cast<void*>(original) });
    }

    bool PatchGameInputReading(IGameInputReading* reading, bool allowV0);

    // GameInputCreate from the system GameInputRedist entry point returns the
    // V0 interface described by the Windows SDK GameInput.h used to build this
    // client. V0 includes GetRawReport before the controller-state methods,
    // placing GetMouseState at slot 16 (IUnknown slots 0-2, then 13 methods).
    constexpr SIZE_T kGameInputV0GetMouseStateVtableIndex = 16;
    constexpr SIZE_T kGameInputV0GetKeyStateVtableIndex = 15;
    // GameInput V2 removes the V0-only methods, placing GetMouseState at slot 14.
    constexpr SIZE_T kGameInputV2GetMouseStateVtableIndex = 14;
    constexpr SIZE_T kGameInputV2GetKeyStateVtableIndex = 13;
    constexpr IID kGameInputReadingV2Iid =
        { 0x65f06483, 0xdb76, 0x40b7, { 0xb7, 0x45, 0xf5, 0x91, 0xfa, 0xe5, 0x5f, 0xc9 } };

    // Bedrock can dispatch a cumulative wheel delta on recapture. Match
    // the exact reading on the dispatch thread, independently for each mouse.
    class MenuWheelReading
    {
        struct Reading
        {
            APP_LOCAL_DEVICE_ID device;
            uint64_t timestamp;
        };
        static inline thread_local Reading current_{};
        std::array<Reading, 32> devices_{};
        std::mutex mutex_;
        std::atomic<bool> pending_{false};

        static bool Same(const APP_LOCAL_DEVICE_ID& a, const APP_LOCAL_DEVICE_ID& b)
        {
            return std::memcmp(a.value, b.value, sizeof(a.value)) == 0;
        }

    public:
        bool Pending() const { return pending_.load(); }

        void Reset()
        {
            std::lock_guard lock(mutex_);
            devices_ = {};
            pending_.store(false);
            current_ = {};
        }

        void Observe(const APP_LOCAL_DEVICE_ID& device, uint64_t timestamp, bool open)
        {
            current_ = {};
            if (!timestamp || Same(device, {})) return;
            std::lock_guard lock(mutex_);
            auto* oldest = &devices_.front();
            for (auto& sample : devices_)
            {
                if (sample.timestamp < oldest->timestamp) oldest = &sample;
                if (!Same(device, sample.device)) continue;
                if (open) sample.timestamp = (std::max)(sample.timestamp, timestamp);
                else if (timestamp > sample.timestamp)
                {
                    sample = {};
                    pending_.store(std::any_of(devices_.begin(), devices_.end(),
                        [](const Reading& item) { return item.timestamp != 0; }));
                }
                if (timestamp == sample.timestamp) current_ = sample;
                return;
            }
            if (!open) return;
            // Keep storage bounded even as devices disconnect. Unknown or
            // evicted samples pass through, never matching by time alone.
            *oldest = current_ = {device, timestamp};
            pending_.store(true);
        }

        bool Repeated()
        {
            if (!current_.timestamp || !Pending()) return false;
            std::lock_guard lock(mutex_);
            for (const auto& sample : devices_)
                if (sample.timestamp == current_.timestamp && Same(sample.device, current_.device)) return true;
            return false;
        }
    };
    MenuWheelReading g_menuWheelReading;

    void NoteGameInputMouseRead(IUnknown* reading)
    {
        static volatile LONG calledLogged = 0;
        if (InterlockedCompareExchange(&calledLogged, 1, 0) == 0)
        {
            LogZoomStatus("gameinput-mouse-state-called");
        }

        const bool open = g_menuOpen.load();
        if (open || g_menuWheelReading.Pending())
        {
            // Use the public SDK interface even for V2 readings. Unsupported
            // interfaces cannot identify a replay and must pass through.
            Microsoft::WRL::ComPtr<IGameInputReading> sample;
            if (reading) reading->QueryInterface(IID_PPV_ARGS(&sample));
            Microsoft::WRL::ComPtr<IGameInputDevice> device;
            if (sample) sample->GetDevice(&device);
            const auto* info = device ? device->GetDeviceInfo() : nullptr;
            if (info && info->infoSize >= offsetof(GameInputDeviceInfo, deviceId) + sizeof(info->deviceId))
            {
                g_menuWheelReading.Observe(info->deviceId, sample->GetTimestamp(), open);
                return;
            }
        }
        g_menuWheelReading.Observe({}, 0, open);

        // Keep each device's cumulative reading intact, including during Zoom.
        // Muting is done after the game computes its delta; this also leaves
        // its saved readings valid when the hooks are detached.
    }

    bool MenuSuppressesNativeWheel()
    {
        // Minecraft can consume a derived wheel delta after losing focus.
        // Keep it off the hotbar for the whole menu session. Only the two
        // profiled game consumers use this gate, never Windows messages.
        return (g_menuOpen.load() || g_menuWheelReading.Repeated()) && screens::AllowsShortcuts();
    }

    void __fastcall FilteredNativeMouseWheel(float delta)
    {
        const uintptr_t caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        InterlockedIncrement(&g_nativeMouseCallbacks);
        if (caller == g_gameModuleBase + profile::kWheel && (MenuSuppressesNativeWheel() || ShouldCaptureZoomWheel()))
        {
            static volatile LONG logged = 0;
            if (InterlockedCompareExchange(&logged, 1, 0) == 0)
                LogZoomStatus("native-mouse-wheel-suppressed");
        }
        else if (g_originalNativeMouseWheel != nullptr)
        {
            g_originalNativeMouseWheel(delta);
        }
        InterlockedDecrement(&g_nativeMouseCallbacks);
    }

    void __fastcall MenuPauseRequest(void* game)
    {
        const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress()) - g_gameModuleBase;
        InterlockedIncrement(&g_nativeMouseCallbacks);
        if (caller != profile::kFocusLossPauseReturn || !g_menuOpen.load())
            g_originalPauseRequest(game);
        InterlockedDecrement(&g_nativeMouseCallbacks);
    }

    bool MenuHidesCrosshair()
    {
        // The last interactive image is still on the retained surface in
        // the interval between focus loss and the worker suspending input.
        if (menupresent::presentedMenu.HasArtwork())
            return g_menuOpen.load() && screens::AllowsShortcuts();
        return menupresent::drawing.load() && MenuCapturesInput();
    }

    void __fastcall MenuCrosshairRender(void* renderer, void* context, void* client, void* control)
    {
        InterlockedIncrement(&g_nativeMouseCallbacks);
        if (!MenuHidesCrosshair())
            g_originalCrosshairRender(renderer, context, client, control);
        InterlockedDecrement(&g_nativeMouseCallbacks);
    }

    void __fastcall FilteredMenuButtonDispatch(int button, int pressed)
    {
        const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress()) - g_gameModuleBase;
        InterlockedIncrement(&g_nativeMouseCallbacks);
        if ((caller != profile::kGameInputButtonDispatch && caller != profile::kWindowButtonDispatch) ||
            !MenuCapturesInput()) g_originalMenuButtonDispatch(button, pressed);
        InterlockedDecrement(&g_nativeMouseCallbacks);
    }

    void __fastcall FilteredNativeMouseEvent(void* mouse, int button, int value,
        int x, int y, int dx, int dy, uint32_t eventData, bool extra)
    {
        const uintptr_t caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        InterlockedIncrement(&g_nativeMouseCallbacks);
        const auto source = caller - g_gameModuleBase;
        if (profile::CapturesMouseEvent(source) && MenuCapturesInput())
        {
            // Preserve cumulative GameInput readings. Drop only local derived events.
        }
        else if (caller == g_gameModuleBase + profile::kWheelEvent && static_cast<unsigned char>(button) == 4 &&
            (MenuSuppressesNativeWheel() || ShouldCaptureZoomWheel()))
        {
            static volatile LONG logged = 0;
            if (InterlockedCompareExchange(&logged, 1, 0) == 0)
                LogZoomStatus("native-mouse-scroll-event-suppressed");
        }
        else if (g_originalNativeMouseEvent != nullptr)
        {
            g_originalNativeMouseEvent(mouse, button, value, x, y, dx, dy, eventData, extra);
        }
        InterlockedDecrement(&g_nativeMouseCallbacks);
    }

    bool AutoReqClientEligible(uintptr_t client, uintptr_t game, bool& local)
    {
        autoreq::profile::Connection before, after;
        local = false;
        if (!autoreq::profile::Connected(client, game, before) || !screens::AllowsShortcuts() ||
            !autoreq::profile::Connected(client, game, after) ||
            before.attempt != after.attempt || before.local != after.local) return false;
        local = after.local != 0;
        return !local;
    }

    namespace hiveevents
    {
        using namespace autoreq::events;
        using Dispatch = void (__fastcall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
        struct Hook
        {
            void* target = nullptr;
            Dispatch original = nullptr;
            std::array<unsigned char, 5> patch{};
            bool enabled = false, verified = false;
        };
        Hook hooks[std::size(routes)];
        std::atomic<unsigned> revision{0}, delay{0}, epoch{1};
        std::atomic<ULONGLONG> refreshed{0}, started{0};
        std::atomic<bool> ready{false};
        std::atomic<HWND> requested{nullptr}, watched{nullptr};
        HHOOK focusHook = nullptr;
        std::atomic<unsigned> callbacks{0};
        std::mutex routeCheck;
        bool attempted = false;
        // No trusted source for the exact variant and no owned command
        // sender have been profiled for this image. Do not select New Game
        // or read form bodies as a substitute for either requirement.

        void RevokeOffer();

        void ObserveFocus(const CWPSTRUCT& event)
        {
            if (!event.hwnd || event.hwnd != watched.load()) return;
            if (event.message == WM_KILLFOCUS || event.message == WM_NCDESTROY ||
                (event.message == WM_ACTIVATE && LOWORD(event.wParam) == WA_INACTIVE) ||
                (event.message == WM_ACTIVATEAPP && !event.wParam) ||
                (event.message == WM_SIZE && event.wParam == SIZE_MINIMIZED) ||
                (event.message == WM_SHOWWINDOW && !event.wParam))
                RevokeOffer();
        }

        LRESULT CALLBACK WatchFocus(int code, WPARAM parameter, LPARAM data)
        {
            callbacks.fetch_add(1);
            if (code == HC_ACTION && data) ObserveFocus(*reinterpret_cast<const CWPSTRUCT*>(data));
            const auto result = CallNextHookEx(nullptr, code, parameter, data);
            callbacks.fetch_sub(1);
            return result;
        }

        struct FileGeneration
        {
            FILE_ID_INFO id{};
            USN sequence = 0;

            bool operator==(const FileGeneration& other) const
            {
                return sequence == other.sequence && id.VolumeSerialNumber == other.id.VolumeSerialNumber &&
                    !std::memcmp(&id.FileId, &other.id.FileId, sizeof(id.FileId));
            }

            // Only query the open INI itself. Size, contents and timestamps
            // can all match after two saves between successive polls.
            static std::optional<FileGeneration> Read(HANDLE handle)
            {
                FileGeneration value;
                alignas(USN_RECORD_V2) unsigned char record[1024]{};
                DWORD returned = 0;
                if (!GetFileInformationByHandleEx(handle, FileIdInfo, &value.id, sizeof(value.id)) ||
                    !DeviceIoControl(handle, FSCTL_READ_FILE_USN_DATA, nullptr, 0,
                        record, sizeof(record), &returned, nullptr) || returned < sizeof(USN_RECORD_V2)) return {};
                const auto* change = reinterpret_cast<const USN_RECORD_V2*>(record);
                if (change->MajorVersion != 2 || change->RecordLength != returned || change->Usn <= 0) return {};
                value.sequence = change->Usn;
                return value;
            }

            static std::optional<FileGeneration> Sample(const std::wstring& path)
            {
                const auto handle = CreateFileW(path.c_str(), GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (handle == INVALID_HANDLE_VALUE) return {};
                const auto generation = Read(handle);
                CloseHandle(handle);
                return generation;
            }
        };

        // A due offer requests a fresh read on the settings thread. Deny writes and
        // replacement until the UI thread finishes the synchronous action.
        // It never waits for the file or a contended worker lock.
        struct SavedOptIn
        {
            std::atomic<uint64_t> request{0}, deadline{0};
            std::mutex mutex;
            uint64_t checked = 0;
            using File = std::unique_ptr<void, decltype(&CloseHandle)>;
            File file{nullptr, CloseHandle};
            std::optional<FileGeneration> baseline;
            autoreq::Settings settings{};

            // Read the held file itself. A cached profile value or a second
            // open by pathname cannot establish the saved opt-in.
            static autoreq::Settings ReadSaved(HANDLE handle)
            {
                LARGE_INTEGER size{};
                if (!GetFileSizeEx(handle, &size) || size.QuadPart <= 0 || size.QuadPart > 1024 * 1024)
                    return {};
                std::string bytes(size.LowPart, '\0');
                DWORD read = 0;
                if (!ReadFile(handle, bytes.data(), size.LowPart, &read, nullptr) || read != size.LowPart)
                    return {};
                std::wstring decoded;
                if (bytes.compare(0, 2, "\xFF\xFE") == 0)
                {
                    if (read % 2 || read == 2) return {};
                    decoded.resize((read - 2) / 2);
                    std::memcpy(decoded.data(), bytes.data() + 2, read - 2);
                }
                else
                {
                    const bool utf8 = bytes.compare(0, 3, "\xEF\xBB\xBF") == 0;
                    const int start = utf8 ? 3 : 0;
                    decoded.resize(read);
                    const int length = MultiByteToWideChar(utf8 ? CP_UTF8 : CP_ACP, MB_ERR_INVALID_CHARS,
                        bytes.data() + start, static_cast<int>(read) - start, decoded.data(), static_cast<int>(read));
                    if (!length) return {};
                    decoded.resize(length);
                }
                if (decoded.find(L'\0') != std::wstring::npos) return {};
                return ReadAutoReqSettings({}, decoded);
            }

            void Cancel()
            {
                request.store(0);
                std::unique_lock lock(mutex, std::try_to_lock);
                if (lock) file.reset();
            }

            // Called by the same reader before a general settings refresh.
            // Drop an unclaimed handle and recheck the original ticket after
            // the poll, without extending its deadline or changing its epoch.
            void BeforePoll()
            {
                std::lock_guard lock(mutex);
                if (!file) return;
                file.reset();
                checked = 0;
            }

            void Service(const std::wstring& path, autoreq::Settings (*read)(HANDLE) = ReadSaved)
            {
                std::unique_lock lock(mutex, std::try_to_lock);
                if (!lock) return;
                const auto ticket = request.load();
                if (checked == ticket)
                {
                    if (file && GetTickCount64() > deadline.load()) file.reset();
                    return;
                }
                file.reset();
                checked = ticket;
                const auto until = deadline.load();
                if (!ticket || GetTickCount64() > until) return;
                const auto handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, nullptr);
                if (handle == INVALID_HANDLE_VALUE) return;
                file.reset(handle);
                if (ticket != request.load() || GetTickCount64() > until ||
                    !baseline || !(FileGeneration::Read(handle) == baseline) ||
                    ticket != request.load() || GetTickCount64() > until)
                {
                    file.reset();
                    return;
                }
                settings = read(handle);
                if (!settings.enabled || settings.invalidDelay || ticket != request.load() ||
                    GetTickCount64() > until) file.reset();
            }

            // No result yet, a completed refusal (empty handle), or an
            // owned read handle kept alive through the synchronous reply.
            std::optional<File> Take(uint64_t ticket, unsigned seconds, uint64_t until)
            {
                if (request.load() != ticket)
                {
                    deadline.store(until);
                    request.store(ticket);
                    return std::nullopt;
                }
                std::unique_lock lock(mutex, std::try_to_lock);
                if (!lock || checked != ticket) return std::nullopt;
                if (request.exchange(0) != ticket || settings.delaySeconds != seconds ||
                    GetTickCount64() > deadline.load()) file.reset();
                return std::move(file);
            }
        } saved;

        void RevokeOffer()
        {
            epoch.fetch_add(1);
            saved.Cancel();
        }

        void Stop()
        {
            revision.store(0);
            RevokeOffer();
            requested.store(nullptr);
        }

        void Refresh(unsigned key, autoreq::Settings settings, ULONGLONG now, bool unchanged,
            const std::wstring& path)
        {
            if (!key || !settings.enabled || settings.invalidDelay || settings.delaySeconds > autoreq::kMaxDelaySeconds ||
                key != g_settingsRevision.load() || g_workerState == WorkerClosing)
            {
                if (revision.load()) Stop();
                return;
            }
            const auto generation = FileGeneration::Sample(path);
            if (!generation)
            {
                Stop();
                return;
            }
            // Only this settings poller publishes a new baseline. Invalidate
            // the old offer before the worker can see the new generation.
            if (!unchanged || !(saved.baseline == generation) ||
                key != revision.load() || delay.load() != settings.delaySeconds ||
                now - refreshed.load() > 1000)
            {
                Stop();
                std::lock_guard lock(saved.mutex);
                saved.baseline = generation;
                started.store(now);
                delay.store(settings.delaySeconds);
            }
            refreshed.store(now);
            revision.store(key);
        }

        bool Active(unsigned key)
        {
            return key && key == g_settingsRevision.load() && key == revision.load() &&
                g_workerState == WorkerActive && GetTickCount64() - refreshed.load() <= 1000;
        }

        bool Focused()
        {
            const auto window = menupresent::window.load();
            return window && (!ready.load() || watched.load() == window) &&
                GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId() &&
                g_menuInputReady.load() && !g_menuOpen.load() && MenuFocused(window) &&
                !(GetAsyncKeyState(VK_ESCAPE) & 0x8000) && !(GetAsyncKeyState(g_liveDetachKey.load()) & 0x8000);
        }

        void Record(Signal signal, ULONGLONG elapsed)
        {
            switch (signal)
            {
            case Signal::Dimension: kAutoReqTrace.Note("stage=receive event=dimension", elapsed); break;
            case Signal::Survival: kAutoReqTrace.Note("stage=receive event=survival", elapsed); break;
            case Signal::Creative: kAutoReqTrace.Note("stage=receive event=creative", elapsed); break;
            case Signal::Adventure: kAutoReqTrace.Note("stage=receive event=adventure", elapsed); break;
            case Signal::Spectator: kAutoReqTrace.Note("stage=receive event=spectator", elapsed); break;
            case Signal::OtherType: kAutoReqTrace.Note("stage=receive event=other-type", elapsed); break;
            case Signal::Objective: kAutoReqTrace.Note("stage=receive event=objective", elapsed); break;
            case Signal::Form: kAutoReqTrace.Note("stage=receive event=form", elapsed); break;
            case Signal::Subtitle: kAutoReqTrace.Note("stage=receive event=subtitle", elapsed); break;
            case Signal::Title: kAutoReqTrace.Note("stage=receive event=title", elapsed); break;
            case Signal::Respawn: kAutoReqTrace.Note("stage=receive event=respawn", elapsed); break;
            case Signal::Death: kAutoReqTrace.Note("stage=receive event=death-info", elapsed); break;
            case Signal::Transfer: kAutoReqTrace.Note("stage=receive event=transfer", elapsed); break;
            case Signal::Rejected: kAutoReqTrace.Note("stage=receive decision=rejected", elapsed); break;
            case Signal::Ignored: break;
            }
        }

        void Inspect(size_t index, const Delivery& delivery)
        {
            const auto key = revision.load(), version = epoch.load();
            if (!ready.load() || !Active(key) || !g_autoReqLogging.load()) return;
            const auto client = screens::client.load();
            uintptr_t game = 0;
            const auto window = menupresent::window.load();
            if (!window || GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId() ||
                !autoreq::profile::Field(client, screens::kClientGameOffset, game))
            {
                epoch.fetch_add(1);
                return;
            }
            Identity source;
            const auto now = GetTickCount64();
            const auto signal = Observe(client, game, delivery, source, [&] {
                return Decode(routes[index], delivery);
            });
            if (!Active(key) || version != epoch.load()) return;
            if (signal == Signal::Rejected)
            {
                kAutoReqTrace.Note("stage=receive decision=session-or-route-rejected", now - started.load());
                return;
            }
            if (source.queue.state)
            {
                kAutoReqTrace.Note("stage=receive decision=queue-active", now - started.load());
                return;
            }
            // Observe DeathInfo immediately, even when the game never shows
            // an overview. It cannot alone prove a permanent elimination.
            Record(signal, now - started.load());
            if (signal == Signal::Death || signal == Signal::Spectator)
                kAutoReqTrace.Note("stage=terminal decision=final-elimination-unverified", now - started.load());
            else if (signal == Signal::Dimension)
                kAutoReqTrace.Note("stage=variant decision=probe-unbound", now - started.load());
        }

        void Update(uintptr_t game, uintptr_t caller)
        {
            const auto key = revision.load();
            if (!key || ready.load() || !g_autoReqLogging.load() || requested.load()) return;
            const auto host = menupresent::window.load();
            if (!host || GetWindowThreadProcessId(host, nullptr) != GetCurrentThreadId() ||
                !g_autoReqExactBuild || !g_minecraftGameUpdateReplacementVerified || !Active(key) || !Focused() ||
                caller != g_gameModuleBase + fpsprofile::kUpdateCallerRva +
                    fpsprofile::kUpdateCallOffset + fpsprofile::kUpdateCallLength ||
                !nametag::Matches(g_gameModuleBase + fpsprofile::kMinecraftGameUpdateRva,
                    g_minecraftGameUpdateReplacement.data(), g_minecraftGameUpdateReplacement.size()) ||
                !nametag::Matches(g_gameModuleBase + fpsprofile::kUpdateCallerRva,
                    fpsprofile::kUpdateCaller.data(), fpsprofile::kUpdateCaller.size())) return;
            static ULONGLONG next = 0;
            const auto now = GetTickCount64();
            if (now < next) return;
            next = now + 1000;
            const auto client = screens::client.load();
            Identity source;
            bool local = false;
            if (autoreq::profile::Matches(g_gameModuleBase) && AutoReqClientEligible(client, game, local) &&
                source.Read(client, game) && source.queue.Read(game) && !source.queue.state &&
                source.Same(client, game) && Active(key))
            {
                // A matching guarded sender is read-only evidence. It does
                // not grant an owned origin or permit invoking the service.
                using namespace autoreq::profile;
                Readiness readiness;
                const auto evidence = autoreq::profile::Inspect(client, game, true, &readiness);
                if (evidence != Evidence::SessionMatched || !source.Same(client, game) || !Active(key)) return;
                if (readiness.PrerequisitesMatch(evidence))
                    kAutoReqTrace.Note("stage=owner decision=sender-seen-invocation-unbound");
                else kAutoReqTrace.Note("stage=owner decision=sender-or-queue-unverified");
                requested.store(host);
            }
        }

        template<size_t Index>
        void __fastcall Receive(uintptr_t dispatcher, uintptr_t peer, uintptr_t handler, uintptr_t shared)
        {
            callbacks.fetch_add(1);
            struct Exit { ~Exit() { callbacks.fetch_sub(1); } } exit;
            Inspect(Index, {reinterpret_cast<uintptr_t>(_ReturnAddress()), dispatcher, peer, handler, shared});
            hooks[Index].original(dispatcher, peer, handler, shared);
        }

        constexpr Dispatch receivers[] = {Receive<0>, Receive<1>, Receive<2>, Receive<3>,
            Receive<4>, Receive<5>, Receive<6>, Receive<7>};
        static_assert(std::size(receivers) == std::size(routes));

        bool Verify(size_t index)
        {
            auto& hook = hooks[index];
            const auto address = reinterpret_cast<uintptr_t>(hook.target);
            std::array<unsigned char, 5> patch{};
            if (!screens::Read(address, patch) || patch[0] != 0xE9 ||
                (hook.verified && hook.patch != patch)) return false;
            int32_t delta = 0;
            std::memcpy(&delta, patch.data() + 1, sizeof(delta));
            const uintptr_t relay = address + 5 + delta;
            constexpr unsigned char jump[] = {0xFF, 0x25, 0, 0, 0, 0};
            Dispatch destination = nullptr;
            if (!nametag::Matches(relay, jump, sizeof(jump)) ||
                !screens::Read(relay + sizeof(jump), destination) || destination != receivers[index]) return false;
            if (!hook.verified)
            {
                hook.patch = patch;
                hook.verified = true;
            }
            return true;
        }

        template<class MatchesOriginal>
        bool InstallRoutes(uintptr_t base, MatchesOriginal matches)
        {
            for (size_t i = 0; i < std::size(routes); ++i)
                if (!matches(i)) return false;
            for (size_t i = 0; i < std::size(routes); ++i)
            {
                auto& hook = hooks[i];
                auto target = reinterpret_cast<void*>(base + routes[i].entry);
                if (MH_CreateHook(target, reinterpret_cast<void*>(receivers[i]),
                    reinterpret_cast<void**>(&hook.original)) != MH_OK) return false;
                hook.target = target;
            }
            for (size_t i = 0; i < std::size(routes); ++i)
            {
                auto& hook = hooks[i];
                if (!matches(i) || MH_EnableHook(hook.target) != MH_OK) return false;
                hook.enabled = true;
                if (!Verify(i)) return false;
            }
            return true;
        }

        bool Original(size_t i) { return Matches(g_gameModuleBase, routes[i]); }

        bool Install(HWND window)
        {
            const auto base = g_gameModuleBase;
            DWORD process = 0;
            const auto thread = GetWindowThreadProcessId(window, &process);
            if (!thread || process != GetCurrentProcessId() || window != menupresent::window.load() ||
                !g_autoReqExactBuild || !autoreq::profile::Matches(base) || !autoreq::overview::Matches(base))
                return false;
            // Activation and focus notifications are sent, not queued.
            focusHook = SetWindowsHookExW(WH_CALLWNDPROC, WatchFocus, g_module, thread);
            if (!focusHook) return false;
            watched.store(window);
            return InstallRoutes(base, Original);
        }

        template<class MatchesOriginal>
        bool RestoreRoutes(HMODULE module, SIZE_T size, MatchesOriginal matches)
        {
            // Stop new entries even when the original dispatcher has not
            // returned. Only the short Intact check can be reading patches.
            std::lock_guard lock(routeCheck);
            MEMORY_BASIC_INFORMATION regions[std::size(routes)]{};
            bool clean = true;
            for (size_t i = 0; i < std::size(routes); ++i)
            {
                auto& hook = hooks[i];
                if (!hook.target) continue;
                if (hook.enabled)
                {
                    if (!Verify(i) || MH_DisableHook(hook.target) != MH_OK)
                    {
                        clean = false;
                        continue;
                    }
                    hook.enabled = false;
                }
                if (!matches(i) ||
                    !VirtualQuery(reinterpret_cast<void*>(hook.original), &regions[i], sizeof(regions[i])) ||
                    regions[i].State != MEM_COMMIT)
                {
                    regions[i] = {};
                    clean = false;
                }
            }
            // In-flight callbacks still own the original functions. Neither
            // remove trampolines nor clear hook records until they drain.
            if (callbacks.load()) return false;
            {
                nametag::FrozenThreads frozen;
                if (!frozen.Freeze() || !frozen.Outside(reinterpret_cast<uintptr_t>(module), size) ||
                    callbacks.load()) return false;
                for (auto& region : regions)
                    if (region.RegionSize && !frozen.Outside(reinterpret_cast<uintptr_t>(region.BaseAddress),
                        region.RegionSize))
                    {
                        region = {};
                        clean = false;
                    }
            }
            for (size_t i = 0; i < std::size(routes); ++i)
            {
                if (!regions[i].RegionSize) continue;
                auto& hook = hooks[i];
                if (!matches(i) || MH_RemoveHook(hook.target) != MH_OK) clean = false;
                else hook = {};
            }
            return clean;
        }

        template<class MatchesOriginal = decltype(&Original)>
        bool Restore(HMODULE module, SIZE_T size, MatchesOriginal matches = Original)
        {
            ready.store(false);
            if (!attempted) return true;
            watched.store(nullptr);
            if (focusHook && (UnhookWindowsHookEx(focusHook) || GetLastError() == ERROR_INVALID_HOOK_HANDLE))
                focusHook = nullptr;
            if (!RestoreRoutes(module, size, matches) || focusHook) return false;
            attempted = false;
            requested.store(nullptr);
            return true;
        }

        template<class InstallHooks, class RestoreHooks>
        void Maintain(InstallHooks install, RestoreHooks restore)
        {
            if (ready.load() && watched.load() == menupresent::window.load()) return;
            if (!attempted)
            {
                const auto window = requested.load();
                if (!window || !Active(revision.load())) return;
                attempted = true;
                if (install(window))
                {
                    ready.store(true);
                    kAutoReqTrace.Note("stage=receive decision=ready");
                    return;
                }
                kAutoReqTrace.Note("stage=receive decision=profile-refused");
            }
            if (ready.exchange(false)) RevokeOffer();
            // Never install over an incomplete rollback. A clean rollback
            // requires another verified request from a later game update.
            restore();
        }

        template<class RestoreHooks, class Shutdown, class Wait>
        void Drain(RestoreHooks restore, Shutdown independentShutdown, Wait wait)
        {
            bool pending = !restore();
            independentShutdown([&]
            {
                if (pending) pending = !restore();
                wait();
            });
            while (pending && !restore()) wait();
        }
    }

    std::atomic<uintptr_t> g_sneakOptions{0};
    std::wstring CurrentSneakPath(uintptr_t options);

    std::atomic<bool> g_packsEnabled{false};
    std::atomic<bool> g_packSettingsReady{false};
    std::atomic<unsigned> g_packGeneration{1};
    packs::Request g_packRequest;
    packs::Runtime g_packRuntime;
    std::atomic<bool> g_packApplying{false};
    std::atomic<bool> g_packSaveUnconfirmed{false};

    struct PackBaseline
    {
        unsigned generation{};
        uintptr_t options{};
        std::wstring path;
        packs::Selection selection;

        bool Current() const noexcept
        {
            try
            {
                return generation == g_packGeneration.load() && g_packsEnabled.load() &&
                    options && options == g_sneakOptions.load() && CurrentSneakPath(options) == path;
            }
            catch (...) { return false; }
        }
    };
    std::mutex g_packBaselineMutex;
    std::shared_ptr<PackBaseline> g_packBaseline;
    // Publish the value snapshot with Requested. The worker owns it from
    // Save through completion. No UI, row or serializer pointer is retained.
    struct NativePackChange
    {
        std::shared_ptr<const PackBaseline> baseline;
        packs::native::Session session;
        packs::native::Snapshot snapshot;
        packs::SavedSelection written;
        ULONGLONG captured{};
        bool committed{};

        bool InvalidOwner() const noexcept
        {
            try
            {
                return g_workerState != WorkerActive || !g_packSettingsReady.load() ||
                    !baseline || !baseline->Current() || !session.Current();
            }
            catch (...) { return true; }
        }

        bool Cancelled() const noexcept
        {
            return GetTickCount64() - captured >= packs::kSelectionTimeoutMs || InvalidOwner();
        }

        packs::Phase Save(const std::wstring& roaming, bool (*cancelled)())
        {
            if (!baseline || cancelled()) return packs::Phase::Refused;
            // The immutable baseline can predate the native page opening.
            // Keep the exact pre-write bytes for both backup and cancellation.
            auto current = std::make_shared<PackBaseline>(*baseline);
            packs::native::RefreshFormatting(current->selection);
            baseline = std::move(current);
            written = packs::native::SaveSnapshot(roaming, baseline->path,
                baseline->selection, std::move(snapshot), cancelled);
            if (cancelled()) return packs::Phase::Refused;
            committed = true;
            return packs::Phase::Written;
        }

        void Retire()
        {
            // A completed user save is independent of renderer readiness.
            // Roll back only a cancellation during the write transaction.
            if (!committed && baseline && written.reader)
            {
                packs::Restore(baseline->selection, written);
                g_packSaveUnconfirmed.store(true);
            }
            *this = {};
        }
    } g_packChange;
    // The following context is confined to the verified game window thread.
    struct PackContext
    {
        packs::native::Session session;
        std::shared_ptr<const PackBaseline> baseline;
        unsigned generation{};
        ULONGLONG checked{}, moved{}, saving{};
    } g_packContext;

    // Only reconsider the generated branch when the native pregame test failed.
    // Scope the exception to the one controller, owner and window thread.
    bool __fastcall NativePackGate(uintptr_t owner, packs::native::Gate gate, uintptr_t caller, uintptr_t callback) noexcept
    {
        using namespace packs::native;
        try
        {
            const auto host = menupresent::window.load();
            if (!g_packSettingsReady.load() || !g_packsEnabled.load() || g_workerState != WorkerActive ||
                !host || GetWindowThreadProcessId(host, nullptr) != GetCurrentThreadId() || !MenuFocused(host) ||
                g_menuOpen.load() || g_packApplying.load() || !g_autoReqExactBuild) return false;
            auto& context = g_packContext;
            const auto now = GetTickCount64();
            if (!context.checked || now - context.checked > 1000 || context.generation != g_packGeneration.load() ||
                !context.session.Current() || !Owned(owner, context.session.client)) return false;
            if (!context.baseline || !context.baseline->Current() ||
                !packs::profile::Matches(g_gameModuleBase)) return false;
            const auto manager = context.session.manager;
            if (gate == Gate::Available || gate == Gate::Selected || gate == Gate::Move)
            {
                if (!Global(owner, manager)) return false;
                if (gate == Gate::Selected) return true;
                uintptr_t controller{};
                if (!Field(callback, 8, controller) || controller != owner) return false;
                if (gate == Gate::Available)
                    return caller == g_gameModuleBase + 0x692DA20 && screens::Type(callback, 0x105769B0);
                if (!screens::Type(callback, 0x10576A88)) return false;
                context.moved = now;
                g_packSaveUnconfirmed.store(true);
                return true; // Observe only. The native action still makes its own decision.
            }
            if (gate != Gate::Exit || !context.moved || now - context.moved > 300000) return false;
            context.moved = 0;
            uintptr_t general{};
            uint32_t type{};
            uint16_t flags{};
            Snapshot captured;
            if (!screens::Type(owner, 0x1055B2B0) || !Field(owner, 0xDB0, type) || type ||
                !Field(owner, 0x1089, flags) || flags || !Field(owner, 0x14E0, general) ||
                !Owned(general, context.session.client) ||
                !Selection(general, manager, context.baseline->selection.file, captured) ||
                !context.session.Current() || !context.baseline->Current()) return false;
            context.saving = now;
            g_packChange.baseline = context.baseline;
            g_packChange.session = context.session;
            g_packChange.snapshot = std::move(captured);
            g_packChange.captured = now;
            g_packRequest.client = context.session.client;
            g_packApplying.store(true);
            g_packRequest.phase.store(packs::Phase::Requested);
            return false; // Preserve gameplay's skip of the native file writer.
        }
        catch (...) { return false; }
    }

    void LogPackDecision(const char* reason)
    {
        if (g_statusLogPath.empty()) return;
        char line[120]{};
        const int length = sprintf_s(line, "event=%s time_ms=%llu\r\n", reason, GetTickCount64());
        if (length > 0) g_diagnosticWriter.Submit(g_statusLogPath.c_str(), line, size_t(length));
    }

    // Only the settings poller scans manifests and opens selection files.
    void PollNativePacks()
    {
        using packs::Phase;
        const auto phase = g_packRequest.phase.load();
        if (phase == Phase::Written || phase == Phase::Requested) return;
        if (phase == Phase::Save)
        {
            try
            {
                const auto next = g_packChange.Save(packs::Roaming(), [] { return g_packChange.Cancelled(); });
                if (next == Phase::Written) g_packSaveUnconfirmed.store(false);
                LogPackDecision(next == Phase::Written ? "packs-selection-written" : "packs-save-cancelled");
                g_packRequest.phase.store(next);
                return;
            }
            catch (const packs::ScanError&) { LogPackDecision("packs-selection-mismatch"); }
            catch (const packs::TextureError&) { LogPackDecision("packs-texture-rejected"); }
            catch (...) { LogPackDecision("packs-save-failed"); }
            g_packRequest.phase.store(Phase::Refused);
            return;
        }
        if (phase != Phase::Idle)
        {
            g_packChange.Retire();
            if (phase == Phase::Resuming) return;
            ++g_packGeneration;
            g_packRequest.phase.store(Phase::Idle);
            g_packApplying.store(false);
        }
        std::shared_ptr<PackBaseline> next;
        try
        {
            if (g_packsEnabled.load() && g_packSettingsReady.load())
            {
                // This worker is the sole publisher. Game updates take a
                // short try-lock to acquire a complete, immutable baseline.
                if (g_packBaseline && g_packBaseline->Current()) return;
                auto candidate = std::make_shared<PackBaseline>();
                candidate->generation = g_packGeneration.load();
                candidate->options = g_sneakOptions.load();
                candidate->path = CurrentSneakPath(candidate->options);
                if (candidate->path.empty()) throw packs::ScanError{};
                candidate->selection = packs::Scan(packs::Roaming(), candidate->path);
                const auto& file = candidate->selection.file;
                if (candidate->selection.ready && candidate->Current() && sneak::SameOptionsPath(candidate->path,
                    file.substr(0, file.find_last_of(L'\\') + 1) + L"options.txt")) next = std::move(candidate);
            }
        }
        catch (...) {}
        std::lock_guard lock(g_packBaselineMutex);
        if (!g_packApplying.load()) g_packBaseline = std::move(next);
    }

    void UpdatePacks(uintptr_t game, uintptr_t caller)
    {
        using packs::Phase;
        auto& request = g_packRequest;
        auto phase = request.phase.load();
        if (caller != g_gameModuleBase + fpsprofile::kUpdateCallerRva +
            fpsprofile::kUpdateCallOffset + fpsprofile::kUpdateCallLength) return;
        const char* reason = "packs-session-changed";
        const HWND host = menupresent::window.load();
        if (!host || GetWindowThreadProcessId(host, nullptr) != GetCurrentThreadId()) return;
        auto& context = g_packContext;
        const auto now = GetTickCount64();
        const bool active = g_autoReqExactBuild && g_workerState == WorkerActive &&
            nametag::Matches(g_gameModuleBase + fpsprofile::kUpdateCallerRva,
                fpsprofile::kUpdateCaller.data(), fpsprofile::kUpdateCaller.size()) &&
            nametag::Matches(g_gameModuleBase + fpsprofile::kMinecraftGameUpdateRva,
                g_minecraftGameUpdateReplacement.data(), g_minecraftGameUpdateReplacement.size());
        if (phase == Phase::Idle)
        {
            if (!active || !g_packsEnabled.load() || !g_packSettingsReady.load())
            {
                if (context.moved)
                {
                    ++g_packGeneration;
                    g_fpsCounter.RequestSettingsPoll();
                }
                context = {};
                return;
            }
            if (context.generation != g_packGeneration.load()) context = {};
            if (context.checked && (!context.session.Current() || now - context.checked > 1000 ||
                (context.moved && (now - context.moved > 300000 || screens::AllowsShortcuts()))))
            {
                ++g_packGeneration;
                context = {};
                g_fpsCounter.RequestSettingsPoll();
            }
            if (!context.baseline || !context.baseline->Current())
            {
                std::unique_lock lock(g_packBaselineMutex, std::try_to_lock);
                if (!lock) return;
                context.baseline = g_packBaseline;
                if (context.moved)
                {
                    context = {};
                    return;
                }
            }
            if (context.checked && now - context.checked < 500) return;
            if (!context.session.Read(game) || !g_packRuntime.CanOpenSettings(g_gameModuleBase, game, reason))
            {
                if (context.checked) ++g_packGeneration;
                context = {};
                return;
            }
            context.checked = now;
            context.generation = g_packGeneration.load();
            return;
        }
        if (phase != Phase::Requested && phase != Phase::Written && phase != Phase::Resuming) return;
        bool valid = active && context.session.game == game && context.session.Current() &&
            context.session.client == request.client;
        if (phase != Phase::Resuming)
            valid = valid && g_packsEnabled.load() && context.generation == g_packGeneration.load() &&
                context.saving && !g_packChange.InvalidOwner();
        const bool gameplay = valid && phase == Phase::Written && !g_menuOpen.load() &&
            MenuFocused(host) && screens::AllowsShortcuts();
        const auto next = valid ? g_packRuntime.Advance(request, g_gameModuleBase, game,
            now - context.saving, gameplay, reason) : (phase == Phase::Resuming ? Phase::TimedOut : Phase::Refused);
        if (next == phase) return;
        LogPackDecision(reason);
        request.phase.store(next);
        g_fpsCounter.RequestSettingsPoll();
    }

    void __fastcall CountMinecraftGameUpdate(void* game)
    {
        InterlockedIncrement(&g_fpsHookCallbacks);
        g_fpsCounter.NoteFrame();
        const MinecraftGameUpdateFunction original = g_originalMinecraftGameUpdate;
        if (original != nullptr)
        {
            original(game);
            if (g_packApplying.load() || g_packsEnabled.load()) UpdatePacks(reinterpret_cast<uintptr_t>(game), reinterpret_cast<uintptr_t>(_ReturnAddress()));
            hiveevents::Update(reinterpret_cast<uintptr_t>(game), reinterpret_cast<uintptr_t>(_ReturnAddress()));
        }
        InterlockedDecrement(&g_fpsHookCallbacks);
    }

    bool InstallMinecraftGameUpdateHook()
    {
        if (!g_supportedBuild || g_minecraftGameUpdateTarget != nullptr) return false;
        if (!fpsprofile::Matches(g_gameModuleBase))
        {
            LogZoomStatus("fps-update-profile-rejected", true);
            return false;
        }
        void* target = reinterpret_cast<void*>(g_gameModuleBase + fpsprofile::kMinecraftGameUpdateRva);
        MEMORY_BASIC_INFORMATION memory{};
        if (VirtualQuery(target, &memory, sizeof(memory)) == 0 || memory.Type != MEM_IMAGE ||
            memory.AllocationBase != reinterpret_cast<void*>(g_gameModuleBase) ||
            (memory.Protect & 0xFF) != PAGE_EXECUTE_READ)
        {
            LogZoomStatus("fps-update-target-rejected", true);
            return false;
        }
        const MH_STATUS initialization = MH_Initialize();
        if (initialization == MH_OK) g_minHookInitializedByUs = true;
        if (initialization != MH_OK && initialization != MH_ERROR_ALREADY_INITIALIZED) return false;

        const MH_STATUS created = MH_CreateHook(target, reinterpret_cast<void*>(&CountMinecraftGameUpdate),
            reinterpret_cast<void**>(&g_originalMinecraftGameUpdate));
        if (created != MH_OK)
        {
            LogZoomStatus("fps-update-hook-create-failed", true);
            return false;
        }
        if (MH_EnableHook(target) != MH_OK)
        {
            // Enable can relocate threads before a protection failure. Retain
            // the allocation until the normal teardown verifies it is drained.
            g_minecraftGameUpdateTarget = target;
            g_minecraftGameUpdateDisabled = true;
            LogZoomStatus("fps-update-hook-enable-failed", true);
            return false;
        }
        g_minecraftGameUpdateTarget = target;
        SIZE_T bytesRead = 0;
        g_minecraftGameUpdateReplacementVerified = ReadProcessMemory(GetCurrentProcess(), target,
            g_minecraftGameUpdateReplacement.data(), g_minecraftGameUpdateReplacement.size(), &bytesRead) != FALSE &&
            bytesRead == g_minecraftGameUpdateReplacement.size();
        if (!g_minecraftGameUpdateReplacementVerified)
            LogZoomStatus("fps-update-hook-patch-unverified", true);
        else LogZoomStatus("fps-counter-ready");
        return g_minecraftGameUpdateReplacementVerified;
    }

    bool RestoreMinecraftGameUpdateHook()
    {
        if (g_minecraftGameUpdateTarget == nullptr) return true;
        const uintptr_t address = reinterpret_cast<uintptr_t>(g_minecraftGameUpdateTarget);
        if (!g_minecraftGameUpdateDisabled)
        {
            if (!g_minecraftGameUpdateReplacementVerified || !nametag::Matches(address,
                g_minecraftGameUpdateReplacement.data(), g_minecraftGameUpdateReplacement.size())) return false;
            if (MH_DisableHook(g_minecraftGameUpdateTarget) != MH_OK) return false;
            g_minecraftGameUpdateDisabled = true;
        }
        if (!nametag::Matches(address, fpsprofile::kMinecraftGameUpdateEntry.data(),
            fpsprofile::kMinecraftGameUpdateEntry.size()) ||
            InterlockedCompareExchange(&g_fpsHookCallbacks, 0, 0) != 0) return false;

        MEMORY_BASIC_INFORMATION trampolineMemory{};
        if (g_originalMinecraftGameUpdate == nullptr ||
            VirtualQuery(reinterpret_cast<void*>(g_originalMinecraftGameUpdate), &trampolineMemory,
                sizeof(trampolineMemory)) == 0 || trampolineMemory.State != MEM_COMMIT) return false;
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_module);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
            reinterpret_cast<uintptr_t>(g_module) + dos->e_lfanew);
        {
            // The callback count excludes the relay and detour epilogue. Check
            // both the module and the trampoline's entire committed region.
            nametag::FrozenThreads frozen;
            if (!frozen.Freeze() || !frozen.Outside(reinterpret_cast<uintptr_t>(g_module),
                nt->OptionalHeader.SizeOfImage) ||
                !frozen.Outside(reinterpret_cast<uintptr_t>(trampolineMemory.BaseAddress),
                    trampolineMemory.RegionSize) ||
                InterlockedCompareExchange(&g_fpsHookCallbacks, 0, 0) != 0) return false;
        }
        if (MH_RemoveHook(g_minecraftGameUpdateTarget) != MH_OK) return false;
        g_minecraftGameUpdateTarget = nullptr;
        g_originalMinecraftGameUpdate = nullptr;
        g_minecraftGameUpdateReplacementVerified = false;
        g_minecraftGameUpdateDisabled = false;
        LogZoomStatus("fps-update-hook-restored");
        return true;
    }

    void InstallNativeMouseWheelHooks()
    {
        if (!g_supportedBuild || (g_nativeMouseWheelTarget != nullptr && g_nativeMouseEventTarget != nullptr))
            return;
        const MH_STATUS initialization = MH_Initialize();
        if (initialization == MH_OK) g_minHookInitializedByUs = true;
        if (initialization != MH_OK && initialization != MH_ERROR_ALREADY_INITIALIZED) return;

        struct Hook
        {
            uintptr_t rva;
            void* detour;
            void** original;
            void** installed;
            unsigned int index;
        };
        Hook hooks[] = {
            { 0xB4CDA0, reinterpret_cast<void*>(&FilteredNativeMouseWheel),
                reinterpret_cast<void**>(&g_originalNativeMouseWheel), &g_nativeMouseWheelTarget, 0 },
            { 0xF4A630, reinterpret_cast<void*>(&FilteredNativeMouseEvent),
                reinterpret_cast<void**>(&g_originalNativeMouseEvent), &g_nativeMouseEventTarget, 1 }
        };
        for (const Hook& hook : hooks)
        {
            if (*hook.installed != nullptr) continue;
            void* target = reinterpret_cast<void*>(g_gameModuleBase + hook.rva);
            if (!nametag::Matches(reinterpret_cast<uintptr_t>(target), kNativeMouseEntries[hook.index], 16))
            {
                LogZoomStatus("native-mouse-wheel-profile-changed");
                continue;
            }
            const MH_STATUS created = MH_CreateHook(target, hook.detour, hook.original);
            if (created == MH_OK && MH_EnableHook(target) == MH_OK)
            {
                *hook.installed = target;
                NativeMouseHookState& state = g_nativeMouseHookStates[hook.index];
                state.replacementVerified = nametag::Read(reinterpret_cast<uintptr_t>(target),
                    state.replacement.data(), state.replacement.size());
            }
            else
            {
                if (created == MH_OK) MH_RemoveHook(target);
                *hook.original = nullptr;
                LogZoomStatus("native-mouse-wheel-hook-failed");
            }
        }
        if (g_nativeMouseWheelTarget != nullptr && g_nativeMouseEventTarget != nullptr &&
            g_nativeMouseHookStates[0].replacementVerified && g_nativeMouseHookStates[1].replacementVerified)
            LogZoomStatus("native-mouse-wheel-hooks-ready");
    }

    bool RestoreNativeMouseWheelHooks()
    {
        if (g_nativeMouseWheelTarget == nullptr && g_nativeMouseEventTarget == nullptr) return true;
        void** targets[] = { &g_nativeMouseWheelTarget, &g_nativeMouseEventTarget };
        for (unsigned int index = 0; index < std::size(targets); ++index)
        {
            if (*targets[index] == nullptr) continue;
            NativeMouseHookState& state = g_nativeMouseHookStates[index];
            const uintptr_t address = reinterpret_cast<uintptr_t>(*targets[index]);
            if (!state.disabled)
            {
                // Refuse a foreign patch instead of overwriting it on exit.
                if (!state.replacementVerified || !nametag::Matches(address,
                    state.replacement.data(), state.replacement.size())) return false;
                if (MH_DisableHook(*targets[index]) != MH_OK) return false;
                state.disabled = true;
            }
            if (!nametag::Matches(address, kNativeMouseEntries[index], 16)) return false;
        }
        if (InterlockedCompareExchange(&g_nativeMouseCallbacks, 0, 0) != 0) return false;
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_module);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
            reinterpret_cast<uintptr_t>(g_module) + dos->e_lfanew);
        {
            // Check callback entry/epilogue too, where the counter can be zero.
            // No allocation, logging or CRT calls while threads are frozen.
            nametag::FrozenThreads frozen;
            if (!frozen.Freeze() || !frozen.Outside(reinterpret_cast<uintptr_t>(g_module),
                nt->OptionalHeader.SizeOfImage) ||
                InterlockedCompareExchange(&g_nativeMouseCallbacks, 0, 0) != 0) return false;
        }
        for (void** target : targets)
        {
            if (*target == nullptr) continue;
            if (MH_RemoveHook(*target) != MH_OK) return false;
            *target = nullptr;
        }
        g_originalNativeMouseWheel = nullptr;
        g_originalNativeMouseEvent = nullptr;
        LogZoomStatus("native-mouse-wheel-hooks-restored");
        return true;
    }

    bool STDMETHODCALLTYPE FilteredGameInputGetMouseState(IGameInputReading* reading, GameInputMouseState* state)
    {
        InputCallback callback;
        if (g_originalGameInputGetMouseState == nullptr) return false;
        const bool result = g_originalGameInputGetMouseState(reading, state);
        if (result && state != nullptr) NoteGameInputMouseRead(reading);
        return result;
    }

    bool STDMETHODCALLTYPE FilteredGameInputV2GetMouseState(void* reading, GameInputMouseStateV2Compat* state)
    {
        InputCallback callback;
        if (g_originalGameInputV2GetMouseState == nullptr) return false;
        const bool result = g_originalGameInputV2GetMouseState(reading, state);
        if (result && state != nullptr)
        {
            NoteGameInputMouseRead(static_cast<IUnknown*>(reading));
        }
        return result;
    }

    uint32_t FilterZoomKey(GameInputKeyState* stateArray, uint32_t stateArrayCount, uint32_t validCount,
        bool shortcutsAllowed)
    {
        static volatile LONG suppressedLogged = 0;
        const int zoomKey = g_liveZoomKey.load();
        if (stateArray == nullptr || !g_zoomEnabled.load() || !shortcutsAllowed ||
            ShortcutNeedsRelease(zoomKey)) return validCount;

        const uint32_t boundedCount = (std::min)(stateArrayCount, validCount);
        for (uint32_t index = 0; index < boundedCount; ++index)
        {
            if (stateArray[index].virtualKey != static_cast<uint8_t>(zoomKey)) continue;
            if (index + 1 < boundedCount)
            {
                std::memmove(&stateArray[index], &stateArray[index + 1],
                    (boundedCount - index - 1) * sizeof(GameInputKeyState));
            }
            if (InterlockedCompareExchange(&suppressedLogged, 1, 0) == 0)
            {
                LogZoomStatus("gameinput-zoom-key-suppressed");
            }
            return validCount - 1;
        }
        return validCount;
    }

    uint32_t FilterZoomKey(GameInputKeyState* stateArray, uint32_t stateArrayCount, uint32_t validCount)
    {
        if (stateArray == nullptr) return validCount;
        const uint32_t count = (std::min)(stateArrayCount, validCount);
        for (uint32_t i = 0; i < count; ++i)
        {
            if (stateArray[i].virtualKey == static_cast<uint8_t>(g_liveZoomKey.load()))
                return FilterZoomKey(stateArray, stateArrayCount, validCount,
                    ModuleShortcutsAllowed(g_trackedGameWindow));
        }
        return validCount;
    }

    uint32_t STDMETHODCALLTYPE FilteredGameInputGetKeyState(IGameInputReading* reading,
        uint32_t stateArrayCount, GameInputKeyState* stateArray)
    {
        InputCallback callback;
        if (g_originalGameInputGetKeyState == nullptr) return 0;
        if (MenuCapturesGameCall(reinterpret_cast<uintptr_t>(_ReturnAddress()))) return 0;
        const uint32_t validCount = g_originalGameInputGetKeyState(reading, stateArrayCount, stateArray);
        return FilterZoomKey(stateArray, stateArrayCount, validCount);
    }

    uint32_t STDMETHODCALLTYPE FilteredGameInputV2GetKeyState(void* reading,
        uint32_t stateArrayCount, GameInputKeyState* stateArray)
    {
        InputCallback callback;
        if (g_originalGameInputV2GetKeyState == nullptr) return 0;
        if (MenuCapturesGameCall(reinterpret_cast<uintptr_t>(_ReturnAddress()))) return 0;
        static volatile LONG calledLogged = 0;
        if (InterlockedCompareExchange(&calledLogged, 1, 0) == 0)
            LogZoomStatus("gameinput-v2-key-state-called");
        const uint32_t validCount = g_originalGameInputV2GetKeyState(reading, stateArrayCount, stateArray);
        return FilterZoomKey(stateArray, stateArrayCount, validCount);
    }

    bool ShouldHideZoomKeyFromGame(bool shortcutsAllowed, int zoomKey = g_liveZoomKey.load())
    {
        return g_zoomEnabled.load() && zoomKey > 0 && zoomKey <= 0xFF &&
            shortcutsAllowed && !ShortcutNeedsRelease(zoomKey);
    }

    bool ShouldHideZoomKeyFromGame(int zoomKey)
    {
        return ShouldHideZoomKeyFromGame(ModuleShortcutsAllowed(g_trackedGameWindow), zoomKey);
    }

    SHORT WINAPI FilteredGetAsyncKeyState(int virtualKey)
    {
        InputCallback callback;
        if (g_originalGetAsyncKeyState == nullptr) return 0;
        if (MenuCapturesGameCall(reinterpret_cast<uintptr_t>(_ReturnAddress()))) return 0;
        if (virtualKey == g_liveZoomKey.load() && ShouldHideZoomKeyFromGame(virtualKey))
        {
            static volatile LONG logged = 0;
            if (InterlockedCompareExchange(&logged, 1, 0) == 0)
                LogZoomStatus("getasynckeystate-zoom-key-suppressed");
            return 0;
        }
        return g_originalGetAsyncKeyState(virtualKey);
    }

    SHORT WINAPI FilteredGetKeyState(int virtualKey)
    {
        InputCallback callback;
        if (g_originalGetKeyState == nullptr) return 0;
        if (MenuCapturesGameCall(reinterpret_cast<uintptr_t>(_ReturnAddress()))) return 0;
        if (virtualKey == g_liveZoomKey.load() && ShouldHideZoomKeyFromGame(virtualKey))
        {
            static volatile LONG logged = 0;
            if (InterlockedCompareExchange(&logged, 1, 0) == 0)
                LogZoomStatus("getkeystate-zoom-key-suppressed");
            return 0;
        }
        return g_originalGetKeyState(virtualKey);
    }

    BOOL WINAPI FilteredGetKeyboardState(PBYTE state)
    {
        InputCallback callback;
        if (g_originalGetKeyboardState == nullptr) return FALSE;
        const BOOL result = g_originalGetKeyboardState(state);
        if (result && state && MenuCapturesGameCall(reinterpret_cast<uintptr_t>(_ReturnAddress())))
        {
            std::fill_n(state, 256, BYTE{});
            return result;
        }
        const int zoomKey = g_liveZoomKey.load();
        if (result && state != nullptr && zoomKey > 0 && zoomKey <= 0xFF &&
            (state[zoomKey] & 0x80) != 0 && ShouldHideZoomKeyFromGame(zoomKey))
        {
            static volatile LONG logged = 0;
            state[zoomKey] = 0;
            if (InterlockedCompareExchange(&logged, 1, 0) == 0)
                LogZoomStatus("getkeyboardstate-zoom-key-suppressed");
        }
        return result;
    }

    void InstallKeyboardStateApiHooks()
    {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32 == nullptr) return;
        const MH_STATUS initialization = MH_Initialize();
        if (initialization == MH_OK) g_minHookInitializedByUs = true;
        if (initialization != MH_OK && initialization != MH_ERROR_ALREADY_INITIALIZED) return;

        const auto install = [&](InputHook& hook, const char* name, auto detour, auto& original,
            const char* installedEvent, const char* failedEvent)
        {
            if (hook.entry.target) return;
            void* target = reinterpret_cast<void*>(GetProcAddress(user32, name));
            if (!target) return;
            LogZoomStatus(hook.Install(target, reinterpret_cast<void*>(detour), original) ? installedEvent : failedEvent);
        };
        install(g_asyncKey, "GetAsyncKeyState", &FilteredGetAsyncKeyState, g_originalGetAsyncKeyState,
            "getasynckeystate-hooked", "getasynckeystate-hook-failed");
        install(g_keyState, "GetKeyState", &FilteredGetKeyState, g_originalGetKeyState,
            "getkeystate-hooked", "getkeystate-hook-failed");
        install(g_keyboardState, "GetKeyboardState", &FilteredGetKeyboardState, g_originalGetKeyboardState,
            "getkeyboardstate-hooked", "getkeyboardstate-hook-failed");
    }

    bool PatchGameInputReading(IGameInputReading* reading, bool allowV0)
    {
        if (reading == nullptr) return false;

        void* v2Reading = nullptr;
        if (SUCCEEDED(reading->QueryInterface(kGameInputReadingV2Iid, &v2Reading)) && v2Reading != nullptr)
        {
            void** v2Vtable = *reinterpret_cast<void***>(v2Reading);
            void* v2Target = v2Vtable[kGameInputV2GetMouseStateVtableIndex];
            if (v2Target != nullptr && !g_mouseReadingV2.entry.target)
            {
                const MH_STATUS initialization = MH_Initialize();
                if (initialization == MH_OK) g_minHookInitializedByUs = true;
                if (initialization == MH_OK || initialization == MH_ERROR_ALREADY_INITIALIZED)
                {
                    const bool ready = g_mouseReadingV2.Install(v2Target,
                        reinterpret_cast<void*>(&FilteredGameInputV2GetMouseState), g_originalGameInputV2GetMouseState);
                    LogZoomStatus(ready ? "gameinput-v2-interface-hooked" : "gameinput-v2-inline-hook-failed");
                }
                else
                {
                    LogZoomStatus("gameinput-v2-inline-hook-init-failed");
                }
            }
            void* v2KeyTarget = v2Vtable[kGameInputV2GetKeyStateVtableIndex];
            if (v2KeyTarget != nullptr && !g_keysV2.entry.target)
            {
                const MH_STATUS initialization = MH_Initialize();
                if (initialization == MH_OK) g_minHookInitializedByUs = true;
                if (initialization == MH_OK || initialization == MH_ERROR_ALREADY_INITIALIZED)
                {
                    const bool ready = g_keysV2.Install(v2KeyTarget,
                        reinterpret_cast<void*>(&FilteredGameInputV2GetKeyState), g_originalGameInputV2GetKeyState);
                    LogZoomStatus(ready ? "gameinput-v2-keyboard-hooked" : "gameinput-v2-keyboard-hook-failed");
                }
                else
                {
                    LogZoomStatus("gameinput-v2-keyboard-hook-init-failed");
                }
            }
            static_cast<IUnknown*>(v2Reading)->Release();
            if (!allowV0 ||
                (g_mouseReadingV2.Ready() && g_keysV2.Ready()))
            {
                return g_mouseReadingV2.Ready() || g_keysV2.Ready();
            }
        }
        else
        {
            static volatile LONG v2UnavailableLogged = 0;
            if (InterlockedCompareExchange(&v2UnavailableLogged, 1, 0) == 0)
            {
                LogZoomStatus("gameinput-v2-interface-unavailable");
            }
        }
        if (!allowV0) return false;

        void** vtable = *reinterpret_cast<void***>(reading);
        const MH_STATUS initialization = MH_Initialize();
        if (initialization == MH_OK) g_minHookInitializedByUs = true;
        if (initialization != MH_OK && initialization != MH_ERROR_ALREADY_INITIALIZED)
        {
            LogZoomStatus("gameinput-inline-hook-init-failed");
            return false;
        }

        void* mouseTarget = vtable[kGameInputV0GetMouseStateVtableIndex];
        if (mouseTarget != nullptr && !g_mouseReadingV0.entry.target)
        {
            const bool ready = g_mouseReadingV0.Install(mouseTarget,
                reinterpret_cast<void*>(&FilteredGameInputGetMouseState), g_originalGameInputGetMouseState);
            LogZoomStatus(ready ? "gameinput-inline-hooked" : "gameinput-inline-hook-failed");
        }

        void* keyTarget = vtable[kGameInputV0GetKeyStateVtableIndex];
        if (keyTarget != nullptr && !g_keysV0.entry.target)
        {
            const bool ready = g_keysV0.Install(keyTarget,
                reinterpret_cast<void*>(&FilteredGameInputGetKeyState), g_originalGameInputGetKeyState);
            LogZoomStatus(ready ? "gameinput-keyboard-hooked" : "gameinput-keyboard-hook-failed");
        }
        return g_mouseReadingV0.Ready() || g_keysV0.Ready();
    }

    bool GameInputReady(bool allowV0)
    {
        // A compatibility DLL can provide V0 readings while the game is
        // still starting. Menu readiness specifically needs the V2 keyboard.
        return (g_mouseReadingV2.Ready() && g_keysV2.Ready()) ||
            (allowV0 && g_mouseReadingV0.Ready() && g_keysV0.Ready());
    }

    bool InstallGameInputApiHooks()
    {
        InstallNativeMouseWheelHooks();
        InstallKeyboardStateApiHooks();
        if (GameInputReady(false)) return false;

        HMODULE modules[] = { GetModuleHandleW(L"GameInput.dll"), GetModuleHandleW(L"GameInputRedist.dll") };
        auto tryModules = [&](bool allowV0)
        {
            for (SIZE_T index = 0; index < _countof(modules); ++index)
            {
                HMODULE module = modules[index];
                if (module == nullptr || (index > 0 && module == modules[0])) continue;
                const auto create = reinterpret_cast<GameInputCreateFunction>(
                    GetProcAddress(module, "GameInputCreate"));
                if (create == nullptr) continue;

                IGameInput* gameInput = nullptr;
                const HRESULT result = create(&gameInput);
                if (FAILED(result) || gameInput == nullptr) continue;
                IGameInputReading* mouseReading = nullptr;
                const HRESULT readingResult = gameInput->GetCurrentReading(GameInputKindMouse, nullptr, &mouseReading);
                if (SUCCEEDED(readingResult) && mouseReading != nullptr)
                {
                    PatchGameInputReading(mouseReading, allowV0);
                    mouseReading->Release();
                }
                IGameInputReading* keyboardReading = nullptr;
                const HRESULT keyboardResult = gameInput->GetCurrentReading(
                    GameInputKindKeyboard, nullptr, &keyboardReading);
                if (SUCCEEDED(keyboardResult) && keyboardReading != nullptr)
                {
                    PatchGameInputReading(keyboardReading, allowV0);
                    keyboardReading->Release();
                }
                gameInput->Release();
                if (GameInputReady(allowV0)) return true;
            }
            return false;
        };

        // Bedrock GDK uses GameInput V2. Try V2 across all loaded runtimes
        // before accepting a legacy V0 reading from a compatibility DLL.
        if (tryModules(false)) return true;
        return !GameInputReady(true) && tryModules(true);
    }

    bool RestoreInputImports();

    bool RestoreInputHooks(HMODULE module, SIZE_T moduleSize)
    {
        const bool importsRestored = RestoreInputImports();
        // Disable every entry before draining. An in-flight GameInput or
        // Win32 call may still be returning to us from outside the module.
        InputHook* hooks[]{&g_mouseReadingV0, &g_mouseReadingV2, &g_keysV0, &g_keysV2,
            &g_rawData, &g_rawBuffer, &g_asyncKey, &g_keyState, &g_keyboardState};
        bool disabled = true;
        for (auto* hook : hooks)
            if (!hook->Disable()) disabled = false;
        // A pending import can still call its original. Disable independent
        // entries now, but retain callable state until all paths are closed.
        if (!importsRestored || !disabled || InterlockedCompareExchange(&g_inputCallbacks, 0, 0)) return false;
        MEMORY_BASIC_INFORMATION regions[std::size(hooks)]{};
        size_t count = 0;
        for (const auto* hook : hooks)
        {
            if (!hook->entry.target) continue;
            auto& memory = regions[count++];
            if (!VirtualQuery(hook->entry.trampoline, &memory, sizeof(memory)) || memory.State != MEM_COMMIT)
                return false;
        }
        {
            // Cover the relay, entry and epilogue outside the counted scope.
            // Check every region before freeing any trampoline.
            nametag::FrozenThreads frozen;
            if (!frozen.Freeze() || !frozen.Outside(reinterpret_cast<uintptr_t>(module), moduleSize) ||
                InterlockedCompareExchange(&g_inputCallbacks, 0, 0)) return false;
            for (size_t i = 0; i < count; ++i)
                if (!frozen.Outside(reinterpret_cast<uintptr_t>(regions[i].BaseAddress), regions[i].RegionSize))
                    return false;
        }
        return g_asyncKey.Remove(g_originalGetAsyncKeyState) &&
            g_keyState.Remove(g_originalGetKeyState) && g_keyboardState.Remove(g_originalGetKeyboardState) &&
            g_rawData.Remove(g_originalGetRawInputData) && g_rawBuffer.Remove(g_originalGetRawInputBuffer) &&
            g_keysV0.Remove(g_originalGameInputGetKeyState) && g_keysV2.Remove(g_originalGameInputV2GetKeyState) &&
            g_mouseReadingV0.Remove(g_originalGameInputGetMouseState) &&
            g_mouseReadingV2.Remove(g_originalGameInputV2GetMouseState);
    }

    bool RestoreInputImport(ImportAddressPatch& patch)
    {
        MEMORY_BASIC_INFORMATION memory{};
        uintptr_t entry = 0;
        if (!InputImportPage(patch.slot, patch.owner, memory)) return false;
        if (patch.installed && (!nametag::Read(reinterpret_cast<uintptr_t>(patch.slot), &entry, sizeof(entry)) ||
            (entry != patch.original && entry != reinterpret_cast<uintptr_t>(patch.replacement)))) return false;

        // Only a failed protection restore gives us a reason to change a
        // later page back. An unrelated writer can share this import page.
        if (memory.Protect == patch.pendingProtection) patch.pendingProtection = 0;
        if (patch.pendingProtection && memory.Protect != PAGE_READWRITE) return false;
        bool restored = !patch.installed || entry == patch.original;
        if (!restored)
        {
            DWORD priorProtection = PAGE_READWRITE;
            if (memory.Protect != PAGE_READWRITE)
            {
                if (!VirtualProtect(patch.slot, sizeof(entry), PAGE_READWRITE, &priorProtection)) return false;
                if (priorProtection != PAGE_READWRITE) patch.pendingProtection = priorProtection;
            }
            if (priorProtection == memory.Protect)
            {
                const auto original = reinterpret_cast<void*>(patch.original);
                const auto prior = InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(patch.slot),
                    original, patch.replacement);
                restored = prior == patch.replacement || prior == original;
            }
        }
        return RestoreInputProtection(patch) && restored;
    }

    bool RestoreInputImports()
    {
        // Preserve pending records in order, including their module references.
        unsigned int pending = 0;
        for (unsigned int i = 0; i < g_inputImportPatchCount; ++i)
        {
            auto patch = std::exchange(g_inputImportPatches[i], {});
            if (RestoreInputImport(patch)) FreeLibrary(patch.owner);
            else g_inputImportPatches[pending++] = patch;
        }
        g_inputImportPatchCount = pending;
        return pending == 0;
    }

    unsigned int PatchRawInputImports(HMODULE module)
    {
        if (module == nullptr) return 0;
        unsigned int patched = 0;
        __try
        {
            auto* base = reinterpret_cast<BYTE*>(module);
            auto* dos = reinterpret_cast<PIMAGE_DOS_HEADER>(base);
            if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return 0;
            auto* nt = reinterpret_cast<PIMAGE_NT_HEADERS64>(base + dos->e_lfanew);
            if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
                return 0;

            const IMAGE_DATA_DIRECTORY imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
            if (imports.VirtualAddress == 0 || imports.Size < sizeof(IMAGE_IMPORT_DESCRIPTOR)) return 0;
            auto* descriptor = reinterpret_cast<PIMAGE_IMPORT_DESCRIPTOR>(base + imports.VirtualAddress);
            for (; descriptor->Name != 0 && descriptor->FirstThunk != 0; ++descriptor)
            {
                auto* addresses = reinterpret_cast<PIMAGE_THUNK_DATA64>(base + descriptor->FirstThunk);
                for (SIZE_T index = 0; addresses[index].u1.Function != 0; ++index)
                {
                    auto* slot = reinterpret_cast<uintptr_t*>(&addresses[index].u1.Function);
                    if (!g_rawData.entry.target && ReplaceImportAddress(slot, reinterpret_cast<uintptr_t>(
                        g_originalGetRawInputData), reinterpret_cast<void*>(&FilteredGetRawInputData)))
                        ++patched;
                    else if (!g_rawBuffer.entry.target && ReplaceImportAddress(slot, reinterpret_cast<uintptr_t>(
                        g_originalGetRawInputBuffer), reinterpret_cast<void*>(&FilteredGetRawInputBuffer)))
                        ++patched;
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return patched;
        }
        return patched;
    }

    unsigned int InstallRawInputApiHooks()
    {
        // Inline API hooks also cover imports in modules loaded later. Once
        // both are installed, repeated module snapshots add no coverage.
        if (g_rawData.Ready() && g_rawBuffer.Ready()) return 0;
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32 == nullptr) return 0;
        void* rawInputData = reinterpret_cast<void*>(GetProcAddress(user32, "GetRawInputData"));
        void* rawInputBuffer = reinterpret_cast<void*>(GetProcAddress(user32, "GetRawInputBuffer"));
        if (rawInputData == nullptr || rawInputBuffer == nullptr) return 0;

        const MH_STATUS initialization = MH_Initialize();
        if (initialization == MH_OK) g_minHookInitializedByUs = true;
        else if (initialization != MH_ERROR_ALREADY_INITIALIZED)
        {
            LogZoomStatus("raw-input-inline-hook-init-failed");
            return 0;
        }

        bool inlineHookAdded = false;
        if (!g_rawData.entry.target && !g_originalGetRawInputData)
        {
            inlineHookAdded = g_rawData.Install(rawInputData,
                reinterpret_cast<void*>(&FilteredGetRawInputData), g_originalGetRawInputData);
            if (!inlineHookAdded) LogZoomStatus("raw-input-data-inline-hook-failed");
        }
        if (!g_rawBuffer.entry.target && !g_originalGetRawInputBuffer)
        {
            const bool added = g_rawBuffer.Install(rawInputBuffer,
                reinterpret_cast<void*>(&FilteredGetRawInputBuffer), g_originalGetRawInputBuffer);
            if (!added) LogZoomStatus("raw-input-buffer-inline-hook-failed");
            inlineHookAdded |= added;
        }
        if (inlineHookAdded) LogZoomStatus("raw-input-inline-hooked");
        if (g_rawData.Ready() && g_rawBuffer.Ready())
            return inlineHookAdded ? 1u : 0u;

        // Import fallbacks need a stable callable original for the entire
        // session, even when the corresponding inline hook was unavailable.
        if (!g_rawData.entry.target) g_originalGetRawInputData = reinterpret_cast<GetRawInputDataFunction>(rawInputData);
        if (!g_rawBuffer.entry.target) g_originalGetRawInputBuffer = reinterpret_cast<GetRawInputBufferFunction>(rawInputBuffer);

        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
            GetCurrentProcessId());
        if (snapshot == INVALID_HANDLE_VALUE) return 0;

        unsigned int patched = 0;
        MODULEENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if (Module32FirstW(snapshot, &entry))
        {
            do
            {
                patched += PatchRawInputImports(entry.hModule);
            } while (Module32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        return patched;
    }

    // Transform only messages removed by Minecraft's own window thread. The
    // physical modifier and other applications' keyboard state stay untouched.
    struct SneakInput
    {
        static LPARAM KeyBits(WPARAM key, bool down)
        {
            const auto scan = MapVirtualKeyW(UINT(key), MAPVK_VK_TO_VSC_EX);
            return 1 | ((scan & 255) << 16) | ((scan >> 8) == 0xe0 ? 1u << 24 : 0) |
                (down ? 0 : 0xc0000000u);
        }
        bool held = false;
        bool latched = false;
        // A combined Custom/native hold can outlive a binding change. Keep
        // responsibility for cleanup until the native key release arrives.
        bool physicalHold = false;
        WPARAM native = 0;

        static bool IsDown(const MSG& message)
        {
            // Plain F10 is delivered as a system key. Bit 29 identifies Alt.
            return message.message == WM_KEYDOWN || (message.message == WM_SYSKEYDOWN &&
                message.wParam == VK_F10 && !(message.lParam & (1u << 29)));
        }

        static bool Consume(MSG& message)
        {
            message.message = WM_NULL;
            message.wParam = message.lParam = 0;
            return true;
        }

        bool Filter(MSG& message, WPARAM trigger, bool physicalDown)
        {
            const bool down = IsDown(message);
            // Alt can change an ordinary press's matching release into a system key-up.
            if (!down && message.message != WM_KEYUP && message.message != WM_SYSKEYUP) return false;
            // Native toggle mode owns its own edges. GetKeyState reports
            // this very down, not a second, independent physical hold.
            if (trigger == native) physicalDown = false;
            else if (message.wParam == native)
            {
                if (physicalHold && !latched)
                {
                    if (!down) physicalHold = false;
                    return false;
                }
                if (latched) physicalHold = down;
            }
            if (message.wParam == trigger)
            {
                if (down)
                {
                    // A repeat can be the first message after switching windows.
                    // Conversely, a missed key-up must not swallow a fresh down.
                    if (message.lParam & (1u << 30)) return held && Consume(message);
                    held = true;
                    latched = !latched;
                    physicalHold = physicalDown;
                    if (!physicalHold)
                    {
                        message.message = latched ? WM_KEYDOWN : WM_KEYUP;
                        message.wParam = native;
                        message.lParam = KeyBits(native, latched);
                        return true;
                    }
                }
                else if (!std::exchange(held, false)) return false;
            }
            else if (message.wParam != native || !latched) return false;

            // Repeats, matching releases and physical key edges during a
            // Custom latch must not end the hold or start a second one.
            return Consume(message);
        }
    };

    std::wstring CurrentSneakPath(uintptr_t options)
    {
        if (!options || !g_autoReqExactBuild) return {};
        constexpr unsigned char setter[] = {0x48, 0x8D, 0xB9, 0x70, 0x1A, 0, 0, 0x48, 0x89, 0x55, 0xB8};
        constexpr unsigned char load[] = {0x48, 0x8B, 0x9E, 0x80, 0x1A, 0, 0, 0x48, 0x83, 0xBE, 0x88, 0x1A, 0, 0, 0x10};
        constexpr unsigned char save[] = {0x48, 0x8B, 0xBE, 0x80, 0x1A, 0, 0, 0x48, 0x83, 0xBE, 0x88, 0x1A, 0, 0, 0x10};
        fov::Target current;
        float values[5]{};
        if (!screens::Slot(g_gameModuleBase, fov::kOptionsVtableRva, 0x90, 0x3833720) ||
            !screens::Code(g_gameModuleBase, 0x3833744, setter) || !screens::Code(g_gameModuleBase, 0x383386E, load) ||
            !screens::Code(g_gameModuleBase, 0x3835B65, save) || !ReadVerifiedTarget(options, current, values)) return {};
        return sneak::ReadOptionsPath(options, ReadPrivateMemory);
    }

    sneak::Binding CurrentSneakBinding()
    {
        const auto options = g_sneakOptions.load();
        const auto path = CurrentSneakPath(options);
        if (path.empty()) return {0, sneak::Problem::Profiles};
        const auto binding = sneak::LoadCurrentBinding(path);
        if (options != g_sneakOptions.load() || CurrentSneakPath(options) != path)
            return {0, sneak::Problem::Profiles};
        return binding;
    }

    std::atomic<sneak::Binding> g_sneakBinding{};
    std::atomic<bool> g_sneakStatusChanged{false};
    bool g_sneakEnabled = false; // Worker only.
    std::atomic<bool> g_sneakArmed{false};
    std::mutex g_sneakMutex;
    struct SneakSession
    {
        HWND game = nullptr;
        DWORD thread = 0;
        WPARAM trigger = 0;
        DWORD began = 0;
        SneakInput input;
        // A release sent to the game does not release the physical key. Until
        // a native down reaches this window again, the old hold cannot stand
        // in for the down needed by a new Custom latch.
        struct ReleasedKey
        {
            HWND game = nullptr;
            DWORD thread = 0;
            WPARAM key = 0;

            bool Matches(HWND window, DWORD owner, WPARAM vk) const
            {
                return game == window && thread == owner && key == vk;
            }
        } released;

        bool Release()
        {
            // The owner can change during teardown. Release only to the same
            // live, process-local window, even if it is no longer foreground.
            trigger = 0;
            DWORD process = 0;
            if ((input.latched || input.physicalHold) && game && GetWindowThreadProcessId(game, &process) == thread &&
                process == GetCurrentProcessId())
            {
                if (!PostMessageW(game, WM_KEYUP, input.native, SneakInput::KeyBits(input.native, false))) return false;
                released = {game, thread, input.native};
            }
            *this = {nullptr, 0, 0, 0, {}, released};
            return true;
        }

        bool Eligible() const
        {
            return g_workerState == WorkerActive && g_menuInputReady.load() && !g_menuOpen.load() &&
                game == g_trackedGameWindow.load() && MenuFocused(game) && screens::AllowsShortcuts();
        }

        bool Filter(MSG& message, bool physicalDown)
        {
            if (message.wParam == input.native && SneakInput::IsDown(message) &&
                released.Matches(game, thread, message.wParam))
            {
                // Autorepeat still belongs to the hold we released, even if a
                // rebind has since changed the trigger or reset its held bit.
                if (message.lParam & (1u << 30)) return SneakInput::Consume(message);
                released = {};
            }
            // Changing the binding retires queued presses. An older physical
            // release can still finish the hold transferred by Rebind.
            if (static_cast<LONG>(message.time - began) < 0 &&
                !(input.physicalHold && message.wParam == input.native && !SneakInput::IsDown(message)))
                return false;
            const bool delivered = physicalDown && !released.Matches(game, thread, input.native);
            const bool handled = input.Filter(message, trigger, delivered);
            if (handled && message.message == WM_KEYUP) released = {game, thread, input.native};
            return handled;
        }

        bool Rebind(WPARAM next, bool gameplay)
        {
            if (!gameplay || !trigger || !input.physicalHold) return Release();
            // The game already has the native key down. Hand the hold back to the
            // physical key without a release/repress pair.
            input.held = input.latched = false;
            trigger = next;
            began = GetTickCount();
            return true;
        }
    } g_sneak;

    // A settings screen can save a new layout immediately before returning
    // to gameplay. A poll that started before that return cannot arm input.
    struct SneakBindingRefresh
    {
        HWND game = nullptr;
        DWORD thread = 0;
        std::atomic<uint64_t> generation{0};
        bool ready = false;
    } g_sneakRefresh;

    template<typename Read>
    void PollSneakBinding(Read read)
    {
        const auto generation = g_sneakRefresh.generation.load();
        const auto binding = read(); // Never perform file IO under the input lock.
        std::lock_guard lock(g_sneakMutex);
        if (generation != g_sneakRefresh.generation.load()) return;
        const auto previous = g_sneakBinding.exchange(binding);
        const bool changed = previous.key != binding.key || previous.problem != binding.problem;
        if (changed)
        {
            // The menu can remain open while the initial read or a repair finishes.
            g_sneakStatusChanged.store(true);
            if (g_sneakArmed.load()) g_sneakArmed.store(!g_sneak.Release());
        }
        const bool resumed = g_sneakRefresh.game && !g_sneakRefresh.ready;
        if (resumed) g_sneakRefresh.ready = true;
        if (resumed || changed) WakeZoomWorker();
    }

    bool ResetSneak()
    {
        std::lock_guard lock(g_sneakMutex);
        g_sneakRefresh.game = nullptr;
        const bool released = g_sneak.Release();
        g_sneakArmed.store(!released);
        return released;
    }

    bool SneakBindingAvailable(int key, const ZoomConfig& config)
    {
        if (!key || (config.useCustomKey && config.sneakKey == key)) return false;
        for (const int shortcut : {config.zoomKey, config.menuKey, config.nametagKey,
            config.alwaysDayKey, config.fullBrightKey, config.exitKey})
            if (shortcut == key) return false;
        return true;
    }

    void UpdateSneak(HWND game)
    {
        if (!game || !g_sneakEnabled || g_gameInputHooks.empty() || g_workerState != WorkerActive)
        {
            ResetSneak();
            return;
        }
        const DWORD owner = g_gameInputHooks.front().threadId;
        std::lock_guard lock(g_sneakMutex);
        if (g_sneakRefresh.game != game || g_sneakRefresh.thread != owner)
        {
            g_sneakRefresh.game = game;
            g_sneakRefresh.thread = owner;
            g_sneakRefresh.ready = false;
            ++g_sneakRefresh.generation;
            g_fpsCounter.RequestSettingsPoll();
        }
        const int native = g_sneakBinding.load().key;
        if (!g_sneakRefresh.ready || !SneakBindingAvailable(native, g_zoomConfig))
        {
            if (g_sneakArmed.load()) g_sneakArmed.store(!g_sneak.Release());
            return;
        }
        const WPARAM trigger = g_zoomConfig.useCustomKey ? g_zoomConfig.sneakKey : native;
        if (g_sneak.game == game && g_sneak.thread == owner && g_sneak.trigger == trigger &&
            g_sneak.input.native == WPARAM(native)) return;
        if (!g_sneak.Release()) return;
        g_sneakArmed.store(false);
        DWORD process = 0;
        if (GetWindowThreadProcessId(game, &process) != owner || process != GetCurrentProcessId()) return;
        g_sneak = {game, owner, trigger, GetTickCount(), {}, g_sneak.released};
        g_sneak.input.native = native;
        g_sneakArmed.store(true);
    }

    bool FilterSneakMessage(MSG& message)
    {
        const bool down = SneakInput::IsDown(message);
        if (!down && message.message != WM_KEYUP && message.message != WM_SYSKEYUP) return false;
        if (!g_sneakArmed.load() && (!down || message.wParam != WPARAM(g_sneakBinding.load().key))) return false;
        std::lock_guard lock(g_sneakMutex);
        // A normal press can pass through during the background binding read.
        if (!g_sneak.trigger || g_sneak.game != message.hwnd || g_sneak.thread != GetCurrentThreadId() ||
            (message.wParam != g_sneak.trigger && message.wParam != g_sneak.input.native))
        {
            if (down && g_sneak.released.Matches(message.hwnd, GetCurrentThreadId(), message.wParam))
                g_sneak.released = {};
            return false;
        }
        if (!g_sneak.Eligible())
        {
            g_sneakRefresh.game = nullptr;
            g_sneakArmed.store(!g_sneak.Release());
            return false;
        }
        return g_sneak.Filter(message, (GetKeyState(int(g_sneak.input.native)) & 0x8000) != 0);
    }

    LRESULT CALLBACK GameInputMessageHookProc(int code, WPARAM removeFlag, LPARAM data);

    unsigned int InstallGameInputMessageHooks(HWND gameWindow)
    {
        // Window messages belong to the window's owning thread. Native and
        // Raw Input hooks cover the other input interfaces independently.
        DWORD processId = 0;
        const DWORD threadId = GetWindowThreadProcessId(gameWindow, &processId);
        if (!threadId || processId != GetCurrentProcessId() || threadId == GetCurrentThreadId()) return 0;
        if (g_gameInputHooks.size() == 1 && g_gameInputHooks.front().threadId == threadId) return 0;
        for (const GameInputHook& previous : g_gameInputHooks)
        {
            if (!g_menuPointer.ReadyToUnhook(previous.threadId)) return 0;
            if (previous.handle != nullptr) UnhookWindowsHookEx(previous.handle);
        }
        g_gameInputHooks.clear();
        const HHOOK hook = SetWindowsHookExW(WH_GETMESSAGE, GameInputMessageHookProc, g_module, threadId);
        if (hook == nullptr) return 0;
        g_gameInputHooks.push_back({threadId, hook});
        return 1;
    }

    bool FilterZoomWheelMessage(MSG& message, bool capture, UINT messageType)
    {
        if (!capture || (message.message != WM_MOUSEWHEEL && message.message != WM_POINTERWHEEL))
            return false;

        // Both message types carry a signed wheel delta in the high word.
        // Capture only input already delivered to this game's message queue;
        // a global low-level mouse hook would make desktop motion wait for
        // our worker's memory scans, hook installation and sleep intervals.
        const SHORT delta = static_cast<SHORT>(HIWORD(message.wParam));
        if (delta == 0) return false;
        if (message.message == messageType) QueueZoomWheel(delta);
        const bool pointer = message.message == WM_POINTERWHEEL;
        message.message = WM_NULL;
        message.wParam = 0;
        message.lParam = 0;
        volatile LONG* logged = pointer ? &g_pointerWheelEventLogged : &g_messageWheelEventLogged;
        if (InterlockedCompareExchange(logged, 1, 0) == 0)
            LogZoomStatus(pointer ? "pointer-wheel-suppressed" : "message-wheel-suppressed");
        return true;
    }

    void FilterMenuWheelMessage(MSG& message, bool mouseInPointer, const MenuInput& input)
    {
        // Use the window's native mouse message family. Its compatibility
        // counterpart and the game's derived wheel events must not add another step.
        const UINT verticalWheel = mouseInPointer ? WM_POINTERWHEEL : WM_MOUSEWHEEL;
        if (message.message == verticalWheel)
        {
            POINT point{static_cast<short>(LOWORD(message.lParam)), static_cast<short>(HIWORD(message.lParam))};
            if (ScreenToClient(message.hwnd, &point))
                QueueMenuMouse({MenuMouseEvent::Wheel, point.x, point.y, GET_WHEEL_DELTA_WPARAM(message.wParam), input});
        }
        message.message = WM_NULL;
        message.wParam = 0;
        message.lParam = 0;
    }

    LRESULT CALLBACK GameInputMessageHookProc(int code, WPARAM removeFlag, LPARAM data)
    {
        InputCallback callback;
        if (code >= 0 && removeFlag == PM_REMOVE && data != 0)
        {
            MenuInput input;
            if (menupresent::drawing.load() || g_menuPointer.Active())
            {
                input = menupresent::presentedMenu.Read();
                g_menuPointer.OnMessage(input);
            }
            auto* message = reinterpret_cast<MSG*>(data);
            if (((message->message >= WM_MOUSEFIRST && message->message <= WM_MOUSELAST) ||
                message->message == WM_POINTERWHEEL || message->message == WM_POINTERHWHEEL) &&
                message->hwnd == menupresent::window.load() && MenuCapturesInput())
            {
                if (message->message == WM_MOUSEWHEEL || message->message == WM_POINTERWHEEL ||
                    message->message == WM_MOUSEHWHEEL || message->message == WM_POINTERHWHEEL)
                {
                    FilterMenuWheelMessage(*message, IsMouseInPointerEnabled() != FALSE, input);
                    return 0;
                }
                POINT cursor = message->pt;
                RECT client{};
                GUITHREADINFO gui{sizeof(gui)};
                if (!GetClientRect(message->hwnd, &client) || !ScreenToClient(message->hwnd, &cursor) ||
                    !PtInRect(&client, cursor) ||
                    (GetGUIThreadInfo(GetCurrentThreadId(), &gui) && (gui.flags & GUI_INMOVESIZE)))
                    return CallNextHookEx(nullptr, code, removeFlag, data);
                switch (message->message)
                {
                case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
                case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK: case WM_MBUTTONDBLCLK: case WM_XBUTTONDBLCLK:
                    QueueMenuMouse({MenuMouseEvent::OtherPress, cursor.x, cursor.y, 0, input});
                    break;
                case WM_LBUTTONDOWN:
                    QueueMenuMouse({MenuMouseEvent::Left, cursor.x, cursor.y, 0, input});
                    break;
                case WM_LBUTTONUP:
                    QueueMenuMouse({MenuMouseEvent::LeftUp, cursor.x, cursor.y, 0, input});
                    break;
                case WM_RBUTTONDOWN:
                    QueueMenuMouse({MenuMouseEvent::Right, cursor.x, cursor.y, 0, input});
                    break;
                }
                message->message = WM_NULL;
                message->wParam = 0;
                message->lParam = 0;
                return 0;
            }
            const int zoomKey = g_liveZoomKey.load();
            if (FilterSneakMessage(*message)) return 0;
            const bool zoomKeyUp = (message->message == WM_KEYUP || message->message == WM_SYSKEYUP) &&
                message->wParam == static_cast<WPARAM>(zoomKey);
            const bool passZoomKeyUp = zoomKeyUp &&
                AcknowledgeZoomKeyReleasePass(kZoomReleasePassMessage);
            if (!passZoomKeyUp &&
                (message->message == WM_KEYDOWN || message->message == WM_KEYUP ||
                    message->message == WM_SYSKEYDOWN || message->message == WM_SYSKEYUP) &&
                message->wParam == static_cast<WPARAM>(zoomKey) && ShouldHideZoomKeyFromGame(zoomKey))
            {
                static volatile LONG suppressedLogged = 0;
                message->message = WM_NULL;
                message->wParam = 0;
                message->lParam = 0;
                if (InterlockedCompareExchange(&suppressedLogged, 1, 0) == 0)
                    LogZoomStatus("window-message-zoom-key-suppressed");
                return 0;
            }
        }
        if (code >= 0 && removeFlag == PM_REMOVE && data != 0)
        {
            auto* message = reinterpret_cast<MSG*>(data);
            if ((message->message == WM_MOUSEWHEEL || message->message == WM_POINTERWHEEL) &&
                ShouldCaptureZoomWheel() && FilterZoomWheelMessage(*message, true, ZoomWheelMessageType()))
                return 0;
        }

        return CallNextHookEx(nullptr, code, removeFlag, data);
    }

    bool IsMenuShortcut(DWORD key)
    {
        return key == static_cast<DWORD>(g_zoomConfig.menuKey);
    }

    void ReconcileMenuShortcut(int key, bool held)
    {
        // A passed-through key may have been released while the game was
        // inactive. Suppressed presses do not reliably appear in async state,
        // so a released sample alone cannot clear their capture.
        if (!g_menuKeysCaptured[key]) g_menuKeysDown[key] = held;
    }

    struct MenuHookMonitor
    {
        bool observed = false;
        bool wasHeld = false;

        ULONGLONG pendingDownUntil = 0;

        bool Poll(int key, bool held, ULONGLONG now)
        {
            const bool sawEvent = std::exchange(observed, false);
            const bool edge = held && !wasHeld;
            wasHeld = held;
            // Windows publishes forwarded downs after the hook returns.
            // Keep the repeat guard until publication or key-up, but expire
            // it if both events went missing while the game was inactive.
            if (held || !g_menuKeysDown[key] || g_menuKeysCaptured[key]) pendingDownUntil = 0;
            else if (sawEvent) pendingDownUntil = now + 250;
            if (now < pendingDownUntil) return false;

            const bool missed = !sawEvent && edge &&
                (!g_menuKeysDown[key] || g_menuKeysCaptured[key]);
            // This new press reached Windows. A capture from before hook
            // loss must not consume its repeats or matching release.
            if (missed) g_menuKeysCaptured[key] = false;
            // After hook key-up, Windows may still report held for several
            // polls. Only an unobserved down edge can establish a new press.
            if (missed || !held) ReconcileMenuShortcut(key, held);
            return missed;
        }
    };
    MenuHookMonitor g_menuHookMonitor;

    void ResetMenuInputAfterHookInstall(GetKeyboardKeyStateFunction readKey)
    {
        // The previous hook may have missed any menu key's release. Retire
        // its captures, but guard against repeats even for suppressed keys
        // whose physical hold is invisible to Windows. Their next down and
        // up pass through without activating a control.
        for (int key = 1; key < static_cast<int>(g_menuKeysDown.size()); ++key)
        {
            if (!g_menuKeysCaptured[key] && !g_menuKeysDown[key] && key != g_zoomConfig.menuKey) continue;
            g_menuKeysDown[key] = g_menuKeysCaptured[key] || (readKey(key) & 0x8000) != 0;
        }
        g_menuKeysCaptured.fill(false);
        g_menuHookMonitor = {};
        g_menuHookMonitor.wasHeld = g_menuKeysDown[g_zoomConfig.menuKey];
    }

    enum class MenuKeyEvent { Pass, Consume, FreshPress };

    MenuKeyEvent ObserveMenuKey(DWORD vk, bool down)
    {
        if (IsMenuShortcut(vk)) g_menuHookMonitor.observed = true;
        bool& captured = g_menuKeysCaptured[vk];
        const bool alreadyDown = std::exchange(g_menuKeysDown[vk], down);
        if (down && !alreadyDown) return MenuKeyEvent::FreshPress;
        const bool consume = down ? captured : std::exchange(captured, false);
        return consume ? MenuKeyEvent::Consume : MenuKeyEvent::Pass;
    }

    void QueueMenuPress(const KBDLLHOOKSTRUCT& key, HKL layout)
    {
        // The hook can consume and release modifiers before the worker drains
        // this press. Snapshot the keyboard state, but defer the editor choice.
        auto& pending = g_menuKeysPending.emplace_back(static_cast<int>(key.vkCode));
        pending.control = g_menuKeysDown[VK_LCONTROL] || g_menuKeysDown[VK_RCONTROL] || g_menuKeysDown[VK_CONTROL];
        pending.shift = g_menuKeysDown[VK_LSHIFT] || g_menuKeysDown[VK_RSHIFT] || g_menuKeysDown[VK_SHIFT];
        pending.scanCode = key.scanCode;
        pending.layout = layout;
    }

    template<typename Translate>
    wchar_t ColorCharacter(const QueuedMenuKey& press, Translate translate)
    {
        if (!press.layout) return 0;
        BYTE state[256]{};
        state[VK_SHIFT] = press.shift ? 0x80 : 0;
        // A numeric keypad digit has already been distinguished from a
        // navigation key by Windows. Preserve that choice during translation.
        if (press.key >= VK_NUMPAD0 && press.key <= VK_NUMPAD9) state[VK_NUMLOCK] = 1;
        wchar_t chars[4]{};
        // Flag 4 prevents ToUnicodeEx from altering the OS dead-key buffer.
        if (translate(press.key, press.scanCode, state, chars, int(std::size(chars)), 4, press.layout) != 1) return 0;
        return chars[0];
    }

    bool CaptureMenuKey(const KBDLLHOOKSTRUCT& key, bool down, bool up,
        bool focused = MenuFocused(g_trackedGameWindow))
    {
        const DWORD vk = key.vkCode;
        if (vk >= g_menuKeysDown.size() || (!down && !up)) return false;
        const auto event = ObserveMenuKey(vk, down);
        if (event == MenuKeyEvent::Pass) return false;
        if (event == MenuKeyEvent::Consume)
        {
            // A repeat or release can reach the hook before the worker
            // observes the screen change and retires the captured keys.
            if (focused && screens::AllowsShortcuts()) return true;
            g_menuKeysCaptured[vk] = false;
            return false;
        }
        // Leave Windows focus switching and system shortcuts available.
        if ((key.flags & LLKHF_ALTDOWN) || vk == VK_LMENU || vk == VK_RMENU ||
            vk == VK_LWIN || vk == VK_RWIN || (vk == VK_TAB &&
                ((GetAsyncKeyState(VK_LMENU) | GetAsyncKeyState(VK_RMENU)) & 0x8000))) return false;
        const bool open = g_menuOpen.load();
        if (open && (!menupresent::drawing.load() ||
            (!menupresent::presentedMenu.Read().geometry && !IsMenuShortcut(vk) && vk != VK_ESCAPE))) return false;
        if (!open && (!IsMenuShortcut(vk) || !MenuHostReady())) return false;
        if (!focused || !screens::AllowsShortcuts()) return false;
        if (g_menuKeysPending.size() >= 64) return false;
        const DWORD thread = open ? GetWindowThreadProcessId(g_trackedGameWindow.load(), nullptr) : 0;
        QueueMenuPress(key, thread ? GetKeyboardLayout(thread) : nullptr);
        WakeZoomWorker();
        g_menuKeysCaptured[vk] = true;
        return true;
    }

    template<class Allowed>
    bool ObserveModuleShortcut(const KBDLLHOOKSTRUCT& event, bool down, bool up, Allowed allowed)
    {
        if (!down && !up) return false;
        const DWORD vk = event.vkCode;
        const int tab = g_tabListReady && g_zoomConfig.tabList.enabled ? g_zoomConfig.tabList.key : 0;
        // Both orders can start and finish a chord between worker polls.
        // CaptureMenuKey has already recorded the current down/up event.
        const bool alt = vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;
        const bool blocked = tab && down && ((vk == DWORD(tab) && (event.flags & LLKHF_ALTDOWN)) ||
            (alt && (g_menuKeysDown[tab] || (GetAsyncKeyState(tab) & 0x8000))));
        if (tab && up && vk == DWORD(tab)) menupresent::tabDisplay.Release();
        if (blocked)
        {
            menupresent::tabDisplay.BlockUntilRelease();
            ObserveShortcut(tab, true, false);
            WakeZoomWorker();
            return false;
        }
        for (const int key : {g_zoomConfig.zoomKey, g_zoomConfig.nametagKey, g_zoomConfig.alwaysDayKey,
            g_zoomConfig.fullBrightKey, g_zoomConfig.exitKey, tab})
        {
            if (!key || vk != static_cast<DWORD>(key)) continue;
            const bool active = allowed();
            ObserveShortcut(key, down, active);
            if (key == tab)
            {
                if (down)
                {
                    if (active && !ShortcutNeedsRelease(key)) menupresent::tabDisplay.Begin();
                    else menupresent::tabDisplay.BlockUntilRelease();
                }
                WakeZoomWorker();
            }
            return active;
        }
        return false;
    }

    template<class Gameplay, class Forward>
    LRESULT RouteKeyboard(int code, WPARAM message, LPARAM data, Gameplay gameplay, Forward forward)
    {
        if (code == HC_ACTION && data != 0)
        {
            const auto* keyboard = reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
            const bool keyDown = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
            const bool keyUp = message == WM_KEYUP || message == WM_SYSKEYUP;
            const bool exitKey = keyboard->vkCode == static_cast<DWORD>(g_zoomConfig.exitKey);
            // A whole press can occur between game updates. Revoke the
            // offer without consuming input or queuing a gameplay detach.
            if (exitKey && keyDown && hiveevents::ready.load())
            {
                hiveevents::epoch.fetch_add(1);
                hiveevents::saved.request.store(0);
            }
            const bool newExitPress = exitKey && keyDown && !g_menuKeysDown[g_zoomConfig.exitKey];
            const bool menuCaptured = CaptureMenuKey(*keyboard, keyDown, keyUp);
            if (keyboard->vkCode == VK_ESCAPE && keyDown) g_pendingZoomPress = {};
            const bool neededRelease = ShortcutNeedsRelease(static_cast<int>(keyboard->vkCode));
            if (keyboard->vkCode == static_cast<DWORD>(g_zoomConfig.zoomKey) && keyUp && neededRelease)
                InterlockedExchange(&g_zoomReleasePassPending, kZoomReleasePassAll);
            const bool shortcutsAllowed = ObserveModuleShortcut(*keyboard, keyDown, keyUp, gameplay);
            if (newExitPress && !neededRelease && shortcutsAllowed)
            {
                g_pendingDetach = true;
                WakeZoomWorker();
            }
            if (keyboard->vkCode == static_cast<DWORD>(g_zoomConfig.zoomKey))
            {
                const bool gameActive = IsGameActive(g_trackedGameWindow);
                bool stateChanged = false;
                if (keyUp) stateChanged = InterlockedExchange(&g_zoomKeyDown, 0) != 0;
                if (keyDown) stateChanged = InterlockedExchange(&g_zoomKeyDown, 1) == 0;
                if (stateChanged && gameActive)
                {
                    LogZoomStatus(keyDown ? "zoom-key-down" : "zoom-key-up");
                }
                if (stateChanged && g_workerState != WorkerClosing)
                {
                    const bool allowed = shortcutsAllowed && !neededRelease &&
                        (GetAsyncKeyState(VK_ESCAPE) & 0x8000) == 0;
                    const double now = ZoomTimeMs();
                    g_pendingZoomPress.Observe(g_trackedGameWindow, keyDown, allowed, now);
                    WakeZoomWorker();
                }
                if ((keyDown || keyUp) && !(keyUp && neededRelease) && ShouldHideZoomKeyFromGame(shortcutsAllowed))
                {
                    // The configured Zoom shortcut is handled locally; letting it
                    // reach the game can also trigger a held gameplay binding.
                    return 1;
                }
            }
            if (menuCaptured) return 1;
        }
        return forward();
    }

    LRESULT CALLBACK ZoomKeyboardHookProc(int code, WPARAM message, LPARAM data)
    {
        return RouteKeyboard(code, message, data,
            [] { return ModuleShortcutsAllowed(g_trackedGameWindow); },
            [&] { return CallNextHookEx(g_zoomKeyboardHook, code, message, data); });
    }

    void BeginZoomRestoreTransition(double releasedAt, ZoomTransition transition = ZoomTransition::Restore)
    {
        if (!g_zoom.active || g_zoom.restoring || g_zoomRestorePending) return;
        g_captureZoomWheel.store(false);
        StartZoomTransition(g_zoom, g_zoom.originalValue, releasedAt, transition);
    }

    void CancelZoom(double now = ZoomTimeMs())
    {
        // Esc, leaving gameplay, rebinding and detach are independent of
        // the user's Zoom key curve, even if the Zoom key is still held.
        BeginZoomRestoreTransition(now, ZoomTransition::ForcedRestore);
    }

    void MarkWorkerClosing()
    {
        hiveevents::Stop();
        if (g_workerActive) ResetEvent(g_workerActive);
        InterlockedExchange(&g_workerState, WorkerClosing);
        ResetSneak();
        // Readiness can expire in foreground gameplay with Zoom still held.
        // Every shutdown path must settle the current view without waiting for key-up.
        g_captureZoomWheel.store(false);
        g_pendingZoomPress = {};
        ClearZoomWheelInput();
        CancelZoom();
    }

    void RecoverZoomInput()
    {
        g_pendingZoomPress = {};
        ClearZoomWheelInput();
        // The game's async key filter can hide a Zoom key that went down
        // while the keyboard hook was absent. Only use this to require release.
        const auto readKey = g_asyncKey.entry.target && g_originalGetAsyncKeyState
            ? g_originalGetAsyncKeyState : GetAsyncKeyState;
        if (readKey(g_zoomConfig.zoomKey) & 0x8000) InterlockedExchange(&g_zoomKeyDown, 1);
        ObserveShortcut(g_zoomConfig.zoomKey, IsZoomKeyDown(), false);
        CancelZoom();
    }

    void InstallKeyboardHook()
    {
        ResetSneak();
        // Windows may silently discard a timed-out low-level hook. Do not
        // leave two hooks installed if removal fails for another reason.
        const HHOOK previous = g_zoomKeyboardHook.load();
        if (previous && !UnhookWindowsHookEx(previous) && GetLastError() != ERROR_INVALID_HOOK_HANDLE)
        {
            LogZoomStatus("keyboard-hook-removal-failed", true);
            return;
        }
        g_zoomKeyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, ZoomKeyboardHookProc, g_module, 0);
        if (g_zoomKeyboardHook)
            ResetMenuInputAfterHookInstall(g_asyncKey.entry.target && g_originalGetAsyncKeyState
                ? g_originalGetAsyncKeyState : GetAsyncKeyState);
        if (g_zoomKeyboardHook) LogZoomStatus(previous ? "keyboard-hook-reinstalled" : "zoom-keyboard-hooked");
        else LogZoomStatus("zoom-keyboard-hook-failed", true);
    }

    void AdvanceZoomTransition(double now = ZoomTimeMs())
    {
        if (!g_zoom.active || !g_zoom.transitionActive || g_zoomRestorePending) return;

        const bool complete = now >= g_zoom.transitionStartedAt + g_zoom.transitionDurationMs;
        if (complete && g_zoom.restoring)
        {
            // Return directly from the last successful sample to the exact native
            // option under the existing ownership checks, even above the ceiling.
            g_zoom.transitionActive = false;
            const FovRestoreResult restore = RestoreZoom();
            SetOverlayMessage(restore == FovRestoreResult::Restored ?
                L"Original FOV restored" : restore == FovRestoreResult::ValueChanged ?
                L"FOV changed elsewhere; value left untouched" :
                L"Zoom restore pending; module remains active",
                restore == FovRestoreResult::Failed ? RGB(255, 120, 120) : RGB(135, 255, 170));
            return;
        }
        const float nextValue = complete ? g_zoom.transitionTargetValue :
            InterpolateZoomFov(g_zoom, now - g_zoom.transitionStartedAt);
        if (nextValue != g_zoom.displayedValue)
        {
            const uintptr_t valueAddress = g_zoom.target.pattern + sizeof(float) * 2;
            // Serialize arrival and departure writes with incoming notches.
            std::unique_lock limitLock(g_zoomWheelMutex, std::defer_lock);
            const LONG arriving = WheelLimitDirection(nextValue, g_zoom);
            const LONG previous = WheelLimitDirection(g_zoom.displayedValue, g_zoom);
            if (!g_zoom.restoring && (arriving || previous || g_zoom.transition == ZoomTransition::Wheel))
            {
                limitLock.lock();
                // A reversal queued since the last drain supersedes this endpoint.
                // Leave the displayed FOV unchanged for the next validated drain.
                if (arriving && arriving != previous && QueuedReversalLocked(arriving)) return;
                if (g_zoom.transition == ZoomTransition::Wheel &&
                    QueuedReversalLocked(nextValue < g_zoom.displayedValue ? 1 : -1)) return;
            }
            if (!CompareExchangeFloat(valueAddress, g_zoom.displayedValue, nextValue))
            {
                FailZoomRestore();
                return;
            }
            g_zoom.displayedValue = nextValue;
            if (limitLock.owns_lock())
            {
                PublishWheelLimitLocked(g_zoom);
                limitLock.unlock();
            }
            if (std::exchange(g_zoom.firstWritePending, false))
                LogZoomStatus(g_zoom.restoring ? "zoom-restore-first-fov-write" : "zoom-transition-first-fov-write");
        }

        if (complete)
        {
            g_zoom.transitionActive = false;
            PublishWheelLimit(g_zoom);
            LogZoomStatus("zoom-transition-complete");
            SetOverlayMessage(L"Zoom active; scroll to adjust, release Zoom key to restore", RGB(135, 255, 170));
        }
    }

    void FinishReleasedZoomPress(std::optional<double> releasedAfterMs)
    {
        if (!releasedAfterMs) return;

        // A tap between worker updates still turns around at the recorded release time.
        const double releasedAt = g_zoom.transitionStartedAt + *releasedAfterMs;
        AdvanceZoomTransition(releasedAt);
        BeginZoomRestoreTransition(releasedAt);
    }

    template<typename Activate>
    void ProcessZoomKeyEdges(HWND gameWindow, const ZoomPress& press, bool down, bool wasDown,
        bool allowPress, bool needsRelease, Activate activate)
    {
        // The worker can drain up/down/up together, even with equal clock
        // readings. Start restoring the old press before validating a restart.
        // No intermediate frame was displayed, so keep the last written FOV.
        const bool recordedPress = press.window == gameWindow;
        if (recordedPress && press.previousReleaseAt) BeginZoomRestoreTransition(*press.previousReleaseAt);
        if (allowPress && (recordedPress || (down && !wasDown)))
        {
            if (needsRelease)
                SetOverlayMessage(L"Release Zoom key after leaving or refocusing the game", RGB(255, 220, 120));
            else if (g_zoomRestorePending)
                SetOverlayMessage(L"Zoom restore pending; no new zoom started", RGB(255, 120, 120));
            else
                activate(gameWindow, recordedPress ? press.pressedAt : ZoomTimeMs(), press.releasedAfterMs);
        }
        if (fov::ShouldRestoreZoom(down, g_zoom.active, g_zoom.restoring))
        {
            const double releasedAt = press.releasedAfterMs ? press.pressedAt + *press.releasedAfterMs :
                press.previousReleaseAt.value_or(ZoomTimeMs());
            BeginZoomRestoreTransition(releasedAt);
            SetOverlayMessage(L"Restoring original FOV", RGB(135, 255, 170));
        }
    }

    void FinishFovScan(FovScanResult result)
    {
        g_fovScan.result = result;
        g_fovScan.finishedAt = GetTickCount64();
        InterlockedExchange(&g_zoomReadiness, result == FovScanResult::Unique ? 2 : 3);
        const char* event = "refused";
        switch (result)
        {
        case FovScanResult::Unique:
            event = "ready";
            SetOverlayMessage(L"Zoom ready", RGB(135, 255, 170));
            break;
        case FovScanResult::None:
            event = "not-found";
            SetOverlayMessage(L"FOV not initialized yet; automatic retry, no memory changed", RGB(255, 220, 120));
            break;
        case FovScanResult::Multiple:
            event = "ambiguous";
            SetOverlayMessage(L"FOV search was ambiguous; no memory changed", RGB(255, 120, 120));
            break;
        case FovScanResult::TimedOut:
            event = "timeout";
            SetOverlayMessage(L"FOV search timed out; no memory changed", RGB(255, 170, 110));
            break;
        case FovScanResult::ReadFailure:
            event = "read-failed";
            SetOverlayMessage(L"FOV search incomplete; automatic retry, no memory changed", RGB(255, 170, 110));
            break;
        case FovScanResult::QueryFailure:
            event = "query-failed";
            SetOverlayMessage(L"FOV memory map changed; automatic retry, no memory changed", RGB(255, 170, 110));
            break;
        default:
            break;
        }
        LogZoomStatus(event, result == FovScanResult::Multiple || result == FovScanResult::TimedOut);
    }

    bool StartFovScan()
    {
        if (!g_supportedBuild) return false;
        if (g_fovScan.result == FovScanResult::Running || g_fovScan.result == FovScanResult::Verifying) return true;
        SYSTEM_INFO systemInfo{};
        GetSystemInfo(&systemInfo);
        const uintptr_t maxAddress = reinterpret_cast<uintptr_t>(systemInfo.lpMaximumApplicationAddress);
        if (maxAddress == (std::numeric_limits<uintptr_t>::max)())
        {
            FinishFovScan(FovScanResult::QueryFailure);
            return false;
        }
        g_fovScan = {};
        try
        {
            g_fovScan.buffer.resize(kFovScanChunkBytes);
        }
        catch (...)
        {
            FinishFovScan(FovScanResult::ReadFailure);
            return false;
        }
        g_fovScan.cursor = reinterpret_cast<uintptr_t>(systemInfo.lpMinimumApplicationAddress);
        g_fovScan.maxAddressExclusive = maxAddress + 1;
        g_fovScan.startedAt = GetTickCount64();
        g_fovScan.result = FovScanResult::Running;
        InterlockedExchange(&g_zoomReadiness, 1);
        SetOverlayMessage(L"Preparing Zoom automatically", RGB(255, 220, 120));
        LogZoomStatus("search-start");
        return true;
    }

    void AdvanceFovScan()
    {
        const ULONGLONG now = GetTickCount64();
        if (g_fovScan.result == FovScanResult::Verifying)
        {
            if (now - g_fovScan.finishedAt < kFovVerifyDelayMs) return;
            fov::Target current;
            float values[5]{};
            if (ReadVerifiedTarget(g_fovScan.foundTarget.options, current, values) &&
                fov::SameTarget(current, g_fovScan.foundTarget))
            {
                FinishFovScan(FovScanResult::Unique);
            }
            else
            {
                FinishFovScan(FovScanResult::None);
            }
            return;
        }
        if (g_fovScan.result != FovScanResult::Running) return;
        if (now - g_fovScan.startedAt > kFovScanTimeoutMs)
        {
            FinishFovScan(FovScanResult::TimedOut);
            return;
        }

        // Bounded work keeps Zoom-key release, Escape, focus loss and exit responsive.
        SIZE_T byteBudget = 32 * 1024 * 1024;
        unsigned int regionBudget = 1024;
        while (g_fovScan.cursor < g_fovScan.maxAddressExclusive && byteBudget > 0 && regionBudget-- > 0)
        {
            if (GetTickCount64() - now >= 4) break;
            MEMORY_BASIC_INFORMATION memory{};
            if (VirtualQuery(reinterpret_cast<const void*>(g_fovScan.cursor), &memory, sizeof(memory)) == 0)
            {
                FinishFovScan(FovScanResult::QueryFailure);
                return;
            }
            const uintptr_t regionBase = reinterpret_cast<uintptr_t>(memory.BaseAddress);
            if (memory.RegionSize == 0 || regionBase >= g_fovScan.maxAddressExclusive)
            {
                FinishFovScan(FovScanResult::QueryFailure);
                return;
            }
            const uintptr_t regionEnd = regionBase + std::min<uintptr_t>(memory.RegionSize, g_fovScan.maxAddressExclusive - regionBase);
            if (regionEnd <= g_fovScan.cursor)
            {
                FinishFovScan(FovScanResult::QueryFailure);
                return;
            }
            if (memory.State != MEM_COMMIT || memory.Type != MEM_PRIVATE || memory.Protect != PAGE_READWRITE)
            {
                g_fovScan.cursor = regionEnd;
                continue;
            }
            const SIZE_T bytes = static_cast<SIZE_T>(std::min<uintptr_t>(kFovScanChunkBytes, regionEnd - g_fovScan.cursor));
            SIZE_T bytesRead = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(g_fovScan.cursor),
                g_fovScan.buffer.data(), bytes, &bytesRead) || bytesRead != bytes)
            {
                FinishFovScan(FovScanResult::ReadFailure);
                return;
            }
            // A numeric FOV-like copy is insufficient: look for the actual
            // Options type, its FOV field, FloatOption type and all three keys.
            const bool completed = fov::FindOptions(g_fovScan.buffer.data(), bytes, g_fovScan.cursor,
                g_gameModuleBase + fov::kOptionsVtableRva, [](uintptr_t options)
                {
                    const uintptr_t scratch = reinterpret_cast<uintptr_t>(g_fovScan.buffer.data());
                    if (options >= scratch && options - scratch < g_fovScan.buffer.size()) return true;
                    if (g_screenDiscovery.Contains(options)) return true;
                    fov::Target target;
                    float values[5]{};
                    if (!ReadVerifiedTarget(options, target, values)) return true;
                    ++g_fovScan.matches;
                    if (g_fovScan.matches > 1) return false;
                    g_fovScan.foundTarget = target;
                    return true;
                });
            if (!completed)
            {
                FinishFovScan(FovScanResult::Multiple);
                return;
            }
            g_fovScan.bytesScanned += bytes;
            byteBudget -= bytes;
            g_fovScan.cursor += bytes;
        }
        if (g_fovScan.cursor >= g_fovScan.maxAddressExclusive)
        {
            if (g_fovScan.matches == 1)
            {
                g_fovScan.result = FovScanResult::Verifying;
                g_fovScan.finishedAt = GetTickCount64();
                LogZoomStatus("scan-complete");
            }
            else
            {
                FinishFovScan(FovScanResult::None);
            }
        }
    }

    void UpdateFovDiscovery()
    {
        if (!g_supportedBuild || g_zoomRestorePending) return;
        if (g_fovScan.result == FovScanResult::Unique)
        {
            fov::Target current;
            float values[5]{};
            if (ReadVerifiedTarget(g_fovScan.foundTarget.options, current, values) &&
                fov::SameTarget(current, g_fovScan.foundTarget))
            {
                return;
            }
            if (g_zoom.active)
            {
                RestoreZoom();
                if (g_zoomRestorePending) return;
            }
            InterlockedExchange(&g_zoomReadiness, 1);
            g_fovScan.result = FovScanResult::Idle;
            LogZoomStatus("target-invalidated");
        }
        if (g_fovScan.result == FovScanResult::Idle ||
            (g_fovScan.result != FovScanResult::Running && g_fovScan.result != FovScanResult::Verifying &&
             GetTickCount64() - g_fovScan.finishedAt >= kFovRetryDelayMs)) StartFovScan();
        AdvanceFovScan();
    }

    struct MenuSetting
    {
        const wchar_t* section;
        const wchar_t* key;
        double value;
        double minimum;
        double maximum;
        double step;

        float Progress() const
        {
            return maximum > minimum ?
                static_cast<float>(std::clamp((value - minimum) / (maximum - minimum), 0., 1.)) : 0;
        }

        double SliderValue(float fraction) const
        {
            if (fraction <= 0) return minimum;
            if (fraction >= 1) return maximum;
            const double next = minimum + fraction * (maximum - minimum);
            return std::clamp(std::round(next / step) * step, minimum, maximum);
        }
    };

    bool g_menuFpsEnabled = false;
    fpscounter::Position g_menuFpsPosition;
    int g_menuFpsSize = fpscounter::kDefaultFontSize;
    bool g_menuFpsReady = false;
    bool g_menuPainted = false;
    bool g_menuHasSelection = false;
    std::wstring g_menuFontPath;

    unsigned g_mainColor = kDefaultMainColor;
    int g_menuBlur = kDefaultBlur;
    bool g_blurEnabled = true;

    struct MaskBlur
    {
        bool enabled = true;
        int strength = kDefaultBlur;
        int Effective() const { return enabled ? strength : 0; }
    };
    MaskBlur g_panelBlur{true, kDefaultPanelBlur}, g_boxBlur{true, kDefaultBoxBlur};

    int EffectiveBlur() { return g_blurEnabled ? g_menuBlur : 0; }

    std::wstring MenuPreference(const std::wstring& path, const wchar_t* key)
    {
        std::wstring decoded, value;
        if (!ReadUtf8BomConfig(path, decoded)) return {};
        if (decoded.empty()) ReadToolkitConfigValue(L"ClientMenu", key, value, path);
        else ReadDecodedConfigValue(decoded, L"ClientMenu", key, value);
        return TrimWhitespace(value);
    }

    bool LoadBlurEnabled(const std::wstring& path)
    {
        return _wcsicmp(MenuPreference(path, L"BackgroundBlurEnabled").c_str(), L"false") != 0;
    }

    unsigned LoadFavorites(const std::wstring& path)
    {
        std::wstring decoded, text;
        if (!ReadUtf8BomConfig(path, decoded)) return 0;
        constexpr unsigned defaults = (1u << MenuDay) | (1u << MenuBright) | (1u << MenuZoom) | (1u << MenuNametag);
        if (!decoded.empty())
        {
            if (!ReadDecodedConfigValue(decoded, L"ClientMenu", L"Favorites", text)) return defaults;
        }
        else
        {
            // The profile API reports length zero for an explicitly empty list.
            wchar_t names[512]{};
            GetPrivateProfileStringW(L"ClientMenu", L"Favorites", L"\\missing", names, DWORD(std::size(names)), path.c_str());
            if (!wcscmp(names, L"\\missing")) return defaults;
            text = TrimWhitespace(names);
        }
        unsigned mask = 0;
        for (auto key : Controls(Page::Home))
            if (key != Avatar && (L"," + text + L",").find(std::wstring(L",") + Label(key) + L",") != std::wstring::npos)
                mask |= 1u << key;
        return mask;
    }
    struct MenuDrag
    {
        Control control;
        int pressedAxis;
        float trackPixels;
        float startProgress;
        float progress;
        std::optional<int> lastAxis;
        double releasedAt = 0;
        int maxScroll = 0; // A vertical scrollbar drag uses the Y axis instead of X.
    };
    std::optional<MenuDrag> g_menuDrag;
    void FinishMenuDrag(std::optional<int> release = std::nullopt);
    HomeMotion g_homeMotion;
    bool g_menuKeyboardSelection = false;

    int MenuInteger(const std::wstring& path, const wchar_t* key, int fallback, int maximum)
    {
        const auto value = MenuPreference(path, key);
        wchar_t* end = nullptr;
        const long number = std::wcstol(value.c_str(), &end, 10);
        return end != value.c_str() && !*end && number >= 0 && number <= maximum ?
            static_cast<int>(number) : fallback;
    }

    int LoadMenuBlur(const std::wstring& path)
    {
        return MenuInteger(path, L"BackgroundBlurStrength", kDefaultBlur, kMaxBlur);
    }

    MaskBlur LoadMask(const std::wstring& path, bool panel, bool enabled, int strength)
    {
        const auto text = MenuPreference(path, panel ? L"MenuBlurEnabled" : L"BoxBlurEnabled");
        return {text.empty() ? enabled : _wcsicmp(text.c_str(), L"false") != 0,
            MenuInteger(path, panel ? L"MenuBlurStrength" : L"BoxBlurStrength",
                MenuPreference(path, L"BackgroundBlurStrength").empty() ?
                    (panel ? kDefaultPanelBlur : kDefaultBoxBlur) : strength, kMaxBlur)};
    }

    void ReloadMenuBlur(const std::wstring& path)
    {
        g_menuBlur = LoadMenuBlur(path);
        g_blurEnabled = LoadBlurEnabled(path);
        g_panelBlur = LoadMask(path, true, g_blurEnabled, g_menuBlur);
        g_boxBlur = LoadMask(path, false, g_blurEnabled, g_menuBlur);
    }

    void LoadMenuSession(const std::wstring& path)
    {
        // A saved numeric override controls both directions for the entire
        // session, including reversals, suspension and resetting preferences.
        const int shared = MenuInteger(path, L"AnimationDurationMs", -1, 500);
        g_menuOpenMs = shared < 0 ? kDefaultMenuOpenMs : shared;
        g_menuCloseMs = shared < 0 ? kDefaultMenuCloseMs : shared;
        ReloadMenuBlur(path);
    }

    unsigned LoadMainColor(const std::wstring& path)
    {
        std::wstring decoded, value;
        if (!ReadUtf8BomConfig(path, decoded)) return kDefaultMainColor;
        if (decoded.empty()) ReadToolkitConfigValue(L"ClientMenu", L"MainColor", value, path);
        else ReadDecodedConfigValue(decoded, L"ClientMenu", L"MainColor", value);
        unsigned result = kDefaultMainColor;
        ParseMainColor(TrimWhitespace(value), result);
        return result;
    }

    struct LiveSettings
    {
        std::optional<ZoomConfig> zoom;
        fpscounter::Settings fps;
        int blur;
        unsigned int revision;
        unsigned mainColor = kDefaultMainColor;
        bool blurEnabled = true;
        MaskBlur panel{}, boxes{};
    };

    std::mutex g_liveSettingsMutex;
    std::optional<LiveSettings> g_pendingSettings;

    void PollLiveSettings(const std::wstring& path)
    {
        hiveevents::saved.BeforePoll();
        PollNativePacks();
        // Native bindings can change independently of the toolkit INI.
        PollSneakBinding(CurrentSneakBinding);
        static WIN32_FILE_ATTRIBUTE_DATA previous{};
        static unsigned int previousRevision = 0;
        static bool initialized = false;
        const auto readStamp = [&](WIN32_FILE_ATTRIBUTE_DATA& attributes)
        {
            return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes) ||
                GetLastError() == ERROR_FILE_NOT_FOUND;
        };
        const auto sameStamp = [](const WIN32_FILE_ATTRIBUTE_DATA& first, const WIN32_FILE_ATTRIBUTE_DATA& second)
        {
            return CompareFileTime(&first.ftLastWriteTime, &second.ftLastWriteTime) == 0 &&
                first.nFileSizeHigh == second.nFileSizeHigh && first.nFileSizeLow == second.nFileSizeLow;
        };
        WIN32_FILE_ATTRIBUTE_DATA current{};
        const auto revision = g_settingsRevision.load();
        static bool previouslyEnabled = false;
        const auto observing = hiveevents::revision.load();
        if (!readStamp(current))
        {
            g_autoReqLogging.store(false);
            initialized = false;
            hiveevents::Stop();
            return;
        }
        const bool unchanged = initialized && revision == previousRevision && sameStamp(current, previous);
        if (unchanged && !observing && !previouslyEnabled) return;
        ZoomConfig config;
        LiveSettings settings{std::nullopt, fpscounter::LoadSettings(path), LoadMenuBlur(path), revision, LoadMainColor(path), LoadBlurEnabled(path)};
        settings.panel = LoadMask(path, true, settings.blurEnabled, settings.blur);
        settings.boxes = LoadMask(path, false, settings.blurEnabled, settings.blur);
        if (ReadZoomConfig(path, config)) settings.zoom = config;
        WIN32_FILE_ATTRIBUTE_DATA latest{};
        const bool stable = readStamp(latest) && sameStamp(current, latest) && revision == g_settingsRevision.load();
        // Revoke the detailed sink before refreshing the live settings.
        // A stale or unreadable configuration never extends an opt-in.
        if (!stable || !settings.zoom || !settings.zoom->autoReq.detailedLogging)
        {
            g_autoReqLogging.store(false);
            if (!stable) initialized = false;
        }
        else SetAutoReqLogging(settings.zoom->autoReq);
        previouslyEnabled = stable && settings.zoom && settings.zoom->autoReq.enabled;
        hiveevents::Refresh(revision, previouslyEnabled ? settings.zoom->autoReq : autoreq::Settings{},
            GetTickCount64(), unchanged, path);
        if (!stable || unchanged) return;
        std::lock_guard lock(g_liveSettingsMutex);
        g_pendingSettings = settings;
        previous = current;
        previousRevision = revision;
        initialized = true;
    }

    void ApplyLiveZoomConfig(ZoomConfig next)
    {
        // The build compatibility policy is determined once, during startup.
        next.allowUnsupportedGameVersion = g_zoomConfig.allowUnsupportedGameVersion;
        if (next.useCustomKey != g_zoomConfig.useCustomKey) ResetSneak();
        else if (next.useCustomKey && next.sneakKey != g_zoomConfig.sneakKey)
        {
            std::lock_guard lock(g_sneakMutex);
            const bool gameplay = g_sneak.input.physicalHold && g_sneak.Eligible();
            g_sneak.Rebind(next.sneakKey, gameplay);
            g_sneakArmed.store(g_sneak.game != nullptr);
        }
        if (next.tabList.key != g_zoomConfig.tabList.key || !next.tabList.enabled)
            menupresent::tabDisplay.Release();
        const bool changedKey = next.zoomKey != g_zoomConfig.zoomKey;
        if (next.menuKey != g_zoomConfig.menuKey)
        {
            g_menuHookMonitor = {};
            ReconcileMenuShortcut(next.menuKey, (GetAsyncKeyState(next.menuKey) & 0x8000) != 0);
        }
        if (next.exitKey != g_zoomConfig.exitKey)
        {
            g_pendingDetach = false;
            hiveevents::RevokeOffer();
        }
        for (const auto& [oldKey, newKey] : {std::pair{g_zoomConfig.zoomKey, next.zoomKey},
            {g_zoomConfig.tabList.key, next.tabList.key},
            {g_zoomConfig.exitKey, next.exitKey}, {g_zoomConfig.nametagKey, next.nametagKey},
            {g_zoomConfig.alwaysDayKey, next.alwaysDayKey}, {g_zoomConfig.fullBrightKey, next.fullBrightKey}})
        {
            if (oldKey == newKey) continue;
            const bool held = (newKey == next.zoomKey && g_menuKeysDown[newKey]) ||
                (GetAsyncKeyState(newKey) & 0x8000) != 0;
            ObserveShortcut(newKey, held, false);
        }

        float target = 0;
        bool retarget = false;
        if (g_zoom.active && !g_zoom.restoring && !g_zoomRestorePending)
        {
            const int perspective = nametag::Perspective(g_zoom.target.options);
            float previous = 0;
            retarget = ZoomFovForPerspective(g_zoomConfig, perspective, previous) &&
                ZoomFovForPerspective(next, perspective, target) &&
                (target != previous || next.minimumFov != g_zoomConfig.minimumFov);
        }
        g_zoomConfig = next;
        g_liveDetachKey.store(next.exitKey);
        g_liveSmoothingStrength.store(next.cameraSmoothingEnabled ? next.cameraSmoothingStrength : 0);
        InterlockedExchange(&nametag::showWhenHudHidden, next.showNametagWhenHudHidden);
        if (changedKey)
        {
            g_pendingZoomPress = {};
            ClearZoomWheelInput();
            // Seed the hook's held state from the same observation as the
            // release latch, so the worker keeps that latch until key-up.
            InterlockedExchange(&g_zoomKeyDown, ShortcutNeedsRelease(next.zoomKey));
            InterlockedExchange(&g_zoomReleasePassPending, 0);
            g_liveZoomKey.store(next.zoomKey);
            CancelZoom();
        }
        else if (retarget)
        {
            StartZoomTransition(g_zoom, target, ZoomTimeMs(), ZoomTransition::LivePreset);
            ClearZoomWheelInput(&g_zoom);
        }
    }

    void ApplyPendingSettings()
    {
        if (g_sneakStatusChanged.exchange(false))
        {
            g_menuOverlay.Invalidate();
            g_menuDirty = true;
        }
        std::optional<LiveSettings> settings;
        {
            std::unique_lock lock(g_liveSettingsMutex, std::try_to_lock);
            if (!lock.owns_lock()) return;
            settings = std::exchange(g_pendingSettings, std::nullopt);
        }
        if (g_workerState == WorkerClosing || !settings || settings->revision != g_settingsRevision.load()) return;
        if (settings->zoom) ApplyLiveZoomConfig(*settings->zoom);
        g_menuFpsEnabled = settings->fps.enabled;
        g_menuFpsSize = settings->fps.fontSize;
        g_menuFpsPosition = settings->fps.position;
        g_menuBlur = settings->blur;
        g_blurEnabled = settings->blurEnabled;
        g_panelBlur = settings->panel;
        g_boxBlur = settings->boxes;
        g_mainColor = settings->mainColor;
        g_menuOverlay.Invalidate();
        g_menuDirty = true;
    }

    MenuSetting SettingForRow(int row, const ZoomConfig& config = g_zoomConfig)
    {
        switch (row)
        {
        case MenuTabList: return {L"TabList", L"Enabled", double(config.tabList.enabled), 0, 1, 0};
        case TabScale: return {L"TabList", L"Scale", double(config.tabList.scale), 50, 200, 1};
        case TabX: return {L"TabList", L"X", double(config.tabList.x), 0, 100, 1};
        case TabY: return {L"TabList", L"Y", double(config.tabList.y), 0, 100, 1};
        case TabOpacity: return {L"TabList", L"Opacity", double(config.tabList.opacity), 0, 100, 1};
        case TabBlur: return {L"TabList", L"BlurStrength", double(config.tabList.blur), 0, kMaxBlur, 1};
        case TabText: return {L"TabList", L"TextSize", double(config.tabList.text), 12, 48, 1};
        case TabAvatars: return {L"TabList", L"ShowAvatars", double(config.tabList.avatars), 0, 1, 0};
        case TabAvatar: return {L"TabList", L"AvatarSize", double(config.tabList.avatar), 12, 64, 1};
        case TabRows: return {L"TabList", L"RowsPerColumn", double(config.tabList.rows), 1, 8, 1};
        case TabTitle: return {L"TabList", L"ShowTitle", double(config.tabList.title), 0, 1, 0};
        case TabCount: return {L"TabList", L"ShowCount", double(config.tabList.count), 0, 1, 0};
        case AutoReqEnabled: return {L"AutoReq", L"Enabled", double(config.autoReq.enabled), 0, 1, 0};
        case RequeueDelay: return {L"AutoReq", L"RequeueDelaySeconds", double(config.autoReq.delaySeconds),
            0, autoreq::kMaxDelaySeconds, 1};
        case BlurEnabled: return {L"ClientMenu", L"BackgroundBlurEnabled", double(g_blurEnabled), 0, 1, 0};
        case BlurStrength: return {L"ClientMenu", L"BackgroundBlurStrength", double(g_menuBlur), 0, kMaxBlur, 1};
        case PanelEnabled: return {L"ClientMenu", L"MenuBlurEnabled", double(g_panelBlur.enabled), 0, 1, 0};
        case PanelStrength: return {L"ClientMenu", L"MenuBlurStrength", double(g_panelBlur.strength), 0, kMaxBlur, 1};
        case BoxEnabled: return {L"ClientMenu", L"BoxBlurEnabled", double(g_boxBlur.enabled), 0, 1, 0};
        case BoxStrength: return {L"ClientMenu", L"BoxBlurStrength", double(g_boxBlur.strength), 0, kMaxBlur, 1};
        case MenuMinimumFov: return {L"Zoom", L"MinimumFov", config.minimumFov, kZoomMinimumFov, kZoomMaximumFov, 1};
        case UseCustomKey: return {L"ToggleSneak", L"UseCustomKey", double(config.useCustomKey), 0, 1, 0};
        case MenuFirstFov: return {L"Zoom", L"FirstPersonFov", config.firstPersonFov, kZoomMinimumFov, kZoomMaximumFov, 1};
        case MenuThirdFov: return {L"Zoom", L"ThirdPersonFov", config.thirdPersonFov, kZoomMinimumFov, kZoomMaximumFov, 1};
        case MenuEaseStrength: return {L"Zoom", L"EaseOutStrength", config.easeOutStrength, 1, 10, 1};
        case MenuEaseOut: return {L"Zoom", L"EaseOut", double(config.easeOut), 0, 1, 0};
        case MenuShowCurrentFov: return {L"Zoom", L"ShowCurrentFov", double(config.showCurrentFov), 0, 1, 0};
        case MenuInEnabled: return {L"Zoom", L"ZoomInAnimationEnabled", double(config.zoomInEnabled), 0, 1, 0};
        case MenuOutEnabled: return {L"Zoom", L"ZoomOutAnimationEnabled", double(config.zoomOutEnabled), 0, 1, 0};
        case MenuTransition: return {L"Zoom", L"ZoomInDurationMs", 10. * DurationUnits(unsigned(config.transitionDurationMs)), 10, 500, 10};
        case MenuZoomOutDuration: return {L"Zoom", L"ZoomOutDurationMs", 10. * DurationUnits(unsigned(config.zoomOutDurationMs)), 10, 500, 10};
        case MenuSensitivity30: return {L"Zoom", L"SensitivityOffsetAtFov30", config.sensitivityAtFov30, -50, 50, 1};
        case MenuSensitivity1: return {L"Zoom", L"SensitivityOffsetAtFov1", config.sensitivityAtFov1, -50, 50, 0.1};
        case MenuSmoothing: return {L"Zoom", L"CameraSmoothingEnabled", double(config.cameraSmoothingEnabled), 0, 1, 0};
        case MenuSmoothingStrength: return {L"Zoom", L"CameraSmoothingStrength", config.cameraSmoothingStrength, 1, 10, 1};
        case MenuNametagHud: return {L"nametag", L"show_when_hud_hidden", double(config.showNametagWhenHudHidden), 0, 1, 0};
        case MenuFps: return {L"fps_counter", L"enabled", double(g_menuFpsEnabled), 0, 1, 0};
        case MenuFpsX: return {L"fps_counter", L"x_position", double(g_menuFpsPosition.x), 0, 100, 1};
        case MenuFpsY: return {L"fps_counter", L"y_position", double(g_menuFpsPosition.y), 0, 100, 1};
        case MenuFpsSize: return {L"fps_counter", L"font_size", double(g_menuFpsSize), 12, 48, 1};
        default: return {};
        }
    }

    std::wstring MenuNumber(double value)
    {
        // Shortest spelling that round-trips the same value in the INI and menu.
        char digits[32]{};
        const auto result = std::to_chars(digits, std::end(digits), static_cast<float>(value),
            std::chars_format::general);
        return std::wstring(digits, result.ptr);
    }

    bool SaveMenuNumber(Control row, double next)
    {
        const MenuSetting setting = SettingForRow(row);
        if (!setting.key || !std::isfinite(next) || next < setting.minimum || next > setting.maximum ||
            ((row == MenuTransition || row == MenuZoomOutDuration) && std::fmod(next, 10.) != 0) ||
            ((row == MenuTabList || (row >= TabScale && row <= TabCount) ||
                row == MenuFpsSize || row == MenuFpsX || row == MenuFpsY ||
                row == MenuEaseStrength || row == RequeueDelay || row == BlurStrength || row == PanelStrength || row == BoxStrength) && next != std::trunc(next)))
        {
            g_menuFeedback = L"Enter a value within the supported range.";
            return false;
        }

        const std::wstring value = setting.step == 0 ? (next != 0 ? L"true" : L"false") : MenuNumber(next);
        auto nextConfig = g_zoomConfig;
        std::function<bool(const std::wstring&)> validate;
        if (row == MenuTabList || (row >= TabScale && row <= TabCount))
            validate = [&](const std::wstring& candidate) { return ReadZoomConfig(candidate, nextConfig); };
        if (row == AutoReqEnabled || row == RequeueDelay)
        {
            hiveevents::Stop();
            validate = [&](const std::wstring& candidate)
            {
                std::wstring decoded;
                if (!ReadUtf8BomConfig(candidate, decoded)) return false;
                nextConfig.autoReq = ReadAutoReqSettings(candidate, decoded);
                return row == AutoReqEnabled ? nextConfig.autoReq.enabled == (next != 0) :
                    nextConfig.autoReq.delaySeconds == next;
            };
        }
        std::vector<toolkitini::Edit> changes{{setting.section, setting.key, value}};
        if (row == BlurEnabled || row == BlurStrength)
        {
            // Materialize the legacy per-mask fallbacks before changing the
            // background. Subsequent launches must keep their previous values.
            for (const auto key : {PanelEnabled, PanelStrength, BoxEnabled, BoxStrength})
            {
                const auto mask = SettingForRow(key);
                if (MenuPreference(g_toolkitConfigPath, mask.key).empty())
                    changes.push_back({mask.section, mask.key, mask.step ? MenuNumber(mask.value) :
                        mask.value ? L"true" : L"false"});
            }
        }
        if (!toolkitini::SaveValues(g_toolkitConfigPath, changes, validate))
        {
            g_menuFeedback = L"Could not save bedrock-toolkit.ini";
            return false;
        }

        switch (row)
        {
        case PanelEnabled: g_panelBlur.enabled = next != 0; break;
        case PanelStrength: g_panelBlur.strength = static_cast<int>(next); break;
        case BoxEnabled: g_boxBlur.enabled = next != 0; break;
        case BoxStrength: g_boxBlur.strength = static_cast<int>(next); break;
        case BlurEnabled: g_blurEnabled = next != 0; break;
        case BlurStrength: g_menuBlur = static_cast<int>(next); break;
        case MenuMinimumFov: nextConfig.minimumFov = static_cast<float>(next); break;
        case UseCustomKey: nextConfig.useCustomKey = next != 0; break;
        case MenuFirstFov: nextConfig.firstPersonFov = static_cast<float>(next); break;
        case MenuThirdFov: nextConfig.thirdPersonFov = static_cast<float>(next); break;
        case MenuTransition: nextConfig.transitionDurationMs = static_cast<ULONGLONG>(next); break;
        case MenuZoomOutDuration: nextConfig.zoomOutDurationMs = static_cast<ULONGLONG>(next); break;
        case MenuEaseStrength: nextConfig.easeOutStrength = static_cast<float>(next); break;
        case MenuEaseOut: nextConfig.easeOut = next != 0; break;
        case MenuShowCurrentFov: nextConfig.showCurrentFov = next != 0; break;
        case MenuInEnabled: nextConfig.zoomInEnabled = next != 0; break;
        case MenuOutEnabled: nextConfig.zoomOutEnabled = next != 0; break;
        case MenuSensitivity30: nextConfig.sensitivityAtFov30 = static_cast<float>(next); break;
        case MenuSensitivity1: nextConfig.sensitivityAtFov1 = static_cast<float>(next); break;
        case MenuSmoothing: nextConfig.cameraSmoothingEnabled = next != 0; break;
        case MenuSmoothingStrength: nextConfig.cameraSmoothingStrength = static_cast<float>(next); break;
        case MenuNametagHud:
            nextConfig.showNametagWhenHudHidden = next != 0;
            break;
        case MenuFps: g_menuFpsEnabled = next != 0; break;
        case MenuFpsX: g_menuFpsPosition.x = static_cast<int>(next); break;
        case MenuFpsY: g_menuFpsPosition.y = static_cast<int>(next); break;
        case MenuFpsSize: g_menuFpsSize = static_cast<int>(next); break;
        }
        g_menuEditing = false;
        hiveevents::Stop();
        ++g_settingsRevision;
        ApplyLiveZoomConfig(nextConfig);
        if (row == AutoReqEnabled || row == RequeueDelay)
        {
            SetAutoReqLogging(nextConfig.autoReq);
            if (!nextConfig.autoReq.enabled) kAutoReqTrace.Note("stage=settings decision=disabled");
            g_fpsCounter.RequestSettingsPoll();
        }
        LogZoomStatus("client-menu-setting-saved");
        g_menuFeedback.clear();
        return true;
    }

    std::wstring KeyName(int key)
    {
        if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return std::wstring(1, wchar_t(key));
        if (key >= VK_F1 && key <= VK_F24) return L"F" + std::to_wstring(key - VK_F1 + 1);
        for (const wchar_t* name : {L"SPACE", L"TAB", L"INSERT", L"HOME", L"END", L"PAGEUP", L"PAGEDOWN", L"DELETE", L"BACKSPACE"})
        {
            int parsed = 0;
            if (ParseVirtualKey(name, parsed) && key == parsed) return name;
        }
        return {};
    }

    std::wstring ClipboardColor()
    {
        // Read only a bounded Unicode value on explicit Ctrl+V in the editor.
        std::wstring value;
        if (!OpenClipboard(nullptr)) return value;
        if (HANDLE data = GetClipboardData(CF_UNICODETEXT))
        {
            const size_t count = (std::min)(size_t(8), GlobalSize(data) / sizeof(wchar_t));
            if (const auto* text = static_cast<const wchar_t*>(GlobalLock(data)))
            {
                const auto length = wcsnlen(text, count);
                if (length < count) value.assign(text, length);
                GlobalUnlock(data);
            }
        }
        CloseClipboard();
        return value;
    }

    bool PasteMenuColor(std::wstring text)
    {
        if (text.size() == 6) text.insert(0, 1, L'#');
        unsigned color;
        if (!ParseMainColor(text, color)) return false;
        g_menuEditValue = ColorLabel(color);
        return true;
    }

    void EditMenuValue(Control row, int key, bool control = false, wchar_t character = 0,
        std::wstring (*readColor)() = ClipboardColor)
    {
        if (row == MainColor)
        {
            g_menuFeedback.clear();
            if (control && key == 'V')
            {
                if (!PasteMenuColor(readColor())) { g_menuFeedback = L"Enter six HEX digits."; return; }
            }
            else if (key == VK_BACK && g_menuEditValue.size() > 1) g_menuEditValue.pop_back();
            else if (key == VK_DELETE || (control && key == 'A')) g_menuEditValue = L"#";
            else if (key != VK_RETURN)
            {
                if (control || g_menuEditValue.size() >= 7) return;
                if (character >= L'a' && character <= L'f') character -= L'a' - L'A';
                // The editor already supplies the optional leading '#'.
                if ((character >= L'0' && character <= L'9') || (character >= L'A' && character <= L'F'))
                    g_menuEditValue += character;
                else return;
            }
            unsigned rgb = 0;
            if (!ParseMainColor(g_menuEditValue, rgb))
            {
                if (key == VK_RETURN) g_menuFeedback = L"Enter six HEX digits.";
                return;
            }
            if (key == VK_RETURN && rgb == g_mainColor) { g_menuEditing = false; return; }
            if (!toolkitini::SaveValue(g_toolkitConfigPath, L"ClientMenu", L"MainColor", g_menuEditValue.c_str()))
                g_menuFeedback = L"Could not save bedrock-toolkit.ini";
            else
            {
                hiveevents::Stop();
                ++g_settingsRevision;
                g_mainColor = rgb;
                g_menuEditing = key != VK_RETURN;
                g_menuOverlay.Invalidate();
            }
            return;
        }
        if (row == ActivationKey || row == OpenKey || row == SneakKey || row == TabKey)
        {
            auto nextConfig = g_zoomConfig;
            const auto name = KeyName(key);
            if (row == TabKey) nextConfig.tabList.key = key;
            else if (row == SneakKey) nextConfig.sneakKey = key;
            else if (row == OpenKey) nextConfig.menuKey = key;
            else nextConfig.zoomKey = key;
            if (name.empty() || !DistinctShortcuts(nextConfig) || ((row == SneakKey || row == TabKey) && key == g_sneakBinding.load().key))
            {
                g_menuFeedback = L"Choose a supported, unused shortcut.";
                return;
            }
            bool valid = true;
            const auto validate = [&](const std::wstring& candidate)
            {
                valid = ReadZoomConfig(candidate, nextConfig) &&
                    (row == TabKey ? nextConfig.tabList.key : row == SneakKey ? nextConfig.sneakKey : row == OpenKey ? nextConfig.menuKey : nextConfig.zoomKey) == key;
                return valid;
            };
            if (!toolkitini::SaveValue(g_toolkitConfigPath, L"Shortcuts",
                row == TabKey ? L"TabList" : row == SneakKey ? L"ToggleSneak" : row == OpenKey ? L"ClientMenu" : L"Zoom", name.c_str(), validate))
            {
                g_menuFeedback = valid ? L"Could not save the shortcut." : L"Check the settings and shortcut conflicts.";
                return;
            }
            hiveevents::Stop();
            ++g_settingsRevision;
            ApplyLiveZoomConfig(nextConfig);
            g_menuEditing = false;
            g_menuFeedback.clear();
            return;
        }
        if (key == VK_RETURN)
        {
            wchar_t* end = nullptr;
            const double value = row == MenuSensitivity30 || row == MenuSensitivity1 ?
                std::wcstof(g_menuEditValue.c_str(), &end) : std::wcstod(g_menuEditValue.c_str(), &end);
            if (end == g_menuEditValue.c_str() || *end)
                g_menuFeedback = L"Enter a number.";
            else if (row == MenuTransition || row == MenuZoomOutDuration)
            {
                if (value != std::trunc(value)) g_menuFeedback = L"Enter whole units of 10 ms.";
                else SaveMenuNumber(row, value * 10);
            }
            else SaveMenuNumber(row, value);
        }
        else if (key == VK_BACK && !g_menuEditValue.empty()) g_menuEditValue.pop_back();
        else if (g_menuEditValue.size() < 16)
        {
            if (key >= '0' && key <= '9') g_menuEditValue += wchar_t(key);
            else if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9) g_menuEditValue += wchar_t('0' + key - VK_NUMPAD0);
            else if ((key == VK_OEM_PERIOD || key == VK_DECIMAL) && row != MenuTransition && row != MenuZoomOutDuration) g_menuEditValue += L'.';
            else if ((key == VK_OEM_MINUS || key == VK_SUBTRACT) && g_menuEditValue.empty() &&
                SettingForRow(row).minimum < 0) g_menuEditValue += L'-';
        }
    }

    bool Available(Control control);

    void MoveMenuDrag(int axis)
    {
        auto& drag = *g_menuDrag;
        if (drag.maxScroll)
        {
            const float position = std::clamp(drag.startProgress + (axis - drag.pressedAxis) / drag.trackPixels, 0.f, 1.f);
            if (g_menuScroll != position * drag.maxScroll)
            {
                SetMenuScroll(position * drag.maxScroll);
                g_menuDirty = true;
            }
            return;
        }
        if (!Available(drag.control)) return;
        if (axis == drag.lastAxis) return;
        drag.lastAxis = axis;
        const auto setting = SettingForRow(drag.control);
        if (setting.minimum == setting.maximum) return;

        // Follow the pointer between legal values without saving fractional
        // steps. A failed save leaves the control at its last accepted value.
        // A slide or scale can move the track under a held pointer. Only the
        // pointer's displacement from the press may change the grabbed value.
        const float fraction = std::clamp(drag.startProgress + (axis - drag.pressedAxis) / drag.trackPixels, 0.f, 1.f);
        const auto next = setting.SliderValue(fraction);
        const bool changed = static_cast<float>(next) != static_cast<float>(setting.value);
        const float progress = changed && !SaveMenuNumber(drag.control, next) ? setting.Progress() : fraction;
        g_menuDirty |= changed || progress != drag.progress;
        drag.progress = progress;
    }

    void FinishMenuDrag(std::optional<int> release)
    {
        if (!g_menuDrag) return;
        if (release) MoveMenuDrag(*release);
        g_menuDrag.reset();
        const double now = ZoomTimeMs();
        g_menuVisibility.Animate(1, now, g_menuOpenMs);
        g_pageSlide.Animate(0, now, 150);
        g_menuDirty = true; // Realign with the saved step even on a stationary release.
    }

    void StartToast(double now)
    {
        g_toastPending = false;
        g_toastStart = now;
        g_toastFade = {1, 0, now + 1100, 200};
    }

    void Toast(const wchar_t* text)
    {
        g_toast = text;
        // A control can be activated during opening. Apply it immediately,
        // but don't scale its feedback past the top of the client.
        g_toastPending = menuOpacity.load() < 1;
        if (!g_toastPending) StartToast(ZoomTimeMs());
        g_menuDirty = true;
    }

    void AdvanceToast(double now, float opacity)
    {
        if (g_toast.empty()) return;
        if (g_toastPending)
        {
            if (opacity < 1) return;
            StartToast(now);
        }
        if (now < g_toastStart + 150 || now >= g_toastFade.start) g_menuDirty |= now - g_menuFrameTime >= 8;
        if (now >= g_toastFade.start + g_toastFade.duration) { g_toast.clear(); g_menuDirty = true; }
    }

    float ToastOpacity(double now)
    {
        return now >= g_toastFade.start ? g_toastFade.At(now) : Motion{0,1,g_toastStart,110}.At(now);
    }

    constexpr wchar_t kKeyPrompt[] = L"Press a key";

    void DismissKeyPrompt()
    {
        if (g_toast != kKeyPrompt) return;
        // The worker may have prepared a brighter frame than the player saw.
        // Fade only the visible prompt, independent of the editor's lifetime.
        const auto shown = menupresent::presentedMenu.Read();
        if (g_toastPending || !shown.state || shown.state->sampledAt < g_toastStart ||
            shown.state->primary.view.toast != g_toast)
        {
            g_toast.clear();
            return;
        }
        const auto opacity = shown.state->primary.view.toastOpacity;
        g_toastFade = {opacity, 0, ZoomTimeMs(), 200};
    }

    void ToggleFavorite(Control key)
    {
        if (key < MenuZoom || key > MenuPacks) return;
        const unsigned mask = g_menuNavigation.favorites ^ (1u << key);
        std::wstring names;
        for (const auto item : Controls(Page::Home))
            if (item != Avatar && (mask & (1u << item)))
            {
                if (!names.empty()) names += L",";
                names += Label(item);
            }
        if (!toolkitini::SaveValue(g_toolkitConfigPath, L"ClientMenu", L"Favorites", names.c_str()))
            return Toast(L"Could not save Favorites");
        ++g_settingsRevision;
        g_menuNavigation.SetFavorites(mask);
        g_menuHasSelection = false;
        Toast(g_menuNavigation.Favorite(key) ? L"Added to FAVORITES" : L"Removed from FAVORITES");
    }

    bool Available(Control control)
    {
        const auto parent = Dependency(control);
        return parent == control || SettingForRow(parent).value != 0;
    }

    View MenuView();

    bool g_confirmReset = false;

    bool RestoreMenuDefaults(Page page)
    {
        if (Grid(page)) return false;
        const bool all = page == Page::General;
        std::vector<toolkitini::Edit> changes;
        ZoomConfig defaults;
        // New installations opt into smoothing. A missing key in a legacy
        // file deliberately has a different compatibility fallback.
        defaults.cameraSmoothingEnabled = true;
        for (auto target : {Page::Zoom, Page::Sneak, Page::Nametag, Page::AutoReq, Page::TabList})
        {
            if (!all && target != page) continue;
            for (auto row : Controls(target))
            {
                const auto setting = SettingForRow(row, defaults);
                if (setting.key)
                    changes.push_back({setting.section, setting.key, setting.step ? MenuNumber(setting.value) :
                        setting.value ? L"true" : L"false"});
            }
        }
        const bool resetTabList = all || page == Page::TabList;
        if (resetTabList)
        {
            const auto enabled = SettingForRow(MenuTabList, defaults);
            changes.push_back({enabled.section, enabled.key, enabled.value ? L"true" : L"false"});
            changes.push_back({L"Shortcuts", L"TabList", KeyName(defaults.tabList.key)});
        }
        if (all || page == Page::Zoom) changes.push_back({L"Shortcuts", L"Zoom", KeyName(defaults.zoomKey)});
        if (all || page == Page::Sneak) changes.push_back({L"Shortcuts", L"ToggleSneak", KeyName(defaults.sneakKey)});
        if (all || page == Page::Fps)
        {
            const fpscounter::Settings fps;
            changes.push_back({L"fps_counter", L"enabled", fps.enabled ? L"true" : L"false"});
            changes.push_back({L"fps_counter", L"font_size", std::to_wstring(fps.fontSize)});
            changes.push_back({L"fps_counter", L"x_position", std::to_wstring(fps.position.x)});
            changes.push_back({L"fps_counter", L"y_position", std::to_wstring(fps.position.y)});
        }
        if (all)
        {
            changes.push_back({L"Shortcuts", L"ClientMenu", KeyName(defaults.menuKey)});
            changes.push_back({L"ClientMenu", L"MainColor", ColorLabel(kDefaultMainColor)});
            changes.push_back({L"ClientMenu", L"AnimationDurationMs", L""});
            for (auto row : {BlurEnabled, BlurStrength, PanelEnabled, PanelStrength, BoxEnabled, BoxStrength})
            {
                const auto setting = SettingForRow(row);
                const int strength = row == PanelStrength ? kDefaultPanelBlur : row == BoxStrength ? kDefaultBoxBlur : kDefaultBlur;
                changes.push_back({setting.section, setting.key, setting.step ? std::to_wstring(strength) : L"true"});
            }
        }

        ZoomConfig next;
        bool valid = true;
        const auto validate = [&](const std::wstring& candidate)
        {
            const auto sneak = g_sneakBinding.load().key;
            valid = ReadZoomConfig(candidate, next) &&
                (!(all || page == Page::Sneak) || next.sneakKey != sneak) &&
                (!resetTabList || next.tabList.key != sneak);
            return valid;
        };
        if (!toolkitini::SaveValues(g_toolkitConfigPath, changes, validate))
        {
            Toast(valid ? L"Could not save settings" : L"Check settings and shortcut conflicts");
            return false;
        }

        hiveevents::Stop();
        ++g_settingsRevision;
        ApplyLiveZoomConfig(next);
        if (all || page == Page::Fps)
        {
            const fpscounter::Settings fps;
            g_menuFpsEnabled = fps.enabled;
            g_menuFpsSize = fps.fontSize;
            g_menuFpsPosition = fps.position;
        }
        if (all)
        {
            g_mainColor = kDefaultMainColor;
            g_blurEnabled = true;
            g_menuBlur = kDefaultBlur;
            g_panelBlur = {true, kDefaultPanelBlur};
            g_boxBlur = {true, kDefaultBoxBlur};
        }
        g_fpsCounter.RequestSettingsPoll();
        g_menuOverlay.Invalidate();
        Toast(all ? L"All settings reset" : L"Settings reset");
        return true;
    }

    void ActivateMenuControl(Control control, const MenuInput& input = {})
    {
        if (control == ResetSettings)
        {
            if (g_menuNavigation.page == Page::General)
            {
                if (!g_confirmReset)
                {
                    g_confirmReset = true;
                    Toast(L"Confirm reset or press Esc");
                    return;
                }
                // A double-click or queued Enter must not confirm unseen UI.
                if (!input.state || !input.state->primary.view.confirmReset) return;
            }
            g_confirmReset = false;
            RestoreMenuDefaults(g_menuNavigation.page);
            return;
        }
        g_confirmReset = false;
        if (!Available(control)) return;
        const bool toggle = Grid(g_menuNavigation.page) && control > Avatar && control <= MenuPacks;
        const bool before = toggle && MenuView().enabled[control];
        if (toggle) g_homeMotion.Press(control, ZoomTimeMs());
        const MenuSetting setting = SettingForRow(control);
        switch (control)
        {
        case Avatar: if (!Grid(g_menuNavigation.page)) g_menuNavigation.Show(g_menuNavigation.parent); break;
        case MenuZoom:
            if (g_zoomReadiness == 2) g_zoomEnabled.store(!g_zoomEnabled.load());
            break;
        case MenuNametag: LogNametagStatus(nametag::Toggle() ? "menu-toggle" : "menu-toggle-refused"); break;
        case MenuDay: LogAlwaysDayStatus(alwaysday::Toggle() ? "menu-toggle" : "menu-toggle-refused"); break;
        case MenuBright: LogFullBrightStatus(fullbright::Toggle() ? "menu-toggle" : "menu-toggle-refused"); break;
        case MenuFps:
            if (g_menuFpsReady) SaveMenuNumber(control, !g_menuFpsEnabled);
            break;
        case MenuSneak: g_sneakEnabled = !g_sneakEnabled; ResetSneak(); break;
        case MenuTabList:
            if (g_tabListReady || g_zoomConfig.tabList.enabled) SaveMenuNumber(control, !setting.value);
            break;
        case MenuPacks:
            if (g_packsEnabled.load() || (g_autoReqExactBuild && g_minecraftGameUpdateReplacementVerified &&
                g_packSettingsReady.load()))
            {
                ++g_packGeneration;
                g_packsEnabled.store(!g_packsEnabled.load());
                g_fpsCounter.RequestSettingsPoll();
            }
            break;
        case MenuAutoReq: case AutoReqEnabled:
            if (!SaveMenuNumber(AutoReqEnabled, !g_zoomConfig.autoReq.enabled))
                Toast(L"Could not save Auto RQ settings");
            else Toast(g_zoomConfig.autoReq.enabled ? L"Auto RQ saved. Exact Hive queue unavailable on this build" :
                L"Auto RQ disabled");
            return;
        case TabAvatars: case TabTitle: case TabCount:
        case UseCustomKey: case BlurEnabled: case PanelEnabled: case BoxEnabled: case MenuEaseOut: case MenuShowCurrentFov:
        case MenuInEnabled: case MenuOutEnabled: case MenuNametagHud: case MenuSmoothing:
            SaveMenuNumber(control, !setting.value); break;
        default:
            if (setting.key || control == TabKey || control == SneakKey || control == ActivationKey || control == OpenKey || control == MainColor)
            {
                g_menuEditing = true;
                if (control == TabKey || control == ActivationKey || control == SneakKey || control == OpenKey)
                    Toast(kKeyPrompt);
                g_menuEditValue = control == MainColor ? L"#" : L"";
                g_menuFeedback.clear();
            }
        }
        if (toggle)
        {
            const bool after = MenuView().enabled[control];
            Toast(before == after ? L"Module unavailable" : after ? L"Module enabled" : L"Module disabled");
        }
    }

    void DropPendingMenuInput()
    {
        g_menuKeysPending.clear();
        std::optional<int> release;
        {
            std::lock_guard lock(g_menuMouseMutex);
            if (g_menuDrag)
            {
                for (size_t i = 0; i < g_menuMouseCount; ++i)
                {
                    if (g_menuMouseEvents[i].kind == MenuMouseEvent::LeftUp)
                    {
                        release = g_menuDrag->maxScroll ? g_menuMouseEvents[i].y : g_menuMouseEvents[i].x;
                        break;
                    }
                }
            }
            for (size_t i = 0; i < g_menuMouseCount; ++i) g_menuMouseEvents[i].input = {};
            g_menuMouseCount = 0;
        }
        FinishMenuDrag(release);
    }

    void BeginMenuOpening(double now, float opacity = 0)
    {
        g_menuVisibility = {opacity, 1, now, g_menuOpenMs * (1. - opacity)};
        g_menuOpeningPending = opacity < 1;
        menuOpacity.store(g_menuVisibility.from);
    }

    float SampleMenuVisibility(double now)
    {
        if (g_menuOpeningPending)
        {
            const auto first = menupresent::presentedMenu.FirstShown();
            if (!first) return g_menuVisibility.from;
            g_menuVisibility.start = PerformanceTimeMs(*first);
            g_menuOpeningPending = false;
        }
        return g_menuVisibility.Linear(now);
    }

    void BeginMenuDrawing(HWND gameWindow, bool reopening = false)
    {
        if (!reopening) g_menuSession = menupresent::presentedMenu.Reset(nullptr, g_menuSuspended);
        if (std::exchange(g_menuSuspended, false))
        {
            menupresent::resumeFrame.Cancel();
            LogZoomStatus("client-menu-resumed");
        }
        g_menuDirty = true;
        g_menuPainted = false;
        menupresent::lastDraw.store(0);
        menupresent::drawResult.store(S_OK);
        menupresent::tabDisplay.BlockUntilRelease();
        menupresent::drawing.store(true);
        g_menuPointer.Request(gameWindow);
    }

    bool StartMenuDrawing(HWND gameWindow, bool reopening = false)
    {
        if (!g_menuCursorClip.Release(gameWindow)) return false;
        BeginMenuDrawing(gameWindow, reopening);
        return true;
    }

    void SuspendMenu(bool keepNotice = false)
    {
        if (!g_toast.empty()) { g_toast.clear(); g_menuDirty = true; }
        menupresent::resumeFrame.Cancel();
        if (g_menuSuspended)
        {
            // A notice-only foreground frame can arrive before input resumes.
            // A second interruption invalidates that sample as well.
            if (!keepNotice && std::atomic_load(&menupresent::noticePixels))
                menupresent::presentedMenu.ConfirmNotice(++menupresent::menuSerial, {}, false);
            return;
        }
        g_menuSuspended = true;
        menupresent::drawing.store(false);
        menupresent::MenuFrame shown;
        g_menuSession = menupresent::presentedMenu.Reset(&shown, false, keepNotice);
        // Repeated resizes before the first matching commit are one recovery.
        if (shown.bitmap || !keepNotice) g_menuResumeDeadline = 0;
        const float opacity = shown.bitmap ? shown.opacity : g_menuVisibility.from;
        if (shown.bitmap && shown.bitmap->state)
        {
            const auto& state = *shown.bitmap->state;
            if (state.scrollRevision == g_menuScrollRevision &&
                state.primary.view.navigation.page == g_menuNavigation.page)
            {
                // Keep the latest wheel target, but only resume velocity
                // in its direction if another notch has reversed motion.
                g_menuScroll = state.primary.scroll;
                g_menuScrollVelocity = (g_menuScrollTarget - g_menuScroll) * state.scrollVelocity > 0
                    ? state.scrollVelocity : 0;
            }
        }
        g_menuScrollResumePending = g_menuScroll != g_menuScrollTarget;
        const auto prepared = std::atomic_exchange(&menupresent::pixels, std::shared_ptr<const MenuPixels>{});
        g_menuPointer.Request(nullptr);
        // Keep the original in-game clip until this menu is dismissed. Focus
        // loss can release the OS clip before Minecraft has reestablished it.
        DropPendingMenuInput();
        const auto& artwork = g_menuOverlay.Artwork();
        // Finishing a drag can snap a fractional thumb to its saved step.
        // Edits, switches and navigation may already be rasterized but still
        // waiting for presentation. Repaint either state at the held pose.
        if (g_menuDirty || (prepared && prepared != artwork)) g_menuOverlay.Invalidate();
        const auto* home = artwork && artwork->geometry && artwork->geometry->page == Page::Home
            ? &artwork->geometry->home : nullptr;
        if (g_homeMotion.Suspend(home) && (home || Grid(g_menuNavigation.page)))
            g_menuOverlay.Invalidate();
        // A slide can be interrupted on its first, entirely transparent
        // content sample. Settle the destination while retaining the last
        // confirmed opening scale, opacity and scroll through activation.
        if (g_pageSlide.from || shown.offset || g_switchesMoving ||
            (g_displayedPage && g_displayedPage->view.navigation.page != g_menuNavigation.page))
        {
            g_pageSlide = {};
            g_outgoingPage.reset();
            g_switchMotion = {};
            g_switchesMoving = false;
            g_menuOverlay.Invalidate();
        }
        // Forward repeats and releases to Minecraft or the newly focused app.
        // Preserve the down flags so a held key cannot become a fresh press.
        g_menuKeysCaptured.fill(false);
        BeginMenuOpening(ZoomTimeMs(), opacity);
        LogZoomStatus("client-menu-suspended");
    }

    bool FreshPresentation(ULONGLONG now, ULONGLONG last)
    {
        return last && (last >= now || now - last < 300);
    }

    // Before the first menu commit and after dismissal the same composition
    // target carries just the sharp banner. A menu commit adds artwork under
    // it atomically, even when the worker trails several game presentations.
    template<typename Focused>
    void UpdateStandaloneNotice(HWND game, bool parkMenu, Focused focused)
    {
        using namespace menupresent;
        const bool menu = drawing.load() || g_menuOpen.load();
        if (menu && !parkMenu && g_menuOverlay.VisibleMenu()) return;
        const auto active = std::atomic_load(&noticePixels);
        const auto sample = presentedMenu.ForegroundNotice(active);
        const auto eligible = [&]
        {
            DWORD process = 0;
            return game && game == menupresent::window.load() && observing.load() &&
                GetWindowThreadProcessId(game, &process) && process == GetCurrentProcessId() &&
                focused() && FreshPresentation(GetTickCount64(), lastFrame.load()) &&
                presentedMenu.ForegroundNotice(std::atomic_load(&noticePixels)).pixels == sample.pixels;
        };
        if (sample.pixels)
        {
            const HRESULT result = eligible() ?
                g_menuOverlay.Present(game, {}, 0, 0, eligible, sample, menu) : S_FALSE;
            if (result == S_OK && eligible()) return;
            if (FAILED(result)) sample.Committed(result, false, GetTickCount64());
            presentedMenu.ConfirmNotice(++menuSerial, {}, false);
        }
        if (menu && g_menuOverlay.Artwork()) g_menuOverlay.Park();
        else g_menuOverlay.Clear();
    }

    void UpdateStandaloneNotice(HWND game)
    {
        UpdateStandaloneNotice(game, false, [game] { return MenuFocused(game); });
    }

    void ResetMenuFrame()
    {
        g_menuResumeDeadline = 0;
        menupresent::drawing.store(false);
        g_menuSession = menupresent::presentedMenu.Reset();
        std::atomic_store(&menupresent::pixels, std::shared_ptr<const MenuPixels>{});
        g_menuVisibility = {};
        g_menuOpeningPending = false;
        g_switchMotion = {};
        g_switchesMoving = false;
        g_displayedPage.reset();
        g_outgoingPage.reset();
        g_pendingNavigation.reset();
    }

    void ClearMenuFrame()
    {
        ResetMenuFrame();
        UpdateStandaloneNotice(menupresent::window.load());
    }

    // A native screen can pass through an unreadable stack while the game
    // keeps presenting. Neither state authorizes menu input. The verified
    // foreground notice remains independently eligible, even if this was
    // the last game frame or a menu close was in progress.
    template<typename Focused>
    void ParkForBlockedScreen(HWND game, Focused focused)
    {
        if (g_menuOpen.load()) SuspendMenu(true);
        else
        {
            ResetMenuFrame();
            DropPendingMenuInput();
        }
        menupresent::presentedMenu.SetPassive({});
        UpdateStandaloneNotice(game, true, focused);
    }

    bool RestoreMenuLayers(const MenuState& state)
    {
        try
        {
            g_displayedPage = state.primary;
            g_outgoingPage = state.outgoing;
        }
        catch (const std::bad_alloc&) { return false; }
        g_switchMotion = state.switches;
        g_switchesMoving = state.moving;
        g_menuFrameTime = state.sampledAt;
        return true;
    }

    bool FreezeMenuFrame()
    {
        const auto frame = menupresent::presentedMenu.Freeze(g_menuSession);
        if (!frame.bitmap || !frame.bitmap->state || !RestoreMenuLayers(*frame.bitmap->state)) return false;
        const auto& state = *frame.bitmap->state;
        if (frame.offset) g_displayedPage->offset = *frame.offset;
        g_pendingNavigation.reset();
        const unsigned favorites = g_menuNavigation.favorites;
        g_menuNavigation = state.primary.view.navigation;
        g_menuNavigation.SetFavorites(favorites);
        g_menuHasSelection = state.selected;
        g_menuKeyboardSelection = state.keyboard;
        g_homeMotion = frame.bitmap->geometry->home;
        SetMenuScroll(state.primary.scroll);
        g_menuOpeningPending = false;
        g_menuVisibility = {frame.opacity, frame.opacity};
        g_menuVisibility.Animate(0, ZoomTimeMs(), g_menuCloseMs);
        return true;
    }

    void HideMenuOverlay()
    {
        menupresent::presentedMenu.SetPassive({});
        if (g_menuOverlay.VisibleMenu()) g_menuOverlay.Park();
    }

    void DismissMenu(bool animate)
    {
        g_confirmReset = false;
        const bool open = g_menuOpen.exchange(false);
        if (!open && !menupresent::drawing.load()) return;
        if (open)
        {
            // Keep fresh menu-key edges already observed after an ordinary
            // close. Retire actions and geometry belonging to the old page.
            std::deque<QueuedMenuKey> reopen;
            if (animate)
                for (const auto& press : g_menuKeysPending)
                    if (IsMenuShortcut(press.key)) reopen.emplace_back(press.key);
            DropPendingMenuInput();
            g_menuKeysPending.swap(reopen);
            g_menuFeedback.clear();
            g_menuEditValue.clear();
            g_toast.clear();
        }
        if (!animate || !open || g_menuSuspended || !std::atomic_load(&menupresent::pixels) ||
            !FreezeMenuFrame()) ClearMenuFrame();
        if (!open) return;
        menupresent::resumeFrame.Cancel();
        g_menuSuspended = false;
        g_menuEditing = false;
        g_menuPointer.Request(nullptr);
        g_menuCursorClip.Restore();
        LogZoomStatus("client-menu-closed");
    }

    void CloseMenu() { DismissMenu(false); }

    screens::State ReadMenuHost(HWND game)
    {
        DWORD process = 0;
        if (!game || game != menupresent::window.load() || !GetWindowThreadProcessId(game, &process) ||
            process != GetCurrentProcessId() || !menupresent::observing.load() || !g_menuInputReady.load() ||
            !g_menuPainter.Ready() || !IsWindowVisible(game) || IsIconic(game)) return screens::State::Uncertain;
        return screens::ReadState();
    }

    template<typename ReadFocus>
    bool MenuHostAvailable(bool focused, screens::State screen, bool ready, ULONGLONG now, ReadFocus readFocus)
    {
        const bool gameplay = screen == screens::State::Gameplay;
        const auto game = menupresent::window.load();
        if (!focused)
        {
            // A late loss also invalidates a standalone sample. Refocusing
            // before the end of the tick must not revive it without a frame.
            if (!g_menuOpen.load() && std::atomic_load(&menupresent::noticePixels))
                menupresent::presentedMenu.ConfirmNotice(++menupresent::menuSerial, {}, false);
            if (g_menuOpen.load())
            {
                SuspendMenu();
                if (g_menuOverlay.VisibleMenu() && g_menuOverlay.HasNotice())
                {
                    const auto valid = [game] { return ReadMenuHost(game) == screens::State::Gameplay; };
                    if (g_menuOverlay.SyncVisible(game, {}, valid) != S_OK) HideMenuOverlay();
                }
                g_menuResumeDeadline = 0;
                return false;
            }
        }
        else if (!gameplay && (g_menuOpen.load() || menupresent::drawing.load()))
        {
            ParkForBlockedScreen(game, readFocus);
            if (screen == screens::State::MinecraftScreen)
            {
                g_menuResumeDeadline = 0;
                return false;
            }
        }
        else if (gameplay && g_menuOpen.load() && !g_menuSuspended)
        {
            // The client can change again before queued keys are drained.
            const auto input = menupresent::presentedMenu.Read();
            RECT client{};
            if (input.geometry && (!GetClientRect(game, &client) || !input.MatchesClient(client.right, client.bottom)))
            {
                FinishMenuDrag();
                SuspendMenu(true);
            }
        }
        if (g_menuSuspended)
        {
            // Bridge short transitions without granting indefinite suspension
            // to unreadable stacks or a missing renderer on return.
            if (!g_menuResumeDeadline) g_menuResumeDeadline = now + 1500;
            if (now < g_menuResumeDeadline)
                return gameplay && menupresent::resumeFrame.Ready() && ready;
        }
        else if (focused && gameplay && ready) return true;
        CloseMenu();
        DropPendingMenuInput();
        return false;
    }

    bool MenuHostAvailable(bool focused, screens::State screen, bool ready, ULONGLONG now)
    {
        return MenuHostAvailable(focused, screen, ready, now,
            [] { return MenuFocused(menupresent::window.load()); });
    }

    void AdvanceMenuClose(double now)
    {
        const float opacity = CloseProgress(g_menuVisibility, now);
        menuOpacity.store(opacity);
        if (!opacity) ClearMenuFrame();
    }

    bool ChangingMenuPage()
    {
        return g_displayedPage && g_displayedPage->view.navigation.page != g_menuNavigation.page;
    }

    // Both layers describe the last published bitmap until its replacement
    // succeeds, even when several keyboard events arrive in one worker tick.
    std::optional<MenuPage>& OutgoingMenuPage()
    {
        return ChangingMenuPage() ? g_displayedPage : g_outgoingPage;
    }

    void SampleMenuSwitches(View& view, float offset, double now)
    {
        auto& previous = OutgoingMenuPage();
        g_switchesMoving = g_switchMotion.Sample(view, now, offset && previous ? &previous->view : nullptr);
    }

    void CommitMenuPage(MenuPage page)
    {
        if (!page.offset) g_outgoingPage.reset();
        else if (ChangingMenuPage()) g_outgoingPage = std::move(g_displayedPage);
        g_displayedPage = std::move(page);
    }

    void AnimatePageChange(const MenuInput& input = {})
    {
        g_confirmReset = false;
        const double now = ZoomTimeMs();
        // A later paint can already have discarded the returning page. Use
        // the layers seen by this press, keeping its logical destination and
        // any selection made by earlier keys in the same queue.
        if (input.state)
        {
            const bool advanced = g_menuFrameTime != input.state->sampledAt;
            if (!RestoreMenuLayers(*input.state)) { CloseMenu(); return; }
            if (input.presentedOffset)
            {
                g_displayedPage->offset = *input.presentedOffset;
                if (!*input.presentedOffset) g_outgoingPage.reset();
            }
            if (advanced)
            {
                g_switchMotion.Resume(g_menuFrameTime, now);
                g_menuFrameTime = now;
            }
        }
        g_pendingNavigation.reset();
        // A settings page is primary until the first return frame, then
        // outgoing until the originating grid has been presented at rest.
        const bool showingGrid = g_displayedPage && Grid(g_displayedPage->view.navigation.page);
        const auto& settings = showingGrid ? g_outgoingPage : g_displayedPage;
        if (settings && g_menuNavigation.page != Page::General &&
            !Grid(settings->view.navigation.page) && !Grid(g_menuNavigation.page) &&
            g_menuNavigation.page != settings->view.navigation.page)
        {
            g_pendingNavigation = g_menuNavigation;
            if (showingGrid) g_menuNavigation = g_displayedPage->view.navigation;
            else g_menuNavigation.Show(settings->view.navigation.parent);
        }
        const auto& returning = ChangingMenuPage() ? g_outgoingPage : g_displayedPage;
        const auto source = input.geometry ? input.geometry->page : g_displayedPage ? g_displayedPage->view.navigation.page : Page::Home;
        const float direction = Grid(g_menuNavigation.page) &&
            (!Grid(source) || ActiveTab(g_menuNavigation.page) < ActiveTab(source)) ? -1.f : 1.f;
        const bool betweenGrids = Grid(source) && Grid(g_menuNavigation.page);
        const float offset = betweenGrids ? 0.f :
            ChangingMenuPage() ? direction : g_displayedPage ? g_displayedPage->offset : 0.f;
        g_pageSlide = {offset, 0, now, 150 * std::abs(offset)};
        g_homeMotion = input.geometry && input.geometry->page == Page::Home ? input.geometry->home : HomeMotion{};
        SetMenuScroll(returning && returning->view.navigation.page == g_menuNavigation.page ? returning->scroll : 0.f);
    }

    void ContinueNavigation()
    {
        const auto input = menupresent::presentedMenu.Read();
        if (!input.state || !input.MatchesClient(g_menuSize.cx, g_menuSize.cy) ||
            input.geometry->session != g_menuSession || !g_displayedPage ||
            input.geometry->page != g_displayedPage->view.navigation.page) return;
        if (input.presentedOffset && input.state->sampledAt == g_menuFrameTime && !g_menuDrag)
        {
            g_displayedPage->offset = *input.presentedOffset;
            if (!*input.presentedOffset && !ChangingMenuPage())
            {
                g_pageSlide = {};
                g_outgoingPage.reset();
                g_menuDirty = true; // Restore the native-resolution, single-layer endpoint.
            }
        }
        if (!g_pendingNavigation || !input.geometry->interactive || !Grid(input.geometry->page) || input.Offset() != 0) return;
        g_menuNavigation = *g_pendingNavigation;
        AnimatePageChange(input);
        g_menuDirty = true;
    }

    void ReverseMenuClose(double now)
    {
        const float displayed = menupresent::presentedMenu.Reopen();
        BeginMenuOpening(now, displayed);
        // Resume both page layers from the last displayed position.
        const float offset = g_displayedPage->offset;
        g_pageSlide = {offset, 0, now, 150 * std::abs(offset)};
        g_switchMotion.Resume(g_menuFrameTime, now);
        g_menuFrameTime = now;
        g_menuOpen.store(true);
    }

    void ApplyMenuKey(int key, bool fpsReady, const MenuInput& input = menupresent::presentedMenu.Read(),
        bool controlDown = false, wchar_t character = 0, std::wstring (*readColor)() = ClipboardColor)
    {
        if (g_confirmReset && key != VK_RETURN)
        {
            g_confirmReset = false;
            g_menuDirty = true;
            if (key == VK_ESCAPE) { Toast(L"Reset canceled"); return; }
        }
        if (g_menuOpen.load() && g_menuEditing)
        {
            if (key == VK_ESCAPE)
            {
                g_menuEditing = false;
                g_menuFeedback.clear();
            }
            else if (Available(g_menuNavigation.Selected())) EditMenuValue(g_menuNavigation.Selected(), key, controlDown, character, readColor);
            else g_menuEditing = false;
            if (!g_menuEditing) DismissKeyPrompt();
            g_menuDirty = true;
            return;
        }
        if (IsMenuShortcut(key) || key == VK_ESCAPE)
        {
            const bool open = IsMenuShortcut(key) && !g_menuOpen.load() && MenuHostReady();
            if (!open) { DismissMenu(true); return; }
            hiveevents::Stop();
            if ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) |
                GetAsyncKeyState(VK_MBUTTON) | GetAsyncKeyState(VK_XBUTTON1) | GetAsyncKeyState(VK_XBUTTON2)) & 0x8000)
                return;
            const double now = ZoomTimeMs();
            if (g_displayedPage && g_menuVisibility.to == 0 && CloseProgress(g_menuVisibility, now) > 0)
            {
                if (!StartMenuDrawing(menupresent::window.load(), true)) return;
                ReloadMenuBlur(g_toolkitConfigPath);
                ReverseMenuClose(now);
                return;
            }
            SetMenuScroll(0);
            g_menuEditing = false;
            g_menuFeedback.clear();
            g_menuNavigation.Show(Page::Home);
            g_menuHasSelection = false;
            g_menuKeyboardSelection = false;
            g_homeMotion = {};
            LoadMenuSession(g_toolkitConfigPath);
            g_menuNavigation.SetFavorites(LoadFavorites(g_toolkitConfigPath));
            g_fpsCounter.RequestSettingsPoll();
            g_toast.clear();
            g_menuFpsReady = fpsReady;
            const auto fpsSettings = fpscounter::LoadSettings(g_toolkitConfigPath);
            g_menuFpsEnabled = fpsSettings.enabled;
            g_menuFpsSize = fpsSettings.fontSize;
            g_menuFpsPosition = fpsSettings.position;
            if (!StartMenuDrawing(menupresent::window.load())) return;
            BeginMenuOpening(now);
            if (!g_packApplying.load() && g_packSaveUnconfirmed.exchange(false))
                Toast(L"Check your selection in Global Resources");
            else if (g_zoomConfig.autoReq.enabled) Toast(L"Auto RQ unavailable. Exact Hive queue unverified");
            g_displayedPage.reset();
            g_outgoingPage.reset();
            g_pendingNavigation.reset();
            g_switchMotion = {};
            g_pageSlide = {};
            g_menuSize = {};
            g_menuOpen.store(true);
            LogZoomStatus("client-menu-opened");
        }
        else if (g_menuOpen.load() && (key == 'F' || key == VK_RETURN || key == VK_APPS || key == VK_TAB || key == VK_UP ||
            key == VK_DOWN || key == VK_LEFT || key == VK_RIGHT))
        {
            // Keyboard actions can follow a completed edit before its disabled
            // mouse targets have been repainted.
            if (g_menuDrag || (input.geometry && (input.geometry->session != g_menuSession ||
                !input.MatchesClient(g_menuSize.cx, g_menuSize.cy)))) return;
            if (key == VK_TAB)
            {
                const auto tab = g_pendingNavigation ? g_pendingNavigation->Tab() : g_menuNavigation.Tab();
                g_menuNavigation.Show(kTabs[(tab + 1) % std::size(kTabs)]);
                g_menuHasSelection = g_menuKeyboardSelection = false;
                g_menuFeedback.clear();
                AnimatePageChange(input);
                g_menuDirty = true;
                return;
            }
            // Tab and dismissal remain available on pages without controls.
            if (g_menuNavigation.Items().empty()) return;
            // The logical grid includes returning tiles before they can be
            // drawn. Resolve both selection and activation against the frame
            // captured by this key, even if a newer bitmap has since arrived.
            if (Grid(g_menuNavigation.page) && input.geometry && Grid(input.geometry->page))
            {
                const auto& frame = *input.geometry;
                if (frame.page != g_menuNavigation.page || !frame.interactive ||
                    (frame.page == Page::Favorites && frame.favorites != g_menuNavigation.favorites)) return;
                const int dx = (key == VK_RIGHT) - (key == VK_LEFT);
                const int dy = (key == VK_DOWN) - (key == VK_UP);
                // Arrows on a scrolling grid can reveal an offscreen row.
                if (!frame.layout.maxScroll || (!dx && !dy))
                {
                    const int index = g_menuHasSelection && (dx || dy)
                        ? g_menuNavigation.MovedIndex(dx, dy) : g_menuNavigation.index;
                    const auto* tile = frame.layout.Find(g_menuNavigation.Items()[index]);
                    if (!tile || tile->index != index) return;
                }
            }
            if (key == 'F')
            {
                // A prepared page can precede its first successful presentation.
                // Never reinterpret a queued F on that page or a reordered grid.
                if (ChangingMenuPage() || g_pendingNavigation || !input.Fits(g_menuSize.cx, g_menuSize.cy) ||
                    input.geometry->page != g_menuNavigation.page || std::abs(input.Offset()) >= 1 ||
                    (input.geometry->page == Page::Favorites && input.geometry->favorites != g_menuNavigation.favorites)) return;
                if (Grid(g_menuNavigation.page))
                {
                    if (g_menuHasSelection) ToggleFavorite(g_menuNavigation.Selected());
                }
                else ToggleFavorite(Module(g_menuNavigation.page));
                return;
            }
            g_menuKeyboardSelection = true;
            if (!g_menuHasSelection)
            {
                if (key == VK_RETURN || key == VK_APPS) return;
                g_menuHasSelection = true;
                const Layout layout(g_menuSize.cx, g_menuSize.cy, g_menuNavigation, g_menuScroll);
                SetMenuScroll(layout.ScrollToIndex(g_menuNavigation.index));
                g_menuFeedback.clear();
                g_menuDirty = true;
                return;
            }
            g_menuFeedback.clear();
            const auto page = g_menuNavigation.page;
            auto control = g_menuNavigation.Selected();
            if (key == VK_RETURN)
            {
                if (!SettingForRow(control).step) ActivateMenuControl(control, input);
            }
            else if (key == VK_APPS) { g_menuHasSelection = true; g_menuNavigation.OpenSettings(); g_menuHasSelection = false; g_menuFeedback.clear(); }
            else if (key == VK_UP || key == VK_DOWN) { g_menuHasSelection = true; g_menuNavigation.Move(0, key == VK_DOWN ? 1 : -1); }
            else if (key == VK_LEFT || key == VK_RIGHT)
            {
                g_menuHasSelection = true;
                auto setting = SettingForRow(control);
                if (Grid(g_menuNavigation.page) || !setting.key) g_menuNavigation.Move(key == VK_RIGHT ? 1 : -1, 0);
                else if (setting.step && Available(control)) SaveMenuNumber(control, std::clamp(setting.value +
                    (key == VK_RIGHT ? setting.step : -setting.step), setting.minimum, setting.maximum));
            }
            if (page != g_menuNavigation.page)
            {
                AnimatePageChange(input);
            }
            else
            {
                const Layout layout(g_menuSize.cx, g_menuSize.cy, g_menuNavigation, g_menuScroll);
                SetMenuScroll(layout.ScrollToIndex(g_menuNavigation.index));
            }
        }
        g_menuDirty = true;
    }

    void DrainMenuMouse(uint64_t through = UINT64_MAX);

    template<typename Translate = decltype(&ToUnicodeEx)>
    void DrainMenuKeys(bool fpsReady, Translate translate = ToUnicodeEx, std::wstring (*readColor)() = ClipboardColor)
    {
        while (!g_menuKeysPending.empty())
        {
            const auto event = std::move(g_menuKeysPending.front());
            g_menuKeysPending.pop_front();
            // Mouse events arrive on the window thread. Apply only the prefix
            // already queued at this press, leaving later clicks in order.
            if (event.mouseThrough)
            {
                const bool open = g_menuOpen.load();
                DrainMenuMouse(event.mouseThrough);
                if (open && !g_menuOpen.load() && !IsMenuShortcut(event.key)) continue;
            }
            // An earlier queued Enter or Escape can start or end the edit.
            const bool color = g_menuOpen.load() && g_menuEditing && g_menuNavigation.Selected() == MainColor;
            const wchar_t character = color && !event.control ? ColorCharacter(event, translate) : 0;
            ApplyMenuKey(event.key, fpsReady, event.input, event.control, character, readColor);
        }
    }

    float ReadCurrentFov()
    {
        if (g_fovScan.result != FovScanResult::Unique) return 0;
        fov::Target current;
        float values[5]{};
        const auto& expected = g_fovScan.foundTarget;
        return ReadVerifiedTarget(expected.options, current, values) && fov::SameTarget(current, expected)
            ? values[2] : 0;
    }

    View MenuView()
    {
        View view;
        view.navigation = g_menuNavigation;
        view.confirmReset = g_confirmReset;
        if (g_menuDrag && !g_menuDrag->maxScroll) view.dragging = g_menuDrag->control;
        std::copy_n(g_homeMotion.gear, std::size(view.gear), view.gear);
        std::copy_n(g_homeMotion.scale, std::size(view.scale), view.scale);
        auto status = [&](Control control, LONG readiness, bool enabled)
        {
            view.enabled[control] = enabled;
            if (readiness != 2) view.values[control] = L"(unavailable)";
        };
        const auto binding = g_sneakBinding.load();

        status(MenuTabList, g_tabListReady ? 2 : 3, g_zoomConfig.tabList.enabled);
        view.enabled[MenuPacks] = g_packsEnabled.load();
        view.enabled[MenuAutoReq] = g_zoomConfig.autoReq.enabled;
        view.enabled[UseCustomKey] = g_zoomConfig.useCustomKey;
        view.enabled[MenuSneak] = g_sneakEnabled;
        if (!SneakBindingAvailable(binding.key, g_zoomConfig))
        {
            auto& reason = view.values[MenuSneak];
            switch (binding.problem)
            {
            case sneak::Problem::Missing: reason = L"Options missing"; break;
            case sneak::Problem::Unreadable: reason = L"Options unreadable"; break;
            case sneak::Problem::Invalid: reason = L"Check Sneak key"; break;
            case sneak::Problem::ToggleCrouch: reason = L"Use Hold to Sneak"; break;
            case sneak::Problem::NoMatch: reason = L"Active options missing"; break;
            case sneak::Problem::Profiles: reason = L"Active profile unknown"; break;
            case sneak::Problem::None: reason = L"Shortcut conflict"; break;
            }
        }
        status(MenuZoom, g_zoomReadiness, g_zoomEnabled.load());
        status(MenuNametag, nametag::readiness, nametag::enabled != 0);
        status(MenuDay, alwaysday::readiness, alwaysday::enabled != 0);
        status(MenuBright, fullbright::readiness, fullbright::enabled != 0);
        status(MenuFps, g_menuFpsReady ? 2 : 3, g_menuFpsEnabled);
        for (auto control : Controls(view.navigation.page))
        {
            if (Grid(view.navigation.page)) break;
            const auto setting = SettingForRow(control);
            if (setting.key)
            {
                if (setting.step)
                {
                    view.values[control] = control == MenuTransition || control == MenuZoomOutDuration ?
                        DurationLabel(static_cast<unsigned>(setting.value)) : MenuNumber(setting.value);
                    view.progress[control] = g_menuDrag && g_menuDrag->control == control && setting.maximum > setting.minimum
                        ? g_menuDrag->progress : setting.Progress();
                }
                else view.enabled[control] = setting.value != 0;
            }
        }
        view.values[TabKey] = KeyName(g_zoomConfig.tabList.key);
        view.values[SneakKey] = KeyName(g_zoomConfig.sneakKey);
        view.values[ActivationKey] = KeyName(g_zoomConfig.zoomKey);
        view.mainColor = g_mainColor;
        view.values[MainColor] = ColorLabel(g_mainColor);
        view.values[OpenKey] = KeyName(g_zoomConfig.menuKey);
        if (!g_toast.empty() && !g_toastPending && !g_menuSuspended)
        {
            view.toast = g_toast;
            view.toastOpacity = ToastOpacity(ZoomTimeMs());
        }
        if (g_menuEditing) view.values[view.navigation.Selected()] = g_menuEditValue + L"_";
        return view;
    }

    template<typename HostValid>
    void InterruptMenuOverlay(HWND game, HostValid hostValid)
    {
        if (!g_menuOpen.load())
        {
            ClearMenuFrame();
            DropPendingMenuInput();
            return;
        }
        // Retire input at the first observed loss, even if the foreground
        // changes again before MenuHostAvailable runs in this worker tick.
        SuspendMenu();
        POINT origin{};
        SIZE size{};
        if (!hostValid() || !MenuOverlay::Bounds(game, origin, size)) HideMenuOverlay();
        else if (g_menuOverlay.SyncVisible(game, {}, hostValid) == S_FALSE) HideMenuOverlay();
    }

    template<typename Current, typename Interrupted>
    void PresentMenuSurface(HWND game, const menupresent::MenuFrame& sample,
        const NoticeSample& notice, Current current, Interrupted interrupted)
    {
        using namespace menupresent;
        const auto rendered = g_menuOverlay.Present(game, sample.bitmap, sample.opacity,
            sample.offset.value_or(0), current, notice);
        if (rendered == S_FALSE || !current())
        {
            // An uncommitted attempt leaves the prior sample authoritative.
            if (rendered == S_OK && g_menuOpen.load() && !presentedMenu.RetainCommit(sample)) return;
            interrupted();
            return;
        }
        drawResult.store(rendered);
        if (presentedMenu.Complete(sample, rendered, S_OK, true)) PostMessageW(game, WM_NULL, 0, 0);
        if (rendered == S_OK) lastDraw.store(GetTickCount64());
        else CloseMenu();
    }

    template<typename Focused, typename ReadHost>
    void UpdateMenuOverlay(HWND game, Focused readFocus, ReadHost readHost)
    {
        using namespace menupresent;
        using screens::State;
        if (!g_menuOpen.load() && !drawing.load()) return;

        // Preserve the reason for the first failed revalidation. A later
        // foreground bounce cannot turn lost focus into a native screen.
        State host = State::Gameplay;
        bool lostFocus = false;
        const auto focused = [&]
        {
            if (!lostFocus) lostFocus = !readFocus();
            return !lostFocus;
        };
        const auto hostValid = [&]
        {
            if (host == State::Gameplay) host = readHost();
            return host == State::Gameplay;
        };
        const auto blocked = [&]
        {
            if (focused()) ParkForBlockedScreen(game, focused);
            else
            {
                if (!g_menuOpen.load()) presentedMenu.ConfirmNotice(++menuSerial, {}, false);
                InterruptMenuOverlay(game, hostValid);
            }
        };
        POINT origin{};
        SIZE size{};
        if (!hostValid() || !MenuOverlay::Bounds(game, origin, size))
        {
            blocked();
            return;
        }
        const bool active = focused();
        if (!active)
        {
            if (!g_menuOpen.load())
            {
                blocked();
                return;
            }
            SuspendMenu();
        }
        const auto notice = active ? presentedMenu.ForegroundNotice(std::atomic_load(&noticePixels)) : NoticeSample{};
        const auto refresh = [&]
        {
            // Do not manufacture a visible opening if no foreground image
            // was ever confirmed. Keep the old image on a transient failure.
            bool interrupted = false;
            const auto eligible = [&]
            {
                // A failed check inside Refresh must not be forgotten if
                // focus returns before the worker consumes the resume request.
                if (!hostValid() || (active && !focused())) interrupted = true;
                return !interrupted;
            };
            if (g_menuOverlay.Artwork() &&
                g_menuOverlay.Refresh(game, g_menuPainter, [] { return MenuView(); }, g_menuScroll,
                    g_menuEditing || (g_menuKeyboardSelection && g_menuHasSelection), eligible, EffectiveBlur(), notice, g_menuSize,
                    g_panelBlur.Effective(), g_boxBlur.Effective()))
                presentedMenu.SetPassive(g_menuOverlay.Artwork(), g_menuOverlay.Opacity());
            if (interrupted || (active && !eligible())) blocked();
        };
        if (g_menuSuspended)
        {
            refresh();
            return;
        }

        const auto eligible = [&] { return focused() && hostValid(); };
        const auto sample = presentedMenu.Take();
        const auto input = presentedMenu.Read();
        const auto current = [&]
        {
            if (!eligible() || !MenuOverlay::Bounds(game, origin, size)) return false;
            // A frozen closing image has no hit targets and can scale with
            // the client. Never publish or reuse mismatched interactive art.
            return !g_menuOpen.load() || ((!input.geometry || input.MatchesClient(size.cx, size.cy)) &&
                (!sample.bitmap || (sample.bitmap->geometry->width == size.cx &&
                    sample.bitmap->geometry->height == size.cy)));
        };
        const auto interrupt = [&]
        {
            // DirectComposition can also reject a resize between painting
            // and committing. Recheck the host before retaining any artwork.
            if (!eligible() || !MenuOverlay::Bounds(game, origin, size)) blocked();
            else if (g_menuOpen.load())
            {
                FinishMenuDrag();
                SuspendMenu(true);
                refresh();
            }
            else if (g_menuOverlay.SyncVisible(game, notice, eligible) == S_FALSE && !eligible()) blocked();
        };
        if (!sample.bitmap)
        {
            const auto result = g_menuOverlay.SyncVisible(game, notice, current);
            if (result == S_FALSE || !current()) interrupt();
            return;
        }
        PresentMenuSurface(game, sample, notice, current, interrupt);
    }

    void UpdateMenuOverlay(HWND game)
    {
        UpdateMenuOverlay(game, [game] { return MenuFocused(game); }, [game] { return ReadMenuHost(game); });
    }

    void UseMenuMouseEvent(const MenuMouseEvent& event)
    {
        const auto& input = event.input;
        if (input.geometry && input.geometry->session != g_menuSession) return;
        if (event.kind == MenuMouseEvent::LeftUp)
        {
            FinishMenuDrag(g_menuDrag && g_menuDrag->maxScroll ? event.y : event.x);
            return;
        }
        const auto width = g_menuSize.cx, height = g_menuSize.cy;
        // The editor disables row targets, but its committed glass still
        // defines the outside-click boundary.
        if (!input.MatchesClient(width, height)) return;
        const bool press = event.kind != MenuMouseEvent::Wheel;
        if (press && !g_menuDrag)
        {
            const auto& layout = input.geometry->layout;
            const float px = ToMenuCoordinate(event.x, width, input.opacity);
            const float py = ToMenuCoordinate(event.y, height, input.opacity);
            if (!layout.OnGlass(px, py))
            {
                const auto selected = g_menuEditing ? g_menuNavigation.Selected() : Avatar;
                const bool binding = selected == ActivationKey || selected == OpenKey || selected == SneakKey;
                if (g_menuEditing && !binding) ApplyMenuKey(VK_ESCAPE, g_menuFpsReady);
                else DismissMenu(true);
                return;
            }
        }
        if (event.kind == MenuMouseEvent::OtherPress || !input.geometry->interactive) return;
        if (!g_menuDrag && event.kind == MenuMouseEvent::Left)
        {
            // The navigation bar stays on the glass layer during page slides.
            const int tab = input.TabAt(event.x, event.y, width, height);
            if (tab >= 0)
            {
                if (g_menuEditing) ApplyMenuKey(VK_ESCAPE, g_menuFpsReady);
                const auto page = kTabs[tab];
                if (page != g_menuNavigation.page || g_pendingNavigation)
                {
                    g_menuNavigation.Show(page);
                    g_menuHasSelection = g_menuKeyboardSelection = false;
                    g_menuFeedback.clear();
                    AnimatePageChange(input);
                    g_menuDirty = true;
                }
                return;
            }
        }
        if (g_menuEditing) return;
        if (input.geometry->page == Page::Favorites && input.geometry->favorites != g_menuNavigation.favorites) return;
        if (input.geometry->page != g_menuNavigation.page || ChangingMenuPage() || g_pendingNavigation)
        {
            // The player can pick another destination before the first slide
            // appears. Only navigate from the captured page. Never apply its
            // index to another page's toggles, settings or slider tracks.
            if (g_menuDrag || !input.state || event.kind == MenuMouseEvent::Wheel) return;
            const int hit = input.Hit(event.x, event.y, width, height);
            if (hit < 0) return;
            Navigation target = input.state->primary.view.navigation;
            target.index = hit;
            target.SetFavorites(g_menuNavigation.favorites);
            if (hit >= int(target.Items().size())) return;
            const auto control = target.Selected();
            if (Grid(target.page))
            {
                const bool navigate = event.kind == MenuMouseEvent::Left
                    ? input.GearAt(control, event.x, event.y)
                    : event.kind == MenuMouseEvent::Right && control != Avatar;
                if (!navigate || !target.OpenSettings()) return;
            }
            else if (event.kind == MenuMouseEvent::Left && control == Avatar) target.Show(target.parent);
            else return;
            if (target.page == (g_pendingNavigation ? g_pendingNavigation->page : g_menuNavigation.page)) return;
            g_menuNavigation = target;
            g_menuHasSelection = g_menuKeyboardSelection = false;
            g_menuFeedback.clear();
            AnimatePageChange(input);
            g_menuDirty = true;
            return;
        }
        if (g_menuDrag)
        {
            if (event.kind != MenuMouseEvent::Left) return;
            FinishMenuDrag();
        }
        const auto& frame = *input.geometry;
        const auto& layout = frame.layout;
        const float opacity = input.opacity;
        const float panelX = ToMenuCoordinate(event.x, width, opacity);
        const float x = input.PageX(panelX);
        const float y = ToMenuCoordinate(event.y, height, opacity);
        const auto freezeDrag = [&]
        {
            // Freeze both transforms at the last displayed geometry
            // so the thumb stays under the grab point until release.
            const float offset = input.Offset();
            if (frame.outgoingHome) g_outgoingPage = MenuPage{*frame.outgoingHome, 0, offset - 1};
            g_menuOpeningPending = false;
            g_menuVisibility = {opacity, opacity};
            g_pageSlide = {offset, offset};
        };
        if (event.kind == MenuMouseEvent::Left && input.ScrollAt(event.x, event.y, width, height))
        {
            const auto& thumb = layout.scrollThumb;
            const float travel = layout.ScrollTravel();
            const float start = thumb.Contains(x,y) ? layout.scroll / layout.maxScroll :
                std::clamp((y - layout.scrollTrack.Y - thumb.Height / 2) / travel, 0.f, 1.f);
            freezeDrag();
            SetMenuScroll(start * layout.maxScroll);
            g_menuDrag = MenuDrag{Avatar, event.y, travel * MenuScale(opacity), start, start, {}, 0, layout.maxScroll};
            g_menuHasSelection = g_menuKeyboardSelection = false;
            g_menuDirty = true;
            return;
        }
        if (event.kind == MenuMouseEvent::Wheel)
        {
            if (std::abs(input.Offset()) >= 1 || !layout.panel.Contains(panelX, y) ||
                (!layout.viewport.Contains(x, y) && !layout.scrollTrack.Contains(x, y))) return;
            const bool reversal = (g_menuScrollTarget - g_menuScroll) * event.delta > 0;
            const float target = layout.ScrollWheel(event.delta, x, y, reversal ? g_menuScroll : g_menuScrollTarget);
            if (target != g_menuScrollTarget)
            {
                if (g_menuScroll == g_menuScrollTarget) g_menuScrollPaintedAt = ZoomTimeMs();
                if (reversal) g_menuScrollVelocity = 0;
                // Do not activate a stale selection after scrolling it out of view.
                if (Grid(frame.page)) g_menuHasSelection = false;
                g_menuScrollTarget = target;
            }
        }
        else
        {
            if (event.kind == MenuMouseEvent::Left && input.FavoriteAt(event.x,event.y,width,height))
            {
                ToggleFavorite(Module(frame.page));
                return;
            }
            const int hit = input.Hit(event.x, event.y, width, height);
            if (hit < 0) return;

            g_menuEditing = false;
            g_menuKeyboardSelection = false;
            if (hit >= int(g_menuNavigation.Items().size()) || !Available(g_menuNavigation.Items()[hit])) return;
            g_menuNavigation.index = hit;
            g_menuHasSelection = true;
            const auto page = g_menuNavigation.page;
            if (event.kind == MenuMouseEvent::Left)
            {
                const auto control = g_menuNavigation.Selected();
                if (control != ResetSettings) g_confirmReset = false;
                const auto setting = SettingForRow(control);
                if (!Grid(page) && setting.step)
                {
                    const auto* row = layout.Find(control);
                    if (!row) return;
                    const RowParts parts(row->rect, control);
                    if (parts.OnSlider(x, y))
                    {
                        SetMenuScroll(layout.scroll);
                        const float progress = frame.progress[control];
                        const float thumb = parts.ThumbCenter(progress);
                        const bool onThumb = std::abs(x - thumb) <= parts.thumb / 2;
                        // Keep the grab point and the exact typed value on a stationary click.
                        const float start = onThumb ? progress : parts.ProgressAt(x);
                        freezeDrag();
                        g_menuDrag = MenuDrag{control, event.x, parts.Travel() * MenuScale(opacity),
                            start, progress, onThumb ? std::optional<int>(event.x) : std::nullopt};
                        MoveMenuDrag(event.x);
                        g_menuDirty = true;
                        return;
                    }
                }
                if (input.GearAt(control, event.x, event.y)) g_menuNavigation.OpenSettings();
                else ActivateMenuControl(control, input);
                if (g_menuEditing)
                    SetMenuScroll(layout.ScrollToIndex(hit));
            }
            else if (Grid(page) && !g_menuNavigation.OpenSettings())
                ToggleFavorite(g_menuNavigation.Selected());
            if (page != g_menuNavigation.page)
            {
                AnimatePageChange(input);
                g_menuHasSelection = false;
                g_menuFeedback.clear();
            }
            g_menuDirty = true;
        }
    }

    bool AdvanceMenuScroll(double now)
    {
        if (g_menuScrollResumePending)
        {
            const auto first = menupresent::presentedMenu.FirstShown();
            if (!first) return false;
            g_menuScrollPaintedAt = PerformanceTimeMs(*first);
            g_menuScrollResumePending = false;
        }
        if (g_menuScroll == g_menuScrollTarget || now - g_menuScrollPaintedAt < 12)
            return false;
        // Exact critically damped response. A new notch changes only the target,
        // so a continuous wheel stream keeps moving even between paint frames.
        constexpr float rate = .036f;
        const float elapsed = static_cast<float>(now - g_menuScrollPaintedAt);
        const float remaining = g_menuScrollTarget - g_menuScroll;
        const float decay = std::exp(-rate * elapsed);
        const float correction = rate * remaining - g_menuScrollVelocity;
        const float distance = (remaining + correction * elapsed) * decay;
        if (std::abs(distance) < .05f || distance * remaining <= 0)
        {
            // Natural settling still belongs to the same wheel animation.
            g_menuScroll = g_menuScrollTarget;
            g_menuScrollVelocity = 0;
        }
        else
        {
            g_menuScroll = g_menuScrollTarget - distance;
            g_menuScrollVelocity = (g_menuScrollVelocity + rate * correction * elapsed) * decay;
        }
        g_menuScrollPaintedAt = now;
        return true;
    }

    void DrainMenuMouse(uint64_t through)
    {
        std::unique_lock lock(g_menuMouseMutex);
        const uint64_t previous = g_menuMouseSerial.load() - g_menuMouseCount;
        if (!g_menuMouseCount || through <= previous) return;
        const size_t count = size_t((std::min)(through - previous, uint64_t(g_menuMouseCount)));
        std::array<MenuMouseEvent, 512> events;
        std::move(g_menuMouseEvents.begin(), g_menuMouseEvents.begin() + count, events.begin());
        std::move(g_menuMouseEvents.begin() + count, g_menuMouseEvents.begin() + g_menuMouseCount,
            g_menuMouseEvents.begin());
        g_menuMouseCount -= count;
        lock.unlock();
        // Each event retains the presentation visible when it was queued.
        for (size_t i = 0; i < count && g_displayedPage && g_menuOpen.load(); ++i) UseMenuMouseEvent(events[i]);
    }

    bool AdvanceHomeMotion(const MenuInput& input, const POINT* cursor, int width, int height, double now)
    {
        // Hit-test at the displayed scale even while the next opacity is
        // advancing. A short press can start and end during the opening.
        if (!input.Fits(width, height) || input.geometry->session != g_menuSession ||
            !Grid(input.geometry->page) || input.geometry->page != g_menuNavigation.page ||
            (input.geometry->page == Page::Favorites && input.geometry->favorites != g_menuNavigation.favorites)) return false;
        const int hovered = cursor ? input.Hit(cursor->x, cursor->y, width, height) : -1;
        const auto key = hovered < 0 ? Avatar : g_menuNavigation.Items()[hovered];
        return g_homeMotion.Advance(hovered < 0 ? -1 : int(key), now,
            cursor && Configurable(key) && input.GearAt(key, cursor->x, cursor->y));
    }

    bool PublishClientMenu(HWND window)
    {
        RECT rect{};
        if (!GetClientRect(window, &rect) || rect.right < 120 || rect.bottom < 120 ||
            rect.right > 8192 || rect.bottom > 8192) return false;
        const int width = rect.right, height = rect.bottom;
        if (g_menuSize.cx != width || g_menuSize.cy != height)
        {
            FinishMenuDrag();
            g_menuSize = {width, height};
            g_menuOverlay.Invalidate();
            const Layout layout(width, height, g_menuNavigation, g_menuScroll);
            SetMenuScroll(g_menuEditing || (g_menuKeyboardSelection && g_menuHasSelection)
                ? layout.ScrollToIndex(g_menuNavigation.index) : layout.scroll);
            g_menuDirty = true;
        }
        DrainMenuMouse();
        if (!g_menuOpen.load()) return true; // An outside press froze the last presented frame.
        // Check the completed Home presentation on ordinary worker ticks,
        // including ticks with no new bitmap to prepare.
        ContinueNavigation();
        const double now = ZoomTimeMs();
        const float opacity = SampleMenuVisibility(now);
        menuOpacity.store(opacity);
        // The worker prepares sharp artwork independently. Once committed,
        // sample the opening pose at Present cadence instead of the worker poll.
        menupresent::presentedMenu.Opening(!g_menuOpeningPending && opacity < 1 ? g_menuVisibility : Motion{});
        // A delayed Present must still see the initial tile positions.
        // Other dirty events may repaint them while the grid clock waits.
        menupresent::presentedMenu.AnchorGrid(g_switchMotion.grid);
        const bool animate = now - g_menuFrameTime >= 8 && g_switchesMoving && !g_switchMotion.grid.pending;
        g_menuDirty |= animate;
        g_menuDirty |= AdvanceMenuScroll(now);
        AdvanceToast(now, opacity);
        if (g_menuDrag && !g_menuDrag->maxScroll && !Available(g_menuDrag->control)) FinishMenuDrag();
        if (g_menuDrag || Grid(g_menuNavigation.page))
        {
            POINT point{};
            const bool located = GetCursorPos(&point) && ScreenToClient(window, &point);
            if (g_menuDrag)
            {
                // The input thread can deliver WM_LBUTTONUP after the physical
                // release. Never apply cursor motion sampled after button-up.
                if (g_menuDrag->releasedAt || !(GetAsyncKeyState(VK_LBUTTON) & 0x8000))
                {
                    if (!g_menuDrag->releasedAt) g_menuDrag->releasedAt = now;
                    // Releases outside the client can be absent from the queue.
                    if (now - g_menuDrag->releasedAt >= 100) FinishMenuDrag();
                }
                else if (located) MoveMenuDrag(g_menuDrag->maxScroll ? point.y : point.x);
            }
            else if (now - g_homeMotion.lastFrame >= 12)
                g_menuDirty |= AdvanceHomeMotion(menupresent::presentedMenu.Read(),
                    located ? &point : nullptr, width, height, now);
        }
        if (!g_menuDirty) return true;

        auto view = MenuView();
        // Render the incoming page at rest. The presentation callback
        // samples the clock, so no worker redraw or upload is needed per frame.
        const float offset = g_pageSlide.from;
        SampleMenuSwitches(view, offset, now);
        const auto& previous = OutgoingMenuPage();
        // Bound transient CPU rasterization and texture traffic on high-DPI
        // displays. Hit testing and the settled bitmap stay at native resolution.
        const float rasterScale = (offset && previous) || (g_switchesMoving && !Grid(view.navigation.page))
            ? (std::min)(1.f, std::sqrt(1920.f * 1080 / (width * height))) : 1.f;
        const int rasterWidth = int(std::lround(width * rasterScale));
        const int rasterHeight = int(std::lround(height * rasterScale));
        std::shared_ptr<MenuPixels> menu;
        try
        {
            menu = std::make_shared<MenuPixels>();
            menu->bgra.resize(static_cast<size_t>(rasterWidth) * rasterHeight * 4);
            if (offset) menu->background.resize(menu->bgra.size());
            if (std::abs(offset) > MenuPixels::kOutgoingEnd && previous) menu->outgoing.resize(menu->bgra.size());
        }
        catch (const std::bad_alloc&)
        {
            return false;
        }
        menu->blur = static_cast<float>(EffectiveBlur());
        menu->panel = float(g_panelBlur.Effective());
        menu->rows = float(g_boxBlur.Effective());
        menu->width = rasterWidth;
        menu->height = rasterHeight;
        Gdiplus::Bitmap canvas(rasterWidth, rasterHeight, rasterWidth * 4, PixelFormat32bppPARGB, menu->bgra.data());
        if (canvas.GetLastStatus() != Gdiplus::Ok) return false;
        auto layout = GridLayout(Layout(rasterWidth, rasterHeight, view.navigation, g_menuScroll, 0, rasterScale), view);
        menu->SetBlurMasks(layout, view);
        if (offset)
        {
            menu->slide = g_pageSlide;
            Gdiplus::Bitmap background(rasterWidth, rasterHeight, rasterWidth * 4, PixelFormat32bppPARGB, menu->background.data());
            if (!g_menuPainter.Draw(canvas, layout, view, &background)) return false;
            if (!menu->outgoing.empty())
            {
                const auto& source = previous->view;
                auto old = GridLayout(Layout(rasterWidth, rasterHeight, source.navigation, previous->scroll, 0, rasterScale), source);
                menu->outgoingBoxes.Set(old, source);
                Gdiplus::Bitmap layer(rasterWidth, rasterHeight, rasterWidth * 4, PixelFormat32bppPARGB, menu->outgoing.data());
                if (!g_menuPainter.DrawContent(layer, old, source, nullptr, false)) return false;
            }
        }
        else if (!g_menuPainter.Draw(canvas, layout, view)) return false;
        try
        {
            if (rasterScale != 1) layout = GridLayout(Layout(width, height, view.navigation, g_menuScroll), view);
            if (view.navigation.page == Page::TabList)
                menu->preview = tablist::Preview(g_zoomConfig.tabList, g_menuPainter.PixelFont(),
                    width, height, view.mainColor, layout.panel.X);
            auto geometry = std::make_shared<MenuGeometry>(g_menuSession, width, height, view, std::move(layout),
                g_homeMotion, offset, !g_menuEditing, offset && previous ? &previous->view : nullptr);
            menu->geometry = std::move(geometry);
            menu->state = std::make_shared<MenuState>(MenuState{{view, g_menuScroll, offset},
                offset ? previous : std::nullopt, g_switchMotion, now, g_switchesMoving,
                g_menuHasSelection, g_menuKeyboardSelection, g_menuScrollVelocity, g_menuScrollRevision});
        }
        catch (const std::bad_alloc&)
        {
            return false; // Never publish pixels without matching input geometry.
        }
        CommitMenuPage({std::move(view), g_menuScroll, offset});
        g_menuFrameTime = now;
        std::atomic_store(&menupresent::pixels, std::shared_ptr<const MenuPixels>(std::move(menu)));
        g_menuDirty = false;
        return true;
    }

    struct NoticeSession
    {
        explicit NoticeSession(const wchar_t* name = L"Local\\BedrockLocalToolkit-Notice") : gateName(name) {}

        Notification animation;
        const wchar_t* gateName;
        HANDLE gate = nullptr;
        ULONGLONG withdrawn = 0, retryAt = 0;
        bool resumeEntrance = false;
        std::shared_ptr<NoticePixels> pendingClosing;
        ULONGLONG closingDeadline = 0;

        enum class Claim { Owned, Busy, Failed };

        Claim Acquire()
        {
            if (gate) return Claim::Owned;
            auto mutex = CreateMutexW(nullptr, FALSE, gateName);
            if (!mutex) return Claim::Failed;
            const auto result = WaitForSingleObject(mutex, 0);
            if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED)
            {
                gate = mutex;
                return Claim::Owned;
            }
            CloseHandle(mutex);
            return result == WAIT_TIMEOUT ? Claim::Busy : Claim::Failed;
        }

        void Release()
        {
            if (!gate) return;
            ReleaseMutex(gate);
            CloseHandle(std::exchange(gate, nullptr));
            withdrawn = 0;
        }

        void Withdraw(ULONGLONG now)
        {
            if (!gate) return;
            if (!withdrawn)
            {
                std::atomic_store(&menupresent::noticePixels, std::shared_ptr<const NoticePixels>{});
                menupresent::presentedMenu.ConfirmNotice(++menupresent::menuSerial, {}, false);
                animation.kind = Notice::None;
                withdrawn = now;
            }
            // Let the last visible frame be replaced before another copy
            // displays ERROR. A stopped presenter cannot hold the claim.
            if (menupresent::lastClearFrame.load() > withdrawn ||
                !FreshPresentation(now, menupresent::lastFrame.load()) || now - withdrawn >= 300)
                Release();
        }

        void BeginAnimation(NoticePixels& notice, bool closing,
            const std::shared_ptr<const NoticePixels>& previous, double now)
        {
            Observe(previous);
            // A stalled presenter may still be showing the leading edge even
            // though the startup clock has advanced into its hold.
            if (!closing && resumeEntrance)
            {
                // Use fresh artwork and presentation results after withdrawal,
                // but keep the first visible frame as the entrance origin.
                animation.kind = Notice::Started;
                notice.firstPresented.store(static_cast<ULONGLONG>(animation.start));
            }
            else animation.Update(true, closing, now, previous ? previous->Displayed() : 0);
            resumeEntrance = false;
            notice.animation = animation;
            notice.presentationTimed = !closing;
            if (animation.outgoing > 0) notice.outgoing = previous;
        }

        void PublishClaimed(std::shared_ptr<NoticePixels> notice, bool closing, ULONGLONG now)
        {
            withdrawn = 0;
            const auto previous = std::atomic_load(&menupresent::noticePixels);
            if (!closing && previous && previous->animation.kind == Notice::Started)
            {
                // A live accent change replaces only the atlas. Preserve the
                // original first-frame and hold clocks, including mid-entry.
                notice->animation = previous->animation;
                notice->presentationTimed = true;
                notice->firstPresented.store(previous->firstPresented.load());
                notice->firstFull.store(previous->firstFull.load());
                notice->shownProgress = previous->Displayed();
            }
            else BeginAnimation(*notice, closing, previous, double(now));
            std::atomic_store(&menupresent::noticePixels, std::shared_ptr<const NoticePixels>(std::move(notice)));
        }

        bool QueueClosing(std::shared_ptr<NoticePixels> notice, ULONGLONG now)
        {
            // Cover ERROR's 5880 ms lifetime while leaving time for Closing
            // and the final clear frame within the launcher's fifteen seconds.
            if (closingDeadline || !notice) return false;
            closingDeadline = now + 6000;
            pendingClosing = std::move(notice);
            retryAt = now;
            return AdvanceClosing(now, true);
        }

        bool Publish(bool closing)
        {
            if (!g_menuPainter.Ready() || (!closing && Acquire() != Claim::Owned)) return false;
            // Generate the normalized mask on the worker, outside Present.
            NoticePixels::StartupMask();
            auto notice = std::make_shared<NoticePixels>();
            notice->mainColor = g_mainColor;
            Gdiplus::Bitmap canvas(notice->width, notice->height, notice->width * 4,
                PixelFormat32bppPARGB, notice->bgra);
            if (canvas.GetLastStatus() != Gdiplus::Ok ||
                !g_menuPainter.DrawNotice(canvas, closing ? Notice::Closing : Notice::Started,
                    notice->mainColor, &notice->widths)) return false;
            // Keep the backing store alive until canvas is destroyed even
            // if the renderer has gone stale and the request is discarded.
            if (closing) return QueueClosing(notice, GetTickCount64());
            PublishClaimed(std::move(notice), false, GetTickCount64());
            return true;
        }

        bool TryPublish(bool closing)
        {
            if (closingDeadline) return false;
            try { if (Publish(closing)) return true; }
            catch (const std::bad_alloc&) {}
            const auto now = GetTickCount64();
            retryAt = now + 250;
            Withdraw(now);
            return false;
        }

        void Observe(const std::shared_ptr<const NoticePixels>& current)
        {
            if (animation.kind != Notice::Started || animation.announced || !current) return;
            if (const auto first = current->firstPresented.load())
            {
                animation.start = double(first);
                animation.announced = true;
            }
        }

        void Startup(bool ready)
        {
            const auto now = GetTickCount64();
            if (withdrawn) { Withdraw(now); return; }
            if (animation.kind == Notice::Started)
            {
                const auto current = std::atomic_load(&menupresent::noticePixels);
                Observe(current);
                const double elapsed = double(now) - animation.start;
                const auto full = current ? current->firstFull.load() : 0;
                if (full && elapsed >= animation.Duration() &&
                    double(now - full) >= animation.Duration() - Notification::kSlideMs)
                    Withdraw(now);
                else if (current && current->mainColor != g_mainColor && ready) TryPublish(false);
                else if (!full && (!ready || (current && current->failed.load() && elapsed >= 250)))
                {
                    resumeEntrance = animation.announced;
                    Withdraw(now);
                }
                return;
            }
            if (ready && (!animation.announced || resumeEntrance) && now >= retryAt) TryPublish(false);
        }

        bool ClosingVisible(ULONGLONG now) const
        {
            const auto current = std::atomic_load(&menupresent::noticePixels);
            return current && animation.kind == Notice::Closing && !current->failed.load() &&
                FreshPresentation(now, menupresent::lastFrame.load()) &&
                double(now) < animation.start + animation.Duration();
        }

        bool AdvanceClosing(ULONGLONG now, bool foreground)
        {
            if (pendingClosing)
            {
                if (!foreground || now >= closingDeadline || !FreshPresentation(now, menupresent::lastFrame.load()))
                    pendingClosing.reset();
                else
                {
                    if (now < retryAt) return true;
                    const auto claim = Acquire();
                    if (claim == Claim::Busy)
                    {
                        retryAt = now + 50;
                        return true;
                    }
                    if (claim == Claim::Owned) PublishClaimed(std::move(pendingClosing), true, now);
                    else pendingClosing.reset();
                }
            }
            if (!gate) return false;
            if (foreground && ClosingVisible(now)) return true;
            Withdraw(now);
            if (!foreground) Release();
            return gate != nullptr;
        }
    };

    bool RestoreGameplayFeatures()
    {
        // Attempt every independent restoration on every pass, including
        // while the last checked FOV write is waiting for a retry.
        const auto zoom = RestoreZoom();
        const bool brightRestored = fullbright::Shutdown();
        const bool dayRestored = alwaysday::Shutdown();
        const bool nametagRestored = nametag::Shutdown();
        return zoom != FovRestoreResult::Failed && brightRestored && dayRestored && nametagRestored;
    }

    struct TabOverlay
    {
        tablist::List last;
        tablist::Settings previous;
        unsigned previousColor = kDefaultMainColor;
        std::shared_ptr<const tablist::Frame> frame;
        uint64_t hold = 0;
        ULONGLONG next = 0;

        void Hide()
        {
            if (!frame) return;
            menupresent::tabDisplay.Publish(hold, nullptr);
            frame.reset();
            last = {};
            next = 0;
        }

        static bool Held(int key, bool asyncDown, bool hooked)
        {
            // The async state can still report down after the hook delivered
            // key-up. Only a new down event can start another hooked hold.
            return asyncDown && (!hooked || g_menuKeysDown[key]);
        }

        static bool Active(int key, bool held, bool gameplay, bool alt, int sneakKey)
        {
            const bool allowed = gameplay && !alt && key != sneakKey;
            // Windows can still report up just after the low-level down event.
            auto& display = menupresent::tabDisplay;
            if (!held && !g_menuKeysDown[key])
            {
                ObserveShortcut(key, false, allowed);
                display.Release();
                return false;
            }
            if (held) ObserveShortcut(key, true, allowed);
            if (!allowed || ShortcutNeedsRelease(key))
            {
                display.BlockUntilRelease();
                return false;
            }
            return held && display.Begin();
        }

        template<class Sample, class Render, class Eligible>
        void Refresh(UINT width, UINT height, Sample sample, Render render, Eligible eligible)
        {
            const auto valid = [&] { return menupresent::tabDisplay.Check(hold, eligible()); };
            tablist::List current;
            const bool sampled = sample(current, valid);
            if (!valid() || !sampled) return Hide();
            if (frame && frame->screenWidth == width && frame->screenHeight == height && current == last) return;
            auto painted = render(current);
            if (!valid() || !painted || !menupresent::tabDisplay.Publish(hold, painted)) return Hide();
            last = std::move(current);
            frame = std::move(painted);
        }

        bool Due(const tablist::Settings& settings, ULONGLONG now)
        {
            const auto current = menupresent::tabDisplay.Current();
            if (!current || hold != current || previousColor != g_mainColor || !tablist::Same(settings, previous))
            {
                Hide();
                next = 0;
            }
            if (!current) return false;
            hold = current;
            previous = settings;
            previousColor = g_mainColor;
            if (now < next) return false;
            next = now + 33;
            return true;
        }

        void Update(HWND game, bool gameplay, ULONGLONG now)
        {
            const auto& settings = g_zoomConfig.tabList;
            const int key = settings.key;
            const auto held = [key] {
                return Held(key, (GetAsyncKeyState(key) & 0x8000) != 0, g_zoomKeyboardHook.load() != nullptr);
            };
            const bool allowed = g_tabListReady && settings.enabled && gameplay &&
                !menupresent::drawing.load() && MenuFocused(game);
            if (!Active(key, held(), allowed, (GetAsyncKeyState(VK_MENU) & 0x8000) != 0,
                g_sneakBinding.load().key)) return Hide();
            if (!Due(settings, now)) return;
            RECT client{};
            if (!GetClientRect(game, &client)) return Hide();
            Refresh(client.right, client.bottom,
                [&](tablist::List& data, auto valid) {
                    const auto player = screens::client.load();
                    const autoreq::profile::RosterHiveCheck hive(player,
                        settings.title && g_autoReqExactBuild && autoreq::profile::Matches(g_gameModuleBase));
                    return tablist::Snapshot(player, settings, data, valid,
                        [&](uintptr_t level, uintptr_t guard) { return hive.Verified(level, guard); });
                },
                [&](const tablist::List& data) {
                    return tablist::Paint(data, settings, g_menuPainter.PixelFont(), client.right, client.bottom, g_mainColor);
                },
                [&] { return MenuFocused(game) && held() && !g_menuOpen.load() &&
                    !(GetAsyncKeyState(VK_MENU) & 0x8000) && !menupresent::drawing.load() &&
                    !ShortcutNeedsRelease(key) && screens::AllowsShortcuts(); });
        }
    };

    DWORD WINAPI OverlayWorker(void* startup)
    {
        // The worker owns this reference independently of the launcher.
        // Never begin a session or authorize unload on an uncertain wait.
        if (!StartupComplete(startup, INFINITE)) return 1;
        CloseHandle(startup);
        // Diagnostics are optional; failed startup drops logs without falling
        // back to synchronous writes on the keyboard-hook owner.
        g_diagnosticWriter.Start();
        SetAutoReqLogging(g_zoomConfig.autoReq);
        const bool fpsFrameSourceReady = g_fpsCounter.Start(g_module, g_toolkitConfigPath,
            LogZoomStatus, PollLiveSettings,
            [](const std::wstring& path) { hiveevents::saved.Service(path); }) && InstallMinecraftGameUpdateHook();
        g_packSettingsReady.store(fpsFrameSourceReady && g_autoReqExactBuild &&
            packs::native::Install(g_gameModuleBase, reinterpret_cast<void*>(NativePackGate)));
        g_fpsCounter.Publish(GetGameWindow(), false, fpsFrameSourceReady);
        toolkitfont::LoadGameFont(g_menuFontPath);
        const auto configFolder = g_toolkitConfigPath.substr(0, g_toolkitConfigPath.find_last_of(L"\\/") + 1);
        g_mainColor = LoadMainColor(g_toolkitConfigPath);
        g_menuPainter.Start(configFolder + L"menu-avatar.bmp", g_menuFontPath,
            toolkitfont::GameAssetPath(L"data\\resource_packs\\vanilla\\font\\minecraft-ten.ttf"));
        const bool nametagReady = nametag::Initialize(g_gameModuleBase, g_supportedBuild, g_zoomConfig.showNametagWhenHudHidden);
        LogNametagStatus("initialize", g_supportedBuild && !nametagReady);
        const bool alwaysDayReady = alwaysday::Initialize(g_gameModuleBase, g_supportedBuild);
        LogAlwaysDayStatus("initialize", g_supportedBuild && !alwaysDayReady);
        const bool fullBrightReady = fullbright::Initialize(g_gameModuleBase, g_supportedBuild);
        LogFullBrightStatus("initialize", g_supportedBuild && !fullBrightReady);
        ULONGLONG lastBrightLog = GetTickCount64();
        bool brightWasDown = (GetAsyncKeyState(g_zoomConfig.fullBrightKey) & 0x8000) != 0;
        ULONGLONG lastDayLog = GetTickCount64();
        bool dayWasDown = (GetAsyncKeyState(g_zoomConfig.alwaysDayKey) & 0x8000) != 0;
        LONG lastNametagReadiness = InterlockedCompareExchange(&nametag::readiness, 0, 0);
        ULONGLONG lastNametagLog = GetTickCount64();
        LONG64 lastOwnChecks = 0;
        bool f6WasDown = false;
        bool f7WasDown = (GetAsyncKeyState(g_zoomConfig.nametagKey) & 0x8000) != 0;
        bool escapeWasDown = false;
        bool detachWasDown = (GetAsyncKeyState(g_zoomConfig.exitKey) & 0x8000) != 0;
        bool zoomNeedsRelease = false;
        HANDLE workerTimer = CreateWaitableTimerExW(nullptr, nullptr,
            CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_MODIFY_STATE | SYNCHRONIZE);
        if (workerTimer == nullptr)
            workerTimer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_MODIFY_STATE | SYNCHRONIZE);
        g_zoomWorkerThread.store(GetCurrentThreadId());
        bool stopWhenRestored = false;
        NoticeSession notification;
        std::optional<RestoreDelay> renderingRestore;
        bool shortcutsWereAllowed = false;
        screens::Discovery::State lastScreenDiscoveryState = screens::Discovery::State::Idle;
        ULONGLONG lastRawApiHookScanAt = 0;
        ULONGLONG lastGameInputHookScanAt = 0;
        bool rawInputHookStatusLogged = false;
        bool rawInputHookMissingLogged = false;
        MSG message{};

        g_trackedGameWindow = GetGameWindow();
        menupresent::window.store(g_trackedGameWindow);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_module);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(reinterpret_cast<uintptr_t>(g_module) + dos->e_lfanew);
        const SIZE_T moduleSize = nt->OptionalHeader.SizeOfImage;
        const auto removeMenuHooks = [&]
        {
            for (auto hook : {&g_menuCrosshairHook, &g_menuPauseHook, &g_menuButtonDispatchHook})
                if (!RemoveMenuInputHook(*hook, g_module, moduleSize, g_nativeMouseCallbacks)) return false;
            return true;
        };
        const bool graphicsReady = g_supportedBuild && menupresent::Start(g_gameModuleBase);
        if (g_supportedBuild && !graphicsReady) LogZoomStatus("client-menu-dxgi-hook-unavailable", true);
        const bool buttonReady = graphicsReady && g_menuButtonDispatchHook.Install(
            reinterpret_cast<void*>(g_gameModuleBase + profile::kButtonDispatch),
            reinterpret_cast<HMODULE>(g_gameModuleBase),
            reinterpret_cast<void*>(&FilteredMenuButtonDispatch), g_originalMenuButtonDispatch);
        const auto gameModule = reinterpret_cast<HMODULE>(g_gameModuleBase);
        const bool menuReady = buttonReady && g_menuPauseHook.Install(
            reinterpret_cast<void*>(g_gameModuleBase + profile::kPauseRequest), gameModule,
            reinterpret_cast<void*>(&MenuPauseRequest), g_originalPauseRequest) && g_menuCrosshairHook.Install(
            reinterpret_cast<void*>(g_gameModuleBase + profile::kCrosshairRender), gameModule,
            reinterpret_cast<void*>(&MenuCrosshairRender), g_originalCrosshairRender);
        bool menuRollbackPending = g_supportedBuild && !menuReady;
        ULONGLONG nextMenuRollbackAt = 0;
        if (menuRollbackPending) LogZoomStatus("client-menu-input-or-render-profile-unavailable", true);
        TabOverlay tabOverlay;
        ULONGLONG menuOpenedAt = 0;
        const bool cameraRotationReady = InstallCameraRotationHook();
        constexpr ULONGLONG cameraRollbackRetryMs = 100;
        ULONGLONG nextCameraRollbackAt = 0;
        LogZoomStatus(cameraRotationReady ? "camera-rotation-hook-ready" : "camera-rotation-profile-unavailable",
            g_supportedBuild && !cameraRotationReady);
        if (!cameraRotationReady && g_cameraRelay && !RestoreCameraRotationHook())
        {
            LogZoomStatus("camera-rotation-rollback-pending", true);
            nextCameraRollbackAt = GetTickCount64() + cameraRollbackRetryMs;
        }
        if (g_supportedBuild) InstallKeyboardHook();
        ULONGLONG nextKeyboardRetryAt = g_zoomKeyboardHook ? 0 : GetTickCount64() + 2'000;
        bool keyboardRepairPending = false;
        GameWindowLifetime lifetime{g_trackedGameWindow.load()};
        MenuStartup startupCheck{GetTickCount64() + 10'000};

        while (InterlockedCompareExchange(&g_stopRequested, 0, 0) == 0)
        {
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                if (message.message == WM_QUIT)
                {
                    MarkWorkerClosing();
                    stopWhenRestored = true;
                    break;
                }

                TranslateMessage(&message);
                DispatchMessageW(&message);
            }

            if (InterlockedCompareExchange(&g_stopRequested, 0, 0) != 0)
            {
                break;
            }

            ApplyPendingSettings();
            const HWND gameWindow = GetGameWindow();
            g_trackedGameWindow = gameWindow;
            menupresent::window.store(gameWindow);
            const ULONGLONG loopTime = GetTickCount64();
            if (!stopWhenRestored && lifetime.Ended(gameWindow, loopTime))
            {
                // WM_QUIT normally belongs to the game thread, not this worker.
                // Reuse the checked restoration path without retaining a banner.
                LogZoomStatus("game-window-destroyed");
                MarkWorkerClosing();
                stopWhenRestored = true;
            }
            if (menuRollbackPending && loopTime >= nextMenuRollbackAt)
            {
                menuRollbackPending = !(removeMenuHooks() && menupresent::Stop(g_module, moduleSize));
                nextMenuRollbackAt = loopTime + 250;
            }
            const bool foreground = IsGameActive(gameWindow);
            if (g_versionMismatchBypassed)
            {
                const bool detachDown = (GetAsyncKeyState(g_zoomConfig.exitKey) & 0x8000) != 0;
                if (MayDetachUnsupportedBuild(true, foreground, detachDown, detachWasDown))
                {
                    LogZoomStatus("unsupported-build-diagnostic-detach-requested");
                    MarkWorkerClosing();
                    stopWhenRestored = true;
                }
                detachWasDown = detachDown;
            }
            const auto screen = foreground ? screens::ReadState() : screens::State::Uncertain;
            const bool gameplay = screen == screens::State::Gameplay;
            const int menuKey = g_zoomConfig.menuKey;
            const bool menuHeld = (GetAsyncKeyState(menuKey) & 0x8000) != 0;
            if (g_menuHookMonitor.Poll(menuKey, menuHeld, loopTime) && foreground) keyboardRepairPending = true;
            if (g_supportedBuild && !stopWhenRestored && foreground && loopTime >= nextKeyboardRetryAt &&
                (!g_zoomKeyboardHook || keyboardRepairPending))
            {
                InstallKeyboardHook();
                RecoverZoomInput();
                keyboardRepairPending = false;
                nextKeyboardRetryAt = loopTime + 2'000;
            }
            if (!stopWhenRestored && gameWindow) UpdateMenuOverlay(gameWindow);
            if (stopWhenRestored || !gameWindow)
            {
                CloseMenu();
                DropPendingMenuInput();
            }
            else
            {
                const bool ready = MenuHostReady();
                // Overlay revalidation can observe a new native screen long
                // after the initial shortcut snapshot. Use a fresh input gate.
                const bool focused = foreground && MenuFocused(gameWindow);
                const auto current = focused && (g_menuOpen.load() || menupresent::drawing.load()) ?
                    screens::ReadState() : screen;
                if (MenuHostAvailable(focused, current, ready, loopTime))
                {
                    if (g_menuSuspended) StartMenuDrawing(gameWindow);
                    else DrainMenuKeys(fpsFrameSourceReady);
                }
            }
            if (g_menuOpen.load() && !g_menuSuspended)
            {
                if (!menuOpenedAt) menuOpenedAt = loopTime;
                const auto drawn = menupresent::lastDraw.load();
                if (!g_menuCursorClip.Release(gameWindow) || !PublishClientMenu(gameWindow) ||
                    (loopTime > (std::max)(menuOpenedAt, drawn) + 1500))
                {
                    // Focus or the screen can change during rasterization.
                    const bool focused = MenuFocused(gameWindow);
                    const auto current = focused ? screens::ReadState() : screens::State::Uncertain;
                    if (!focused || current != screens::State::Gameplay)
                    {
                        MenuHostAvailable(focused, current, false, loopTime);
                        menuOpenedAt = 0;
                    }
                    else
                    {
                        char event[80]{};
                        sprintf_s(event, "client-menu-dxgi-frame-unavailable hr=0x%08lx",
                            static_cast<unsigned long>(menupresent::drawResult.load()));
                        LogZoomStatus(event, true);
                        CloseMenu();
                    }
                }
                else if (drawn && !g_menuPainted)
                {
                    LogZoomStatus("client-menu-painted");
                    g_menuPainted = true;
                }
            }
            else
            {
                menuOpenedAt = 0;
                if (!g_menuOpen.load() && menupresent::drawing.load())
                    AdvanceMenuClose(ZoomTimeMs());
            }
            const bool active = gameplay && !g_menuOpen.load();
            tabOverlay.Update(gameWindow, active && !stopWhenRestored, loopTime);
            if (g_sneakEnabled || g_sneakArmed.load())
                UpdateSneak(active && !stopWhenRestored && MenuFocused(gameWindow) && g_menuInputReady.load()
                    ? gameWindow : nullptr);
            const bool detachPressed = std::exchange(g_pendingDetach, false);
            const ZoomPress press = std::exchange(g_pendingZoomPress, {});
            if (active != shortcutsWereAllowed)
            {
                LogZoomStatus(active ? "gameplay-shortcuts-allowed" : "screen-shortcuts-blocked");
                shortcutsWereAllowed = active;
            }
            for (const int key : {g_zoomConfig.zoomKey, g_zoomConfig.nametagKey, g_zoomConfig.alwaysDayKey,
                g_zoomConfig.fullBrightKey, g_zoomConfig.exitKey})
                ObserveShortcut(key, key == g_zoomConfig.zoomKey ? IsZoomKeyDown() :
                    (GetAsyncKeyState(key) & 0x8000) != 0, active);

            if (active && !stopWhenRestored)
            {
                const bool f6Down = IsZoomKeyDown();
                if (ShortcutNeedsRelease(g_zoomConfig.zoomKey)) zoomNeedsRelease = true;
                if (zoomNeedsRelease && !f6Down)
                {
                    zoomNeedsRelease = false;
                }

                const bool escapeDown = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
                if (escapeDown && !escapeWasDown)
                {
                    ClearZoomWheelInput();
                    zoomNeedsRelease = f6Down;
                    if (g_zoom.active)
                    {
                        CancelZoom();
                        SetOverlayMessage(L"Restoring original FOV", RGB(135, 255, 170));
                    }
                }
                escapeWasDown = escapeDown;

                ProcessZoomKeyEdges(gameWindow, press, f6Down, f6WasDown,
                    !escapeDown, zoomNeedsRelease, ApplyZoom);
                f6WasDown = f6Down;

                if (f6Down && g_zoom.active)
                {
                    ApplyZoomWheel(gameWindow, f6Down);
                }
                else
                {
                    ClearZoomWheelInput();
                }

                const bool brightDown = (GetAsyncKeyState(g_zoomConfig.fullBrightKey) & 0x8000) != 0;
                if (brightDown && !brightWasDown &&
                    !ShortcutNeedsRelease(g_zoomConfig.fullBrightKey) && ModuleShortcutsAllowed(gameWindow))
                {
                    const bool toggled = fullbright::Toggle();
                    LogFullBrightStatus(toggled ? "toggle" : "toggle-refused");
                    SetOverlayMessage(toggled ? L"Full Bright toggled" : L"Full Bright unavailable; profile refused",
                        toggled ? RGB(135, 255, 170) : RGB(255, 220, 120));
                }
                brightWasDown = brightDown;
                const bool dayDown = (GetAsyncKeyState(g_zoomConfig.alwaysDayKey) & 0x8000) != 0;
                if (dayDown && !dayWasDown &&
                    !ShortcutNeedsRelease(g_zoomConfig.alwaysDayKey) && ModuleShortcutsAllowed(gameWindow))
                {
                    const bool toggled = alwaysday::Toggle();
                    LogAlwaysDayStatus(toggled ? "toggle" : "toggle-refused");
                    SetOverlayMessage(toggled ? L"Always day toggled" : L"Always day unavailable; profile refused",
                        toggled ? RGB(135, 255, 170) : RGB(255, 220, 120));
                }
                dayWasDown = dayDown;
                const bool f7Down = (GetAsyncKeyState(g_zoomConfig.nametagKey) & 0x8000) != 0;
                if (f7Down && !f7WasDown &&
                    !ShortcutNeedsRelease(g_zoomConfig.nametagKey) && ModuleShortcutsAllowed(gameWindow))
                {
                    const bool toggled = nametag::Toggle();
                    LogNametagStatus(toggled ? "toggle" : "toggle-refused");
                    SetOverlayMessage(toggled ? L"Nametag toggled" :
                        L"Nametag is not ready; no name enabled", toggled ? RGB(135, 255, 170) : RGB(255, 220, 120));
                }
                f7WasDown = f7Down;

                const bool detachDown = (GetAsyncKeyState(g_zoomConfig.exitKey) & 0x8000) != 0;
                if ((detachPressed || (detachDown && !detachWasDown)) && !ShortcutNeedsRelease(g_zoomConfig.exitKey) &&
                    ModuleShortcutsAllowed(gameWindow))
                {
                    MarkWorkerClosing();
                    if (menuReady && g_menuPainter.Ready() &&
                        FreshPresentation(GetTickCount64(), menupresent::lastFrame.load()))
                        notification.TryPublish(true);
                    stopWhenRestored = true;
                    if (g_zoom.active)
                        SetOverlayMessage(L"Restoring FOV before module exit", RGB(255, 220, 120));
                }
                detachWasDown = detachDown;

            }
            else if (!stopWhenRestored)
            {
                ClearZoomWheelInput();
                const bool f6Down = IsZoomKeyDown();
                zoomNeedsRelease = f6Down;
                f6WasDown = f6Down;
                if (g_zoom.active)
                {
                    CancelZoom();
                    SetOverlayMessage(L"Restoring original FOV after leaving gameplay", RGB(135, 255, 170));
                }

                brightWasDown = (GetAsyncKeyState(g_zoomConfig.fullBrightKey) & 0x8000) != 0;
                dayWasDown = (GetAsyncKeyState(g_zoomConfig.alwaysDayKey) & 0x8000) != 0;
                f7WasDown = (GetAsyncKeyState(g_zoomConfig.nametagKey) & 0x8000) != 0;
                escapeWasDown = false;
                detachWasDown = (GetAsyncKeyState(g_zoomConfig.exitKey) & 0x8000) != 0;
            }

            // Shutdown retries through the full native restoration path below.
            // A successful FOV retry alone must never authorize worker exit.
            if (foreground && !stopWhenRestored && g_zoomRestorePending && g_zoom.active)
            {
                const FovRestoreResult restore = RestoreZoom();
                if (restore == FovRestoreResult::Restored)
                    SetOverlayMessage(L"Original FOV restored after retry", RGB(135, 255, 170));
                else if (restore == FovRestoreResult::ValueChanged)
                    SetOverlayMessage(L"FOV changed elsewhere; value left untouched", RGB(255, 220, 120));
            }

            AdvanceZoomTransition();

            const bool showHud = gameplay && !stopWhenRestored;
            const float currentFov = showHud && g_zoomConfig.showCurrentFov ? ReadCurrentFov() : 0;
            const bool preview = g_menuOpen && !g_menuSuspended && g_menuNavigation.page == Page::Fps;
            g_fpsCounter.Publish(gameWindow, showHud, fpsFrameSourceReady,
                preview ? .35f : menupresent::presentedMenu.Opacity(), currentFov, g_menuFpsPosition, g_mainColor, preview);

            if ((stopWhenRestored || InterlockedCompareExchange(&g_stopRequested, 0, 0)) &&
                !g_zoom.transitionActive)
            {
                stopWhenRestored = true;
                if (RestoreGameplayFeatures())
                {
                    LogNametagStatus("exit-restored");
                    LogAlwaysDayStatus("exit-restored");
                    LogFullBrightStatus("exit-restored");
                    InterlockedExchange(&g_stopRequested, 1);
                }
                else
                {
                    InterlockedExchange(&g_stopRequested, 0);
                    if (!renderingRestore) renderingRestore.emplace();
                    renderingRestore->Report("native-rendering-restore-pending");
                    SetOverlayMessage(L"Restoring native state; module kept active until safe", RGB(255, 120, 120));
                }
            }

            if (InterlockedCompareExchange(&g_stopRequested, 0, 0) == 0 && !stopWhenRestored)
            {
                g_screenDiscovery.Advance(reinterpret_cast<uintptr_t>(g_fovScan.buffer.data()), g_fovScan.buffer.size());
                if (g_screenDiscovery.state != lastScreenDiscoveryState)
                {
                    if (g_screenDiscovery.state == screens::Discovery::State::Ready) LogZoomStatus("screen-client-ready");
                    if (g_screenDiscovery.state == screens::Discovery::State::Refused) LogZoomStatus("screen-discovery-refused");
                    lastScreenDiscoveryState = g_screenDiscovery.state;
                }
                if ((!g_zoom.transitionActive || g_zoomRestorePending) &&
                    GetTickCount64() - lastBrightLog >= 5'000 && InterlockedCompareExchange(&fullbright::enabled, 0, 0))
                {
                    LogFullBrightStatus("runtime");
                    lastBrightLog = GetTickCount64();
                }
                if ((!g_zoom.transitionActive || g_zoomRestorePending) &&
                    GetTickCount64() - lastDayLog >= 5'000 && InterlockedCompareExchange(&alwaysday::enabled, 0, 0))
                {
                    LogAlwaysDayStatus("runtime");
                    lastDayLog = GetTickCount64();
                }
                UpdateFovDiscovery();
                const auto options = g_fovScan.result == FovScanResult::Unique ? g_fovScan.foundTarget.options : 0;
                nametag::BindOptions(options);
                if (g_sneakOptions.exchange(options) != options)
                {
                    ResetSneak();
                    g_fpsCounter.RequestSettingsPoll();
                }
                const LONG ready = InterlockedCompareExchange(&nametag::readiness, 0, 0);
                const LONG64 checks = InterlockedCompareExchange64(&nametag::ownChecks, 0, 0);
                if ((!g_zoom.transitionActive || g_zoomRestorePending) && (ready != lastNametagReadiness ||
                    (checks != lastOwnChecks && GetTickCount64() - lastNametagLog >= 5'000)))
                {
                    LogNametagStatus("runtime");
                    lastNametagReadiness = ready;
                    lastOwnChecks = checks;
                    lastNametagLog = GetTickCount64();
                }
                // A discovery slice may have queued keyboard callbacks. Leave
                // any newly recorded edge for the input step in the next pass.
                PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
                if (g_pendingZoomPress.window != nullptr) continue;
                if (!g_zoom.active && fov::MayActivate(g_zoomEnabled.load() && ModuleShortcutsAllowed(gameWindow),
                    IsZoomKeyDown(),
                    (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0,
                    zoomNeedsRelease || ShortcutNeedsRelease(g_zoomConfig.zoomKey), g_zoomRestorePending, stopWhenRestored,
                    g_fovScan.result == FovScanResult::Unique))
                {
                    ApplyZoom(gameWindow);
                }
            }
            // Process Zoom input and start its transition before optional hook maintenance.
            if (!stopWhenRestored)
            {
                hiveevents::Maintain(hiveevents::Install, [&] { hiveevents::Restore(g_module, moduleSize); });
            }
            if (!cameraRotationReady && g_cameraRelay && GetTickCount64() >= nextCameraRollbackAt)
            {
                if (RestoreCameraRotationHook())
                    LogZoomStatus("camera-rotation-hook-restored");
                else
                    nextCameraRollbackAt = GetTickCount64() + cameraRollbackRetryMs;
            }
            if (g_supportedBuild && !stopWhenRestored && !g_zoom.transitionActive &&
                loopTime - lastRawApiHookScanAt >= 2'000)
            {
                const unsigned int patched = InstallRawInputApiHooks();
                if (patched > 0)
                {
                    LogZoomStatus("raw-input-api-hooked");
                    rawInputHookStatusLogged = true;
                }
                else if (!rawInputHookStatusLogged)
                {
                    if (!rawInputHookMissingLogged)
                    {
                        LogZoomStatus("raw-input-api-hook-not-found-yet");
                        rawInputHookMissingLogged = true;
                    }
                }
                lastRawApiHookScanAt = loopTime;
            }
            if (g_supportedBuild && !stopWhenRestored && !g_zoom.transitionActive &&
                loopTime - lastGameInputHookScanAt >= (startupCheck.confirmed ? 2'000 : 250))
            {
                if (InstallGameInputApiHooks())
                {
                    LogZoomStatus("gameinput-api-hooked");
                }
                const unsigned int installed = InstallGameInputMessageHooks(lifetime.last);
                if (installed > 0)
                {
                    LogZoomStatus("game-input-message-hooks-installed");
                }
                lastGameInputHookScanAt = loopTime;
            }
            const bool inputReady = menuReady && g_nativeMouseHookStates[0].replacementVerified &&
                g_nativeMouseHookStates[1].replacementVerified && g_keysV2.Ready() &&
                g_zoomKeyboardHook != nullptr && !g_gameInputHooks.empty() &&
                g_gameInputHooks.front().threadId == GetWindowThreadProcessId(lifetime.last, nullptr);
            if (!stopWhenRestored && g_workerState == WorkerActive)
            {
                // A hidden or minimized owner remains usable. A destroyed
                // owner invalidates the target until a replacement is checked.
                const bool diagnostic = g_versionMismatchBypassed;
                if (!startupCheck.Poll(GetTickCount64(), diagnostic || (menuReady && g_menuPainter.Ready()),
                    diagnostic || inputReady, diagnostic || g_menuOverlay.Prepared(lifetime.last),
                    [&] { return diagnostic ? S_OK : g_menuOverlay.Prepare(lifetime.last); }))
                {
                    char failure[112]{};
                    sprintf_s(failure, "client-menu-initialization-failed input=%d composition=0x%08lx",
                        inputReady, static_cast<unsigned long>(startupCheck.composition));
                    LogZoomStatus(failure, true);
                    stopWhenRestored = true;
                }
            }
            g_menuInputReady.store(inputReady && startupCheck.confirmed && !stopWhenRestored);
            if (!stopWhenRestored)
            {
                const bool ready = foreground && MenuHostReady() && cameraRotationReady && fpsFrameSourceReady &&
                    g_screenDiscovery.state == screens::Discovery::State::Ready && g_zoomReadiness == 2 &&
                    nametag::readiness == 2 && alwaysday::readiness == 2 && fullbright::readiness == 2;
                notification.Startup(ready);
            }
            else notification.AdvanceClosing(GetTickCount64(), foreground);
            UpdateStandaloneNotice(gameWindow);
            if (cameraRotationReady)
            {
                const HWND eligible = active && g_zoom.active && !g_zoomRestorePending ? gameWindow : nullptr;
                g_cameraTurnScale.store(eligible ? ZoomCameraScale(g_zoom, g_zoomConfig) : 1.0f);
                if (InterlockedCompareExchangePointer(&g_cameraZoomWindow, nullptr, nullptr) != eligible)
                {
                    InterlockedIncrement(&g_cameraSession);
                    InterlockedExchangePointer(&g_cameraZoomWindow, eligible);
                }
            }
            UpdateZoomDiagnostics();
            WaitForWorkerInput(workerTimer, g_fovScan.result == FovScanResult::Running ||
                (g_zoom.transitionActive && !g_zoomRestorePending) ? 1 :
                g_menuOpen.load() || menupresent::drawing.load() ||
                notification.animation.kind != Notice::None ? 4 : 16);
        }

        tabOverlay.Hide();
        menupresent::tabDisplay.Release();
        g_zoomWorkerThread.store(0);
        CloseMenu();
        g_menuInputReady.store(false);
        const auto waitOnce = [&]
        {
            notification.AdvanceClosing(GetTickCount64(), IsGameActive(menupresent::window.load()));
            UpdateStandaloneNotice(menupresent::window.load());
            MSG pending{};
            while (PeekMessageW(&pending, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&pending);
                DispatchMessageW(&pending);
            }
            WaitForWorkerInput(workerTimer, 16);
        };
        g_packSettingsReady.store(false);
        g_packsEnabled.store(false);
        RestoreDelay fpsRestore, autoReqRestore;
        hiveevents::saved.Cancel();
        hiveevents::Drain([&]
        {
            if (hiveevents::Restore(g_module, moduleSize)) return true;
            autoReqRestore.Report("auto-rq-restore-pending");
            return false;
        }, [&](auto waitForRestoration)
        {
            if (g_zoomKeyboardHook != nullptr)
            {
                while (!UnhookWindowsHookEx(g_zoomKeyboardHook) && GetLastError() != ERROR_INVALID_HOOK_HANDLE)
                    waitForRestoration();
                g_zoomKeyboardHook = nullptr;
            }
            g_fpsCounter.BeginShutdown();
            while (!ResetSneak()) waitForRestoration();
            RestoreDelay menuRestore;
            while (!g_menuPauseHook.Disable() || !g_menuCrosshairHook.Disable() ||
                !g_menuButtonDispatchHook.Disable())
            {
                menuRestore.Report("client-menu-hook-restore-pending");
                waitForRestoration();
            }
            for (const GameInputHook& hook : g_gameInputHooks)
            {
                while (!g_menuPointer.ReadyToUnhook(hook.threadId)) waitForRestoration();
                while (hook.handle && !UnhookWindowsHookEx(hook.handle) && GetLastError() != ERROR_INVALID_HOOK_HANDLE)
                    waitForRestoration();
            }
            g_gameInputHooks.clear();
            while (!RestoreMinecraftGameUpdateHook())
            {
                fpsRestore.Report("fps-update-restore-pending");
                SetOverlayMessage(L"FPS hook restore pending; module remains loaded", RGB(255, 170, 110));
                FlushZoomStatusLogs();
                waitForRestoration();
            }
            const bool hadCameraRelay = g_cameraRelay != nullptr;
            RestoreDelay inputRestore;
            while (!RestoreCameraRotationHook() || !RestoreNativeMouseWheelHooks())
            {
                inputRestore.Report("native-input-restore-pending");
                SetOverlayMessage(L"Input hook restore pending; module remains loaded", RGB(255, 170, 110));
                FlushZoomStatusLogs();
                waitForRestoration();
            }
            while (!removeMenuHooks()) waitForRestoration();
            if (hadCameraRelay) LogZoomStatus("camera-rotation-hook-restored");
            while (!RestoreInputHooks(g_module, moduleSize))
            {
                inputRestore.Report("gameinput-restore-pending");
                waitForRestoration();
            }
            InterlockedExchange(&g_zoomKeyDown, 0);
            g_trackedGameWindow = nullptr;
            ClearZoomWheelInput();

            // A healthy foreground can still show Closing before presenter shutdown.
            while (notification.pendingClosing || notification.gate) waitForRestoration();
            g_menuOverlay.Hide();
            while (!menupresent::Stop(g_module, moduleSize))
            {
                menuRestore.Report("client-menu-hook-restore-pending");
                waitForRestoration();
            }
            if (graphicsReady) LogZoomStatus("client-menu-dxgi-hooks-restored");
            while (!g_fpsCounter.FinishShutdown()) waitForRestoration();
            hiveevents::saved.Cancel();
        }, waitOnce);
        if (g_minHookInitializedByUs)
        {
            while (true)
            {
                const auto status = MH_Uninitialize();
                if (status == MH_OK || status == MH_ERROR_NOT_INITIALIZED) break;
                waitOnce();
            }
            g_minHookInitializedByUs = false;
        }

        while (!packs::native::Shutdown()) waitOnce();
        g_packChange.Retire();
        g_packContext = {};
        g_packBaseline.reset();
        FlushZoomStatusLogs();
        g_diagnosticWriter.BeginShutdown();
        while (!g_diagnosticWriter.FinishShutdown())
        {
            // Never unload while the writer still executes module code.
            MSG diagnosticMessage{};
            while (PeekMessageW(&diagnosticMessage, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&diagnosticMessage);
                DispatchMessageW(&diagnosticMessage);
            }
            WaitForWorkerInput(workerTimer, 16);
        }
        if (workerTimer != nullptr) CloseHandle(workerTimer);

        g_menuPainter.Stop();
        if (!g_menuFontPath.empty()) RemoveFontResourceExW(g_menuFontPath.c_str(), FR_PRIVATE, nullptr);
        CloseHandle(std::exchange(g_workerActive, nullptr));
        FreeLibraryAndExitThread(g_module, 0);
    }
}

static DWORD InitializeGameMod()
{
    const DWORD claim = ClaimWorker();
    if (claim != 1) return claim;

    InterlockedExchange(&g_stopRequested, 0);
    g_menuOpen.store(false);
    g_menuWheelReading.Reset();
    g_zoomEnabled.store(true);
    g_sneakEnabled = false;
    g_sneakOptions.store(0);
    ResetSneak();
    g_menuNavigation.Show(Page::Home);
    g_menuEditing = false;
    g_menuKeysPending.clear();
    g_menuKeysDown.fill(false);
    g_menuKeysCaptured.fill(false);
    g_menuHookMonitor = {};
    g_menuFeedback.clear();
    InterlockedExchange(&g_nativeMouseCallbacks, 0);
    std::fill(std::begin(g_nativeMouseHookStates), std::end(g_nativeMouseHookStates), NativeMouseHookState{});
    g_zoom = {};
    g_captureZoomWheel.store(false);
    g_zoomConfig = {};
    g_zoomRestorePending = false;
    g_fovPointerConfig = {};
    g_fovScan = {};
    g_screenDiscovery = {};
    screens::client.store(0);
    screens::profileValid = false;
    for (auto& blocked : g_shortcutNeedsRelease) InterlockedExchange(&blocked, 0);
    InterlockedExchange(&g_zoomReleasePassPending, 0);
    g_supportedBuild = false;
    g_versionMismatchBypassed = false;
    g_gameModuleBase = 0;
    InterlockedExchange(&g_zoomReadiness, 0);
    InterlockedExchange(&nametag::readiness, 0);
    InterlockedExchange(&alwaysday::readiness, 0);
    InterlockedExchange(&fullbright::readiness, 0);
    const bool configLoaded = LoadZoomConfig();
    ConfigureDiagnostics();
    g_fovScan.startedAt = GetTickCount64();
    if (!configLoaded)
    {
        g_zoomConfig = {};
        g_liveZoomKey.store(g_zoomConfig.zoomKey);
        g_liveDetachKey.store(g_zoomConfig.exitKey);
        g_liveSmoothingStrength.store(0);
        LogZoomStatus("zoom-config-invalid-using-defaults", true);
    }
    else
    {
        LogZoomStatus("zoom-config-loaded");
    }
    if (!InitializeFovBuild())
    {
        InterlockedExchange(&g_zoomReadiness, 3);
        LogZoomStatus("unsupported-build", true);
        SetOverlayMessage(L"Unsupported Minecraft build; Zoom will not change memory", RGB(255, 170, 110));
        InterlockedExchange(&g_workerState, WorkerIdle);
        // The worker and its diagnostic writer never run on this path.
        return kBuildRejected;
    }
    else if (g_versionMismatchBypassed)
    {
        LogZoomStatus("unsupported-build-version-bypass-enabled");
        SetOverlayMessage(L"Experimental mode: unsupported build; features remain profile-gated", RGB(255, 170, 110));
    }
    else
    {
        LoadFovPointerConfig();
        fov::Target hint;
        const FovResolveResult result = ResolveFovTarget(hint);
        LogZoomStatus(result == FovResolveResult::Resolved ? "chain-verified-needs-uniqueness" : "chain-rejected");
        // The saved chain is still tried first, but historical allocator paths
        // never bypass the global uniqueness check for the actual Options type.
        // The worker starts that scan after hook setup so it gets its own deadline.
        InterlockedExchange(&g_zoomReadiness, 1);
    }
    wchar_t name[80];
    swprintf_s(name, L"Local\\BedrockLocalToolkit-Active-%lu", GetCurrentProcessId());
    g_workerActive = CreateEventW(nullptr, TRUE, FALSE, name);
    const HANDLE startup = g_workerActive && GetLastError() != ERROR_ALREADY_EXISTS ? StartupThread() : nullptr;
    const HANDLE worker = startup ? CreateThread(nullptr, 0, OverlayWorker, startup, 0, nullptr) : nullptr;
    if (worker == nullptr)
    {
        if (startup) CloseHandle(startup);
        if (g_workerActive) CloseHandle(std::exchange(g_workerActive, nullptr));
        InterlockedExchange(&g_workerState, WorkerIdle);
        return kWorkerStartFailed;
    }

    CloseHandle(worker);
    return 1;
}

extern "C" __declspec(dllexport) DWORD WINAPI StartGameMod(LPVOID)
{
    const DWORD result = InitializeGameMod();
    // A rejected fresh start has no worker or installed hooks. Finish the
    // call and release that load together so a corrected launch can retry.
    if (RejectedFreshStart(result)) FreeLibraryAndExitThread(g_module, result);
    return result;
}

extern "C" __declspec(dllexport) DWORD WINAPI GetZoomReadiness(LPVOID)
{
    return static_cast<DWORD>(InterlockedCompareExchange(&g_zoomReadiness, 0, 0));
}

extern "C" __declspec(dllexport) DWORD WINAPI GetAlwaysDayReadiness(LPVOID)
{
    return static_cast<DWORD>(InterlockedCompareExchange(&alwaysday::readiness, 0, 0));
}

extern "C" __declspec(dllexport) DWORD WINAPI GetFullBrightReadiness(LPVOID)
{
    return static_cast<DWORD>(InterlockedCompareExchange(&fullbright::readiness, 0, 0));
}

extern "C" __declspec(dllexport) DWORD WINAPI GetNametagReadiness(LPVOID)
{
    return static_cast<DWORD>(InterlockedCompareExchange(&nametag::readiness, 0, 0));
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_module = instance;
        // Nametag uses POD thread-local render context; allow CRT TLS handling.
    }
    return TRUE;
}
