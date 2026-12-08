#include <windows.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <fstream>
#include <deque>
#include <iterator>
#include <sstream>
#include <intrin.h>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <appmodel.h>
#include <tlhelp32.h>
#include <GameInput.h>
#include "vendor/minhook/include/MinHook.h"
#include "FovDiscovery.h"
#include "Nametag.h"
#include "AlwaysDay.h"
#include "FullBright.h"
#include "ScreenInput.h"
#include "DiagnosticWriter.h"
#include "ToolkitIni.h"
#include "FpsCounter.h"
#include "ClientMenuPainter.h"
#include "ClientMenuPresent.h"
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
    constexpr float kZoomMinimumFov = 1.0f;
    constexpr float kZoomMaximumFov = 120.0f;
    constexpr float kZoomWheelStep = 5.0f;
    constexpr float kMouseSensitivityMinimum = 0.0f;
    constexpr float kMouseSensitivityMaximum = 100.0f;
    constexpr float kMouseSensitivityRuntimeMinimum = 0.0f;
    constexpr float kMouseSensitivityRuntimeMaximum = 1.0f;
    constexpr float kMouseSensitivityPercentScale = 0.01f;
    constexpr ULONGLONG kDefaultZoomTransitionDurationMs = 75;
    constexpr double kFovHalfAngleRadians = 0.0087266462599716478846;

    double ZoomTimeMs()
    {
        static const double ticksPerMs = []
        {
            LARGE_INTEGER frequency{};
            QueryPerformanceFrequency(&frequency);
            return static_cast<double>(frequency.QuadPart) / 1000.0;
        }();
        LARGE_INTEGER counter{};
        QueryPerformanceCounter(&counter);
        return static_cast<double>(counter.QuadPart) / ticksPerMs;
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

    double LogFovProjection(float fov)
    {
        return std::log(std::tan(fov * kFovHalfAngleRadians));
    }

    float GetZoomMouseSensitivityValue(float normalSensitivity, float targetSensitivityPercent,
        float scalingStrength, float normalFov, float currentFov)
    {
        if (!std::isfinite(normalSensitivity) || !std::isfinite(targetSensitivityPercent) ||
            !std::isfinite(scalingStrength) || !std::isfinite(normalFov) || !std::isfinite(currentFov) ||
            normalFov <= kZoomMinimumFov)
            return normalSensitivity;

        const double minimumFov = kZoomMinimumFov;
        const double boundedNormalFov = std::clamp(static_cast<double>(normalFov), minimumFov, 120.0);
        const double boundedCurrentFov = std::clamp(static_cast<double>(currentFov), minimumFov, boundedNormalFov);
        const double normalHalfAngle = boundedNormalFov * kFovHalfAngleRadians;
        const double currentHalfAngle = boundedCurrentFov * kFovHalfAngleRadians;
        const double normalProjectionScale = std::tan(normalHalfAngle);
        if (!std::isfinite(normalProjectionScale) || normalProjectionScale <= 0.0)
            return normalSensitivity;

        // A strength of one compensates for optical magnification. Higher
        // exponents further slow screen-space motion as the view narrows.
        const double opticalSensitivityScale = std::tan(currentHalfAngle) / normalProjectionScale;
        const double zoomProgress = std::clamp(
            (boundedNormalFov - boundedCurrentFov) / (boundedNormalFov - minimumFov), 0.0, 1.0);
        const double configuredMultiplier = std::clamp(
            static_cast<double>(targetSensitivityPercent), 0.0, 100.0) * kMouseSensitivityPercentScale;
        const double zoomMultiplier = 1.0 + (configuredMultiplier - 1.0) * zoomProgress;
        return static_cast<float>(static_cast<double>(normalSensitivity) *
            std::pow(opticalSensitivityScale, scalingStrength) * zoomMultiplier);
    }

    struct ZoomConfig
    {
        float firstPersonFov = kDefaultFirstPersonZoomFov;
        float thirdPersonFov = kDefaultThirdPersonZoomFov;
        ULONGLONG transitionDurationMs = kDefaultZoomTransitionDurationMs;
        float mouseSensitivity = 45.0f;
        float sensitivityScalingStrength = 1.5f;
        bool cameraSmoothingEnabled = false;
        float cameraSmoothingStrength = 5.0f;
        bool showNametagWhenHudHidden = true;
        int zoomKey = 'T';
        int nametagKey = VK_F7;
        int alwaysDayKey = VK_F6;
        int fullBrightKey = VK_F8;
        int exitKey = VK_F10;
        bool allowUnsupportedGameVersion = false;
    };
    ZoomConfig g_zoomConfig;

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

    struct FovZoomState
    {
        fov::Target target;
        float originalValue = 0.0f;
        bool active = false;
        float originalMinimumValue = 30.0f;
        float currentZoomValue = kDefaultFirstPersonZoomFov;
        float displayedValue = 0.0f;
        float transitionStartValue = 0.0f;
        float transitionTargetValue = 0.0f;
        double transitionStartProjection = 0.0;
        double transitionTargetProjection = 0.0;
        double transitionReferenceDistance = 0.0;
        double transitionStartedAt = 0;
        double transitionDurationMs = 0;
        bool transitionActive = false;
        bool restoring = false;
    };

    void StartZoomTransition(FovZoomState& zoom, float target, double startedAt, bool restoring = false)
    {
        zoom.transitionStartValue = zoom.displayedValue;
        zoom.transitionTargetValue = target;
        zoom.transitionStartProjection = LogFovProjection(zoom.displayedValue);
        zoom.transitionTargetProjection = LogFovProjection(target);
        const double distance = std::abs(zoom.transitionTargetProjection - zoom.transitionStartProjection);
        // Give every visible step at least the configured time and extend larger moves
        // in proportion to the change in magnification. Restoration uses a shorter
        // scale so deep wheel zooms begin returning promptly without an abrupt snap.
        constexpr double kZoomRestoreDurationScale = 0.65;
        const double magnificationScale = distance / zoom.transitionReferenceDistance;
        const double durationScale = restoring ?
            (std::max)(1.0, magnificationScale * kZoomRestoreDurationScale) :
            (std::max)(1.0, magnificationScale);
        zoom.transitionDurationMs = distance == 0 ? 0 :
            static_cast<double>(g_zoomConfig.transitionDurationMs) * durationScale;
        zoom.transitionStartedAt = startedAt;
        zoom.transitionActive = true;
        zoom.restoring = restoring;
    }

    double ZoomTransitionReferenceDistance(float normalFov, float zoomFov)
    {
        // A tiny difference between normal and configured FOV must not turn
        // later wheel steps into arbitrarily long transitions.
        return (std::max)(std::log(2.0), std::abs(LogFovProjection(normalFov) - LogFovProjection(zoomFov)));
    }

    float InterpolateZoomFov(const FovZoomState& zoom, double elapsedMs)
    {
        if (elapsedMs >= zoom.transitionDurationMs) return zoom.transitionTargetValue;
        if (elapsedMs <= 0) return zoom.transitionStartValue;

        const double progress = elapsedMs / zoom.transitionDurationMs;
        const double eased = progress * progress * (3.0 - 2.0 * progress);
        const double projection = zoom.transitionStartProjection +
            (zoom.transitionTargetProjection - zoom.transitionStartProjection) * eased;
        return static_cast<float>(std::atan(std::exp(projection)) / kFovHalfAngleRadians);
    }

    bool ScheduleZoomWheelTransition(FovZoomState& zoom, LONG steps, double startedAt)
    {
        const float requested = zoom.currentZoomValue - static_cast<float>(steps) * kZoomWheelStep;
        const float nextValue = (std::clamp)(requested, kZoomMinimumFov, kZoomMaximumFov);
        if (std::fabs(nextValue - zoom.transitionTargetValue) < kFovMatchTolerance) return false;

        zoom.currentZoomValue = nextValue;
        StartZoomTransition(zoom, nextValue, startedAt);
        return true;
    }

    struct ZoomSensitivityState
    {
        fov::Target target;
        uintptr_t owner = 0;
        uintptr_t valueAddress = 0;
        float originalValue = 0.0f;
        float zoomValue = 0.0f;
        bool active = false;
        uintptr_t optionsSlotAddress = 0;
        bool bindingLost = false;
        bool targetInvalidated = false;
        uintptr_t wrapper = 0;
    };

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
    HWND g_trackedGameWindow = nullptr;
    HHOOK g_zoomKeyboardHook = nullptr;
    volatile LONG g_zoomKeyDown = 0;
    // Both the low-level hook and the consumer run on the Zoom worker.
    struct ZoomPress
    {
        HWND window = nullptr;
        double pressedAt = 0.0;
        std::optional<double> releasedAfterMs;

        void Observe(HWND gameWindow, bool down, bool allowed, double now)
        {
            if (!allowed) *this = {};
            else if (down) *this = {gameWindow, now, std::nullopt};
            else if (window == gameWindow) releasedAfterMs = now - pressedAt;
            else *this = {};
        }
    };
    ZoomPress g_pendingZoomPress;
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
    Painter g_menuPainter;
    int g_menuScroll = 0;
    bool g_menuDirty = false;
    bool g_menuSuspended = false;
    SIZE g_menuSize{};
    struct MenuCursorClip
    {
        HWND window = nullptr;
        POINT anchor{};
        RECT released{};

        bool Release(HWND game)
        {
            RECT clip{};
            if (GetForegroundWindow() != game || !GetClipCursor(&clip)) return false;
            // Bedrock grabs the cursor with a zero-area clip at its current
            // location. Preserve normal cursor confinement in other modes.
            if (clip.left != clip.right || clip.top != clip.bottom) return true;
            POINT point{clip.left, clip.top};
            RECT client{};
            if (!ScreenToClient(game, &point) || !GetClientRect(game, &client) || !PtInRect(&client, point))
                return false;
            if (!ClipCursor(nullptr)) return false;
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

        void OnMessage()
        {
            std::lock_guard lock(mutex_);
            const DWORD thread = GetCurrentThreadId();
            if (!wanted_ || GetForegroundWindow() != wanted_ ||
                GetWindowThreadProcessId(wanted_, nullptr) != thread)
            {
                if (owner_ == thread)
                {
                    if (GetCursor() == arrow_) SetCursor(previous_);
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
                if (!arrow_) return;
                releasedCapture_ = GetCapture() == wanted_ && ReleaseCapture() ? wanted_ : nullptr;
                previous_ = SetCursor(arrow_);
                owner_ = thread;
                CURSORINFO info{sizeof(info)};
                if (GetCursorInfo(&info) && info.flags == 0)
                {
                    do { ++showCalls_; } while (ShowCursor(TRUE) < 0);
                }
            }
            else
            {
                POINT point{};
                RECT client{};
                const bool inside = GetCursorPos(&point) && ScreenToClient(wanted_, &point) &&
                    GetClientRect(wanted_, &client) && PtInRect(&client, point);
                // Windows selects caption and sizing cursors in the nonclient area.
                if (!GetCursor() || (inside && GetCursor() != arrow_)) SetCursor(arrow_);
            }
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
        HCURSOR arrow_ = nullptr, previous_ = nullptr;
        int showCalls_ = 0;
    };
    MenuPointer g_menuPointer;
    struct MenuMouseEvent
    {
        enum Kind { Left, LeftUp, Right, Wheel } kind;
        int x;
        int y;
        int delta = 0;
    };
    std::mutex g_menuMouseMutex;
    std::array<MenuMouseEvent, 512> g_menuMouseEvents;
    size_t g_menuMouseCount = 0;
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
    std::deque<int> g_menuKeysPending;
    std::array<bool, 256> g_menuKeysDown{};
    std::array<bool, 256> g_menuKeysCaptured{};
    std::wstring g_menuFeedback;
    volatile LONG g_workerStarted = 0;
    volatile LONG g_pendingZoomWheel = 0;
    volatile LONG g_rawWheelInputActive = 0;
    volatile LONG g_wheelDedupeLock = 0;
    LONG g_zoomWheelRemainder = 0;
    volatile LONG g_lastLegacyWheelDelta = 0;
    volatile LONG64 g_lastLegacyWheelAt = 0;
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
    void* g_gameInputMouseStateTarget = nullptr;
    void* g_gameInputV2MouseStateTarget = nullptr;
    void* g_gameInputKeyStateTarget = nullptr;
    void* g_gameInputV2KeyStateTarget = nullptr;
    void* g_rawInputDataTarget = nullptr;
    void* g_rawInputBufferTarget = nullptr;
    void* g_getAsyncKeyStateTarget = nullptr;
    void* g_getKeyStateTarget = nullptr;
    void* g_getKeyboardStateTarget = nullptr;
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
    };
    ImportAddressPatch g_inputImportPatches[256];
    unsigned int g_inputImportPatchCount = 0;
    bool g_zoomRestorePending = false;
    FovZoomState g_zoom;
    ZoomSensitivityState g_zoomSensitivity;
    ZoomSensitivityState g_preparedZoomSensitivity;
    ULONGLONG g_nextZoomSensitivityRetryAt = 0;
    FovPointerConfig g_fovPointerConfig;
    FovScanState g_fovScan;
    screens::Discovery g_screenDiscovery;
    volatile LONG g_shortcutNeedsRelease[256]{};
    constexpr LONG kZoomReleasePassRawInput = 1;
    constexpr LONG kZoomReleasePassMessage = 2;
    constexpr LONG kZoomReleasePassAll = kZoomReleasePassRawInput | kZoomReleasePassMessage;
    volatile LONG g_zoomReleasePassPending = 0;
    uintptr_t g_gameModuleBase = 0;
    bool g_supportedBuild = false;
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

    BOOL CALLBACK FindGameWindow(HWND window, LPARAM result)
    {
        DWORD processId = 0;
        GetWindowThreadProcessId(window, &processId);
        if (processId == GetCurrentProcessId() && window != g_fpsCounter.Window() && IsWindowVisible(window))
        {
            *reinterpret_cast<HWND*>(result) = window;
            return FALSE;
        }

        return TRUE;
    }

    HWND GetGameWindow()
    {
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

    bool MenuCapturesInput()
    {
        return g_menuOpen.load() && menupresent::drawing.load() &&
            IsGameActive(menupresent::window.load()) && screens::AllowsShortcuts();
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
            g_menuMouseEvents[g_menuMouseCount++] = event;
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
            (g_zoomKeyboardHook == nullptr && (GetAsyncKeyState(g_zoomConfig.zoomKey) & 0x8000) != 0);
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

    bool ReadMouseSensitivityEntry(uintptr_t wrapper, uintptr_t& address, float& value)
    {
        // The named option stores one float per input mode in a circular list.
        constexpr uintptr_t kListOffset = 0x20;
        constexpr uintptr_t kValueOffset = 0x14;
        constexpr uint32_t kMouseMode = 1;
        struct Entry
        {
            uintptr_t next;
            uintptr_t previous;
            uint32_t mode;
            float value;
        };
        static_assert(offsetof(Entry, value) == kValueOffset);
        uintptr_t list[2]{};
        if (wrapper > (std::numeric_limits<uintptr_t>::max)() - kListOffset ||
            !ReadPrivateMemory(wrapper + kListOffset, list, sizeof(list)) ||
            list[0] == 0 || list[0] % alignof(Entry) != 0 || list[1] == 0 || list[1] > 16)
            return false;

        uintptr_t links[2]{};
        if (!ReadPrivateMemory(list[0], links, sizeof(links))) return false;
        uintptr_t previous = list[0];
        uintptr_t node = links[0];
        uintptr_t match = 0;
        float matchedValue = 0.0f;
        for (uintptr_t i = 0; i < list[1]; ++i)
        {
            Entry entry{};
            if (node == 0 || node == list[0] || node % alignof(Entry) != 0 ||
                !ReadPrivateMemory(node, &entry, sizeof(entry)) || entry.previous != previous)
                return false;
            if (entry.mode == kMouseMode)
            {
                if (match != 0 || !std::isfinite(entry.value) ||
                    entry.value < kMouseSensitivityRuntimeMinimum || entry.value > kMouseSensitivityRuntimeMaximum)
                    return false;
                match = node + kValueOffset;
                matchedValue = entry.value;
            }
            previous = node;
            node = entry.next;
        }
        if (node != list[0] || previous != links[1] || match == 0) return false;
        address = match;
        value = matchedValue;
        return true;
    }

    bool ReadVerifiedMouseSensitivity(uintptr_t options, uintptr_t& owner, uintptr_t& valueAddress,
        uintptr_t& optionsSlotAddress, float& value, uintptr_t* wrapperAddress = nullptr)
    {
        if (!g_supportedBuild || options == 0 || (options & 7) != 0 ||
            options > (std::numeric_limits<uintptr_t>::max)() - fov::kOptionsSearchBytes)
            return false;

        uintptr_t optionsVtable = 0;
        if (!ReadPrivateMemory(options, &optionsVtable, sizeof(optionsVtable)) ||
            optionsVtable != g_gameModuleBase + fov::kOptionsVtableRva)
            return false;

        // Resolve the named mouse sensitivity slider from the verified Options
        // object independently of the current FOV target.
        unsigned int matches = 0;
        uintptr_t foundOwner = 0;
        uintptr_t foundWrapper = 0;
        uintptr_t foundAddress = 0;
        uintptr_t foundSlotAddress = 0;
        float foundValue = 0.0f;
        constexpr size_t kSlotBatchSize = 64;
        uintptr_t slots[kSlotBatchSize]{};
        for (size_t offset = 0; offset + sizeof(uintptr_t) <= fov::kOptionsSearchBytes;
            offset += sizeof(uintptr_t))
        {
            const size_t index = offset / sizeof(uintptr_t);
            if (index % kSlotBatchSize == 0)
            {
                const size_t remaining = (fov::kOptionsSearchBytes - offset) / sizeof(uintptr_t);
                const size_t count = (std::min)(remaining, kSlotBatchSize);
                if (!ReadPrivateMemory(options + offset, slots, count * sizeof(uintptr_t)))
                {
                    // A batch may cross memory regions even when each slot is readable.
                    for (size_t i = 0; i < count; ++i)
                        if (!ReadPrivateMemory(options + offset + i * sizeof(uintptr_t), &slots[i], sizeof(uintptr_t)))
                            return false;
                }
            }
            const uintptr_t wrapper = slots[index % kSlotBatchSize];
            if (wrapper == 0 || (wrapper & 7) != 0 ||
                wrapper > (std::numeric_limits<uintptr_t>::max)() - fov::kPatternOffset) continue;

            uintptr_t header[2]{};
            if (!ReadPrivateMemory(wrapper, header, sizeof(header)) ||
                header[0] != g_gameModuleBase + fov::kMouseSensitivityVtableRva || header[1] == 0 ||
                (header[1] & 7) != 0 || header[1] > (std::numeric_limits<uintptr_t>::max)() - 0x200 ||
                !MatchOptionString(header[1] + fov::kKeyOffset, "ctrl_sensitivity2", sizeof("ctrl_sensitivity2") - 1) ||
                !MatchOptionString(header[1] + fov::kDisplayNameOffset, "sensitivity", sizeof("sensitivity") - 1) ||
                !MatchOptionString(header[1] + fov::kCaptionOffset, "options.sensitivity", sizeof("options.sensitivity") - 1))
                continue;

            uintptr_t address = 0;
            float optionValue = 0.0f;
            if (!ReadMouseSensitivityEntry(wrapper, address, optionValue)) return false;

            ++matches;
            foundOwner = header[1];
            foundWrapper = wrapper;
            foundAddress = address;
            foundSlotAddress = options + offset;
            foundValue = optionValue;
        }

        if (matches != 1) return false;
        owner = foundOwner;
        valueAddress = foundAddress;
        optionsSlotAddress = foundSlotAddress;
        value = foundValue;
        if (wrapperAddress) *wrapperAddress = foundWrapper;
        return true;
    }

    bool SameFloatBits(float left, float right);
    enum class TrackedSensitivityValidation
    {
        Valid,
        Invalidated,
        RetryableFailure
    };
    TrackedSensitivityValidation ReadTrackedZoomMouseSensitivity(float& value);
    bool CompareExchangeFloat(uintptr_t address, float expected, float replacement);
    void LogZoomStatus(const char* event);

    void UpdateZoomMouseSensitivityForFov(float currentFov)
    {
        if (!g_zoomSensitivity.active || g_zoomSensitivity.bindingLost) return;

        float currentValue = 0.0f;
        const TrackedSensitivityValidation validation = ReadTrackedZoomMouseSensitivity(currentValue);
        if (validation != TrackedSensitivityValidation::Valid)
        {
            if (g_zoomSensitivity.bindingLost)
                LogZoomStatus("mouse-sensitivity-options-binding-changed");
            else if (validation == TrackedSensitivityValidation::Invalidated)
            {
                g_zoomSensitivity.bindingLost = true;
                g_zoomSensitivity.targetInvalidated = true;
                LogZoomStatus("mouse-sensitivity-target-invalidated");
            }
            else
                LogZoomStatus("mouse-sensitivity-update-validation-failed");
            return;
        }
        if (!SameFloatBits(currentValue, g_zoomSensitivity.zoomValue))
        {
            g_zoomSensitivity.active = false;
            LogZoomStatus("mouse-sensitivity-changed-externally");
            return;
        }

        const float desiredValue = GetZoomMouseSensitivityValue(g_zoomSensitivity.originalValue,
            g_zoomConfig.mouseSensitivity, g_zoomConfig.sensitivityScalingStrength, g_zoom.originalValue, currentFov);
        if (SameFloatBits(currentValue, desiredValue)) return;
        if (CompareExchangeFloat(g_zoomSensitivity.valueAddress, currentValue, desiredValue))
        {
            g_zoomSensitivity.zoomValue = desiredValue;
            return;
        }
        LogZoomStatus("mouse-sensitivity-update-conflict");
    }

    // Input callbacks must never wait for disk or a diagnostic lock. Events
    // have static lifetime; the worker formats snapshots for the file writer.
    diagnostics::Writer g_diagnosticWriter;
    SRWLOCK g_zoomLogLock = SRWLOCK_INIT;
    struct ZoomLogEvent
    {
        const char* name;
        double timeMs;
    };
    std::array<ZoomLogEvent, 64> g_zoomLogEvents{};
    size_t g_zoomLogEventCount = 0;

    void LogZoomStatus(const char* event)
    {
        if (!TryAcquireSRWLockExclusive(&g_zoomLogLock)) return;
        if (g_zoomLogEventCount < g_zoomLogEvents.size())
            g_zoomLogEvents[g_zoomLogEventCount++] = {event, ZoomTimeMs()};
        ReleaseSRWLockExclusive(&g_zoomLogLock);
    }

    void WriteZoomStatus(const ZoomLogEvent& event)
    {
        if (g_statusLogPath.empty()) return;
        char line[512]{};
        const int length = sprintf_s(line,
            "pid=%lu event=%s result=%d elapsed_ms=%llu bytes=%llu matches=%u options=0x%llX pattern=0x%llX owner=0x%llX screen_profile=%d screen_client=0x%llX time_ms=%.3f\r\n",
            GetCurrentProcessId(), event.name, static_cast<int>(g_fovScan.result),
            GetTickCount64() - g_fovScan.startedAt, static_cast<unsigned long long>(g_fovScan.bytesScanned),
            g_fovScan.matches, static_cast<unsigned long long>(g_fovScan.foundTarget.options),
            static_cast<unsigned long long>(g_fovScan.foundTarget.pattern),
            static_cast<unsigned long long>(g_fovScan.foundTarget.owner), screens::profileValid ? 1 : 0,
            static_cast<unsigned long long>(screens::client.load()), event.timeMs);
        if (length > 0) g_diagnosticWriter.Submit(g_statusLogPath.c_str(), line, static_cast<size_t>(length));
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

    void UpdateZoomDiagnostics()
    {
        // A failed CAS can leave transitionActive set while animation is
        // blocked. Its restoration diagnostics must still be submitted.
        if (!g_zoom.transitionActive || g_zoomRestorePending) FlushZoomStatusLogs();
    }

    void LogNametagStatus(const char* event)
    {
        if (g_nametagLogPath.empty()) return;
        char line[512]{};
        const int length = sprintf_s(line,
            "pid=%lu event=%s status=%s ready=%ld enabled=%ld own_checks=%lld rear=%lld front=%lld depth=%lld show_when_hud_hidden=%ld hud_overrides=%lld names_mask_overrides=%lld\r\n",
            GetCurrentProcessId(), event, nametag::status,
            InterlockedCompareExchange(&nametag::readiness, 0, 0),
            InterlockedCompareExchange(&nametag::enabled, 0, 0),
            InterlockedCompareExchange64(&nametag::ownChecks, 0, 0),
            InterlockedCompareExchange64(&nametag::shownRear, 0, 0),
            InterlockedCompareExchange64(&nametag::shownFront, 0, 0),
            InterlockedCompareExchange64(&nametag::depthSelections, 0, 0),
            InterlockedCompareExchange(&nametag::showWhenHudHidden, 0, 0),
            InterlockedCompareExchange64(&nametag::hudOverrides, 0, 0),
            InterlockedCompareExchange64(&nametag::namesMaskOverrides, 0, 0));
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

    enum class SensitivityRestoreResult
    {
        NotActive,
        Restored,
        ValueChanged,
        Failed
    };

    bool SameFloatBits(float left, float right)
    {
        uint32_t leftBits = 0, rightBits = 0;
        std::memcpy(&leftBits, &left, sizeof(leftBits));
        std::memcpy(&rightBits, &right, sizeof(rightBits));
        return leftBits == rightBits;
    }

    TrackedSensitivityValidation ReadTrackedZoomMouseSensitivityWrapper(float& value)
    {
        if (!g_zoomSensitivity.active || g_zoomSensitivity.wrapper == 0)
            return TrackedSensitivityValidation::Invalidated;
        const uintptr_t wrapper = g_zoomSensitivity.wrapper;

        MEMORY_BASIC_INFORMATION memory{};
        if (VirtualQuery(reinterpret_cast<const void*>(wrapper), &memory, sizeof(memory)) == 0 ||
            memory.State != MEM_COMMIT || memory.Type != MEM_PRIVATE)
            return TrackedSensitivityValidation::Invalidated;
        if ((memory.Protect & 0xFF) != PAGE_READWRITE ||
            (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
            return TrackedSensitivityValidation::RetryableFailure;

        uintptr_t header[2]{};
        if (!ReadPrivateMemory(wrapper, header, sizeof(header)))
            return TrackedSensitivityValidation::RetryableFailure;
        if (header[0] != g_gameModuleBase + fov::kMouseSensitivityVtableRva ||
            header[1] != g_zoomSensitivity.owner || header[1] == 0 || (header[1] & 7) != 0 ||
            header[1] > (std::numeric_limits<uintptr_t>::max)() - 0x200)
            return TrackedSensitivityValidation::Invalidated;
        if (!MatchOptionString(header[1] + fov::kKeyOffset, "ctrl_sensitivity2", sizeof("ctrl_sensitivity2") - 1) ||
            !MatchOptionString(header[1] + fov::kDisplayNameOffset, "sensitivity", sizeof("sensitivity") - 1) ||
            !MatchOptionString(header[1] + fov::kCaptionOffset, "options.sensitivity", sizeof("options.sensitivity") - 1))
            return TrackedSensitivityValidation::RetryableFailure;

        uintptr_t address = 0;
        if (!ReadMouseSensitivityEntry(wrapper, address, value))
            return TrackedSensitivityValidation::RetryableFailure;
        if (address != g_zoomSensitivity.valueAddress)
            return TrackedSensitivityValidation::Invalidated;
        return TrackedSensitivityValidation::Valid;
    }

    TrackedSensitivityValidation ReadTrackedZoomMouseSensitivity(float& value)
    {
        if (!g_zoomSensitivity.active || g_zoomSensitivity.bindingLost ||
            g_zoomSensitivity.target.options == 0 || g_zoomSensitivity.optionsSlotAddress <
                g_zoomSensitivity.target.options ||
            g_zoomSensitivity.target.options > (std::numeric_limits<uintptr_t>::max)() -
                fov::kOptionsSearchBytes ||
            g_zoomSensitivity.optionsSlotAddress >= g_zoomSensitivity.target.options + fov::kOptionsSearchBytes ||
            g_zoomSensitivity.optionsSlotAddress % alignof(uintptr_t) != 0 ||
            g_zoomSensitivity.wrapper == 0)
            return TrackedSensitivityValidation::Invalidated;

        uintptr_t optionsVtable = 0;
        uintptr_t wrapper = 0;
        if (!ReadPrivateMemory(g_zoomSensitivity.target.options, &optionsVtable, sizeof(optionsVtable)) ||
            optionsVtable != g_gameModuleBase + fov::kOptionsVtableRva ||
            !ReadPrivateMemory(g_zoomSensitivity.optionsSlotAddress, &wrapper, sizeof(wrapper)))
            return TrackedSensitivityValidation::RetryableFailure;

        if (wrapper != g_zoomSensitivity.wrapper)
        {
            g_zoomSensitivity.bindingLost = true;
            return TrackedSensitivityValidation::Invalidated;
        }
        return ReadTrackedZoomMouseSensitivityWrapper(value);
    }

    SensitivityRestoreResult RestoreZoomSensitivityValue(uintptr_t address, float originalValue, float zoomValue)
    {
        float currentValue = 0.0f;
        if (!ReadPrivateMemory(address, &currentValue, sizeof(currentValue)))
            return SensitivityRestoreResult::Failed;
        if (!std::isfinite(currentValue)) return SensitivityRestoreResult::ValueChanged;
        if (SameFloatBits(currentValue, originalValue))
            return SensitivityRestoreResult::Restored;
        if (SameFloatBits(currentValue, zoomValue))
            return CompareExchangeFloat(address, zoomValue, originalValue) ?
                SensitivityRestoreResult::Restored : SensitivityRestoreResult::Failed;
        return SensitivityRestoreResult::ValueChanged;
    }

    SensitivityRestoreResult RestoreZoomSensitivity()
    {
        if (!g_zoomSensitivity.active) return SensitivityRestoreResult::NotActive;
        uintptr_t currentOwner = 0;
        uintptr_t currentAddress = 0;
        uintptr_t currentSlotAddress = 0;
        float currentValue = 0.0f;
        auto validation = ReadTrackedZoomMouseSensitivity(currentValue);
        if (validation != TrackedSensitivityValidation::Valid && !g_zoomSensitivity.bindingLost &&
            ReadVerifiedMouseSensitivity(g_zoomSensitivity.target.options, currentOwner, currentAddress,
                currentSlotAddress, currentValue))
        {
            if (currentSlotAddress != g_zoomSensitivity.optionsSlotAddress ||
                currentAddress != g_zoomSensitivity.valueAddress)
                g_zoomSensitivity.bindingLost = true;
            else if (currentOwner != g_zoomSensitivity.owner)
            {
                g_zoomSensitivity.active = false;
                LogZoomStatus("mouse-sensitivity-target-changed");
                return SensitivityRestoreResult::ValueChanged;
            }
            else
            {
                validation = ReadTrackedZoomMouseSensitivity(currentValue);
            }
        }

        if (g_zoomSensitivity.targetInvalidated)
        {
            g_zoomSensitivity.active = false;
            LogZoomStatus("mouse-sensitivity-target-invalidated-after-rebind");
            return SensitivityRestoreResult::ValueChanged;
        }

        if (!g_zoomSensitivity.bindingLost)
        {
            if (validation != TrackedSensitivityValidation::Valid)
            {
                if (validation == TrackedSensitivityValidation::Invalidated)
                {
                    g_zoomSensitivity.active = false;
                    LogZoomStatus("mouse-sensitivity-target-invalidated");
                    return SensitivityRestoreResult::ValueChanged;
                }
                return SensitivityRestoreResult::Failed;
            }
            else
            {
                const SensitivityRestoreResult result = RestoreZoomSensitivityValue(g_zoomSensitivity.valueAddress,
                    g_zoomSensitivity.originalValue, g_zoomSensitivity.zoomValue);
                if (result != SensitivityRestoreResult::Failed) g_zoomSensitivity.active = false;
                LogZoomStatus(result == SensitivityRestoreResult::Restored ? "mouse-sensitivity-restored" :
                    result == SensitivityRestoreResult::ValueChanged ? "mouse-sensitivity-changed-externally" :
                    "mouse-sensitivity-restore-pending");
                return result;
            }
        }

        const TrackedSensitivityValidation detachedValidation =
            ReadTrackedZoomMouseSensitivityWrapper(currentValue);
        if (detachedValidation == TrackedSensitivityValidation::Invalidated)
        {
            g_zoomSensitivity.active = false;
            LogZoomStatus("mouse-sensitivity-target-invalidated-after-rebind");
            return SensitivityRestoreResult::ValueChanged;
        }
        if (detachedValidation == TrackedSensitivityValidation::RetryableFailure)
            return SensitivityRestoreResult::Failed;
        const SensitivityRestoreResult result = RestoreZoomSensitivityValue(g_zoomSensitivity.valueAddress,
            g_zoomSensitivity.originalValue, g_zoomSensitivity.zoomValue);
        if (result != SensitivityRestoreResult::Failed) g_zoomSensitivity.active = false;
        LogZoomStatus(result == SensitivityRestoreResult::Restored ? "mouse-sensitivity-restored-after-rebind" :
            result == SensitivityRestoreResult::ValueChanged ? "mouse-sensitivity-changed-externally" :
            "mouse-sensitivity-restore-pending");
        return result;
    }

    FovRestoreResult CompleteZoomRestore(FovRestoreResult fovResult)
    {
        const SensitivityRestoreResult sensitivityResult = RestoreZoomSensitivity();
        if (sensitivityResult == SensitivityRestoreResult::Failed)
        {
            g_zoomRestorePending = true;
            return FovRestoreResult::Failed;
        }

        g_zoom.active = false;
        g_zoomRestorePending = false;
        g_zoom.transitionActive = false;
        g_zoom.restoring = false;
        if (fovResult == FovRestoreResult::ValueChanged ||
            sensitivityResult == SensitivityRestoreResult::ValueChanged)
            return FovRestoreResult::ValueChanged;

        LogZoomStatus("restored");
        return FovRestoreResult::Restored;
    }

    FovRestoreResult FailZoomRestore()
    {
        // FOV and mouse sensitivity are separate targets. A failed FOV read or
        // write must not leave the temporary sensitivity in place.
        RestoreZoomSensitivity();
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

    void LogAlwaysDayStatus(const char* event)
    {
        if (g_alwaysDayLogPath.empty()) return;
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

    void LogFullBrightStatus(const char* event)
    {
        if (g_fullBrightLogPath.empty()) return;
        char line[256]{};
        const int length = sprintf_s(line,
            "pid=%lu event=%s status=%s ready=%ld enabled=%ld profile=1 source=light-image brightness_overrides=%lld\r\n",
            GetCurrentProcessId(), event, fullbright::status,
            InterlockedCompareExchange(&fullbright::readiness, 0, 0),
            InterlockedCompareExchange(&fullbright::enabled, 0, 0), fullbright::OverrideCount());
        if (length > 0) g_diagnosticWriter.Submit(g_fullBrightLogPath.c_str(), line, static_cast<size_t>(length));
    }

    bool LoadZoomConfigFromPath(const std::wstring& configPath)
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
        if (readValue(L"Zoom", L"Fov", value))
        {
            if (!parseFloat(value, kZoomMinimumFov, kZoomMaximumFov, loaded.firstPersonFov)) return false;
            loaded.thirdPersonFov = loaded.firstPersonFov;
        }
        const auto readZoomFloat = [&](const wchar_t* key, float minimum, float maximum, float& target)
        {
            return !readValue(L"Zoom", key, value) || parseFloat(value, minimum, maximum, target);
        };
        if (!readZoomFloat(L"FirstPersonFov", kZoomMinimumFov, kZoomMaximumFov, loaded.firstPersonFov) ||
            !readZoomFloat(L"ThirdPersonFov", kZoomMinimumFov, kZoomMaximumFov, loaded.thirdPersonFov) ||
            !readZoomFloat(L"MouseSensitivity", kMouseSensitivityMinimum, kMouseSensitivityMaximum, loaded.mouseSensitivity) ||
            !readZoomFloat(L"SensitivityScalingStrength", 1.0f, 2.0f, loaded.sensitivityScalingStrength) ||
            !readZoomFloat(L"CameraSmoothingStrength", 1.0f, 10.0f, loaded.cameraSmoothingStrength)) return false;
        if (readValue(L"Zoom", L"TransitionDurationMs", value))
        {
            value = TrimWhitespace(value);
            wchar_t* end = nullptr;
            errno = 0;
            const unsigned long parsed = std::wcstoul(value.c_str(), &end, 10);
            if (errno == ERANGE || end == value.c_str() || *end != L'\0' || parsed < 1 || parsed > 10'000)
                return false;
            loaded.transitionDurationMs = parsed;
        }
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
        if (!readBoolean(L"Zoom", L"CameraSmoothingEnabled", loaded.cameraSmoothingEnabled) ||
            !readBoolean(L"nametag", L"show_when_hud_hidden", loaded.showNametagWhenHudHidden)) return false;
        if (readValue(L"Compatibility", L"AllowUnsupportedGameVersion", value))
        {
            value = TrimWhitespace(value);
            if (_wcsicmp(value.c_str(), L"true") == 0) loaded.allowUnsupportedGameVersion = true;
            else loaded.allowUnsupportedGameVersion = false;
        }
        if (!readKey(L"Zoom", loaded.zoomKey) || !readKey(L"Nametag", loaded.nametagKey) ||
            !readKey(L"AlwaysDay", loaded.alwaysDayKey) || !readKey(L"FullBright", loaded.fullBrightKey) ||
            !readKey(L"SafeDetach", loaded.exitKey)) return false;
        const int keys[] = {loaded.zoomKey, loaded.nametagKey, loaded.alwaysDayKey, loaded.fullBrightKey,
            'K', loaded.exitKey};
        for (size_t i = 0; i < std::size(keys); ++i)
            for (size_t j = i + 1; j < std::size(keys); ++j)
                if (keys[i] == keys[j]) return false;
        g_zoomConfig = loaded;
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
        constexpr unsigned char eventCall[] = {0xE8, 0x2C, 0x49, 0x66, 0x00};
        constexpr unsigned char wheelDelta[] = {
            0x8B, 0x9D, 0x20, 0x01, 0x00, 0x00, 0x48, 0x8B, 0x85, 0xE8, 0x00, 0x00, 0x00, 0x2B, 0x58, 0x40,
            0x66, 0x85, 0xDB,
        };
        // The native event now takes a 32-bit field before its final flag.
        constexpr unsigned char eventDataLoad[] = {0x44, 0x8B, 0xB4, 0x24, 0xC8, 0x00, 0x00, 0x00};
        constexpr unsigned char eventFlagLoad[] = {0x0F, 0xB6, 0x84, 0x24, 0xD0, 0x00, 0x00, 0x00};
        if (!matchesCode(0xF256DB, eventDataLoad) || !matchesCode(0xF256FE, eventFlagLoad) ||
            !matchesCode(0xB27E60, kNativeMouseEntries[0]) || !matchesCode(0xF256C0, kNativeMouseEntries[1]) ||
            !matchesCode(0x8C0D4E, wheelCall) || !matchesCode(0x8C0D8F, eventCall) ||
            !matchesCode(0x8C0CD1, wheelDelta)) return false;
        if (!screens::Initialize(g_gameModuleBase, true))
        {
            LogZoomStatus("screen-profile-rejected");
            return false;
        }
        g_supportedBuild = true;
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
        const uintptr_t valueAddress = minimumAddress + sizeof(float) * 2;
        const bool valueIsZoomed = std::fabs(values[2] - g_zoom.displayedValue) < kFovMatchTolerance;
        const bool valueIsOriginal = std::fabs(values[2] - g_zoom.originalValue) < kFovMatchTolerance;
        if (valueIsZoomed)
        {
            if (!CompareExchangeFloat(valueAddress, g_zoom.displayedValue, g_zoom.originalValue))
            {
                return FailZoomRestore();
            }
        }
        else if (!valueIsOriginal)
        {
            // Preserve a value changed by the game or the user while Zoom was active,
            // but still put back the temporary slider floor we own.
            if (std::fabs(values[0] - kZoomMinimumFov) < kFovMatchTolerance &&
                !CompareExchangeFloat(minimumAddress, kZoomMinimumFov, g_zoom.originalMinimumValue))
            {
                return FailZoomRestore();
            }
            return CompleteZoomRestore(FovRestoreResult::ValueChanged);
        }

        if (std::fabs(values[0] - kZoomMinimumFov) < kFovMatchTolerance &&
            !CompareExchangeFloat(minimumAddress, kZoomMinimumFov, g_zoom.originalMinimumValue))
        {
            return FailZoomRestore();
        }

        float verify[5]{};
        if (ReadVerifiedTarget(g_zoom.target.options, current, verify) && fov::SameTarget(current, g_zoom.target) &&
            std::fabs(verify[0] - g_zoom.originalMinimumValue) < kFovMatchTolerance &&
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

    bool BindPreparedZoomSensitivity(const fov::Target& target)
    {
        g_zoomSensitivity = g_preparedZoomSensitivity;
        float value = 0.0f;
        if (fov::SameTarget(g_zoomSensitivity.target, target) &&
            ReadTrackedZoomMouseSensitivity(value) == TrackedSensitivityValidation::Valid)
        {
            g_zoomSensitivity.originalValue = value;
            g_zoomSensitivity.zoomValue = value;
            return true;
        }

        if (g_preparedZoomSensitivity.active) g_preparedZoomSensitivity = {};
        g_zoomSensitivity = {};
        return false;
    }

    void FinishReleasedZoomPress(std::optional<double> releasedAfterMs);

    void ApplyZoomAtTarget(HWND gameWindow, const fov::Target& target, std::optional<double> releasedAfterMs)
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
                SameFloatBits(values[0], kZoomMinimumFov) && SameFloatBits(values[2], g_zoom.displayedValue))
            {
                g_zoom.currentZoomValue = zoomFov;
                StartZoomTransition(g_zoom, zoomFov, ZoomTimeMs());
                LogZoomStatus("zoom-restarted-during-restore");
                FinishReleasedZoomPress(releasedAfterMs);
            }
            return;
        }
        if (std::fabs(values[0] - kZoomMinimumFov) < kFovMatchTolerance &&
            std::fabs(values[2] - zoomFov) < kFovMatchTolerance)
        {
            SetOverlayMessage(L"FOV already matches the configured Zoom level", RGB(255, 220, 120));
            return;
        }

        // A direct write below the configured 30-degree floor did not change
        // the rendered view. Lower both compare-and-swap checked fields while
        // held so the game can accept the requested value below that floor.
        if (std::fabs(values[0] - 30.0f) >= kFovMatchTolerance)
        {
            SetOverlayMessage(L"FOV minimum changed; Zoom refused", RGB(255, 170, 110));
            return;
        }

        g_zoom.target = target;
        g_zoom.originalMinimumValue = values[0];
        g_zoom.originalValue = values[2];
        g_zoom.currentZoomValue = zoomFov;
        g_zoom.displayedValue = values[2];
        g_zoom.transitionReferenceDistance = ZoomTransitionReferenceDistance(values[2], zoomFov);
        g_zoom.transitionActive = true;
        g_zoom.restoring = false;
        g_zoom.active = true;
        g_zoomRestorePending = true;

        LogZoomStatus(BindPreparedZoomSensitivity(target) ? "mouse-sensitivity-scaling-applied" :
            "mouse-sensitivity-target-unavailable-zoom-without-change");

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
            std::fabs(verify[0] - kZoomMinimumFov) < kFovMatchTolerance &&
            std::fabs(verify[2] - values[2]) < kFovMatchTolerance)
        {
            g_zoomRestorePending = false;
            InterlockedExchange(&g_pendingZoomWheel, 0);
            g_zoomWheelRemainder = 0;
            // Start the configured animation only after the guarded setup writes
            // have succeeded. Time spent validating the target must not consume
            // the transition before the worker can advance it.
            StartZoomTransition(g_zoom, zoomFov, ZoomTimeMs());
            LogZoomStatus("zoom-started");
            SetOverlayMessage(g_zoomSensitivity.active ?
                L"Zooming; mouse sensitivity adjusted, release Zoom key to restore" :
                L"Zooming; mouse sensitivity unchanged, release Zoom key to restore", RGB(135, 255, 170));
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

    void ApplyZoom(HWND gameWindow, std::optional<double> releasedAfterMs = std::nullopt)
    {
        if (!g_supportedBuild)
        {
            SetOverlayMessage(L"Unsupported Minecraft build; no memory changed", RGB(255, 170, 110));
        }
        else if (g_fovScan.result == FovScanResult::Unique)
        {
            ApplyZoomAtTarget(gameWindow, g_fovScan.foundTarget, releasedAfterMs);
        }
        else
        {
            SetOverlayMessage(L"Verifying FOV automatically; Zoom waits for a unique target", RGB(255, 220, 120));
        }
    }

    void ClearZoomWheelInput()
    {
        InterlockedExchange(&g_pendingZoomWheel, 0);
        g_zoomWheelRemainder = 0;
    }

    void ApplyZoomWheel(HWND gameWindow, bool f6Down)
    {
        const LONG pending = InterlockedExchange(&g_pendingZoomWheel, 0);
        if (!g_zoom.active || g_zoom.restoring || g_zoomRestorePending || !f6Down ||
            !ModuleShortcutsAllowed(gameWindow) || ShortcutNeedsRelease(g_zoomConfig.zoomKey))
        {
            g_zoomWheelRemainder = 0;
            return;
        }

        const LONG accumulated = g_zoomWheelRemainder + pending;
        const LONG steps = accumulated / WHEEL_DELTA;
        g_zoomWheelRemainder = accumulated - steps * WHEEL_DELTA;
        if (steps == 0) return;

        fov::Target current;
        float values[5]{};
        if (!ReadVerifiedTarget(g_zoom.target.options, current, values) ||
            !fov::SameTarget(current, g_zoom.target) ||
            std::fabs(values[0] - kZoomMinimumFov) >= kFovMatchTolerance ||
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

        if (!ScheduleZoomWheelTransition(g_zoom, steps, ZoomTimeMs())) return;
        float verify[5]{};
        if (!ReadVerifiedTarget(g_zoom.target.options, current, verify) ||
            !fov::SameTarget(current, g_zoom.target) ||
            std::fabs(verify[0] - kZoomMinimumFov) >= kFovMatchTolerance ||
            std::fabs(verify[2] - g_zoom.displayedValue) >= kFovMatchTolerance)
        {
            g_zoomRestorePending = true;
            SetOverlayMessage(L"Zoom update check failed; restore pending", RGB(255, 120, 120));
            return;
        }

        LogZoomStatus("zoom-wheel");
        SetOverlayMessage(L"Zoom adjusted; scroll to tune, release Zoom key to restore", RGB(135, 255, 170));
    }

    bool ShouldCaptureZoomWheel()
    {
        return g_zoom.active && !g_zoom.restoring && !g_zoomRestorePending &&
            g_trackedGameWindow != nullptr &&
            IsZoomKeyDown() &&
            (GetAsyncKeyState(VK_ESCAPE) & 0x8000) == 0 && ModuleShortcutsAllowed(g_trackedGameWindow) &&
            !ShortcutNeedsRelease(g_zoomConfig.zoomKey);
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

    void __fastcall SmoothCameraTurn(void* player, const float* delta, unsigned int inputMode)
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
            if (inputMode != zoom::camera::kMouseAndKeyboard || !window || !IsZoomKeyDown() ||
                (GetAsyncKeyState(VK_ESCAPE) & 0x8000) || ShortcutNeedsRelease(g_zoomConfig.zoomKey) ||
                !ModuleShortcutsAllowed(window))
            {
                filter.Reset();
            }
            else
            {
                const auto output = filter.Update(player, session, {delta[1], delta[0]},
                    ZoomTimeMs(), g_zoomConfig.cameraSmoothingStrength);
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
        const auto relay = zoom::camera::Relay(reinterpret_cast<uintptr_t>(&SmoothCameraTurn));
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

    void CaptureLegacyWheel(SHORT delta)
    {
        while (InterlockedCompareExchange(&g_wheelDedupeLock, 1, 0) != 0) YieldProcessor();
        if (InterlockedCompareExchange(&g_rawWheelInputActive, 0, 0) == 0)
        {
            InterlockedExchange(&g_lastLegacyWheelDelta, delta);
            InterlockedExchange64(&g_lastLegacyWheelAt, static_cast<LONG64>(GetTickCount64()));
            InterlockedAdd(&g_pendingZoomWheel, delta);
        }
        InterlockedExchange(&g_wheelDedupeLock, 0);
    }

    void CaptureRawWheel(SHORT delta)
    {
        while (InterlockedCompareExchange(&g_wheelDedupeLock, 1, 0) != 0) YieldProcessor();
        const ULONGLONG now = GetTickCount64();
        const bool pairedLegacyEvent = InterlockedCompareExchange(&g_rawWheelInputActive, 0, 0) == 0 &&
            delta == InterlockedCompareExchange(&g_lastLegacyWheelDelta, 0, 0) &&
            now - static_cast<ULONGLONG>(InterlockedCompareExchange64(&g_lastLegacyWheelAt, 0, 0)) <= 50;
        InterlockedExchange(&g_rawWheelInputActive, 1);
        if (!pairedLegacyEvent) InterlockedAdd(&g_pendingZoomWheel, delta);
        InterlockedExchange(&g_wheelDedupeLock, 0);
    }

    void FilterRawInputWheel(RAWINPUT& input)
    {
        if (input.header.dwType != RIM_TYPEMOUSE || !ShouldCaptureZoomWheel()) return;
        RAWMOUSE& mouse = input.data.mouse;
        if ((mouse.usButtonFlags & RI_MOUSE_WHEEL) == 0) return;

        const SHORT delta = static_cast<SHORT>(mouse.usButtonData);
        if (delta == 0) return;
        CaptureRawWheel(delta);
        if (InterlockedCompareExchange(&g_rawWheelEventLogged, 1, 0) == 0)
        {
            LogZoomStatus("raw-wheel-filtered");
        }
        mouse.usButtonFlags = static_cast<USHORT>(mouse.usButtonFlags & ~RI_MOUSE_WHEEL);
        mouse.usButtonData = 0;
    }

    void FilterRawInputZoomKey(RAWINPUT& input, bool shortcutsAllowed)
    {
        static volatile LONG suppressedLogged = 0;
        if (input.header.dwType != RIM_TYPEKEYBOARD) return;

        RAWKEYBOARD& keyboard = input.data.keyboard;
        if (keyboard.VKey != static_cast<USHORT>(g_zoomConfig.zoomKey)) return;
        if ((keyboard.Flags & RI_KEY_BREAK) != 0 &&
            AcknowledgeZoomKeyReleasePass(kZoomReleasePassRawInput)) return;
        if (!g_zoomEnabled.load() || !shortcutsAllowed || ShortcutNeedsRelease(g_zoomConfig.zoomKey)) return;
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
        FilterRawInputZoomKey(input, ModuleShortcutsAllowed(g_trackedGameWindow));
    }

    UINT WINAPI FilteredGetRawInputData(HRAWINPUT rawInput, UINT command, LPVOID data,
        PUINT size, UINT headerSize)
    {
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

    bool ReplaceImportAddress(uintptr_t* address, void* replacement)
    {
        if (address == nullptr || *address == reinterpret_cast<uintptr_t>(replacement) ||
            g_inputImportPatchCount >= _countof(g_inputImportPatches)) return false;
        const uintptr_t original = *address;
        DWORD oldProtection = 0;
        if (!VirtualProtect(address, sizeof(*address), PAGE_READWRITE, &oldProtection)) return false;
        InterlockedExchangePointer(reinterpret_cast<void* volatile*>(address), replacement);
        DWORD ignored = 0;
        VirtualProtect(address, sizeof(*address), oldProtection, &ignored);
        if (g_inputImportPatchCount < _countof(g_inputImportPatches))
        {
            g_inputImportPatches[g_inputImportPatchCount++] = { address, original };
        }
        return true;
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

    void NoteGameInputMouseRead()
    {
        static volatile LONG calledLogged = 0;
        if (InterlockedCompareExchange(&calledLogged, 1, 0) == 0)
        {
            LogZoomStatus("gameinput-mouse-state-called");
        }

        // Keep each device's cumulative reading intact, including during Zoom.
        // Muting is done after the game computes its delta; this also leaves
        // its saved readings valid when the hooks are detached.
    }

    void __fastcall FilteredNativeMouseWheel(float delta)
    {
        const uintptr_t caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        InterlockedIncrement(&g_nativeMouseCallbacks);
        if (caller == g_gameModuleBase + profile::kWheel && (MenuCapturesInput() || ShouldCaptureZoomWheel()))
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

    void __fastcall MenuCrosshairRender(void* renderer, void* context, void* client, void* control)
    {
        InterlockedIncrement(&g_nativeMouseCallbacks);
        if (!menupresent::drawing.load() || GetForegroundWindow() != menupresent::window.load())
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
            ShouldCaptureZoomWheel())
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

    void __fastcall CountMinecraftGameUpdate(void* game)
    {
        InterlockedIncrement(&g_fpsHookCallbacks);
        g_fpsCounter.NoteFrame();
        const MinecraftGameUpdateFunction original = g_originalMinecraftGameUpdate;
        if (original != nullptr) original(game);
        InterlockedDecrement(&g_fpsHookCallbacks);
    }

    bool InstallMinecraftGameUpdateHook()
    {
        if (!g_supportedBuild || g_minecraftGameUpdateTarget != nullptr) return false;
        if (!fpsprofile::Matches(g_gameModuleBase))
        {
            LogZoomStatus("fps-update-profile-rejected");
            return false;
        }
        void* target = reinterpret_cast<void*>(g_gameModuleBase + fpsprofile::kMinecraftGameUpdateRva);
        MEMORY_BASIC_INFORMATION memory{};
        if (VirtualQuery(target, &memory, sizeof(memory)) == 0 || memory.Type != MEM_IMAGE ||
            memory.AllocationBase != reinterpret_cast<void*>(g_gameModuleBase) ||
            (memory.Protect & 0xFF) != PAGE_EXECUTE_READ)
        {
            LogZoomStatus("fps-update-target-rejected");
            return false;
        }
        const MH_STATUS initialization = MH_Initialize();
        if (initialization == MH_OK) g_minHookInitializedByUs = true;
        if (initialization != MH_OK && initialization != MH_ERROR_ALREADY_INITIALIZED) return false;

        const MH_STATUS created = MH_CreateHook(target, reinterpret_cast<void*>(&CountMinecraftGameUpdate),
            reinterpret_cast<void**>(&g_originalMinecraftGameUpdate));
        if (created != MH_OK)
        {
            LogZoomStatus("fps-update-hook-create-failed");
            return false;
        }
        if (MH_EnableHook(target) != MH_OK)
        {
            // Enable can relocate threads before a protection failure. Retain
            // the allocation until the normal teardown verifies it is drained.
            g_minecraftGameUpdateTarget = target;
            g_minecraftGameUpdateDisabled = true;
            LogZoomStatus("fps-update-hook-enable-failed");
            return false;
        }
        g_minecraftGameUpdateTarget = target;
        SIZE_T bytesRead = 0;
        g_minecraftGameUpdateReplacementVerified = ReadProcessMemory(GetCurrentProcess(), target,
            g_minecraftGameUpdateReplacement.data(), g_minecraftGameUpdateReplacement.size(), &bytesRead) != FALSE &&
            bytesRead == g_minecraftGameUpdateReplacement.size();
        if (!g_minecraftGameUpdateReplacementVerified)
            LogZoomStatus("fps-update-hook-patch-unverified");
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
            { 0xB27E60, reinterpret_cast<void*>(&FilteredNativeMouseWheel),
                reinterpret_cast<void**>(&g_originalNativeMouseWheel), &g_nativeMouseWheelTarget, 0 },
            { 0xF256C0, reinterpret_cast<void*>(&FilteredNativeMouseEvent),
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
        if (g_originalGameInputGetMouseState == nullptr) return false;
        const bool result = g_originalGameInputGetMouseState(reading, state);
        if (result && state != nullptr) NoteGameInputMouseRead();
        return result;
    }

    bool STDMETHODCALLTYPE FilteredGameInputV2GetMouseState(void* reading, GameInputMouseStateV2Compat* state)
    {
        if (g_originalGameInputV2GetMouseState == nullptr) return false;
        const bool result = g_originalGameInputV2GetMouseState(reading, state);
        if (result && state != nullptr)
        {
            NoteGameInputMouseRead();
        }
        return result;
    }

    uint32_t FilterZoomKey(GameInputKeyState* stateArray, uint32_t stateArrayCount, uint32_t validCount,
        bool shortcutsAllowed)
    {
        static volatile LONG suppressedLogged = 0;
        if (stateArray == nullptr || !g_zoomEnabled.load() || !shortcutsAllowed ||
            ShortcutNeedsRelease(g_zoomConfig.zoomKey)) return validCount;

        const uint32_t boundedCount = (std::min)(stateArrayCount, validCount);
        for (uint32_t index = 0; index < boundedCount; ++index)
        {
            if (stateArray[index].virtualKey != static_cast<uint8_t>(g_zoomConfig.zoomKey)) continue;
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
            if (stateArray[i].virtualKey == static_cast<uint8_t>(g_zoomConfig.zoomKey))
                return FilterZoomKey(stateArray, stateArrayCount, validCount,
                    ModuleShortcutsAllowed(g_trackedGameWindow));
        }
        return validCount;
    }

    uint32_t STDMETHODCALLTYPE FilteredGameInputGetKeyState(IGameInputReading* reading,
        uint32_t stateArrayCount, GameInputKeyState* stateArray)
    {
        if (g_originalGameInputGetKeyState == nullptr) return 0;
        if (MenuCapturesGameCall(reinterpret_cast<uintptr_t>(_ReturnAddress()))) return 0;
        const uint32_t validCount = g_originalGameInputGetKeyState(reading, stateArrayCount, stateArray);
        return FilterZoomKey(stateArray, stateArrayCount, validCount);
    }

    uint32_t STDMETHODCALLTYPE FilteredGameInputV2GetKeyState(void* reading,
        uint32_t stateArrayCount, GameInputKeyState* stateArray)
    {
        if (g_originalGameInputV2GetKeyState == nullptr) return 0;
        if (MenuCapturesGameCall(reinterpret_cast<uintptr_t>(_ReturnAddress()))) return 0;
        static volatile LONG calledLogged = 0;
        if (InterlockedCompareExchange(&calledLogged, 1, 0) == 0)
            LogZoomStatus("gameinput-v2-key-state-called");
        const uint32_t validCount = g_originalGameInputV2GetKeyState(reading, stateArrayCount, stateArray);
        return FilterZoomKey(stateArray, stateArrayCount, validCount);
    }

    bool ShouldHideZoomKeyFromGame(bool shortcutsAllowed)
    {
        return g_zoomEnabled.load() && g_zoomConfig.zoomKey > 0 && g_zoomConfig.zoomKey <= 0xFF &&
            shortcutsAllowed && !ShortcutNeedsRelease(g_zoomConfig.zoomKey);
    }

    bool ShouldHideZoomKeyFromGame()
    {
        return ShouldHideZoomKeyFromGame(ModuleShortcutsAllowed(g_trackedGameWindow));
    }

    SHORT WINAPI FilteredGetAsyncKeyState(int virtualKey)
    {
        if (g_originalGetAsyncKeyState == nullptr) return 0;
        if (MenuCapturesGameCall(reinterpret_cast<uintptr_t>(_ReturnAddress()))) return 0;
        if (virtualKey == g_zoomConfig.zoomKey && ShouldHideZoomKeyFromGame())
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
        if (g_originalGetKeyState == nullptr) return 0;
        if (MenuCapturesGameCall(reinterpret_cast<uintptr_t>(_ReturnAddress()))) return 0;
        if (virtualKey == g_zoomConfig.zoomKey && ShouldHideZoomKeyFromGame())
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
        if (g_originalGetKeyboardState == nullptr) return FALSE;
        const BOOL result = g_originalGetKeyboardState(state);
        if (result && state && MenuCapturesGameCall(reinterpret_cast<uintptr_t>(_ReturnAddress())))
        {
            std::fill_n(state, 256, BYTE{});
            return result;
        }
        if (result && state != nullptr && g_zoomConfig.zoomKey > 0 && g_zoomConfig.zoomKey <= 0xFF &&
            (state[g_zoomConfig.zoomKey] & 0x80) != 0 && ShouldHideZoomKeyFromGame())
        {
            static volatile LONG logged = 0;
            state[g_zoomConfig.zoomKey] = 0;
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

        struct ApiHook
        {
            const char* name;
            void* detour;
            void** original;
            void** target;
            const char* installedEvent;
            const char* failedEvent;
        };
        ApiHook hooks[] = {
            { "GetAsyncKeyState", reinterpret_cast<void*>(&FilteredGetAsyncKeyState),
                reinterpret_cast<void**>(&g_originalGetAsyncKeyState), &g_getAsyncKeyStateTarget,
                "getasynckeystate-hooked", "getasynckeystate-hook-failed" },
            { "GetKeyState", reinterpret_cast<void*>(&FilteredGetKeyState),
                reinterpret_cast<void**>(&g_originalGetKeyState), &g_getKeyStateTarget,
                "getkeystate-hooked", "getkeystate-hook-failed" },
            { "GetKeyboardState", reinterpret_cast<void*>(&FilteredGetKeyboardState),
                reinterpret_cast<void**>(&g_originalGetKeyboardState), &g_getKeyboardStateTarget,
                "getkeyboardstate-hooked", "getkeyboardstate-hook-failed" }
        };
        for (ApiHook& hook : hooks)
        {
            if (*hook.target != nullptr) continue;
            void* target = reinterpret_cast<void*>(GetProcAddress(user32, hook.name));
            if (target == nullptr) continue;
            const MH_STATUS created = MH_CreateHook(target, hook.detour, hook.original);
            if (created == MH_OK && MH_EnableHook(target) == MH_OK)
            {
                *hook.target = target;
                LogZoomStatus(hook.installedEvent);
            }
            else
            {
                if (created == MH_OK) MH_RemoveHook(target);
                LogZoomStatus(hook.failedEvent);
            }
        }
    }

    bool PatchGameInputReading(IGameInputReading* reading, bool allowV0)
    {
        if (reading == nullptr) return false;

        void* v2Reading = nullptr;
        if (SUCCEEDED(reading->QueryInterface(kGameInputReadingV2Iid, &v2Reading)) && v2Reading != nullptr)
        {
            void** v2Vtable = *reinterpret_cast<void***>(v2Reading);
            void* v2Target = v2Vtable[kGameInputV2GetMouseStateVtableIndex];
            if (v2Target != nullptr && g_gameInputV2MouseStateTarget == nullptr)
            {
                const MH_STATUS initialization = MH_Initialize();
                if (initialization == MH_OK) g_minHookInitializedByUs = true;
                if (initialization == MH_OK || initialization == MH_ERROR_ALREADY_INITIALIZED)
                {
                    const MH_STATUS created = MH_CreateHook(v2Target,
                        reinterpret_cast<void*>(&FilteredGameInputV2GetMouseState),
                        reinterpret_cast<void**>(&g_originalGameInputV2GetMouseState));
                    if (created == MH_OK && MH_EnableHook(v2Target) == MH_OK)
                    {
                        g_gameInputV2MouseStateTarget = v2Target;
                        LogZoomStatus("gameinput-v2-interface-hooked");
                    }
                    else
                    {
                        if (created == MH_OK) MH_RemoveHook(v2Target);
                        g_originalGameInputV2GetMouseState = nullptr;
                        LogZoomStatus("gameinput-v2-inline-hook-failed");
                    }
                }
                else
                {
                    LogZoomStatus("gameinput-v2-inline-hook-init-failed");
                }
            }
            void* v2KeyTarget = v2Vtable[kGameInputV2GetKeyStateVtableIndex];
            if (v2KeyTarget != nullptr && g_gameInputV2KeyStateTarget == nullptr)
            {
                const MH_STATUS initialization = MH_Initialize();
                if (initialization == MH_OK) g_minHookInitializedByUs = true;
                if (initialization == MH_OK || initialization == MH_ERROR_ALREADY_INITIALIZED)
                {
                    const MH_STATUS created = MH_CreateHook(v2KeyTarget,
                        reinterpret_cast<void*>(&FilteredGameInputV2GetKeyState),
                        reinterpret_cast<void**>(&g_originalGameInputV2GetKeyState));
                    if (created == MH_OK && MH_EnableHook(v2KeyTarget) == MH_OK)
                    {
                        g_gameInputV2KeyStateTarget = v2KeyTarget;
                        LogZoomStatus("gameinput-v2-keyboard-hooked");
                    }
                    else
                    {
                        if (created == MH_OK) MH_RemoveHook(v2KeyTarget);
                        g_originalGameInputV2GetKeyState = nullptr;
                        LogZoomStatus("gameinput-v2-keyboard-hook-failed");
                    }
                }
                else
                {
                    LogZoomStatus("gameinput-v2-keyboard-hook-init-failed");
                }
            }
            static_cast<IUnknown*>(v2Reading)->Release();
            if (!allowV0 ||
                (g_gameInputV2MouseStateTarget != nullptr && g_gameInputV2KeyStateTarget != nullptr))
            {
                return g_gameInputV2MouseStateTarget != nullptr || g_gameInputV2KeyStateTarget != nullptr;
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
        if (mouseTarget != nullptr && g_gameInputMouseStateTarget == nullptr)
        {
            const MH_STATUS created = MH_CreateHook(mouseTarget,
                reinterpret_cast<void*>(&FilteredGameInputGetMouseState),
                reinterpret_cast<void**>(&g_originalGameInputGetMouseState));
            if (created == MH_OK && MH_EnableHook(mouseTarget) == MH_OK)
            {
                g_gameInputMouseStateTarget = mouseTarget;
                LogZoomStatus("gameinput-inline-hooked");
            }
            else
            {
                if (created == MH_OK) MH_RemoveHook(mouseTarget);
                g_originalGameInputGetMouseState = nullptr;
                LogZoomStatus("gameinput-inline-hook-failed");
            }
        }

        void* keyTarget = vtable[kGameInputV0GetKeyStateVtableIndex];
        if (keyTarget != nullptr && g_gameInputKeyStateTarget == nullptr)
        {
            const MH_STATUS created = MH_CreateHook(keyTarget,
                reinterpret_cast<void*>(&FilteredGameInputGetKeyState),
                reinterpret_cast<void**>(&g_originalGameInputGetKeyState));
            if (created == MH_OK && MH_EnableHook(keyTarget) == MH_OK)
            {
                g_gameInputKeyStateTarget = keyTarget;
                LogZoomStatus("gameinput-keyboard-hooked");
            }
            else
            {
                if (created == MH_OK) MH_RemoveHook(keyTarget);
                g_originalGameInputGetKeyState = nullptr;
                LogZoomStatus("gameinput-keyboard-hook-failed");
            }
        }
        return g_gameInputMouseStateTarget != nullptr || g_gameInputKeyStateTarget != nullptr;
    }

    bool InstallGameInputApiHooks()
    {
        InstallNativeMouseWheelHooks();
        InstallKeyboardStateApiHooks();
        if ((g_gameInputMouseStateTarget != nullptr || g_gameInputV2MouseStateTarget != nullptr) &&
            (g_gameInputKeyStateTarget != nullptr || g_gameInputV2KeyStateTarget != nullptr)) return false;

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
                const bool mouseHooked = g_gameInputMouseStateTarget != nullptr ||
                    g_gameInputV2MouseStateTarget != nullptr;
                const bool keyboardHooked = g_gameInputKeyStateTarget != nullptr ||
                    g_gameInputV2KeyStateTarget != nullptr;
                if (mouseHooked && keyboardHooked) return true;
            }
            return false;
        };

        // Bedrock GDK uses GameInput V2. Try V2 across all loaded runtimes
        // before accepting a legacy V0 reading from a compatibility DLL.
        if (tryModules(false)) return true;
        return tryModules(true);
    }

    void RestoreGameInputHooks()
    {
        for (unsigned int index = g_inputImportPatchCount; index > 0; --index)
        {
            ImportAddressPatch& patch = g_inputImportPatches[index - 1];
            if (patch.slot != nullptr)
            {
                DWORD oldProtection = 0;
                if (VirtualProtect(patch.slot, sizeof(uintptr_t), PAGE_READWRITE, &oldProtection))
                {
                    const uintptr_t current = *patch.slot;
                    if (current == reinterpret_cast<uintptr_t>(&FilteredGetRawInputData) ||
                        current == reinterpret_cast<uintptr_t>(&FilteredGetRawInputBuffer))
                    {
                        InterlockedExchangePointer(reinterpret_cast<void* volatile*>(patch.slot),
                            reinterpret_cast<void*>(patch.original));
                    }
                    DWORD ignored = 0;
                    VirtualProtect(patch.slot, sizeof(uintptr_t), oldProtection, &ignored);
                }
            }
            patch = {};
        }
        g_inputImportPatchCount = 0;

        for (void* target : { g_gameInputMouseStateTarget, g_gameInputV2MouseStateTarget,
            g_gameInputKeyStateTarget, g_gameInputV2KeyStateTarget,
            g_rawInputDataTarget, g_rawInputBufferTarget, g_getAsyncKeyStateTarget,
            g_getKeyStateTarget, g_getKeyboardStateTarget })
        {
            if (target != nullptr)
            {
                MH_DisableHook(target);
                MH_RemoveHook(target);
            }
        }
        g_gameInputMouseStateTarget = nullptr;
        g_gameInputV2MouseStateTarget = nullptr;
        g_gameInputKeyStateTarget = nullptr;
        g_gameInputV2KeyStateTarget = nullptr;
        g_rawInputDataTarget = nullptr;
        g_rawInputBufferTarget = nullptr;
        g_getAsyncKeyStateTarget = nullptr;
        g_getKeyStateTarget = nullptr;
        g_getKeyboardStateTarget = nullptr;
        g_originalGameInputGetMouseState = nullptr;
        g_originalGameInputV2GetMouseState = nullptr;
        g_originalGameInputGetKeyState = nullptr;
        g_originalGameInputV2GetKeyState = nullptr;
        g_originalGetRawInputData = nullptr;
        g_originalGetRawInputBuffer = nullptr;
        g_originalGetAsyncKeyState = nullptr;
        g_originalGetKeyState = nullptr;
        g_originalGetKeyboardState = nullptr;
        if (g_minHookInitializedByUs)
        {
            MH_Uninitialize();
            g_minHookInitializedByUs = false;
        }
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
                auto* names = descriptor->OriginalFirstThunk != 0 ?
                    reinterpret_cast<PIMAGE_THUNK_DATA64>(base + descriptor->OriginalFirstThunk) : nullptr;
                auto* addresses = reinterpret_cast<PIMAGE_THUNK_DATA64>(base + descriptor->FirstThunk);
                for (SIZE_T index = 0; addresses[index].u1.Function != 0; ++index)
                {
                    if (names == nullptr)
                    {
                        const uintptr_t importedAddress = static_cast<uintptr_t>(addresses[index].u1.Function);
                        if (importedAddress == reinterpret_cast<uintptr_t>(g_originalGetRawInputData) &&
                            ReplaceImportAddress(reinterpret_cast<uintptr_t*>(&addresses[index].u1.Function),
                                reinterpret_cast<void*>(&FilteredGetRawInputData)))
                        {
                            ++patched;
                        }
                        else if (importedAddress == reinterpret_cast<uintptr_t>(g_originalGetRawInputBuffer) &&
                            ReplaceImportAddress(reinterpret_cast<uintptr_t*>(&addresses[index].u1.Function),
                                reinterpret_cast<void*>(&FilteredGetRawInputBuffer)))
                        {
                            ++patched;
                        }
                        continue;
                    }
                    if (IMAGE_SNAP_BY_ORDINAL64(names[index].u1.Ordinal)) continue;
                    auto* importName = reinterpret_cast<PIMAGE_IMPORT_BY_NAME>(base + names[index].u1.AddressOfData);
                    const char* functionName = reinterpret_cast<const char*>(importName->Name);
                    if (std::strcmp(functionName, "GetRawInputData") == 0 &&
                        ReplaceImportAddress(reinterpret_cast<uintptr_t*>(&addresses[index].u1.Function),
                            reinterpret_cast<void*>(&FilteredGetRawInputData)))
                    {
                        ++patched;
                    }
                    else if (std::strcmp(functionName, "GetRawInputBuffer") == 0 &&
                        ReplaceImportAddress(reinterpret_cast<uintptr_t*>(&addresses[index].u1.Function),
                            reinterpret_cast<void*>(&FilteredGetRawInputBuffer)))
                    {
                        ++patched;
                    }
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
        if (g_rawInputDataTarget != nullptr && g_rawInputBufferTarget != nullptr) return 0;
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
        if (g_rawInputDataTarget == nullptr)
        {
            const MH_STATUS created = MH_CreateHook(rawInputData,
                reinterpret_cast<void*>(&FilteredGetRawInputData),
                reinterpret_cast<void**>(&g_originalGetRawInputData));
            if (created == MH_OK && MH_EnableHook(rawInputData) == MH_OK)
            {
                g_rawInputDataTarget = rawInputData;
                inlineHookAdded = true;
            }
            else
            {
                if (created == MH_OK) MH_RemoveHook(rawInputData);
                g_originalGetRawInputData = nullptr;
                LogZoomStatus("raw-input-data-inline-hook-failed");
            }
        }
        if (g_rawInputBufferTarget == nullptr)
        {
            const MH_STATUS created = MH_CreateHook(rawInputBuffer,
                reinterpret_cast<void*>(&FilteredGetRawInputBuffer),
                reinterpret_cast<void**>(&g_originalGetRawInputBuffer));
            if (created == MH_OK && MH_EnableHook(rawInputBuffer) == MH_OK)
            {
                g_rawInputBufferTarget = rawInputBuffer;
                inlineHookAdded = true;
            }
            else
            {
                if (created == MH_OK) MH_RemoveHook(rawInputBuffer);
                g_originalGetRawInputBuffer = nullptr;
                LogZoomStatus("raw-input-buffer-inline-hook-failed");
            }
        }
        if (inlineHookAdded) LogZoomStatus("raw-input-inline-hooked");
        if (g_rawInputDataTarget != nullptr && g_rawInputBufferTarget != nullptr)
            return inlineHookAdded ? 1u : 0u;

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

    bool FilterZoomWheelMessage(MSG& message, bool capture)
    {
        if (!capture || (message.message != WM_MOUSEWHEEL && message.message != WM_POINTERWHEEL))
            return false;

        // Both message types carry a signed wheel delta in the high word.
        // Capture only input already delivered to this game's message queue;
        // a global low-level mouse hook would make desktop motion wait for
        // our worker's memory scans, hook installation and sleep intervals.
        const SHORT delta = static_cast<SHORT>(HIWORD(message.wParam));
        if (delta == 0) return false;
        CaptureLegacyWheel(delta);
        const bool pointer = message.message == WM_POINTERWHEEL;
        message.message = WM_NULL;
        message.wParam = 0;
        message.lParam = 0;
        volatile LONG* logged = pointer ? &g_pointerWheelEventLogged : &g_messageWheelEventLogged;
        if (InterlockedCompareExchange(logged, 1, 0) == 0)
            LogZoomStatus(pointer ? "pointer-wheel-suppressed" : "message-wheel-suppressed");
        return true;
    }

    void FilterMenuWheelMessage(MSG& message, bool mouseInPointer)
    {
        // Use the window's native mouse message family. Its compatibility
        // counterpart and the game's derived wheel events must not add another step.
        const UINT verticalWheel = mouseInPointer ? WM_POINTERWHEEL : WM_MOUSEWHEEL;
        if (message.message == verticalWheel)
        {
            POINT point{static_cast<short>(LOWORD(message.lParam)), static_cast<short>(HIWORD(message.lParam))};
            if (ScreenToClient(message.hwnd, &point))
                QueueMenuMouse({MenuMouseEvent::Wheel, point.x, point.y, GET_WHEEL_DELTA_WPARAM(message.wParam)});
        }
        message.message = WM_NULL;
        message.wParam = 0;
        message.lParam = 0;
    }

    LRESULT CALLBACK GameInputMessageHookProc(int code, WPARAM removeFlag, LPARAM data)
    {
        if (code >= 0 && removeFlag == PM_REMOVE && data != 0)
        {
            if (menupresent::drawing.load() || g_menuPointer.Active()) g_menuPointer.OnMessage();
            auto* message = reinterpret_cast<MSG*>(data);
            if (((message->message >= WM_MOUSEFIRST && message->message <= WM_MOUSELAST) ||
                message->message == WM_POINTERWHEEL || message->message == WM_POINTERHWHEEL) &&
                message->hwnd == menupresent::window.load() && MenuCapturesInput())
            {
                if (message->message == WM_MOUSEWHEEL || message->message == WM_POINTERWHEEL ||
                    message->message == WM_MOUSEHWHEEL || message->message == WM_POINTERHWHEEL)
                {
                    FilterMenuWheelMessage(*message, IsMouseInPointerEnabled() != FALSE);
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
                case WM_LBUTTONDOWN:
                    QueueMenuMouse({MenuMouseEvent::Left, cursor.x, cursor.y});
                    break;
                case WM_LBUTTONUP:
                    QueueMenuMouse({MenuMouseEvent::LeftUp, cursor.x, cursor.y});
                    break;
                case WM_RBUTTONDOWN:
                    QueueMenuMouse({MenuMouseEvent::Right, cursor.x, cursor.y});
                    break;
                }
                message->message = WM_NULL;
                message->wParam = 0;
                message->lParam = 0;
                return 0;
            }
            const bool zoomKeyUp = (message->message == WM_KEYUP || message->message == WM_SYSKEYUP) &&
                message->wParam == static_cast<WPARAM>(g_zoomConfig.zoomKey);
            const bool passZoomKeyUp = zoomKeyUp &&
                AcknowledgeZoomKeyReleasePass(kZoomReleasePassMessage);
            if (!passZoomKeyUp &&
                (message->message == WM_KEYDOWN || message->message == WM_KEYUP ||
                    message->message == WM_SYSKEYDOWN || message->message == WM_SYSKEYUP) &&
                message->wParam == static_cast<WPARAM>(g_zoomConfig.zoomKey) && ShouldHideZoomKeyFromGame())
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
                FilterZoomWheelMessage(*message, ShouldCaptureZoomWheel()))
                return 0;
        }

        return CallNextHookEx(nullptr, code, removeFlag, data);
    }

    bool IsMenuShortcut(DWORD key)
    {
        return key == 'K';
    }

    bool CaptureMenuKey(const KBDLLHOOKSTRUCT& key, bool down, bool up)
    {
        const DWORD vk = key.vkCode;
        if (vk >= g_menuKeysDown.size() || (!down && !up)) return false;
        bool& captured = g_menuKeysCaptured[vk];
        const bool alreadyDown = std::exchange(g_menuKeysDown[vk], down);
        if (up) return std::exchange(captured, false);
        if (alreadyDown) return captured;
        // Leave Windows focus switching and system shortcuts available.
        if ((key.flags & LLKHF_ALTDOWN) || vk == VK_LMENU || vk == VK_RMENU ||
            vk == VK_LWIN || vk == VK_RWIN || (vk == VK_TAB &&
                ((GetAsyncKeyState(VK_LMENU) | GetAsyncKeyState(VK_RMENU)) & 0x8000))) return false;
        const bool open = g_menuOpen.load();
        if (open && !menupresent::drawing.load()) return false;
        if (!open && (!IsMenuShortcut(vk) || !MenuHostReady())) return false;
        const HWND game = g_trackedGameWindow;
        if (!IsGameActive(game) || !screens::AllowsShortcuts()) return false;
        if (g_menuKeysPending.size() < 64) g_menuKeysPending.push_back(static_cast<int>(vk));
        captured = true;
        return true;
    }

    LRESULT CALLBACK ZoomKeyboardHookProc(int code, WPARAM message, LPARAM data)
    {
        if (code == HC_ACTION && data != 0)
        {
            const auto* keyboard = reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
            const bool keyDown = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
            const bool keyUp = message == WM_KEYUP || message == WM_SYSKEYUP;
            const bool menuCaptured = CaptureMenuKey(*keyboard, keyDown, keyUp);
            if (keyboard->vkCode == VK_ESCAPE && keyDown) g_pendingZoomPress = {};
            const bool neededRelease = ShortcutNeedsRelease(static_cast<int>(keyboard->vkCode));
            bool shortcutsAllowed = false;
            if (keyboard->vkCode == static_cast<DWORD>(g_zoomConfig.zoomKey) && keyUp && neededRelease)
                InterlockedExchange(&g_zoomReleasePassPending, kZoomReleasePassAll);
            for (const int key : {g_zoomConfig.zoomKey, g_zoomConfig.nametagKey, g_zoomConfig.alwaysDayKey,
                g_zoomConfig.fullBrightKey, g_zoomConfig.exitKey})
            {
                if (keyboard->vkCode == static_cast<DWORD>(key) && (keyDown || keyUp))
                {
                    shortcutsAllowed = ModuleShortcutsAllowed(g_trackedGameWindow);
                    ObserveShortcut(key, keyDown, shortcutsAllowed);
                    break;
                }
            }
            if (keyboard->vkCode == static_cast<DWORD>(g_zoomConfig.zoomKey))
            {
                const bool gameActive = IsGameActive(g_trackedGameWindow);
                bool stateChanged = false;
                if (keyUp) stateChanged = InterlockedExchange(&g_zoomKeyDown, 0) != 0;
                if (keyDown) stateChanged = InterlockedExchange(&g_zoomKeyDown, 1) == 0;
                if (stateChanged) InterlockedIncrement(&g_cameraSession);
                if (stateChanged && gameActive)
                {
                    LogZoomStatus(keyDown ? "zoom-key-down" : "zoom-key-up");
                }
                if (stateChanged)
                {
                    const bool allowed = shortcutsAllowed && !neededRelease &&
                        (GetAsyncKeyState(VK_ESCAPE) & 0x8000) == 0;
                    g_pendingZoomPress.Observe(g_trackedGameWindow, keyDown, allowed, ZoomTimeMs());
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
        return CallNextHookEx(g_zoomKeyboardHook, code, message, data);
    }

    void BeginZoomRestoreTransition()
    {
        if (!g_zoom.active || g_zoom.restoring || g_zoomRestorePending) return;
        StartZoomTransition(g_zoom, g_zoom.originalValue, ZoomTimeMs(), true);
    }

    void AdvanceZoomTransition(double now = ZoomTimeMs())
    {
        if (!g_zoom.active || !g_zoom.transitionActive || g_zoomRestorePending) return;

        const double elapsedMs = now - g_zoom.transitionStartedAt;
        const float nextValue = InterpolateZoomFov(g_zoom, elapsedMs);
        const bool complete = elapsedMs >= g_zoom.transitionDurationMs;
        if (nextValue != g_zoom.displayedValue)
        {
            const uintptr_t valueAddress = g_zoom.target.pattern + sizeof(float) * 2;
            if (!CompareExchangeFloat(valueAddress, g_zoom.displayedValue, nextValue))
            {
                g_zoomRestorePending = true;
                return;
            }
            if (!g_zoom.restoring && g_zoom.displayedValue == g_zoom.transitionStartValue)
                LogZoomStatus("zoom-transition-first-fov-write");
            g_zoom.displayedValue = nextValue;
        }

        UpdateZoomMouseSensitivityForFov(g_zoom.displayedValue);

        if (complete)
        {
            g_zoom.displayedValue = g_zoom.transitionTargetValue;
            if (!g_zoom.restoring) g_zoom.currentZoomValue = g_zoom.transitionTargetValue;
            g_zoom.transitionActive = false;
            if (g_zoom.restoring)
            {
                const FovRestoreResult restore = RestoreZoom();
                SetOverlayMessage(restore == FovRestoreResult::Restored ?
                    L"Original FOV restored" : restore == FovRestoreResult::ValueChanged ?
                    L"FOV changed elsewhere; value left untouched" :
                    L"Zoom restore pending; module remains active",
                    restore == FovRestoreResult::Failed ? RGB(255, 120, 120) : RGB(135, 255, 170));
            }
            else
            {
                LogZoomStatus("zoom-transition-complete");
                SetOverlayMessage(L"Zoom active; scroll to adjust, release Zoom key to restore", RGB(135, 255, 170));
            }
        }
    }

    void FinishReleasedZoomPress(std::optional<double> releasedAfterMs)
    {
        if (!releasedAfterMs) return;

        // Replay only the part of the easing curve covered by the held key,
        // then start restoring immediately at the current wall-clock time.
        AdvanceZoomTransition(g_zoom.transitionStartedAt + *releasedAfterMs);
        BeginZoomRestoreTransition();
    }

    void PrepareZoomSensitivity(const fov::Target& target, ULONGLONG now = GetTickCount64())
    {
        // Resolve uniqueness ahead of activation. Recheck the live binding
        // and read the current value before starting a Zoom session.
        auto& sensitivity = g_preparedZoomSensitivity;
        sensitivity = {};
        sensitivity.target = target;
        LogZoomStatus("mouse-sensitivity-discovery-started");
        sensitivity.active = ReadVerifiedMouseSensitivity(target.options, sensitivity.owner,
            sensitivity.valueAddress, sensitivity.optionsSlotAddress, sensitivity.originalValue, &sensitivity.wrapper);
        g_nextZoomSensitivityRetryAt = now + kFovRetryDelayMs;
        LogZoomStatus(sensitivity.active ? "mouse-sensitivity-ready" : "mouse-sensitivity-unavailable");
    }

    void RetryZoomSensitivityWhileIdle(const fov::Target& target, ULONGLONG now)
    {
        if (g_zoom.active || IsZoomKeyDown() || g_pendingZoomPress.window != nullptr) return;
        if (!fov::SameTarget(g_preparedZoomSensitivity.target, target) ||
            (!g_preparedZoomSensitivity.active && now >= g_nextZoomSensitivityRetryAt))
            PrepareZoomSensitivity(target, now);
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
            PrepareZoomSensitivity(g_fovScan.foundTarget);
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
        LogZoomStatus(event);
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
                RetryZoomSensitivityWhileIdle(current, GetTickCount64());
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
        bool restart;
    };

    ZoomConfig g_menuConfig;
    bool g_menuFpsEnabled = true;
    int g_menuFpsSize = fpscounter::kDefaultFontSize;
    bool g_menuFpsReady = false;
    bool g_menuPainted = false;
    bool g_menuHasSelection = false;
    std::wstring g_menuFontPath;

    int g_menuBlur = kDefaultBlur;
    bool g_menuBlurDragging = false;
    int g_menuPressed = -1;
    ULONGLONG g_menuPressUntil = 0;
    bool g_menuKeyboardSelection = false;

    int LoadMenuBlur(const std::wstring& path)
    {
        std::wstring decoded, value;
        if (!ReadUtf8BomConfig(path, decoded)) return kDefaultBlur;
        const bool found = decoded.empty() ?
            ReadToolkitConfigValue(L"ClientMenu", L"BackgroundBlurStrength", value, path) :
            ReadDecodedConfigValue(decoded, L"ClientMenu", L"BackgroundBlurStrength", value);
        value = TrimWhitespace(value);
        wchar_t* end = nullptr;
        const long number = std::wcstol(value.c_str(), &end, 10);
        return found && end != value.c_str() && !*end && number >= 0 && number <= kMaxBlur ?
            static_cast<int>(number) : kDefaultBlur;
    }

    MenuSetting SettingForRow(int row)
    {
        const auto& config = g_menuConfig;
        switch (row)
        {
        case BlurStrength: return {L"ClientMenu", L"BackgroundBlurStrength", double(g_menuBlur), 0, kMaxBlur, 1, false};
        case MenuFirstFov: return {L"Zoom", L"FirstPersonFov", config.firstPersonFov, 1, 120, 1, true};
        case MenuThirdFov: return {L"Zoom", L"ThirdPersonFov", config.thirdPersonFov, 1, 120, 1, true};
        case MenuTransition: return {L"Zoom", L"TransitionDurationMs", double(config.transitionDurationMs), 1, 10000, 25, true};
        case MenuSensitivity: return {L"Zoom", L"MouseSensitivity", config.mouseSensitivity, 0, 100, 5, true};
        case MenuScaling: return {L"Zoom", L"SensitivityScalingStrength", config.sensitivityScalingStrength, 1, 2, 0.1, true};
        case MenuSmoothing: return {L"Zoom", L"CameraSmoothingEnabled", double(config.cameraSmoothingEnabled), 0, 1, 0, true};
        case MenuSmoothingStrength: return {L"Zoom", L"CameraSmoothingStrength", config.cameraSmoothingStrength, 1, 10, 1, true};
        case MenuNametagHud: return {L"nametag", L"show_when_hud_hidden", double(config.showNametagWhenHudHidden), 0, 1, 0, false};
        case MenuFps: return {L"fps_counter", L"enabled", double(g_menuFpsEnabled), 0, 1, 0, false};
        case MenuFpsSize: return {L"fps_counter", L"font_size", double(g_menuFpsSize), 12, 48, 1, false};
        default: return {};
        }
    }

    void SaveMenuNumber(Control row, double next)
    {
        const MenuSetting setting = SettingForRow(row);
        if (!setting.key || !std::isfinite(next) || next < setting.minimum || next > setting.maximum ||
            ((row == MenuTransition || row == MenuFpsSize || row == BlurStrength) && next != std::trunc(next)))
        {
            g_menuFeedback = L"Enter a value within the supported range.";
            return;
        }

        wchar_t numeric[32]{};
        swprintf_s(numeric, L"%.6g", next);
        const wchar_t* value = setting.step == 0 ? (next != 0 ? L"true" : L"false") : numeric;
        if (!toolkitini::SaveValue(g_toolkitConfigPath, setting.section, setting.key, value))
        {
            g_menuFeedback = L"Could not save bedrock-toolkit.ini";
            return;
        }

        switch (row)
        {
        case BlurStrength: g_menuBlur = static_cast<int>(next); break;
        case MenuFirstFov: g_menuConfig.firstPersonFov = static_cast<float>(next); break;
        case MenuThirdFov: g_menuConfig.thirdPersonFov = static_cast<float>(next); break;
        case MenuTransition: g_menuConfig.transitionDurationMs = static_cast<ULONGLONG>(next); break;
        case MenuSensitivity: g_menuConfig.mouseSensitivity = static_cast<float>(next); break;
        case MenuScaling: g_menuConfig.sensitivityScalingStrength = static_cast<float>(next); break;
        case MenuSmoothing: g_menuConfig.cameraSmoothingEnabled = next != 0; break;
        case MenuSmoothingStrength: g_menuConfig.cameraSmoothingStrength = static_cast<float>(next); break;
        case MenuNametagHud:
            g_menuConfig.showNametagWhenHudHidden = next != 0;
            InterlockedExchange(&nametag::showWhenHudHidden, next != 0);
            break;
        case MenuFps: g_menuFpsEnabled = next != 0; break;
        case MenuFpsSize: g_menuFpsSize = static_cast<int>(next); break;
        }
        g_menuEditing = false;
        LogZoomStatus("client-menu-setting-saved");
        g_menuFeedback = setting.restart ? L"Saved. Restart the toolkit to apply Zoom settings." : L"Setting saved";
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

    void EditMenuValue(Control row, int key)
    {
        if (row == ActivationKey)
        {
            const auto name = KeyName(key);
            if (name.empty() || key == 'K' || key == g_menuConfig.nametagKey || key == g_menuConfig.alwaysDayKey ||
                key == g_menuConfig.fullBrightKey || key == g_menuConfig.exitKey)
            {
                g_menuFeedback = L"Choose a supported, unused shortcut.";
                return;
            }
            if (!toolkitini::SaveValue(g_toolkitConfigPath, L"Shortcuts", L"Zoom", name.c_str()))
            {
                g_menuFeedback = L"Could not save the shortcut.";
                return;
            }
            g_menuConfig.zoomKey = key;
            g_menuEditing = false;
            g_menuFeedback = L"Saved. Restart the toolkit to apply Zoom settings.";
            return;
        }
        if (key == VK_RETURN)
        {
            wchar_t* end = nullptr;
            double value = std::wcstod(g_menuEditValue.c_str(), &end);
            if (end == g_menuEditValue.c_str() || *end)
                g_menuFeedback = L"Enter a number.";
            else SaveMenuNumber(row, value);
        }
        else if (key == VK_BACK && !g_menuEditValue.empty()) g_menuEditValue.pop_back();
        else if (g_menuEditValue.size() < 16)
        {
            if (key >= '0' && key <= '9') g_menuEditValue += wchar_t(key);
            else if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9) g_menuEditValue += wchar_t('0' + key - VK_NUMPAD0);
            else if (key == VK_OEM_PERIOD || key == VK_DECIMAL) g_menuEditValue += L'.';
        }
    }

    void FinishBlurDrag(std::optional<int> releaseX = std::nullopt)
    {
        if (!std::exchange(g_menuBlurDragging, false)) return;
        if (releaseX)
        {
            const Layout layout(g_menuSize.cx, g_menuSize.cy, g_menuNavigation, g_menuScroll);
            const auto& row = layout.items.back();
            if (row.control == BlurStrength)
                g_menuBlur = Layout::BlurAt(row.rect, static_cast<float>(*releaseX));
        }
        SaveMenuNumber(BlurStrength, g_menuBlur);
        g_menuBlur = LoadMenuBlur(g_toolkitConfigPath);
        g_menuDirty = true;
    }

    void ActivateMenuControl(Control control)
    {
        g_menuPressed = control;
        g_menuPressUntil = GetTickCount64() + 110;
        const MenuSetting setting = SettingForRow(control);
        switch (control)
        {
        case BlurStrength: g_menuFeedback = L"Use Left or Right to adjust the blur."; break;
        case Avatar: g_menuNavigation.Show(Page::Home); break;
        case Settings: g_menuNavigation.Show(Page::General); break;
        case MenuZoom:
            if (g_zoomReadiness == 2) g_zoomEnabled.store(!g_zoomEnabled.load());
            break;
        case MenuNametag: LogNametagStatus(nametag::Toggle() ? "menu-toggle" : "menu-toggle-refused"); break;
        case MenuDay: LogAlwaysDayStatus(alwaysday::Toggle() ? "menu-toggle" : "menu-toggle-refused"); break;
        case MenuBright: LogFullBrightStatus(fullbright::Toggle() ? "menu-toggle" : "menu-toggle-refused"); break;
        case MenuFps:
            if (g_menuFpsReady) SaveMenuNumber(control, !g_menuFpsEnabled);
            break;
        case MenuNametagHud: case MenuSmoothing: SaveMenuNumber(control, !setting.value); break;
        default:
            if (setting.key || control == ActivationKey)
            {
                g_menuEditing = true;
                g_menuEditValue.clear();
                g_menuFeedback = control == ActivationKey ? L"Press a new shortcut." : L"Type a value and press Enter.";
            }
        }
    }

    void DropPendingMenuInput()
    {
        g_menuKeysPending.clear();
        std::optional<int> releaseX;
        {
            std::lock_guard lock(g_menuMouseMutex);
            if (g_menuBlurDragging)
            {
                for (size_t i = 0; i < g_menuMouseCount; ++i)
                {
                    if (g_menuMouseEvents[i].kind == MenuMouseEvent::LeftUp)
                    {
                        releaseX = g_menuMouseEvents[i].x;
                        break;
                    }
                }
            }
            g_menuMouseCount = 0;
        }
        FinishBlurDrag(releaseX);
    }

    bool StartMenuDrawing(HWND gameWindow)
    {
        if (!g_menuCursorClip.Release(gameWindow)) return false;
        g_menuDirty = true;
        g_menuPainted = false;
        menupresent::lastDraw.store(0);
        menupresent::drawResult.store(S_OK);
        menupresent::drawing.store(true);
        g_menuPointer.Request(gameWindow);
        return true;
    }

    void SuspendMenu()
    {
        if (g_menuSuspended) return;
        g_menuSuspended = true;
        menupresent::drawing.store(false);
        std::atomic_store(&menupresent::pixels, std::shared_ptr<const MenuPixels>{});
        g_menuPointer.Request(nullptr);
        g_menuCursorClip.Restore();
        DropPendingMenuInput();
        LogZoomStatus("client-menu-suspended");
    }

    void CloseMenu()
    {
        if (!g_menuOpen.exchange(false)) return;
        menupresent::drawing.store(false);
        g_menuSuspended = false;
        g_menuEditing = false;
        g_menuPointer.Request(nullptr);
        g_menuCursorClip.Restore();
        std::atomic_store(&menupresent::pixels, std::shared_ptr<const MenuPixels>{});
        DropPendingMenuInput();
        LogZoomStatus("client-menu-closed");
    }

    void ApplyMenuKey(int key, bool fpsReady)
    {
        if (g_menuOpen.load() && g_menuEditing)
        {
            if (key == VK_ESCAPE)
            {
                g_menuEditing = false;
                g_menuFeedback.clear();
            }
            else EditMenuValue(g_menuNavigation.Selected(), key);
            g_menuDirty = true;
            return;
        }
        if (key == 'K' || key == VK_ESCAPE)
        {
            const bool open = key == 'K' && !g_menuOpen.load() && MenuHostReady();
            if (!open) { CloseMenu(); return; }
            if ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) |
                GetAsyncKeyState(VK_MBUTTON) | GetAsyncKeyState(VK_XBUTTON1) | GetAsyncKeyState(VK_XBUTTON2)) & 0x8000)
                return;
            g_menuScroll = 0;
            g_menuEditing = false;
            g_menuFeedback.clear();
            g_menuNavigation.Show(Page::Home);
            g_menuHasSelection = false;
            g_menuKeyboardSelection = false;
            g_menuPressed = -1;
            g_menuBlur = LoadMenuBlur(g_toolkitConfigPath);
            g_menuFpsReady = fpsReady;
            const auto fpsSettings = fpscounter::LoadSettings(g_toolkitConfigPath);
            g_menuFpsEnabled = fpsSettings.enabled;
            g_menuFpsSize = fpsSettings.fontSize;
            if (!StartMenuDrawing(menupresent::window.load())) return;
            g_menuSize = {};
            g_menuOpen.store(true);
            LogZoomStatus("client-menu-opened");
        }
        else if (g_menuOpen.load() && (key == VK_RETURN || key == VK_APPS || key == VK_UP ||
            key == VK_DOWN || key == VK_LEFT || key == VK_RIGHT))
        {
            g_menuKeyboardSelection = true;
            if (!g_menuHasSelection)
            {
                if (key == VK_RETURN || key == VK_APPS) return;
                g_menuHasSelection = true;
                const Layout layout(g_menuSize.cx, g_menuSize.cy, g_menuNavigation, g_menuScroll);
                g_menuScroll = layout.ScrollToIndex(g_menuNavigation.index);
                g_menuFeedback.clear();
                g_menuDirty = true;
                return;
            }
            g_menuFeedback.clear();
            const auto page = g_menuNavigation.page;
            auto control = g_menuNavigation.Selected();
            if (key == VK_RETURN) { g_menuHasSelection = true; ActivateMenuControl(control); }
            else if (key == VK_APPS) { g_menuHasSelection = true; g_menuNavigation.OpenSettings(); g_menuHasSelection = false; g_menuFeedback.clear(); }
            else if (key == VK_UP || key == VK_DOWN) { g_menuHasSelection = true; g_menuNavigation.Move(0, key == VK_DOWN ? 1 : -1); }
            else if (key == VK_LEFT || key == VK_RIGHT)
            {
                g_menuHasSelection = true;
                auto setting = SettingForRow(control);
                if (g_menuNavigation.page == Page::Home || !setting.key) g_menuNavigation.Move(key == VK_RIGHT ? 1 : -1, 0);
                else if (setting.step) SaveMenuNumber(control, std::clamp(setting.value +
                    (key == VK_RIGHT ? setting.step : -setting.step), setting.minimum, setting.maximum));
            }
            if (page != g_menuNavigation.page) g_menuScroll = 0;
            else
            {
                const Layout layout(g_menuSize.cx, g_menuSize.cy, g_menuNavigation, g_menuScroll);
                g_menuScroll = layout.ScrollToIndex(g_menuNavigation.index);
            }
        }
        g_menuDirty = true;
    }

    View MenuView()
    {
        View view;
        view.navigation = g_menuNavigation;
        view.pressed = g_menuPressed;
        view.blur = g_menuBlur;
        view.feedback = !g_menuFeedback.empty() ? g_menuFeedback :
            g_menuKeyboardSelection && g_menuHasSelection ? Label(view.navigation.Selected()) :
            view.navigation.page == Page::General ? kToolkitVersion : L"";
        auto status = [&](Control control, LONG readiness, bool enabled)
        {
            view.enabled[control] = enabled;
            if (readiness != 2) view.values[control] = L"(unavailable)";
        };
        status(MenuZoom, g_zoomReadiness, g_zoomEnabled.load());
        status(MenuNametag, nametag::readiness, nametag::enabled != 0);
        status(MenuDay, alwaysday::readiness, alwaysday::enabled != 0);
        status(MenuBright, fullbright::readiness, fullbright::enabled != 0);
        status(MenuFps, g_menuFpsReady ? 2 : 3, g_menuFpsEnabled);
        for (auto control : Controls(view.navigation.page))
        {
            if (view.navigation.page == Page::Home) break;
            const auto setting = SettingForRow(control);
            if (setting.key)
            {
                wchar_t numeric[32]{};
                swprintf_s(numeric, L"%.6g", setting.value);
                view.values[control] = setting.step ? numeric : setting.value ? L"On" : L"Off";
            }
        }
        view.values[ActivationKey] = KeyName(g_menuConfig.zoomKey);
        view.values[OpenKey] = L"K";
        view.values[CloseKeys] = L"Esc / K";
        if (g_menuEditing) view.values[view.navigation.Selected()] = g_menuEditValue + L"_";
        return view;
    }

    void UseMenuMouseEvent(const MenuMouseEvent& event)
    {
        if (g_menuEditing) return;
        if (event.kind == MenuMouseEvent::LeftUp)
        {
            FinishBlurDrag(event.x);
            return;
        }
        const auto width = g_menuSize.cx, height = g_menuSize.cy;
        const Layout layout(width, height, g_menuNavigation, g_menuScroll);
        const auto x = static_cast<float>(event.x), y = static_cast<float>(event.y);
        if (event.kind == MenuMouseEvent::Wheel)
        {
            if (g_menuBlurDragging) return;
            g_menuScroll = layout.ScrollWheel(event.delta, x, y);
            g_menuDirty |= g_menuScroll != layout.scroll;
        }
        else
        {
            const int hit = layout.Hit(x, y);
            if (hit < 0) return;

            g_menuEditing = false;
            g_menuKeyboardSelection = false;
            g_menuNavigation.index = hit;
            g_menuHasSelection = true;
            const auto page = g_menuNavigation.page;
            if (event.kind == MenuMouseEvent::Left && g_menuNavigation.Selected() == BlurStrength)
            {
                const auto& row = layout.items.back().rect;
                if (x >= Layout::BlurTrack(row).X - layout.fontSize)
                {
                    g_menuBlur = Layout::BlurAt(row, x);
                    g_menuBlurDragging = true;
                    g_menuDirty = true;
                }
                return;
            }
            if (event.kind == MenuMouseEvent::Left) ActivateMenuControl(g_menuNavigation.Selected());
            else if (g_menuNavigation.Selected() != Settings) g_menuNavigation.OpenSettings();
            if (page != g_menuNavigation.page)
            {
                g_menuHasSelection = false;
                g_menuScroll = 0;
                g_menuFeedback.clear();
            }
            g_menuDirty = true;
        }
    }

    bool PublishClientMenu(HWND window)
    {
        RECT rect{};
        if (!GetClientRect(window, &rect) || rect.right < 120 || rect.bottom < 120 ||
            rect.right > 8192 || rect.bottom > 8192) return false;
        const int width = rect.right, height = rect.bottom;
        if (g_menuSize.cx != width || g_menuSize.cy != height)
        {
            g_menuSize = {width, height};
            const Layout layout(width, height, g_menuNavigation, g_menuScroll);
            g_menuScroll = g_menuEditing || (g_menuKeyboardSelection && g_menuHasSelection)
                ? layout.ScrollToIndex(g_menuNavigation.index) : layout.scroll;
            g_menuDirty = true;
        }
        std::array<MenuMouseEvent, 512> events;
        size_t count;
        {
            std::lock_guard lock(g_menuMouseMutex);
            count = std::exchange(g_menuMouseCount, 0);
            std::copy_n(g_menuMouseEvents.begin(), count, events.begin());
        }
        for (size_t i = 0; i < count; ++i) UseMenuMouseEvent(events[i]);
        if (g_menuBlurDragging)
        {
            POINT point{};
            const Layout layout(width, height, g_menuNavigation, g_menuScroll);
            if (GetCursorPos(&point) && ScreenToClient(window, &point) && layout.items.back().control == BlurStrength)
            {
                const int value = Layout::BlurAt(layout.items.back().rect, static_cast<float>(point.x));
                g_menuDirty |= value != g_menuBlur;
                g_menuBlur = value;
            }
            // A release outside the client area does not enter the game window's message queue.
            if (!(GetAsyncKeyState(VK_LBUTTON) & 0x8000) || layout.items.back().control != BlurStrength)
                FinishBlurDrag();
        }
        if (g_menuPressed >= 0 && GetTickCount64() >= g_menuPressUntil)
        {
            g_menuPressed = -1;
            g_menuDirty = true;
        }
        if (!g_menuDirty) return true;

        std::shared_ptr<MenuPixels> menu;
        try
        {
            menu = std::make_shared<MenuPixels>();
            menu->bgra.resize(static_cast<size_t>(width) * height * 4);
        }
        catch (const std::bad_alloc&)
        {
            return false;
        }
        menu->blur = static_cast<float>(g_menuBlur);
        menu->width = width;
        menu->height = height;
        Gdiplus::Bitmap canvas(width, height, width * 4, PixelFormat32bppPARGB, menu->bgra.data());
        if (canvas.GetLastStatus() != Gdiplus::Ok) return false;
        const auto view = MenuView();
        if (!g_menuPainter.Draw(canvas, Layout(width, height, view.navigation, g_menuScroll), view))
            return false;
        std::atomic_store(&menupresent::pixels, std::shared_ptr<const MenuPixels>(std::move(menu)));
        g_menuDirty = false;
        return true;
    }

    DWORD WINAPI OverlayWorker(void*)
    {
        // Diagnostics are optional; failed startup drops logs without falling
        // back to synchronous writes on the keyboard-hook owner.
        g_diagnosticWriter.Start();
        toolkitfont::LoadGameFont(g_menuFontPath);
        const auto configFolder = g_toolkitConfigPath.substr(0, g_toolkitConfigPath.find_last_of(L"\\/") + 1);
        g_menuPainter.Start(configFolder + L"menu-avatar.bmp", g_menuFontPath,
            toolkitfont::GameAssetPath(L"data\\resource_packs\\vanilla\\font\\minecraft-ten.ttf"));
        g_menuConfig = g_zoomConfig;
        const bool fpsFrameSourceReady = g_fpsCounter.Start(g_module, g_toolkitConfigPath,
            [](const char* event) { LogZoomStatus(event); }) && InstallMinecraftGameUpdateHook();
        nametag::Initialize(g_gameModuleBase, g_supportedBuild, g_zoomConfig.showNametagWhenHudHidden);
        LogNametagStatus("initialize");
        alwaysday::Initialize(g_gameModuleBase, g_supportedBuild);
        LogAlwaysDayStatus("initialize");
        fullbright::Initialize(g_gameModuleBase, g_supportedBuild);
        LogFullBrightStatus("initialize");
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
        bool stopWhenRestored = false;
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
        if (g_supportedBuild && !graphicsReady) LogZoomStatus("client-menu-dxgi-hook-unavailable");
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
        if (menuRollbackPending) LogZoomStatus("client-menu-input-or-render-profile-unavailable");
        ULONGLONG menuOpenedAt = 0;
        const bool cameraRotationReady = g_zoomConfig.cameraSmoothingEnabled && InstallCameraRotationHook();
        constexpr ULONGLONG cameraRollbackRetryMs = 100;
        ULONGLONG nextCameraRollbackAt = 0;
        if (g_zoomConfig.cameraSmoothingEnabled)
        {
            LogZoomStatus(cameraRotationReady ? "camera-rotation-hook-ready" : "camera-rotation-profile-unavailable");
            if (!cameraRotationReady && g_cameraRelay && !RestoreCameraRotationHook())
            {
                LogZoomStatus("camera-rotation-rollback-pending");
                nextCameraRollbackAt = GetTickCount64() + cameraRollbackRetryMs;
            }
        }
        if (g_supportedBuild)
        {
            g_zoomKeyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL,
                ZoomKeyboardHookProc, g_module, 0);
            if (g_zoomKeyboardHook == nullptr)
            {
                LogZoomStatus("zoom-keyboard-hook-failed");
            }
            else
            {
                LogZoomStatus("zoom-keyboard-hooked");
            }
        }

        while (InterlockedCompareExchange(&g_stopRequested, 0, 0) == 0)
        {
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                if (message.message == WM_QUIT)
                {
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

            const HWND gameWindow = GetGameWindow();
            g_trackedGameWindow = gameWindow;
            menupresent::window.store(gameWindow);
            const ULONGLONG loopTime = GetTickCount64();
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
                    InterlockedExchange(&g_stopRequested, 1);
                }
                detachWasDown = detachDown;
            }
            const bool gameplay = foreground && screens::AllowsShortcuts();
            if (stopWhenRestored || !gameWindow)
            {
                CloseMenu();
                DropPendingMenuInput();
            }
            else if (g_menuOpen.load() && !foreground)
            {
                SuspendMenu();
            }
            else if (g_menuSuspended)
            {
                // Resume only after the foreground game and its renderer are both ready.
                if (gameplay && MenuHostReady() && StartMenuDrawing(gameWindow))
                {
                    g_menuSuspended = false;
                    LogZoomStatus("client-menu-resumed");
                }
            }
            else if (!gameplay || !MenuHostReady())
            {
                CloseMenu();
                DropPendingMenuInput();
            }
            else while (!g_menuKeysPending.empty())
            {
                const int key = g_menuKeysPending.front();
                g_menuKeysPending.pop_front();
                ApplyMenuKey(key, fpsFrameSourceReady);
            }
            if (g_menuOpen.load() && !g_menuSuspended)
            {
                if (!menuOpenedAt) menuOpenedAt = loopTime;
                const auto drawn = menupresent::lastDraw.load();
                if (!PublishClientMenu(gameWindow) ||
                    (loopTime > (std::max)(menuOpenedAt, drawn) + 1500))
                {
                    char event[80]{};
                    sprintf_s(event, "client-menu-dxgi-frame-unavailable hr=0x%08lx",
                        static_cast<unsigned long>(menupresent::drawResult.load()));
                    LogZoomStatus(event);
                    CloseMenu();
                }
                else if (drawn && !g_menuPainted)
                {
                    LogZoomStatus("client-menu-painted");
                    g_menuPainted = true;
                }
            }
            else menuOpenedAt = 0;
            const bool active = gameplay && !g_menuOpen.load();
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

            if (active)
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
                        BeginZoomRestoreTransition();
                        SetOverlayMessage(L"Restoring original FOV", RGB(135, 255, 170));
                    }
                }
                escapeWasDown = escapeDown;

                const bool recordedPress = press.window == gameWindow;
                if ((recordedPress || (f6Down && !f6WasDown)) && !escapeDown && !stopWhenRestored)
                {
                    if (zoomNeedsRelease)
                    {
                        SetOverlayMessage(L"Release Zoom key after leaving or refocusing the game", RGB(255, 220, 120));
                    }
                    else if (g_zoomRestorePending)
                    {
                        SetOverlayMessage(L"Zoom restore pending; no new zoom started", RGB(255, 120, 120));
                    }
                    else
                    {
                        ApplyZoom(gameWindow, recordedPress ? press.releasedAfterMs : std::nullopt);
                    }
                }

                if (fov::ShouldRestoreZoom(f6Down, g_zoom.active, g_zoom.restoring))
                {
                    BeginZoomRestoreTransition();
                    SetOverlayMessage(L"Restoring original FOV", RGB(135, 255, 170));
                }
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
                if (brightDown && !brightWasDown && !stopWhenRestored &&
                    !ShortcutNeedsRelease(g_zoomConfig.fullBrightKey) && ModuleShortcutsAllowed(gameWindow))
                {
                    const bool toggled = fullbright::Toggle();
                    LogFullBrightStatus(toggled ? "toggle" : "toggle-refused");
                    SetOverlayMessage(toggled ? L"Full Bright toggled" : L"Full Bright unavailable; profile refused",
                        toggled ? RGB(135, 255, 170) : RGB(255, 220, 120));
                }
                brightWasDown = brightDown;
                const bool dayDown = (GetAsyncKeyState(g_zoomConfig.alwaysDayKey) & 0x8000) != 0;
                if (dayDown && !dayWasDown && !stopWhenRestored &&
                    !ShortcutNeedsRelease(g_zoomConfig.alwaysDayKey) && ModuleShortcutsAllowed(gameWindow))
                {
                    const bool toggled = alwaysday::Toggle();
                    LogAlwaysDayStatus(toggled ? "toggle" : "toggle-refused");
                    SetOverlayMessage(toggled ? L"Always day toggled" : L"Always day unavailable; profile refused",
                        toggled ? RGB(135, 255, 170) : RGB(255, 220, 120));
                }
                dayWasDown = dayDown;
                const bool f7Down = (GetAsyncKeyState(g_zoomConfig.nametagKey) & 0x8000) != 0;
                if (f7Down && !f7WasDown && !stopWhenRestored &&
                    !ShortcutNeedsRelease(g_zoomConfig.nametagKey) && ModuleShortcutsAllowed(gameWindow))
                {
                    const bool toggled = nametag::Toggle();
                    LogNametagStatus(toggled ? "toggle" : "toggle-refused");
                    SetOverlayMessage(toggled ? L"Nametag toggled" :
                        L"Nametag is not ready; no name enabled", toggled ? RGB(135, 255, 170) : RGB(255, 220, 120));
                }
                f7WasDown = f7Down;

                const bool detachDown = (GetAsyncKeyState(g_zoomConfig.exitKey) & 0x8000) != 0;
                if (detachDown && !detachWasDown && !ShortcutNeedsRelease(g_zoomConfig.exitKey) &&
                    ModuleShortcutsAllowed(gameWindow))
                {
                    if (!g_zoom.active)
                    {
                        InterlockedExchange(&g_stopRequested, 1);
                    }
                    else
                    {
                        stopWhenRestored = true;
                        BeginZoomRestoreTransition();
                        SetOverlayMessage(L"Restoring FOV before module exit", RGB(255, 220, 120));
                    }
                }
                detachWasDown = detachDown;

            }
            else
            {
                ClearZoomWheelInput();
                const bool f6Down = IsZoomKeyDown();
                zoomNeedsRelease = f6Down;
                f6WasDown = f6Down;
                if (g_zoom.active)
                {
                    BeginZoomRestoreTransition();
                    SetOverlayMessage(L"Restoring original FOV after leaving gameplay", RGB(135, 255, 170));
                }

                brightWasDown = (GetAsyncKeyState(g_zoomConfig.fullBrightKey) & 0x8000) != 0;
                dayWasDown = (GetAsyncKeyState(g_zoomConfig.alwaysDayKey) & 0x8000) != 0;
                f7WasDown = (GetAsyncKeyState(g_zoomConfig.nametagKey) & 0x8000) != 0;
                escapeWasDown = false;
                detachWasDown = (GetAsyncKeyState(g_zoomConfig.exitKey) & 0x8000) != 0;
            }

            if (foreground && g_zoomRestorePending && g_zoom.active)
            {
                const FovRestoreResult restore = RestoreZoom();
                if (restore == FovRestoreResult::Restored)
                {
                    SetOverlayMessage(L"Original FOV restored after retry", RGB(135, 255, 170));
                    if (stopWhenRestored)
                    {
                        InterlockedExchange(&g_stopRequested, 1);
                    }
                }
                else if (restore == FovRestoreResult::ValueChanged)
                {
                    SetOverlayMessage(L"FOV changed elsewhere; value left untouched", RGB(255, 220, 120));
                    if (stopWhenRestored)
                    {
                        InterlockedExchange(&g_stopRequested, 1);
                    }
                }
            }

            AdvanceZoomTransition();

            if ((stopWhenRestored || InterlockedCompareExchange(&g_stopRequested, 0, 0)) &&
                !g_zoom.transitionActive)
            {
                stopWhenRestored = true;
                const FovRestoreResult restore = RestoreZoom();
                const bool brightRestored = fullbright::Shutdown();
                const bool dayRestored = alwaysday::Shutdown();
                const bool nametagRestored = nametag::Shutdown();
                if (restore != FovRestoreResult::Failed && nametagRestored && dayRestored && brightRestored)
                {
                    LogNametagStatus("exit-restored");
                    LogAlwaysDayStatus("exit-restored");
                    LogFullBrightStatus("exit-restored");
                    InterlockedExchange(&g_stopRequested, 1);
                }
                else
                {
                    InterlockedExchange(&g_stopRequested, 0);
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
                nametag::BindOptions(g_fovScan.result == FovScanResult::Unique ? g_fovScan.foundTarget.options : 0);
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
                loopTime - lastGameInputHookScanAt >= 2'000)
            {
                if (InstallGameInputApiHooks())
                {
                    LogZoomStatus("gameinput-api-hooked");
                }
                const unsigned int installed = InstallGameInputMessageHooks(gameWindow);
                if (installed > 0)
                {
                    LogZoomStatus("game-input-message-hooks-installed");
                }
                lastGameInputHookScanAt = loopTime;
            }
            g_menuInputReady.store(menuReady && g_nativeMouseHookStates[0].replacementVerified &&
                g_nativeMouseHookStates[1].replacementVerified && g_gameInputV2KeyStateTarget != nullptr &&
                g_zoomKeyboardHook != nullptr && !g_gameInputHooks.empty() &&
                g_gameInputHooks.front().threadId == GetWindowThreadProcessId(gameWindow, nullptr));
            g_fpsCounter.Publish(gameWindow, active && !stopWhenRestored, fpsFrameSourceReady);
            if (cameraRotationReady)
            {
                const HWND eligible = active && !stopWhenRestored && g_zoom.active &&
                    !g_zoom.restoring && !g_zoomRestorePending ? gameWindow : nullptr;
                if (InterlockedCompareExchangePointer(&g_cameraZoomWindow, nullptr, nullptr) != eligible)
                {
                    InterlockedIncrement(&g_cameraSession);
                    InterlockedExchangePointer(&g_cameraZoomWindow, eligible);
                }
            }
            UpdateZoomDiagnostics();
            WaitForWorkerInput(workerTimer, g_fovScan.result == FovScanResult::Running ||
                (g_zoom.transitionActive && !g_zoomRestorePending) ? 1 : 16);
        }

        CloseMenu();
        g_menuInputReady.store(false);
        if (g_zoomKeyboardHook != nullptr)
        {
            UnhookWindowsHookEx(g_zoomKeyboardHook);
            g_zoomKeyboardHook = nullptr;
        }
        g_fpsCounter.BeginShutdown();
        bool menuRestorePendingLogged = false;
        while (!g_menuPauseHook.Disable() || !g_menuCrosshairHook.Disable() ||
            !g_menuButtonDispatchHook.Disable() || !menupresent::Stop(g_module, moduleSize))
        {
            if (!menuRestorePendingLogged)
            {
                LogZoomStatus("client-menu-hook-restore-pending");
                FlushZoomStatusLogs();
                menuRestorePendingLogged = true;
            }
            WaitForWorkerInput(workerTimer, 16);
        }
        if (graphicsReady) LogZoomStatus("client-menu-dxgi-hooks-restored");
        for (const GameInputHook& hook : g_gameInputHooks)
        {
            while (!g_menuPointer.ReadyToUnhook(hook.threadId)) Sleep(16);
            if (hook.handle != nullptr) UnhookWindowsHookEx(hook.handle);
        }
        g_gameInputHooks.clear();
        bool fpsRestorePendingLogged = false;
        while (!RestoreMinecraftGameUpdateHook())
        {
            if (!fpsRestorePendingLogged)
            {
                LogZoomStatus("fps-update-restore-pending");
                fpsRestorePendingLogged = true;
            }
            SetOverlayMessage(L"FPS hook restore pending; module remains loaded", RGB(255, 170, 110));
            FlushZoomStatusLogs();
            MSG restoreMessage{};
            while (PeekMessageW(&restoreMessage, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&restoreMessage);
                DispatchMessageW(&restoreMessage);
            }
            Sleep(16);
        }
        const bool hadCameraRelay = g_cameraRelay != nullptr;
        bool inputRestorePendingLogged = false;
        while (!RestoreCameraRotationHook() || !RestoreNativeMouseWheelHooks())
        {
            if (!inputRestorePendingLogged)
            {
                LogZoomStatus("native-input-restore-pending");
                inputRestorePendingLogged = true;
            }
            SetOverlayMessage(L"Input hook restore pending; module remains loaded", RGB(255, 170, 110));
            FlushZoomStatusLogs();
            MSG restoreMessage{};
            while (PeekMessageW(&restoreMessage, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&restoreMessage);
                DispatchMessageW(&restoreMessage);
            }
            Sleep(16);
        }
        while (!removeMenuHooks()) WaitForWorkerInput(workerTimer, 16);
        if (hadCameraRelay) LogZoomStatus("camera-rotation-hook-restored");
        RestoreGameInputHooks();
        InterlockedExchange(&g_zoomKeyDown, 0);
        g_trackedGameWindow = nullptr;
        InterlockedExchange(&g_rawWheelInputActive, 0);
        InterlockedExchange(&g_lastLegacyWheelDelta, 0);
        InterlockedExchange64(&g_lastLegacyWheelAt, 0);
        ClearZoomWheelInput();

        FlushZoomStatusLogs();
        g_diagnosticWriter.BeginShutdown();
        while (!g_diagnosticWriter.FinishShutdown() || !g_fpsCounter.FinishShutdown())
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

        InterlockedExchange(&g_workerStarted, 0);
        g_menuPainter.Stop();
        if (!g_menuFontPath.empty()) RemoveFontResourceExW(g_menuFontPath.c_str(), FR_PRIVATE, nullptr);
        FreeLibraryAndExitThread(g_module, 0);
    }
}

extern "C" __declspec(dllexport) DWORD WINAPI StartGameMod(LPVOID)
{
    if (InterlockedCompareExchange(&g_workerStarted, 1, 0) != 0)
    {
        return 2; // Already running: do not reset the discovery or active Zoom.
    }

    InterlockedExchange(&g_stopRequested, 0);
    g_menuOpen.store(false);
    g_zoomEnabled.store(true);
    g_menuNavigation.Show(Page::Home);
    g_menuEditing = false;
    g_menuKeysPending.clear();
    g_menuKeysDown.fill(false);
    g_menuKeysCaptured.fill(false);
    g_menuFeedback.clear();
    InterlockedExchange(&g_nativeMouseCallbacks, 0);
    std::fill(std::begin(g_nativeMouseHookStates), std::end(g_nativeMouseHookStates), NativeMouseHookState{});
    g_zoom = {};
    g_zoomSensitivity = {};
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
    wchar_t path[MAX_PATH]{};
    if (GetModuleFileNameW(g_module, path, MAX_PATH) > 0)
    {
        g_statusLogPath = path;
        const size_t separator = g_statusLogPath.find_last_of(L"\\/");
        if (separator != std::wstring::npos)
        {
            g_statusLogPath.resize(separator + 1);
            g_statusLogPath += L"zoom-status-" + std::to_wstring(GetCurrentProcessId()) + L".log";
            g_nametagLogPath = g_statusLogPath.substr(0, separator + 1) +
                L"nametag-status-" + std::to_wstring(GetCurrentProcessId()) + L".log";
            g_alwaysDayLogPath = g_statusLogPath.substr(0, separator + 1) +
                L"always-day-status-" + std::to_wstring(GetCurrentProcessId()) + L".log";
            g_fullBrightLogPath = g_statusLogPath.substr(0, separator + 1) +
                L"full-bright-status-" + std::to_wstring(GetCurrentProcessId()) + L".log";
        }
        else g_statusLogPath.clear();
    }
    g_fovScan.startedAt = GetTickCount64();
    if (!LoadZoomConfig())
    {
        g_zoomConfig = {};
        LogZoomStatus("zoom-config-invalid-using-defaults");
    }
    else
    {
        LogZoomStatus("zoom-config-loaded");
    }
    if (!InitializeFovBuild())
    {
        InterlockedExchange(&g_zoomReadiness, 3);
        LogZoomStatus("unsupported-build");
        SetOverlayMessage(L"Unsupported Minecraft build; Zoom will not change memory", RGB(255, 170, 110));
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
        StartFovScan();
    }
    const HANDLE worker = CreateThread(nullptr, 0, OverlayWorker, nullptr, 0, nullptr);
    if (worker == nullptr)
    {
        InterlockedExchange(&g_workerStarted, 0);
        return 0;
    }

    CloseHandle(worker);
    return 1;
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
