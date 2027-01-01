// Executes the real discovery/verification/restore code in this test process.
// No Minecraft process is opened and StartGameMod is never called.
#include "../GameMod/GameMod.cpp"
#include "../GameMod/CameraRotationSmoothing.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace
{
    void Check(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void TestCameraRotationSmoothing()
    {
        const auto relay = zoom::camera::Relay(0x0123456789ABCDEF);
        const std::array<unsigned char, 15> expected{
            0x41, 0x89, 0xF8, 0x48, 0xB8, 0xEF, 0xCD, 0xAB, 0x89, 0x67, 0x45, 0x23, 0x01, 0xFF, 0xE0
        };
        Check(relay == expected, "camera relay forwards EBX as the third argument and preserves the return address");
        Check(!zoom::camera::Matches(0) && !zoom::camera::Matches(UINTPTR_MAX),
            "invalid camera profile addresses are refused");
        for (const int fps : {60, 120, 144, 240})
        {
            zoom::CameraRotationSmoothing filter;
            zoom::TurnDelta total{};
            for (int frame = 0; frame < 3 * fps; ++frame)
            {
                const bool moving = frame < fps;
                const double dt = (frame % 2 ? 1.5 : 0.5) / fps;
                const auto out = filter.Update(moving ? zoom::TurnDelta{0.001, -0.002} :
                    zoom::TurnDelta{}, dt, 10);
                Check(out.pitch == -2 * out.yaw, "diagonal direction survives filtering");
                total.yaw += out.yaw;
                total.pitch += out.pitch;
            }
            Check(std::abs(total.yaw - 0.001 * fps) < 1e-12 &&
                std::abs(total.pitch + 0.002 * fps) < 1e-12, "irregular updates conserve the turn");
        }

        zoom::CameraRotationSmoothing filter;
        Check(filter.Update({1, 0}, 0, 5).yaw == 0, "zero elapsed time defers input");
        Check(filter.Update({}, 0.01, 5).yaw > 0, "deferred input survives a zero interval");
        filter.Reset();
        Check(filter.Update({}, 0.01, 5).yaw == 0, "release discards remaining rotation");
        filter.Update({2, 3}, 0, 5);
        const auto delayed = filter.Update({1, -1}, 0.30, 10);
        const auto tail = filter.Update({}, 2, 10);
        Check(std::abs(delayed.yaw + tail.yaw - 3) < 1e-12 &&
            std::abs(delayed.pitch + tail.pitch - 2) < 1e-12,
            "a slow frame during continuous Zoom preserves accumulated movement on both axes");
        filter.Update({2, 3}, 0, 5);
        filter.Reset();
        const auto resumed = filter.Update({1, -1}, 2, 5);
        Check(resumed.yaw == 1 && resumed.pitch == -1, "an explicit interruption discards pending rotation");
    }

    void TestCameraTurnFilterLifecycle()
    {
        CameraTurnFilter filter;
        int firstPlayer = 0, secondPlayer = 0;
        const zoom::TurnDelta input{2, -3};
        const auto first = filter.Update(&firstPlayer, 1, input, 5000, 10);
        Check(first.yaw > 0 && first.yaw < input.yaw && first.pitch < 0 && first.pitch > input.pitch,
            "the first eligible update smooths both axes");
        const auto next = filter.Update(&firstPlayer, 1, {}, 5010, 10);
        const double fraction = -std::expm1(-0.010 / 0.040);
        Check(std::abs(next.yaw - (input.yaw - first.yaw) * fraction) < 1e-12 &&
            std::abs(next.pitch - (input.pitch - first.pitch) * fraction) < 1e-12,
            "the next callback uses its measured interval and drains the first delta");
        const auto newSession = filter.Update(&firstPlayer, 2, input, 6000, 10);
        const auto newPlayer = filter.Update(&secondPlayer, 2, input, 7000, 10);
        filter.Reset();
        const auto resumed = filter.Update(&secondPlayer, 2, input, 8000, 10);
        for (const auto& output : {newSession, newPlayer, resumed})
            Check(output.yaw == first.yaw && output.pitch == first.pitch,
                "a new session, player, or eligible stream starts without old pending rotation");
    }

    void TestCameraHookRollback()
    {
        auto* site = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE,
            PAGE_READWRITE));
        Check(site != nullptr, "allocate synthetic camera call site");
        const HMODULE previousModule = g_module;
        struct Cleanup
        {
            unsigned char* site;
            HMODULE module;
            ~Cleanup()
            {
                if (g_cameraRelay) VirtualFree(g_cameraRelay, 0, MEM_RELEASE);
                VirtualFree(site, 0, MEM_RELEASE);
                g_cameraRelay = nullptr;
                g_cameraPatch = {};
                g_cameraCallbacks = 0;
                g_module = module;
            }
        } cleanup{site, previousModule};

        g_module = GetModuleHandleW(nullptr);
        g_cameraRelay = nametag::AllocateNear(reinterpret_cast<uintptr_t>(site));
        Check(g_cameraRelay != nullptr, "allocate synthetic camera relay");
        std::memcpy(site, zoom::camera::kCall, sizeof(zoom::camera::kCall));
        DWORD previousProtection = 0;
        Check(VirtualProtect(site, 4096, PAGE_EXECUTE_READ, &previousProtection) != FALSE,
            "protect the original call site");
        Check(nametag::Jump(g_cameraPatch, reinterpret_cast<uintptr_t>(site), zoom::camera::kCall,
            sizeof(zoom::camera::kCall), reinterpret_cast<uintptr_t>(g_cameraRelay)), "prepare synthetic camera patch");
        g_cameraPatch.replacement[0] = 0xE8;
        Check(nametag::WritePatch(g_cameraPatch, true), "write the synthetic camera patch");
        Check(VirtualProtect(site, 4096, PAGE_EXECUTE_READWRITE, &previousProtection) != FALSE,
            "simulate a failed protection restore after writing the call");
        g_cameraPatch.protectionPending = true;
        g_cameraPatch.cachePending = true;
        InterlockedExchange(&g_cameraCallbacks, 1);
        Check(!RestoreCameraRotationHook() && g_cameraRelay && !g_cameraPatch.installed &&
            nametag::Matches(reinterpret_cast<uintptr_t>(site), zoom::camera::kCall, sizeof(zoom::camera::kCall)),
            "rollback restores the original call while keeping the relay for an active callback");
        MEMORY_BASIC_INFORMATION page{};
        Check(VirtualQuery(site, &page, sizeof(page)) && page.Protect == PAGE_EXECUTE_READ &&
            !g_cameraPatch.protectionPending && !g_cameraPatch.cachePending,
            "rollback restores page protection and flushes the call site");
        InterlockedExchange(&g_cameraCallbacks, 0);
        Check(RestoreCameraRotationHook() && !g_cameraRelay, "rollback retry releases the idle relay");
    }

    struct TemporaryToolkitConfig
    {
        wchar_t path[MAX_PATH]{};

        TemporaryToolkitConfig()
        {
            wchar_t directory[MAX_PATH]{};
            const DWORD length = GetTempPathW(static_cast<DWORD>(std::size(directory)), directory);
            Check(length != 0 && length < std::size(directory) &&
                GetTempFileNameW(directory, L"blt", 0, path) != 0, "temporary config path");
        }

        ~TemporaryToolkitConfig()
        {
            WritePrivateProfileStringW(nullptr, nullptr, nullptr, path);
            DeleteFileW(path);
        }

        void Set(const wchar_t* section, const wchar_t* key, const wchar_t* value)
        {
            Check(WritePrivateProfileStringW(section, key, value, path) != FALSE, "write temporary config");
        }

        std::wstring Path() const { return path; }
    };

    void TestMenuIniEdit()
    {
        TemporaryToolkitConfig config;
        const std::string original = "\xEF\xBB\xBF[Zoom]\r\nFirstPersonFov = 19 \r\n"
            "; caf\xC3\xA9\r\n[Other]\r\nfirst=one\r\n";
        { std::ofstream file(config.Path(), std::ios::binary); file << original; }
        Check(toolkitini::SaveValue(config.Path(), L"Zoom", L"FirstPersonFov", L"26"), "edit UTF-8 menu setting");
        Check(toolkitini::SaveValue(config.Path(), L"Zoom", L"ThirdPersonFov", L"29"), "insert missing setting");
        Check(toolkitini::SaveValue(config.Path(), L"Shortcuts", L"Zoom", L"Z"), "insert missing section");
        auto expected = original;
        expected.replace(expected.find("19"), 2, "26");
        expected.insert(expected.find("[Other]"), "ThirdPersonFov=29\r\n");
        expected += "[Shortcuts]\r\nZoom=Z\r\n";
        std::ifstream file(config.Path(), std::ios::binary);
        Check(std::string(std::istreambuf_iterator<char>(file), {}) == expected, "menu edit preserves unrelated UTF-8 bytes");
        file.close();
        Check(toolkitini::SaveValue(config.Path(), L"ClientMenu", L"Favorites", L"Zoom") &&
            toolkitini::SaveValue(config.Path(), L"ClientMenu", L"Favorites", L"") && !LoadFavorites(config.Path()),
            "removing the last favorite survives UTF-8 BOM persistence");
    }

    void TestMenuHookRecovery()
    {
        const auto previousConfig = std::exchange(g_zoomConfig, ZoomConfig{});
        auto& monitor = g_menuHookMonitor;
        monitor = {};
        KBDLLHOOKSTRUCT openKey{};
        openKey.vkCode = '2';
        Check(!CaptureMenuKey(openKey, true, false) && g_menuKeysPending.empty(),
            "unavailable frame or input integration leaves the opening shortcut to the game");
        Check(!monitor.Poll('2', true, 10) && g_menuKeysDown['2'],
            "a key held across a blocked screen still needs release");
        Check(!monitor.Poll('2', false, 20) && !g_menuKeysDown['2'],
            "an unobserved background release clears on return to gameplay");
        Check(monitor.Poll('2', true, 30) && !monitor.Poll('2', true, 40),
            "an unobserved press signals keyboard hook loss once");
        Check(!CaptureMenuKey(openKey, true, false) && g_menuKeysPending.empty(),
            "hook recovery neither replays a missed press nor accepts auto-repeat");
        Check(!CaptureMenuKey(openKey, false, true) && !g_menuKeysDown['2'],
            "a passed-through press retains its native release");
        monitor.Poll('2', false, 50);

        g_menuKeysCaptured['2'] = g_menuKeysDown['2'] = true;
        monitor.observed = true;
        Check(!monitor.Poll('2', false, 60) && monitor.Poll('2', true, 70) &&
            !monitor.Poll('2', true, 80), "lost hook between captured down and up recovers once per press");
        // The lost hook also captured menu controls and observed passed-through
        // keys before disappearing. Only 2 and Tab are visible as held.
        g_menuKeysCaptured[VK_SPACE] = g_menuKeysDown[VK_SPACE] = true;
        g_menuKeysCaptured[VK_RETURN] = g_menuKeysDown[VK_RETURN] = true;
        g_menuKeysDown[VK_TAB] = g_menuKeysDown['J'] = true;
        ResetMenuInputAfterHookInstall([](int key) -> SHORT {
            return key == '2' || key == VK_TAB ? SHRT_MIN : 0;
        });
        KBDLLHOOKSTRUCT space{};
        space.vkCode = VK_SPACE;
        Check(!CaptureMenuKey(space, true, false) && !CaptureMenuKey(space, false, true) &&
            !g_menuKeysDown[VK_SPACE] && g_menuKeysPending.empty(),
            "after losing a captured Space release, fresh Space down and up reach a blocked screen");
        for (const int held : {VK_RETURN, VK_TAB})
        {
            Check(ObserveMenuKey(held, true) == MenuKeyEvent::Pass &&
                ObserveMenuKey(held, false) == MenuKeyEvent::Pass &&
                ObserveMenuKey(held, true) == MenuKeyEvent::FreshPress,
                "held native and suppressed menu keys require release before another action");
            ObserveMenuKey(held, false);
        }
        Check(!g_menuKeysDown['J'], "recovery clears stale passed-through keys");
        Check(!CaptureMenuKey(openKey, true, false) && g_menuKeysPending.empty() &&
            !CaptureMenuKey(openKey, false, true), "stale capture leaves native repeat and release untouched");
        Check(ObserveMenuKey('2', true) == MenuKeyEvent::FreshPress,
            "a fresh press can enter normal menu eligibility checks after recovery");
        g_menuKeysCaptured['2'] = true;
        Check(!monitor.Poll('2', false, 90) && ObserveMenuKey('2', true) == MenuKeyEvent::Consume &&
            !monitor.Poll('2', true, 100), "observed repeat never requests hook repair");
        Check(!monitor.Poll('2', false, 110) && g_menuKeysDown['2'] &&
            ObserveMenuKey('2', false) == MenuKeyEvent::Consume && !g_menuKeysDown['2'],
            "an intercepted press requires a real key-up even when async state reports released");

        g_zoom.active = true;
        g_zoom.originalValue = 70;
        g_zoom.displayedValue = 25;
        g_zoomKeyDown = 1;
        QueueZoomWheel(WHEEL_DELTA);
        openKey.flags = LLKHF_ALTDOWN;
        Check(!CaptureMenuKey(openKey, true, false), "Alt plus menu key is forwarded during Zoom");
        Check(!monitor.Poll('2', false, 120) && !monitor.Poll('2', false, 130) &&
            g_menuKeysDown['2'] && !monitor.Poll('2', true, 140),
            "delayed publication of a forwarded press never requests hook repair");
        Check(!g_zoom.restoring && g_zoomKeyDown && TakeZoomWheelInput().steps == 1 &&
            !ShortcutNeedsRelease(g_zoomConfig.zoomKey), "forwarded shortcut preserves held Zoom and wheel input");
        Check(!CaptureMenuKey(openKey, false, true) && !monitor.Poll('2', true, 145) &&
            !monitor.Poll('2', true, 148) && ObserveMenuKey('2', true) == MenuKeyEvent::FreshPress,
            "stale held samples after forwarded release cannot turn the next fresh press into a repeat");
        Check(!monitor.Poll('2', true, 149) && !CaptureMenuKey(openKey, false, true) &&
            !monitor.Poll('2', false, 150) && !g_menuKeysDown['2'],
            "immediately published down and release leave the shortcut available");
        Check(!CaptureMenuKey(openKey, true, false) && !monitor.Poll('2', false, 160) &&
            !monitor.Poll('2', false, 500) && !g_menuKeysDown['2'] && monitor.Poll('2', true, 510),
            "missing publication and release cannot mask a later lost hook indefinitely");
        monitor.Poll('2', false, 520);
        monitor = {};
        QueueZoomWheel(WHEEL_DELTA);
        g_asyncKey.entry.target = &g_zoom;
        g_originalGetAsyncKeyState = [](int) -> SHORT { return 0; };
        RecoverZoomInput();
        Check(g_zoom.restoring && g_zoom.transitionTargetValue == 70 && !TakeZoomWheelInput().steps &&
            ShortcutNeedsRelease(g_zoomConfig.zoomKey), "hook loss restores Zoom and requires release");
        g_zoomKeyDown = 0;
        ObserveShortcut(g_zoomConfig.zoomKey, false, false);
        g_zoom = {};
        g_originalGetAsyncKeyState = [](int key) -> SHORT { return key == g_zoomConfig.zoomKey ? SHRT_MIN : 0; };
        RecoverZoomInput();
        Check(g_zoomKeyDown && ShortcutNeedsRelease(g_zoomConfig.zoomKey) && !g_zoom.active,
            "a newly held Zoom key during recovery is latched from native state without activation");
        g_asyncKey.entry.target = nullptr;
        g_originalGetAsyncKeyState = nullptr;
        g_zoomKeyDown = 0;
        ObserveShortcut(g_zoomConfig.zoomKey, false, false);
        g_zoomConfig = previousConfig;
    }

    void TestSneak()
    {
        const auto previous = g_zoomConfig;
        g_zoomConfig = {};
        g_sneakEnabled = false;
        ResetSneak();
        constexpr auto normal = "ctrl_togglecrouch_mouse:0\nkeyboard_type_0_key.sneak:17\r\nkeyboard_type_1_key.sneak:16\n";
        Check(sneak::KeyboardBinding(std::string(normal) + "ctrl_fullkeyboardgameplay:0\nctrl_type_0_key.sneak:3").key == VK_CONTROL &&
            sneak::KeyboardBinding(std::string(normal) + "ctrl_fullkeyboardgameplay:1").key == VK_SHIFT,
            "the selected keyboard layout supplies the native virtual key");
        const std::string layout = "ctrl_fullkeyboardgameplay:0\nkeyboard_type_0_key.sneak:72\n";
        Check(sneak::KeyboardBinding(layout + "ctrl_togglecrouch_mouse:0\nkeyboard_type_1_key.sneak:\nkeyboard_type_1_key.sneak:16").key == 'H',
            "a stale inactive layout cannot disable the valid active binding");
        Check(sneak::KeyboardBinding(layout + "ctrl_togglecrouch_mouse:1").problem == sneak::Problem::ToggleCrouch &&
            !sneak::KeyboardBinding(layout).key && !sneak::KeyboardBinding(layout + "ctrl_togglecrouch_mouse:2").key,
            "only a verified keyboard hold can be released with key-up");
        for (const auto invalid : {"", "0", "-99", "17,16", "17x", "999", "18", "17\nkeyboard_type_0_key.sneak:16"})
            Check(!sneak::KeyboardBinding(std::string("ctrl_togglecrouch_mouse:0\nctrl_fullkeyboardgameplay:0\nkeyboard_type_0_key.sneak:") + invalid).key,
                "invalid or ambiguous native bindings cannot arm a keyboard latch");
        Check(!sneak::KeyboardBinding(normal).key && !SneakBindingAvailable(0, g_zoomConfig) &&
            !SneakBindingAvailable(g_zoomConfig.menuKey, g_zoomConfig) && !SneakBindingAvailable('V', g_zoomConfig),
            "no guessing the layout or taking a shortcut");
        TemporaryToolkitConfig temp;
        const std::filesystem::path users = temp.Path() + L"-profiles";
        Check(std::filesystem::create_directory(users), "create synthetic Bedrock profile root");
        const auto profile = [&](const wchar_t* name, int vk)
        {
            const auto directory = users / name / L"games/com.mojang/minecraftpe";
            std::filesystem::create_directories(directory);
            std::ofstream(directory / "options.txt") << "ctrl_togglecrouch_mouse:0\nctrl_fullkeyboardgameplay:0\nkeyboard_type_0_key.sneak:" << vk;
        };
        profile(L"Shared", VK_SHIFT);
        profile(L"first", VK_CONTROL);
        Check(sneak::LoadBinding(users.wstring()).key == VK_CONTROL, "only player profiles supply the binding");
        profile(L"second", VK_SHIFT);
        Check(sneak::LoadBinding(users.wstring()).problem == sneak::Problem::Profiles, "conflicting profiles cannot select an arbitrary key");
        const auto options = [&](const wchar_t* name) {
            return users / name / L"games/com.mojang/minecraftpe/options.txt";
        };
        const auto oldOptions = g_sneakOptions.exchange(0);
        Check(CurrentSneakBinding().problem == sneak::Problem::Profiles,
            "an unknown active account cannot select even a sole inactive profile");
        g_sneakOptions.store(oldOptions);
        auto activePath = options(L"second").generic_u8string();
        std::vector<unsigned char> owner(0x1A90);
        const auto address = reinterpret_cast<uintptr_t>(owner.data());
        const uintptr_t field[] = {reinterpret_cast<uintptr_t>(activePath.data()), 0, activePath.size(), activePath.capacity()};
        std::memcpy(owner.data() + 0x1A70, field, sizeof(field));
        const auto live = sneak::ReadOptionsPath(address, ReadPrivateMemory);
        Check(!live.empty() && sneak::LoadBinding(users.wstring(), live).key == VK_SHIFT &&
            sneak::LoadBinding(users.wstring(), options(L"first").wstring()).key == VK_CONTROL,
            "a known active profile wins over another valid layout");
        profile(L"second", 'H');
        Check(sneak::LoadBinding(users.wstring(), live).key == 'H' &&
            !sneak::LoadBinding(users.wstring(), options(L"Shared").wstring()).key &&
            !sneak::LoadBinding(users.wstring(), options(L"unknown").wstring()).key &&
            !sneak::LoadBinding(users.wstring(), options(L"first/../second").wstring()).key,
            "refresh the selected binding without accepting foreign or ambiguous paths");
        activePath[0] = 0;
        Check(sneak::ReadOptionsPath(address, ReadPrivateMemory).empty() &&
            sneak::ReadOptionsPath(UINTPTR_MAX, ReadPrivateMemory).empty(),
            "a corrupt or inaccessible Options path cannot identify a user");
        profile(L"second", VK_CONTROL);
        Check(sneak::LoadBinding(users.wstring()).key == VK_CONTROL, "matching profiles have one unambiguous binding");
        std::filesystem::remove_all(users);

        const auto oldBinding = g_sneakBinding.exchange({0, sneak::Problem::Missing});
        Check(MenuView().values[MenuSneak] == L"Options missing", "explain missing Bedrock options");
        g_menuDirty = false;
        PollSneakBinding([] { return sneak::Binding{VK_CONTROL, sneak::Problem::None}; });
        ApplyPendingSettings();
        Check(g_menuDirty && MenuView().values[MenuSneak].empty(), "a binding refresh clears the stale menu warning");
        MSG message{nullptr, WM_KEYDOWN, VK_SHIFT, SneakInput::KeyBits(VK_SHIFT, true)};
        Check(!FilterSneakMessage(message), "disabled sneak leaves the keyboard alone");
        ActivateMenuControl(MenuSneak);
        Check(MenuView().enabled[MenuSneak], "Home enables Toggle Sneak for this session");
        SneakInput input;
        const auto key = [&](WPARAM trigger, WPARAM vk, bool down, bool shift = false, bool repeat = false)
        {
            message = {nullptr, down ? UINT(WM_KEYDOWN) : UINT(WM_KEYUP), vk, repeat ? 1L << 30 : 0L};
            input.Filter(message, trigger, shift);
            return message.message;
        };
        for (const int native : {VK_SHIFT, VK_CONTROL, int('H')})
        {
            input.native = native;
            Check(key(native, native, true, true) == WM_KEYDOWN && input.latched &&
                key(native, native, true, true, true) == WM_NULL && input.latched &&
                key(native, native, false) == WM_NULL && input.latched &&
                key(native, native, true, true) == WM_KEYUP && !input.latched &&
                key(native, native, false) == WM_NULL, "native toggle owns down, repeat, release and unlatch");
        }
        input.native = VK_CONTROL;
        Check(key('V', VK_CONTROL, true) == WM_KEYDOWN && key('V', VK_CONTROL, false) == WM_KEYUP && !input.latched,
            "native Ctrl stays a regular hold");
        Check(key('V', 'V', true) == WM_KEYDOWN && message.wParam == VK_CONTROL &&
            key('V', 'V', false) == WM_NULL && key('V', VK_SHIFT, true) == WM_KEYDOWN &&
            key('V', VK_CONTROL, true, true) == WM_NULL && key('V', 'V', true, true) == WM_NULL &&
            !input.latched && key('V', 'V', false, true) == WM_NULL && key('V', VK_CONTROL, false) == WM_KEYUP,
            "Custom emits Ctrl and preserves a physical Ctrl hold after unlatching without touching Shift");
        Check(key('V', 'V', true) == WM_KEYDOWN && message.wParam == VK_CONTROL &&
            key('V', 'V', true, false, true) == WM_NULL && input.latched &&
            key('V', 'V', true) == WM_KEYUP && message.wParam == VK_CONTROL &&
            key('V', 'V', false) == WM_NULL && !input.latched,
            "a fresh press after a lost Custom release still stands up, while autorepeat stays suppressed");
        input.native = VK_SHIFT;
        Check(key('V', 'V', true, false, true) == WM_KEYDOWN && !input.latched &&
            key('V', 'V', false) == WM_KEYUP, "a held key from outside gameplay cannot latch");

        message = {nullptr, WM_SYSKEYDOWN, 'J'};
        Check(!input.Filter(message, 'J', false) && !input.latched, "Alt shortcuts pass unchanged");
        Check(key('J', 'J', true) == WM_KEYDOWN, "press a custom key before Alt");
        message = {nullptr, WM_SYSKEYUP, 'J'};
        Check(input.Filter(message, 'J', false) && !input.held && input.latched &&
            key('J', 'J', true) == WM_KEYUP && key('J', 'J', false) == WM_NULL,
            "Alt during a press cannot strand the repeat guard or swallow the next toggle");

        constexpr LPARAM alt = 1u << 29, repeat = 1u << 30;
        message = {nullptr, WM_SYSKEYDOWN, VK_F10, alt};
        Check(!input.Filter(message, VK_F10, false) && !input.latched && !input.held,
            "Alt+F10 passes through even when F10 is bound");
        for (const bool on : {true, false})
        {
            message = {nullptr, WM_SYSKEYDOWN, VK_F10};
            Check(input.Filter(message, VK_F10, false) && input.latched == on &&
                message.message == UINT(on ? WM_KEYDOWN : WM_KEYUP) && message.wParam == VK_SHIFT,
                "plain F10 toggles sneak in both directions");
            message = {nullptr, WM_SYSKEYDOWN, VK_F10, repeat};
            Check(input.Filter(message, VK_F10, false) && message.message == WM_NULL && input.latched == on,
                "F10 autorepeat cannot toggle");
            message = {nullptr, WM_SYSKEYUP, VK_F10};
            Check(input.Filter(message, VK_F10, false) && !input.held && input.latched == on,
                "F10 release retires its capture");
        }

        TemporaryToolkitConfig config;
        auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        g_menuNavigation.Show(Page::Sneak);
        config.Set(L"ToggleSneak", L"Custom", L"obsolete");
        Check(Controls(Page::Sneak) == std::vector<Control>{Avatar, UseCustomKey, SneakKey, ResetSettings} &&
            MenuView().enabled[UseCustomKey], "Use Custom Key precedes its selector and is independent of the session switch");
        ActivateMenuControl(SneakKey);
        for (int conflict : {VK_SHIFT, int('T'), int('2'), VK_F6, VK_F7, VK_F8, VK_F10})
        {
            EditMenuValue(SneakKey, conflict);
            Check(g_menuEditing && g_zoomConfig.sneakKey == 'V', "reject reserved and unsupported sneak keys");
        }
        EditMenuValue(SneakKey, VK_NEXT);
        ZoomConfig saved;
        const auto view = MenuView();
        Check(ReadZoomConfig(config.Path(), saved) && saved.sneakKey == VK_NEXT &&
            !g_menuEditing && view.enabled[UseCustomKey] && view.values[SneakKey] == L"PAGEDOWN",
            "the supported key persists without changing the session switch");
        Check(key(VK_NEXT, VK_SHIFT, true) == WM_KEYDOWN && !input.latched &&
            key(VK_NEXT, VK_NEXT, true, true) == WM_NULL && input.latched &&
            key(VK_NEXT, VK_NEXT, false, true) == WM_NULL && key(VK_NEXT, VK_SHIFT, false) == WM_NULL,
            "Custom preserves a physical Shift hold after release");
        Check(key(VK_NEXT, VK_SHIFT, true, true) == WM_NULL && key(VK_NEXT, VK_NEXT, true, true) == WM_NULL &&
            !input.latched && key(VK_NEXT, VK_NEXT, false, true) == WM_NULL &&
            key(VK_NEXT, VK_SHIFT, false) == WM_KEYUP, "unlatching Custom preserves physical Shift");
        Check(key(VK_NEXT, VK_NEXT, true) == WM_KEYDOWN && message.wParam == VK_SHIFT &&
            key(VK_NEXT, VK_NEXT, false) == WM_NULL && key(VK_NEXT, 'W', true) == WM_KEYDOWN &&
            message.wParam == 'W' && key(VK_NEXT, VK_NEXT, true) == WM_KEYUP && message.wParam == VK_SHIFT,
            "Custom translates only its own binding");
        const auto game = CreateWindowExW(0, L"STATIC", nullptr, WS_POPUP, 0, 0, 50, 50,
            nullptr, nullptr, nullptr, nullptr);
        Check(game != nullptr, "create a local keyboard message target");
        const auto worker = InterlockedExchange(&g_workerState, WorkerActive);
        const auto hooks = std::exchange(g_gameInputHooks, std::vector<GameInputHook>{{GetCurrentThreadId(), nullptr}});
        UpdateSneak(game);
        PollSneakBinding([] { return sneak::Binding{VK_SHIFT, sneak::Problem::None}; });
        UpdateSneak(game);
        Check(g_sneakArmed && g_sneak.trigger == VK_NEXT && g_sneak.input.native == VK_SHIFT, "fresh settings arm the custom trigger");
        PollSneakBinding([&]
        {
            UpdateSneak(nullptr);
            UpdateSneak(game);
            return sneak::Binding{VK_SHIFT, sneak::Problem::None}; // A read already in flight when settings were saved.
        });
        UpdateSneak(game);
        message = {game, WM_KEYDOWN, VK_SHIFT};
        Check(!g_sneakArmed && !FilterSneakMessage(message) && message.message == WM_KEYDOWN,
            "after gameplay resumes the cached key and any stale read pass through");
        PollSneakBinding([] { return sneak::Binding{VK_CONTROL, sneak::Problem::None}; });
        UpdateSneak(game);
        message = {game, WM_KEYDOWN, VK_NEXT, 0, g_sneak.began};
        Check(g_sneakArmed && g_sneak.trigger == VK_NEXT && g_sneak.Filter(message, false) &&
            message.wParam == VK_CONTROL && message.message == WM_KEYDOWN && g_sneak.input.latched,
            "the first eligible press after a refresh toggles the new Ctrl binding");
        UpdateSneak(nullptr);
        Check(PeekMessageW(&message, game, WM_KEYUP, WM_KEYUP, PM_REMOVE) && message.wParam == VK_CONTROL,
            "suspension releases the freshly selected binding");
        const auto rearm = [&](int native = VK_CONTROL)
        {
            UpdateSneak(game);
            PollSneakBinding([=] { return sneak::Binding{native, sneak::Problem::None}; });
            UpdateSneak(game);
            Check(g_sneakArmed && g_sneak.input.native == WPARAM(native), "rearm the verified native binding");
        };
        const auto deliver = [&](UINT kind, WPARAM vk, bool physicalDown, LPARAM bits = 0)
        {
            message = {game, kind, vk, bits, g_sneak.began};
            g_sneak.Filter(message, physicalDown);
            if (message.message != WM_NULL) Check(message.wParam == g_sneak.input.native, "deliver only the native binding");
            return message.message;
        };
        constexpr WPARAM custom = VK_NEXT;
        g_zoomConfig.useCustomKey = false;
        for (const int native : {VK_SHIFT, VK_CONTROL, int('H')})
        {
            rearm(native);
            Check(g_sneak.trigger == WPARAM(native) &&
                deliver(WM_KEYDOWN, native, true) == WM_KEYDOWN && deliver(WM_KEYUP, native, false) == WM_NULL &&
                deliver(WM_KEYDOWN, native, true) == WM_KEYUP && deliver(WM_KEYUP, native, false) == WM_NULL,
                "disabling Use Custom Key makes the active profile binding the toggle");
            UpdateSneak(nullptr);
        }
        g_zoomConfig.useCustomKey = true;
        rearm();
        Check(deliver(WM_KEYDOWN, custom, false) == WM_KEYDOWN && deliver(WM_KEYUP, custom, false) == WM_NULL &&
            deliver(WM_KEYDOWN, VK_CONTROL, true) == WM_NULL, "merge a held Ctrl with an active Custom latch");
        UpdateSneak(nullptr);
        Check(PeekMessageW(&message, game, WM_KEYUP, WM_KEYUP, PM_REMOVE) && message.wParam == VK_CONTROL,
            "opening the menu releases the combined game hold");
        rearm();
        Check(deliver(WM_KEYDOWN, custom, true) == WM_KEYDOWN && deliver(WM_KEYUP, custom, true) == WM_NULL &&
            deliver(WM_KEYUP, VK_CONTROL, false) == WM_NULL && g_sneak.input.latched &&
            deliver(WM_KEYDOWN, custom, false) == WM_KEYUP && deliver(WM_KEYUP, custom, false) == WM_NULL,
            "a stale physical Ctrl hold cannot hide the first Custom down after the menu closes");
        UpdateSneak(nullptr);
        UpdateSneak(game);
        message = {game, WM_KEYDOWN, VK_CONTROL};
        Check(!FilterSneakMessage(message) && message.message == WM_KEYDOWN,
            "a fresh native hold passes through while the binding is pending");
        rearm();
        Check(deliver(WM_KEYDOWN, custom, true) == WM_NULL && deliver(WM_KEYUP, custom, true) == WM_NULL &&
            deliver(WM_KEYDOWN, custom, true) == WM_NULL && deliver(WM_KEYUP, custom, true) == WM_NULL &&
            deliver(WM_KEYUP, VK_CONTROL, false) == WM_KEYUP,
            "an ordinary physical hold already delivered during refresh remains independent");
        UpdateSneak(nullptr);
        for (const int native : {VK_CONTROL, int('H')})
        {
            rearm(native);
            Check(deliver(WM_KEYDOWN, custom, false) == WM_KEYDOWN &&
                deliver(WM_KEYUP, custom, false) == WM_NULL && g_sneak.input.latched,
                "a custom press holds the active native binding");
            PollSneakBinding([] { return sneak::Binding{VK_SHIFT, sneak::Problem::None}; });
            Check(!g_sneakArmed && PeekMessageW(&message, game, WM_KEYUP, WM_KEYUP, PM_REMOVE) &&
                message.wParam == WPARAM(native), "a native rebind immediately releases the original key");
            rearm(native);
            Check(deliver(WM_KEYDOWN, native, true) == WM_KEYDOWN &&
                deliver(WM_KEYDOWN, custom, true) == WM_NULL && deliver(WM_KEYUP, custom, true) == WM_NULL &&
                deliver(WM_KEYDOWN, custom, true) == WM_NULL && deliver(WM_KEYUP, custom, true) == WM_NULL &&
                deliver(WM_KEYUP, native, false) == WM_KEYUP,
                "a fresh native down reaches the game and survives independent Custom toggles");
            UpdateSneak(nullptr);
        }
        g_gameInputHooks = hooks;
        InterlockedExchange(&g_workerState, worker);
        config.Set(L"Shortcuts", L"SafeDetach", L"F9");
        config.Set(L"Shortcuts", L"ToggleSneak", L"F10");
        Check(ReadZoomConfig(config.Path(), saved) && saved.sneakKey == VK_F10 && saved.exitKey == VK_F9,
            "F10 is available after moving Safe Detach");

        for (const int next : {int('B'), int('K')})
        for (const bool shiftFirst : {true, false})
        {
            SneakSession session{game, GetCurrentThreadId(), 'J', 0, {false, false, false, VK_SHIFT}};
            const auto send = [&](UINT kind, WPARAM vk, bool shift)
            {
                message = {game, kind, vk, 0, session.began};
                return session.Filter(message, shift);
            };
            if (shiftFirst) Check(!send(WM_KEYDOWN, VK_SHIFT, true), "native Shift starts normally");
            Check(send(WM_KEYDOWN, 'J', shiftFirst) && send(WM_KEYUP, 'J', shiftFirst), "latch Custom");
            if (!shiftFirst) Check(send(WM_KEYDOWN, VK_SHIFT, true), "merge Shift into Custom");
            Check(session.Rebind(next, true) && session.trigger == WPARAM(next) &&
                !session.input.latched && !session.input.held && session.input.physicalHold &&
                !PeekMessageW(&message, game, WM_KEYUP, WM_KEYUP, PM_REMOVE),
                "changing the custom binding clears only the latch while Shift is held");
            message = {game, WM_KEYDOWN, WPARAM(next), 0, session.began - 1};
            Check(!session.Filter(message, true) && !session.input.latched, "rebind rejects stale key presses");
            message = {game, WM_KEYUP, VK_SHIFT, 0, session.began - DWORD(shiftFirst)};
            Check(!session.Filter(message, false) && !session.input.physicalHold &&
                send(WM_KEYDOWN, next, false) && message.message == WM_KEYDOWN && session.input.latched,
                "the physical release reaches the game and the next press uses the new binding");
            Check(session.Rebind('B', true) && PeekMessageW(&message, game, WM_KEYUP, WM_KEYUP, PM_REMOVE),
                "rebinding a latch without physical Shift queues its release");
        }
        SneakSession control{game, GetCurrentThreadId(), 'V', 0, {false, true, false, VK_CONTROL}};
        Check(control.Release() && PeekMessageW(&message, game, WM_KEYUP, WM_KEYUP, PM_REMOVE) &&
            message.wParam == VK_CONTROL && message.lParam == (0xc0000001u | (0x1d << 16)),
            "reset releases the original native key, including its scan code");
        SneakSession interrupted{game, GetCurrentThreadId(), 'J', 0, {false, true, true, VK_SHIFT}};
        Check(interrupted.Rebind('B', true) && interrupted.Release() &&
            PeekMessageW(&message, game, WM_KEYUP, WM_KEYUP, PM_REMOVE) && message.wParam == VK_SHIFT,
            "an interruption retires an inherited hold without waiting for physical Shift-up");
        g_sneak = {game, GetCurrentThreadId(), VK_NEXT, 0, {false, true, false, VK_SHIFT}};
        g_sneakArmed.store(true);
        UpdateSneak(nullptr);
        Check(PeekMessageW(&message, game, WM_KEYUP, WM_KEYUP, PM_REMOVE) &&
            message.wParam == VK_SHIFT && message.lParam == SneakInput::KeyBits(VK_SHIFT, false) && !g_sneakArmed,
            "losing the gameplay window queues a release without waiting for another key event");
        g_sneak = {game, GetCurrentThreadId() + 1, VK_NEXT, 0, {false, true, false, VK_SHIFT}};
        Check(ResetSneak() && !PeekMessageW(&message, game, WM_KEYUP, WM_KEYUP, PM_REMOVE),
            "a replacement window owner never receives the old release");
        DestroyWindow(game);
        g_sneak.input.latched = true;
        ApplyLiveZoomConfig(previous);
        Check(!g_sneak.input.latched, "a live rebind clears the latch");
        g_menuNavigation.Show(Page::Home);
        g_sneak.input.latched = true;
        ActivateMenuControl(MenuSneak);
        Check(!g_sneak.input.latched && !g_sneakEnabled, "disabling clears the latch");
        g_sneakBinding.store(oldBinding);
        g_toolkitConfigPath = previousPath;
        g_homeMotion = {};
    }

    void TestAutoReqIni()
    {
        enum class Encoding { Ansi, Utf8Bom, Utf16 };
        struct IniCase
        {
            std::string entries;
            bool enabled;
            unsigned seconds;
            bool logging = false;
        };
        const IniCase cases[] = {
            {"Enabled=true", true, 2},
            {"DetailedLogging=' TrUe '", false, 2, true},
            {"Enabled=true\r\nDetailedLogging=true\r\nRequeueDelaySeconds=31", false, 2, true},
            {"DetailedLogging=true!", false, 2},
            {"DetailedLogging=1", false, 2},
            {"DetailedLogging=" + std::string(200, 'x'), false, 2},
            {"Enabled=true\r\nRequeueDelaySeconds=", false, 2},
            {"Enabled=true\r\nRequeueDelaySeconds=" + std::string(200, '9'), false, 2},
            {"Enabled=true\r\nRequeueDelaySeconds=31", false, 2},
            {"Enabled=true\r\nRequeueDelaySeconds=\"2\"", true, 2},
            {"Enabled='true'\r\nRequeueDelaySeconds=\"17\"", true, 17},
            {"Enabled=\" TrUe \"\r\nRequeueDelaySeconds=' 0 '", true, 0},
            {"Enabled=\"false\"\r\nRequeueDelaySeconds='30'", false, 30},
            {"Enabled='true\"\r\nRequeueDelaySeconds=7", false, 7},
            {"Enabled=\"true!\"\r\nRequeueDelaySeconds=7", false, 7},
            {"Enabled=true\r\nRequeueDelaySeconds=\"\"", false, 2},
            {"Enabled=true\r\nRequeueDelaySeconds='31'", false, 2},
            {"Enabled=true\r\nRequeueDelaySeconds=\"7'", false, 2},
            {"Enabled=true\r\nRequeueDelaySeconds=\"'7'\"", false, 2},
            {"Enabled=true\r\nRequeueDelaySeconds=\"" + std::string(125, ' ') + "7\"", true, 7},
            {"Enabled=true\r\nRequeueDelaySeconds=\"" + std::string(126, ' ') + "2\"", false, 2},
        };
        for (auto encoding : {Encoding::Ansi, Encoding::Utf8Bom, Encoding::Utf16})
        {
            const std::string name = encoding == Encoding::Ansi ? "ANSI" :
                encoding == Encoding::Utf8Bom ? "UTF-8 BOM" : "UTF-16";
            for (const auto& test : cases)
            {
                TemporaryToolkitConfig temp;
                const std::string text = "[AutoReq]\r\n" + test.entries + "\r\n[Zoom]\r\nFirstPersonFov=19\r\n";
                std::ofstream file(temp.Path(), std::ios::binary);
                if (encoding == Encoding::Utf16)
                {
                    const std::wstring wide = L"\uFEFF" + std::wstring(text.begin(), text.end());
                    file.write(reinterpret_cast<const char*>(wide.data()), wide.size() * sizeof(wchar_t));
                }
                else
                {
                    if (encoding == Encoding::Utf8Bom) file << "\xEF\xBB\xBF";
                    file << text;
                }
                file.close();
                ZoomConfig loaded;
                hiveevents::SavedOptIn saved;
                saved.baseline = hiveevents::FileGeneration::Sample(temp.Path());
                const auto deadline = GetTickCount64() + autoreq::kDispatchWindowMs;
                Check(!saved.Take(1, test.seconds, deadline), "request a fresh settings read");
                saved.Service(temp.Path());
                const auto permission = saved.Take(1, test.seconds, deadline);
                Check(permission && bool(*permission) == test.enabled,
                    ("unexpected dispatch permission for " + name + " " + test.entries).c_str());
                Check(file && ReadZoomConfig(temp.Path(), loaded) && loaded.firstPersonFov == 19 &&
                    loaded.autoReq.enabled == test.enabled && loaded.autoReq.delaySeconds == test.seconds &&
                    loaded.autoReq.detailedLogging == test.logging,
                    ("unexpected Auto Req settings for " + name + " " + test.entries).c_str());
            }
        }
    }

    struct TabListInput
    {
        ZoomConfig saved = g_zoomConfig;
        std::array<bool, 256> down = g_menuKeysDown, captured = g_menuKeysCaptured;
        bool open = g_menuOpen.exchange(false);
        bool ready = std::exchange(g_tabListReady, true);

        TabListInput()
        {
            g_menuKeysDown.fill(false);
            g_menuKeysCaptured.fill(false);
            g_zoomConfig = {};
            g_zoomConfig.tabList.key = 'P';
            g_zoomConfig.tabList.enabled = true;
        }

        ~TabListInput()
        {
            menupresent::tabDisplay.Release();
            g_zoomConfig = saved;
            g_menuKeysDown = down;
            g_menuKeysCaptured = captured;
            g_menuOpen.store(open);
            g_tabListReady = ready;
        }

        void operator()(DWORD key, WPARAM message, DWORD flags = 0) const
        {
            KBDLLHOOKSTRUCT event{};
            event.vkCode = key;
            event.flags = flags;
            const auto result = RouteKeyboard(HC_ACTION, message, reinterpret_cast<LPARAM>(&event),
                [] { return true; }, [] { return LRESULT(123); });
            Check(result == 123, "Tab List forwards the chord and releases to the next hook");
        }
    };

    void TestTabListSource()
    {
        for (int count = 1; count <= 64; ++count)
            for (int preferred = 1; preferred <= 8; ++preferred)
            {
                tablist::Grid grid(count, preferred);
                Check(grid.rows >= 1 && grid.rows <= 8 && grid.columns >= 1 && grid.columns <= 8 &&
                    (count - 1) / grid.rows == grid.columns - 1 &&
                    (preferred != 8 || grid.columns == (count + 7) / 8), "bounded column-major grid");
            }

        // Two intrusive list nodes, synthetic local ECS pages and one classic skin.
        std::vector<BYTE> arena(0xB000);
        const auto start = reinterpret_cast<uintptr_t>(arena.data());
        const auto put = [](uintptr_t where, const auto& value)
        {
            std::memcpy(reinterpret_cast<void*>(where), &value, sizeof(value));
        };
        const auto string = [&](uintptr_t address, const char* name)
        {
            const size_t size = std::strlen(name);
            std::memcpy(reinterpret_cast<void*>(address), name, size + 1);
            put(address + 16, size);
            put(address + 24, size_t(15));
        };
        const uintptr_t client = start, instance = start+0x300, owner = start+0x500, level = start+0x600;
        const uintptr_t data = start+0xC00, map = start+0x1000, head = start+0x1100;
        const uintptr_t first = start+0x1200, second = start+0x1400, guard = start+0x1600;
        const uintptr_t registry = start+0x1700, entityPages = start+0x1900, entity = start+0x1950;
        const uintptr_t bucket = start+0x1A00, entry = start+0x1B00, storage = start+0x1C00;
        const uintptr_t packed = start+0x1D00, component = start+0x1E00, skin = start+0x2400, pixels = start+0x2700;
        const auto savedBase = std::exchange(screens::moduleBase, 0x140000000ull);
        const bool savedProfile = std::exchange(screens::profileValid, true);
        put(client, screens::moduleBase + screens::kClientVtableRva);
        put(client+0x1E0, instance);
        put(instance+0xE0, owner);
        put(guard, BYTE(1));
        put(guard+8, 1);
        put(owner+0x30, guard);
        put(owner+0x40, level);
        put(level, screens::moduleBase + tablist::profile::kLevelTable);
        put(level+8, guard);
        put(level+0x80, guard);
        put(level+0x90, data);
        string(data+0x2B0, "Test");
        const uintptr_t holder = start+0x1610, mapGuard = start+0x1630;
        put(level+0x4D8, holder);
        put(holder+8, mapGuard);
        put(mapGuard, BYTE(1));
        put(level+0x4E0, map);
        put(map+8, head);
        put(map+16, size_t(2));
        put(client+0x278, registry);
        put(client+0x280, guard);
        put(registry+0x110, entityPages);
        put(registry+0x118, entityPages+8);
        put(registry+0x150, size_t(1));
        put(entityPages, entity);
        put(registry+0x78, bucket);
        put(registry+0x80, bucket+8);
        put(registry+0x98, entry);
        put(registry+0xA0, entry+32);
        put(entry+8, 0xB845379);
        put(entry+16, storage);
        put(storage+8, entityPages);
        put(storage+16, entityPages+8);
        put(storage+0x50, packed);
        put(packed, component);
        const tablist::Id self{11,22}, other{33,44};
        put(component+0xB8, self);
        put(head, first);
        put(head+8, second);
        put(first, second);
        put(first+8, head);
        put(first+16, other);
        put(first+40, other);
        string(first+0x38, "Visitor");
        put(second, head);
        put(second+8, first);
        put(second+16, self);
        put(second+40, self);
        string(second+0x38, "You");
        put(first+0xC0, skin);
        put(first+0xC8, guard);
        put(skin+0x80, 4);
        put(skin+0x84, 64);
        put(skin+0x88, 64);
        put(skin+0xA0, pixels);
        put(skin+0xA8, size_t(64*64*4));
        put(pixels+(8*64+8)*4, 0xFF112233u);
        put(pixels+(8*64+41)*4, 0xFFABCDEFu);
        tablist::Source source;
        tablist::List list;
        Check(source.Open(client) && source.Copy({}, list) && list.count == 2 && list.title == L"Test" &&
            list.players.size() == 2 && !list.players[1].local && list.players[0].local &&
            list.players[0].name == L"You" && list.players[1].face[0] == 0xFF332211 &&
            list.players[1].face[1] == 0xFFEFCDAB && !list.players[0].face[0],
            "the list uses UUID identity and actual head and hat colors, with no synthetic fallback");
        {
            const auto prior = screens::client.exchange(client);
            tablist::Settings settings;
            settings.enabled = true;
            int calls = 0;
            bool verified = true;
            const auto sample = [&] {
                return tablist::Snapshot(client, settings, list, [] { return true; },
                    [&](uintptr_t current, uintptr_t lifetime) {
                        ++calls;
                        return verified && current == level && lifetime == guard;
                    });
            };
            Check(sample() && calls == 1 && list.title == L"The Hive", "verified Hive replaces a map title");
            verified = false;
            Check(sample() && calls == 2 && list.title == L"Test", "loss of proof restores the native title");
            string(data+0x2B0, "");
            Check(sample() && list.title.empty(), "unknown server with an empty title remains untitled");
            verified = true;
            Check(sample() && list.title == L"The Hive", "a verified session can have an empty level title");
            settings.title = false;
            Check(sample() && calls == 4 && list.title.empty(), "a hidden title skips the identity check");
            screens::client.store(prior);
        }
        put(mapGuard, BYTE(0));
        Check(!source.Open(client), "expired social list cannot be displayed");
        put(mapGuard, BYTE(1));
        string(data+0x2B0, "");
        Check(source.Open(client) && source.Copy({}, list) && list.title.empty(), "empty world name has no invented title");
        constexpr char formatting[] = "\xC2\xA7" "b" "\xC2\xA7" "r";
        string(data+0x2B0, formatting);
        Check(source.Copy({}, list) && list.title.empty() && list.count == 2 && list.players.size() == 2 &&
            list.players[1].name == L"Visitor" && list.players[0].local, "formatting-only title keeps the roster visible");
        string(data+0x2B0, "\xC2");
        Check(!source.Copy({}, list), "invalid UTF-8 is not an empty title");
        string(data+0x2B0, "Test");
        for (const char* invalid : {"", formatting, "\xC2"})
        {
            string(first+0x38, invalid);
            Check(!source.Copy({}, list), "empty, formatting-only and invalid UTF-8 player names are rejected");
        }
        string(first+0x38, "Visitor");
        put(skin+0xA8, size_t(1));
        Check(source.Copy({}, list) && !list.players[1].face[0], "truncated skin cannot be displayed");
        put(second+16, other);
        put(second+40, other);
        Check(!source.Copy({}, list), "duplicate UUID rejected");
        put(second+16, self);
        put(second+40, self);
        put(head, second);
        put(second+8, head);
        Check(!source.Copy({}, list), "membership change while reading rejects the stale sample");
        put(map+16, size_t(1));
        Check(source.Open(client) && source.Copy({}, list) && list.count == 1 && list.players.size() == 1 &&
            list.players.front().local, "next sample removes the disconnected player");
        put(head, first);
        put(second+8, first);
        put(map+16, size_t(2));
        string(first+0x38, "New player");
        Check(source.Open(client) && source.Copy({}, list) && list.count == 2 &&
            list.players[1].name == L"New player" && list.players[0].local, "rejoining rebuilds the list");

        // Keep a visible frame while changing the real reader's synthetic map.
        // Changes beyond row 64 leave the entire visible prefix and its links intact.
        TabOverlay panel;
        const auto published = [&] { return menupresent::tabDisplay.Read(panel.hold); };
        const auto populate = [&](size_t count)
        {
            const uintptr_t base = start + 0x6800;
            put(map+16, count);
            put(head, base);
            put(head+8, base + (count-1)*0x100);
            for (size_t i = 0; i < count; ++i)
            {
                const auto node = base + i*0x100;
                const tablist::Id id = i ? tablist::Id{i, 5} : self;
                put(node, i+1 == count ? head : node+0x100);
                put(node+8, i ? node-0x100 : head);
                put(node+16, id);
                put(node+40, id);
                string(node+0x38, ("Player"+std::to_string(i)).c_str());
            }
        };
        bool eligible = true;
        int copies = 0, renders = 0;
        const auto refresh = [&](auto inject)
        {
            const auto prior = published();
            copies = renders = 0;
            panel.Refresh(1280, 720, [&](tablist::List& data, auto valid) {
                return tablist::StableSnapshot(client, data, [&](const tablist::Source& view, tablist::List& rows) {
                    Check(published() == prior, "sampling never clears or replaces the held panel");
                    ++copies;
                    inject(copies, false);
                    const bool copied = view.Copy({}, rows);
                    inject(copies, true);
                    return copied;
                }, valid, [](uintptr_t, uintptr_t) { return false; });
            }, [&](const tablist::List&) {
                Check(published() == prior, "the previous frame stays published until the new one is ready");
                ++renders;
                auto image = std::make_shared<tablist::Frame>();
                image->screenWidth = 1280;
                image->screenHeight = 720;
                return image;
            }, [&] { return eligible; });
        };
        const auto verify = [&](size_t count)
        {
            Check(published() && published() == panel.frame && renders == 1 && panel.last.count == count &&
                panel.last.players.size() == (std::min)(count, size_t(64)), "publish one coherent roster and full count");
            for (size_t i = 0; i < panel.last.players.size(); ++i)
                Check(panel.last.players[i].name == L"Player"+std::to_wstring(i) &&
                    panel.last.players[i].local == (i == 0), "publication uses the new rows without stale entries");
        };
        const auto stable = [](int, bool) {};
        {
            const TabListInput send;
            const auto& settings = g_zoomConfig.tabList;
            const auto active = [&] {
                return TabOverlay::Active('P', TabOverlay::Held('P', true, true), true, false, 0);
            };
            populate(7);
            send('P', WM_KEYDOWN);
            Check(active() && panel.Due(settings, 100), "first press immediately samples the roster");
            refresh(stable);
            verify(7);
            const auto original = published();
            send('P', WM_KEYDOWN);
            Check(active() && published() == original && !panel.Due(settings, 101),
                "auto-repeat preserves the held frame and refresh interval");
            send('P', WM_KEYUP);
            Check(!published() && !active(), "key-up beats stale asynchronous held state before worker polling");
            populate(8);
            send('P', WM_KEYDOWN);
            Check(!published() && active() && panel.Due(settings, 102) && !panel.frame && panel.last.players.empty(),
                "rapid re-press discards the old frame and samples before the previous deadline");
            refresh(stable);
            verify(8);
            Check(copies == 2 && published() != original, "the fresh press publishes only the new roster");
            send('P', WM_KEYUP);
            Check(!published() && TabOverlay::Held('P', true, false), "polling still works when no hook is installed");
            panel.Hide();
        }
        Check(menupresent::tabDisplay.Begin() && panel.Due({}, 200), "start a new roster hold");
        refresh(stable);
        verify(8);
        for (const size_t count : {9, 8})
        {
            refresh([&](int read, bool after) { if (read == 1 && after) populate(count); });
            Check(copies == 3, "one immediate retry after joining or leaving between traversals");
            verify(count);
        }
        populate(65);
        const auto firstRow = start + 0x6800;
        const auto tail = firstRow + 64 * 0x100;
        for (const int offset : {16, 40})
        {
            put(firstRow + offset, other);
            put(tail + offset, self);
        }
        Check(source.Open(client) && source.Copy({}, list) && list.count == 65 && list.players.size() == 64 &&
            list.players.front().local && list.players.front().name == L"Player64" &&
            list.players[1].name == L"Player0" && list.players.back().name == L"Player62",
            "the local UUID beyond the visible prefix comes first without reordering other players");
        populate(65);
        refresh(stable);
        verify(65);
        for (const size_t count : {66, 65})
        {
            refresh([&](int read, bool after) { if (read == 2 && !after) populate(count); });
            Check(copies == 4, "tail membership changed after the second count read");
            verify(count);
        }
        refresh([&](int read, bool after) { if (read == 2 && after) put(holder+8, guard); });
        Check(copies == 2 && !published() && !renders, "changed owner after final traversal fails closed");
        put(holder+8, mapGuard);
        refresh(stable);
        verify(65);
        refresh([&](int read, bool after) { if (after) populate(read == 1 ? 66 : 65); });
        Check(copies == 2 && !published() && !renders, "persistent instability hides the panel after one retry");
        refresh(stable);
        verify(65);
        refresh([&](int, bool after) { if (after) eligible = false; });
        Check(copies == 1 && !published() && !renders && !menupresent::tabDisplay.Begin(),
            "lost eligibility never retries or retains an old frame");
        menupresent::tabDisplay.Release();

        put(entity, 0x40000);
        Check(!source.Open(client), "stale entity generation rejected");
        put(entity, 0);
        put(guard, BYTE(0));
        Check(!source.Open(client), "retired level rejected");
        screens::moduleBase = savedBase;
        screens::profileValid = savedProfile;
    }

    void TestTabListAlt()
    {
        const TabListInput send;
        auto& tab = g_zoomConfig.tabList;
        const auto held = [&] { return TabOverlay::Active(tab.key, true, true, false, 0); };
        TabOverlay panel;
        const auto published = [&] { return menupresent::tabDisplay.Read(panel.hold); };
        const auto show = [&] {
            panel.frame = std::make_shared<tablist::Frame>();
            Check(menupresent::tabDisplay.Publish(panel.hold, panel.frame), "publish a held Tab List");
        };

        // Alt was already down on entry. Its release reaches the hook before
        // the first worker observation, which can still see the old key state.
        send('P', WM_SYSKEYDOWN, LLKHF_ALTDOWN);
        send(VK_LMENU, WM_SYSKEYUP);
        Check(!TabOverlay::Active('P', false, true, false, 0) && !held(),
            "a fast Alt release cannot turn Alt+P into a plain press");
        send('P', WM_KEYDOWN);
        Check(!held(), "a repeat after releasing Alt cannot rearm Tab List");
        send('P', WM_KEYUP);
        send('P', WM_KEYDOWN);
        Check(held() && panel.Due(tab, 100), "fresh P after release can open the panel");
        show();
        send(VK_RMENU, WM_SYSKEYDOWN);
        send(VK_RMENU, WM_SYSKEYUP);
        Check(!published() && !held(), "tapping Alt during a hold withdraws the panel before another poll");
        send('P', WM_KEYUP);
        send('P', WM_KEYDOWN);
        Check(held() && panel.Due(tab, 101) && !panel.frame,
            "a new press refreshes a withdrawn frame before the usual timer");
        show();
        send('P', WM_SYSKEYDOWN, LLKHF_ALTDOWN);
        Check(!published() && !held(), "an Alt-modified repeat invalidates a published frame");
        send('P', WM_SYSKEYUP, LLKHF_ALTDOWN);
        panel.Hide();

        tab.enabled = false;
        send('P', WM_SYSKEYDOWN, LLKHF_ALTDOWN);
        send(VK_LMENU, WM_SYSKEYDOWN);
        Check(!ShortcutNeedsRelease('P'), "disabled Tab List ignores both chord orders");
        send(VK_LMENU, WM_SYSKEYUP);
        send('P', WM_KEYUP);
        tab.enabled = true;
        send(g_zoomConfig.nametagKey, WM_SYSKEYDOWN, LLKHF_ALTDOWN);
        Check(!ShortcutNeedsRelease(g_zoomConfig.nametagKey), "other shortcuts keep their own Alt behavior");
        send(g_zoomConfig.nametagKey, WM_SYSKEYUP);
    }

    void TestTabListDenials()
    {
        const TabListInput send;
        TabOverlay panel;
        auto& display = menupresent::tabDisplay;
        const auto active = [] { return TabOverlay::Active('P', true, true, false, 0); };
        const auto published = [&] { return display.Read(panel.hold); };
        size_t count = 0;
        enum class Denial { None, Sampling, Painting };
        const auto refresh = [&](Denial denial = Denial::None)
        {
            bool eligible = true;
            panel.Refresh(1280, 720, [&](tablist::List& data, auto valid) {
                data.count = ++count;
                if (denial != Denial::Sampling) return true;
                eligible = false;
                Check(!valid(), "native screen denied during a roster traversal");
                eligible = true; // Already back in gameplay when the sample returns.
                return false;
            }, [&](const tablist::List&) {
                if (denial == Denial::Painting) eligible = false;
                return std::make_shared<tablist::Frame>();
            }, [&] { return eligible; });
        };
        const auto press = [&] {
            send('P', WM_KEYDOWN);
            Check(active() && panel.Due(g_zoomConfig.tabList, 100), "fresh key-down starts a distinct hold");
            refresh();
            Check(published() && published() == panel.frame, "publish the new hold's frame");
            return panel.hold;
        };
        const auto rejected = [&] {
            send('P', WM_KEYDOWN); // Auto-repeat after the game is already eligible again.
            Check(!published() && !active() && !panel.Due(g_zoomConfig.tabList, 200),
                "returning to gameplay cannot revive a blocked hold");
            send('P', WM_KEYUP);
        };

        press();
        refresh(Denial::Sampling);
        rejected();
        press();
        refresh(Denial::Painting);
        rejected();

        const auto old = press();
        const auto first = published();
        refresh();
        Check(published() && first != published() && display.Current() == old && active(),
            "ordinary roster updates replace the bitmap without ending the hold");
        Check(!menupresent::CheckTabPresentation(old, true, false, false) &&
            !display.Publish(old, first), "screen denial invalidates every frame of the observed hold");
        rejected();

        const auto current = press();
        const auto next = published();
        Check(current != old && !menupresent::CheckTabPresentation(old, false, false, true) &&
            !display.Publish(old, first) && published() == next && active(),
            "a stale presentation cannot cancel or overwrite a later press");
        Check(!menupresent::CheckTabPresentation(current, false, false, true), "lost presentation focus");
        rejected();
        const auto menu = press();
        Check(!menupresent::CheckTabPresentation(menu, true, true, true), "menu blocked presentation");
        rejected();
        press();
        send('P', WM_KEYUP);
    }

    void TestTabListMenu()
    {
        TemporaryToolkitConfig temp;
        const auto path = std::exchange(g_toolkitConfigPath, temp.Path());
        const auto saved = g_zoomConfig;
        const auto navigation = g_menuNavigation;
        const bool ready = std::exchange(g_tabListReady, false);
        const auto active = TabOverlay::Active;
        Check(!active(VK_TAB, false, true, false, 0) && active(VK_TAB, true, true, false, 0) &&
            !active(VK_TAB, false, true, false, 0), "hold to show and release to hide");
        Check(!active(VK_TAB, true, true, true, 0) && !active(VK_TAB, true, true, false, 0) &&
            !active(VK_TAB, false, true, false, 0) && active(VK_TAB, true, true, false, 0),
            "Alt+Tab cannot activate the panel until the next press");
        Check(!active(VK_TAB, true, false, false, 0) && !active(VK_TAB, true, true, false, 0) &&
            !active(VK_TAB, false, true, false, 0), "menu and focus changes require a fresh press");
        Check(!active('P', true, true, false, 'P') && !active('P', false, true, false, 0) &&
            active('P', true, true, false, 0) && !active('P', false, true, false, 0),
            "remapped key stays clear of the active Sneak binding");
        g_menuNavigation.Show(Page::Home);
        const auto& home = g_menuNavigation.Items();
        g_menuNavigation.index = int(std::find(home.begin(), home.end(), MenuTabList) - home.begin());
        Check(ReadZoomConfig(temp.Path(), g_zoomConfig) && !g_zoomConfig.tabList.enabled &&
            g_zoomConfig.tabList.key == 'Y' && MenuView().values[TabKey] == L"Y", "Tab List is opt-in");
        int checks = 0;
        const auto sendPress = [&](int key)
        {
            for (const bool down : {true, true, false})
                ObserveModuleShortcut(KBDLLHOOKSTRUCT{DWORD(key)}, down, !down, [&] { ++checks; return true; });
        };
        g_tabListReady = true;
        sendPress('Y');
        Check(!checks, "disabled Tab List skips eligibility checks for down, repeat and release");
        g_tabListReady = false;
        g_zoomConfig.tabList.enabled = true;
        sendPress('Y');
        Check(!checks, "unavailable Tab List skips eligibility checks even with saved enablement");
        g_zoomConfig.tabList.enabled = false;
        ActivateMenuControl(MenuTabList);
        Check(!g_zoomConfig.tabList.enabled, "unsupported builds cannot enable Tab List");
        g_tabListReady = true;
        ActivateMenuControl(MenuTabList);
        Check(g_zoomConfig.tabList.enabled && g_menuNavigation.OpenSettings() &&
            g_menuNavigation.Selected() == TabKey, "Home switch and settings gear");
        ActivateMenuControl(TabKey);
        EditMenuValue(TabKey, g_zoomConfig.menuKey);
        Check(g_menuEditing, "Tab List rejects an existing shortcut");
        EditMenuValue(TabKey, 'P');
        Check(!g_menuEditing && MenuView().values[TabKey] == L"P", "Tab List accepts an unused binding");
        sendPress('Y');
        Check(!checks, "the previous Tab List key no longer queries gameplay");
        sendPress('P');
        Check(checks == 3, "the enabled remapped key checks gameplay");
        const int zoomKey = std::exchange(g_zoomConfig.zoomKey, VK_TAB);
        g_tabListReady = false;
        sendPress(VK_TAB);
        Check(checks == 6, "another shortcut rebound to Tab still checks gameplay");
        g_tabListReady = true;
        g_zoomConfig.zoomKey = zoomKey;
        Check(!SaveMenuNumber(TabRows, 9) && !SaveMenuNumber(TabText, 18.5) &&
            SaveMenuNumber(TabRows, 5) && SaveMenuNumber(TabText, 28) && SaveMenuNumber(TabAvatar, 35) &&
            SaveMenuNumber(TabX, 10) && SaveMenuNumber(TabY, 20) && SaveMenuNumber(TabScale, 110) &&
            SaveMenuNumber(TabOpacity, 60) && !SaveMenuNumber(TabBlur, 9) && SaveMenuNumber(TabBlur, 7), "Tab List sliders save bounded values");
        ActivateMenuControl(TabAvatars);
        ActivateMenuControl(TabTitle);
        ActivateMenuControl(TabCount);
        ZoomConfig restored;
        Check(!Available(TabAvatar) && ReadZoomConfig(temp.Path(), restored) &&
            tablist::Same(restored.tabList, g_zoomConfig.tabList) && restored.tabList.enabled &&
            restored.tabList.key == 'P' && !restored.tabList.title && !restored.tabList.count &&
            !restored.tabList.avatars && restored.tabList.rows == 5 && restored.tabList.text == 28 &&
            restored.tabList.avatar == 35 && restored.tabList.x == 10 && restored.tabList.y == 20 &&
            restored.tabList.scale == 110 && restored.tabList.opacity == 60 && restored.tabList.blur == 7, "Tab List settings round trip");
        g_menuNavigation.SetFavorites(LoadFavorites(temp.Path()));
        ToggleFavorite(MenuTabList);
        const auto pinned = LoadFavorites(temp.Path());
        Check((pinned & (1u << MenuTabList)) && g_menuNavigation.Favorite(MenuTabList),
            "Tab List can be pinned alongside the default Favorites");
        const auto binding = g_sneakBinding.exchange({'Y', sneak::Problem::None});
        const auto revision = g_settingsRevision.load();
        Check(!RestoreMenuDefaults(Page::TabList) && !RestoreMenuDefaults(Page::General) &&
            g_settingsRevision.load() == revision && tablist::Same(restored.tabList, g_zoomConfig.tabList),
            "neither reset can assign Y over the active Sneak key");
        g_sneakBinding.store({});
        temp.Set(L"Shortcuts", L"Nametag", L"Y");
        Check(!RestoreMenuDefaults(Page::TabList) && !RestoreMenuDefaults(Page::General) &&
            g_settingsRevision.load() == revision && ReadZoomConfig(temp.Path(), restored) &&
            restored.nametagKey == 'Y' && tablist::Same(restored.tabList, g_zoomConfig.tabList) &&
            g_toast == L"Check settings and shortcut conflicts", "a reserved Y cancels both resets before saving");
        temp.Set(L"Shortcuts", L"Nametag", L"F9");
        ActivateMenuControl(ResetSettings);
        Check(ReadZoomConfig(temp.Path(), restored) && tablist::Same(restored.tabList, {}) &&
            tablist::Same(g_zoomConfig.tabList, {}) && !MenuView().enabled[MenuTabList] &&
            MenuView().values[TabKey] == L"Y" && Available(TabAvatar) && restored.nametagKey == VK_F9 &&
            LoadFavorites(temp.Path()) == pinned && g_toast == L"Settings reset",
            "page reset restores every Tab List preference and the saved switch, retaining Favorites and other bindings");
        g_sneakBinding.store(binding);
        TemporaryToolkitConfig legacy;
        legacy.Set(L"Shortcuts", L"ClientMenu", L"TAB");
        Check(ReadZoomConfig(legacy.Path(), restored) && restored.menuKey == VK_TAB &&
            restored.tabList.key == 'Y', "legacy Tab binding is preserved");
        legacy.Set(L"Shortcuts", L"ToggleSneak", L"Y");
        Check(ReadZoomConfig(legacy.Path(), restored) && restored.tabList.key == VK_F4,
            "a saved Y binding and Tab menu shift the default to F4");
        g_tabListReady = ready;
        g_toolkitConfigPath = path;
        g_menuNavigation = navigation;
        ApplyLiveZoomConfig(saved);
    }

    void TestAutoReqMenu()
    {
        TemporaryToolkitConfig temp;
        const auto previousPath = std::exchange(g_toolkitConfigPath, temp.Path());
        const auto previousConfig = g_zoomConfig;
        const auto navigation = g_menuNavigation;
        auto home = Controls(Page::Home);
        g_menuNavigation.Show(Page::Home);
        const auto tile = std::find(home.begin(), home.end(), MenuAutoReq);
        Check(tile != home.end() && std::wstring(Label(MenuAutoReq)).find(L"The Hive") != std::wstring::npos,
            "production Home identifies the supported server");
        g_menuNavigation.index = int(tile - home.begin());
        Check(ReadZoomConfig(temp.Path(), g_zoomConfig) && !g_zoomConfig.autoReq.enabled &&
            g_zoomConfig.autoReq.delaySeconds == 2, "Auto Req is opt-in with a two-second delay");
        ActivateMenuControl(MenuAutoReq);
        Check(!hiveevents::revision.load() && MenuView().enabled[MenuAutoReq] &&
            MenuView().values[MenuAutoReq].empty() && MenuView().values[MenuPacks].empty() &&
            g_toast.find(L"unavailable") != std::wstring::npos && g_menuNavigation.OpenSettings() &&
            g_menuNavigation.Selected() == AutoReqEnabled && MenuView().enabled[AutoReqEnabled],
            "Home shows the saved preference with the exact queue limitation in the top notification");
        ActivateMenuControl(AutoReqEnabled);
        Check(!MenuView().enabled[AutoReqEnabled], "settings toggle disables Auto Req");
        const auto diagnostics = std::exchange(g_verboseDiagnostics, false);
        temp.Set(L"AutoReq", L"DetailedLogging", L"true");
        const auto exact = std::exchange(g_autoReqExactBuild, true);
        const auto verified = std::exchange(g_minecraftGameUpdateReplacementVerified, true);
        const auto worker = InterlockedExchange(&g_workerState, WorkerActive);
        ActivateMenuControl(AutoReqEnabled);
        Check(g_autoReqLogging.load() && !hiveevents::revision.load(),
            "enable waits for stable readback even with diagnostics");
        temp.Set(L"AutoReq", L"DetailedLogging", L"false");
        ActivateMenuControl(AutoReqEnabled);
        Check(!g_autoReqLogging.load() && !hiveevents::revision.load(), "saving a disabled opt-in stops detailed checks");
        g_verboseDiagnostics = true;
        ActivateMenuControl(AutoReqEnabled);
        Check(g_zoomConfig.autoReq.enabled && !g_autoReqLogging.load(), "global diagnostics do not enable detailed logging");
        InterlockedExchange(&g_workerState, worker);
        g_minecraftGameUpdateReplacementVerified = verified;
        g_autoReqExactBuild = exact;
        g_verboseDiagnostics = diagnostics;
        g_menuNavigation.Move(0, 1);
        Check(g_menuNavigation.Selected() == RequeueDelay &&
            SettingForRow(RequeueDelay).SliderValue(.5f) == 15 &&
            !SaveMenuNumber(RequeueDelay, -1) && !SaveMenuNumber(RequeueDelay, 1.25) &&
            !SaveMenuNumber(RequeueDelay, 31) && SaveMenuNumber(RequeueDelay, 0) && !hiveevents::revision.load(),
            "Auto Req slider and editor use whole seconds in range");
        ActivateMenuControl(RequeueDelay);
        for (const int key : {int('3'), int('0'), int(VK_RETURN)}) EditMenuValue(RequeueDelay, key);
        ZoomConfig saved;
        Check(!g_menuEditing && MenuView().values[RequeueDelay] == L"30" &&
            MenuView().progress[RequeueDelay] == 1 && ReadZoomConfig(temp.Path(), saved) &&
            saved.autoReq.enabled && saved.autoReq.delaySeconds == 30, "Auto Req persists both controls");
        autoreq::Controller controller;
        autoreq::Frame frame{1, 1, true, autoreq::Phase::Playing, true, {}, {1, 1, autoreq::Source::MatchUi, "SKY"}};
        controller.Update(saved.autoReq, frame, 0);
        frame.phase = autoreq::Phase::Results;
        frame.replay = {1, 1, autoreq::ReplayState::Offered};
        frame.result = {1, 1, autoreq::Outcome::Win, autoreq::ResultSource::PlayerResults};
        Check(controller.Update(saved.autoReq, frame, 100).command.empty() &&
            controller.Update(saved.autoReq, frame, 30099).command.empty() &&
            controller.Update(saved.autoReq, frame, 30100).command == "/q SKY",
            "the controller consumes the exact saved menu delay");
        for (auto invalid : {L"-1", L"31", L"1.2", L"5s"})
        {
            temp.Set(L"AutoReq", L"RequeueDelaySeconds", invalid);
            Check(ReadZoomConfig(temp.Path(), saved) && !saved.autoReq.enabled,
                "invalid Auto Req delays disable only Auto Req");
        }
        temp.Set(L"AutoReq", L"RequeueDelaySeconds", L"0");
        temp.Set(L"AutoReq", L"Enabled", L"1");
        Check(ReadZoomConfig(temp.Path(), saved) && !saved.autoReq.enabled,
            "only an explicit true enables Auto Req");
        temp.Set(L"AutoReq", L"Enabled", L"false");
        temp.Set(L"AutoReq", L"RequeueDelaySeconds", L"31");
        Check(ReadZoomConfig(temp.Path(), g_zoomConfig) && !SaveMenuNumber(AutoReqEnabled, 1) &&
            !MenuView().enabled[AutoReqEnabled] && ReadZoomConfig(temp.Path(), saved) && !saved.autoReq.enabled,
            "an invalid delay prevents enabling Auto Req in memory and on disk");
        Check(SaveMenuNumber(RequeueDelay, 5) && ReadZoomConfig(temp.Path(), saved) &&
            !saved.autoReq.enabled && !MenuView().enabled[AutoReqEnabled] && saved.autoReq.delaySeconds == 5 &&
            SaveMenuNumber(AutoReqEnabled, 1) && ReadZoomConfig(temp.Path(), saved) && saved.autoReq.enabled &&
            MenuView().enabled[AutoReqEnabled], "fixing a malformed delay preserves the disabled setting until enabled");
        temp.Set(L"AutoReq", L"RequeueDelaySeconds", L"31");
        Check(ReadZoomConfig(temp.Path(), g_zoomConfig) && !g_zoomConfig.autoReq.enabled &&
            SaveMenuNumber(RequeueDelay, 6) && MenuView().enabled[AutoReqEnabled] &&
            ReadZoomConfig(temp.Path(), saved) && saved.autoReq.enabled && saved.autoReq.delaySeconds == 6,
            "correcting the delay applies both persisted settings immediately");
        g_zoomConfig = previousConfig;
        g_menuNavigation = navigation;
        g_toolkitConfigPath = previousPath;
        g_homeMotion = {};
    }

    void TestMenuEditor()
    {
        TemporaryToolkitConfig config;
        auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        auto previousConfig = g_zoomConfig;
        g_zoomConfig = ZoomConfig{};
        g_menuEditing = true;
        EditMenuValue(ActivationKey, g_zoomConfig.exitKey);
        Check(g_menuEditing && g_zoomConfig.zoomKey == 'T', "conflicting shortcut preserves old binding");
        EditMenuValue(ActivationKey, '2');
        Check(g_menuEditing && g_zoomConfig.zoomKey == 'T', "menu key cannot be assigned to Zoom");
        EditMenuValue(ActivationKey, 'C');
        Check(!g_menuEditing && g_zoomConfig.zoomKey == 'C' && g_liveZoomKey.load() == 'C', "supported shortcut applied live");
        g_menuEditing = true;
        ActivateMenuControl(OpenKey);
        for (int conflict : {g_zoomConfig.zoomKey, g_zoomConfig.exitKey, g_zoomConfig.nametagKey,
            g_zoomConfig.alwaysDayKey, g_zoomConfig.fullBrightKey})
        {
            EditMenuValue(OpenKey, conflict);
            Check(g_menuEditing && IsMenuShortcut('2'), "conflicting key keeps the menu binding");
        }
        EditMenuValue(OpenKey, 'J');
        ZoomConfig reloaded;
        Check(!g_menuEditing && IsMenuShortcut('J') && !IsMenuShortcut('2') &&
            ReadZoomConfig(config.Path(), reloaded) && reloaded.menuKey == 'J' &&
            MenuView().values[OpenKey] == L"J", "menu shortcut applies immediately and persists");
        g_menuEditing = true;
        g_menuEditValue = L"1.255";
        EditMenuValue(MenuTransition, VK_RETURN);
        Check(g_menuEditing, "animation duration rejects fractional milliseconds");
        g_menuEditValue = L"12";
        EditMenuValue(MenuTransition, VK_RETURN);
        Check(!g_menuEditing && g_zoomConfig.transitionDurationMs == 120, "whole animation duration saved");
        std::wstring saved;
        Check(ReadToolkitConfigValue(L"Shortcuts", L"Zoom", saved, config.Path()) && saved == L"C", "binding persists");
        Check(ReadToolkitConfigValue(L"Zoom", L"ZoomInDurationMs", saved, config.Path()) && saved == L"120" &&
            g_menuFeedback.empty(), "duration persists without a save notification");
        Check(!SaveMenuNumber(MenuZoomOutDuration, 612) && !SaveMenuNumber(MenuZoomOutDuration, 125) &&
            SaveMenuNumber(MenuZoomOutDuration, 130) &&
            g_menuFeedback.empty(), "reject excess milliseconds and clear errors on success");
        SaveMenuNumber(MenuSensitivity30, -30);
        g_menuEditing = true;
        g_menuEditValue.clear();
        for (const int key : {VK_OEM_MINUS, int('2'), VK_DECIMAL, int('5'), VK_RETURN})
            EditMenuValue(MenuSensitivity1, key);
        Check(ReadToolkitConfigValue(L"Zoom", L"ZoomOutDurationMs", saved, config.Path()) && saved == L"130" &&
            ReadToolkitConfigValue(L"Zoom", L"SensitivityOffsetAtFov30", saved, config.Path()) && saved == L"-30" &&
            ReadToolkitConfigValue(L"Zoom", L"SensitivityOffsetAtFov1", saved, config.Path()) && saved == L"-2.5" &&
            !g_menuEditing && g_menuFeedback.empty(), "signed keyboard entry persists independently");
        config.Set(L"Zoom", L"SensitivityAtFov25", L"4");
        config.Set(L"Zoom", L"SensitivityAtFov45", L"12.345678");
        Check(LoadZoomConfigFromPath(config.Path()) && g_zoomConfig.sensitivityAtFov30 == -30.f, "signed midpoint supersedes both legacy percentages");
        for (const auto row : {MenuSensitivity1, MenuSensitivity30})
        {
            g_menuEditing = true;
            g_menuEditValue = L"12.345678";
            EditMenuValue(row, VK_RETURN);
            Check(!g_menuEditing && LoadZoomConfigFromPath(config.Path()) &&
                (row == MenuSensitivity1 ? g_zoomConfig.sensitivityAtFov1 : g_zoomConfig.sensitivityAtFov30) == 12.345678f &&
                g_zoomConfig.zoomKey == 'C' && g_zoomConfig.transitionDurationMs == 120 &&
                g_zoomConfig.zoomOutDurationMs == 130, "fractional endpoints survive a menu save and reload");
        }
        ApplyLiveZoomConfig(previousConfig);
        g_toolkitConfigPath = previousPath;
        g_menuFeedback.clear();
        g_menuEditValue.clear();
    }

    void TestMenuShortcutBeforeRefresh()
    {
        TemporaryToolkitConfig config;
        const auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        const auto previousConfig = g_zoomConfig;
        for (const bool utf8 : {false, true})
        {
            const auto bytes = [&]
            {
                std::ifstream file(config.Path(), std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(file), {});
            };
            const std::string external = std::string(utf8 ? "\xEF\xBB\xBF" : "") +
                "[Shortcuts]\r\nZoom=J\r\nClientMenu=K\r\n[Zoom]\r\nFirstPersonFov=19\r\n"
                "[Compatibility]\r\nAllowUnsupportedGameVersion=true\r\n";
            { std::ofstream file(config.Path(), std::ios::binary); file << external; }
            ApplyLiveZoomConfig(ZoomConfig{});
            g_menuEditing = true;
            const auto revision = g_settingsRevision.load();
            EditMenuValue(OpenKey, 'J');
            ZoomConfig reloaded;
            Check(g_menuEditing && IsMenuShortcut('2') && g_liveZoomKey.load() == 'T' &&
                g_settingsRevision.load() == revision && bytes() == external &&
                ReadZoomConfig(config.Path(), reloaded) && reloaded.menuKey == 'K' && reloaded.zoomKey == 'J',
                "an unrefreshed Zoom conflict preserves the live keys and reloadable INI");
            EditMenuValue(OpenKey, 'L');
            Check(!g_menuEditing && IsMenuShortcut('L') && g_liveZoomKey.load() == 'J' &&
                g_zoomConfig.firstPersonFov == 19 && !g_zoomConfig.allowUnsupportedGameVersion &&
                ReadZoomConfig(config.Path(), reloaded) && reloaded.menuKey == 'L' && reloaded.zoomKey == 'J' &&
                reloaded.allowUnsupportedGameVersion, "a valid rebind applies the complete saved configuration safely");

            Check(toolkitini::SaveValue(config.Path(), L"Shortcuts", L"ClientMenu", L"U"), "external menu edit");
            const auto before = bytes();
            g_menuEditing = true;
            EditMenuValue(ActivationKey, 'U');
            Check(g_menuEditing && IsMenuShortcut('L') && g_liveZoomKey.load() == 'J' && bytes() == before &&
                ReadZoomConfig(config.Path(), reloaded) && reloaded.menuKey == 'U' && reloaded.zoomKey == 'J',
                "an unrefreshed menu conflict also blocks a Zoom rebind");
            Check(!toolkitini::SaveValue(config.Path(), L"Shortcuts", L"ClientMenu", L"V",
                [&](const std::wstring& candidate)
                {
                    return ReadZoomConfig(candidate, reloaded) && reloaded.menuKey == 'V' &&
                        toolkitini::SaveValue(config.Path(), L"Shortcuts", L"Zoom", L"V");
                }) && ReadZoomConfig(config.Path(), reloaded) && reloaded.menuKey == 'U' && reloaded.zoomKey == 'V',
                "an external edit during validation wins over the staged rebind");
        }
        g_menuEditing = false;
        g_menuFeedback.clear();
        ApplyLiveZoomConfig(previousConfig);
        g_toolkitConfigPath = previousPath;
    }

    void TestMenuKeyboardInput()
    {
        TemporaryToolkitConfig config;
        auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        auto previousConfig = g_zoomConfig;
        const auto previousPress = g_pendingZoomPress;
        const LONG previousSession = g_cameraSession;
        const LONG previousReleasePass = g_zoomReleasePassPending;
        const LONG previousKeyDown = g_zoomKeyDown;
        g_zoomConfig = ZoomConfig{};
        g_menuOpen.store(true);

        KBDLLHOOKSTRUCT zoomKey{};
        zoomKey.vkCode = static_cast<DWORD>(g_zoomConfig.zoomKey);
        const LONG previousNeedsRelease = g_shortcutNeedsRelease[zoomKey.vkCode];
        InterlockedExchange(&g_zoomKeyDown, 1);
        InterlockedExchange(&g_shortcutNeedsRelease[zoomKey.vkCode], 1);
        ZoomKeyboardHookProc(HC_ACTION, WM_KEYUP, reinterpret_cast<LPARAM>(&zoomKey));
        Check(g_zoomKeyDown == 0 && !ShortcutNeedsRelease(g_zoomConfig.zoomKey),
            "releasing Zoom while the menu is open clears held and release-blocked state");
        ZoomKeyboardHookProc(HC_ACTION, WM_KEYDOWN, reinterpret_cast<LPARAM>(&zoomKey));
        Check(g_zoomKeyDown != 0 && ShortcutNeedsRelease(g_zoomConfig.zoomKey),
            "pressing Zoom while the menu is open requires release before activation");
        ZoomKeyboardHookProc(HC_ACTION, WM_KEYUP, reinterpret_cast<LPARAM>(&zoomKey));

        g_menuNavigation.Show(Page::Zoom);
        g_menuHasSelection = false;
        ApplyMenuKey(VK_RETURN, false);
        Check(!g_menuHasSelection && !g_menuEditing, "Enter does not activate an unselected setting");
        g_menuHasSelection = true;
        g_menuNavigation.index = 2;
        ApplyMenuKey(VK_RETURN, false);
        Check(!g_menuEditing, "Enter cannot start a numeric edit without clicking its box");
        g_menuNavigation.index = 1;
        g_menuEditing = true;
        g_menuFeedback.clear();
        KBDLLHOOKSTRUCT systemKey{};
        systemKey.vkCode = VK_F10;
        systemKey.flags = LLKHF_ALTDOWN;
        Check(!CaptureMenuKey(systemKey, true, false) && g_menuKeysPending.empty(),
            "Alt system keys are not queued for the menu");
        CaptureMenuKey(systemKey, false, true);
        ApplyMenuKey(VK_F10, false);
        Check(g_menuEditing && !g_menuFeedback.empty(), "conflicting F10 reports a conflict");
        g_zoomConfig.exitKey = VK_F11;
        config.Set(L"Shortcuts", L"SafeDetach", L"F11");
        ApplyMenuKey(VK_F10, false);
        std::wstring saved;
        Check(!g_menuEditing && g_zoomConfig.zoomKey == VK_F10 &&
            ReadToolkitConfigValue(L"Shortcuts", L"Zoom", saved, config.Path()) && saved == L"F10",
            "non-Alt F10 system key saves an available shortcut");

        g_menuOpen.store(false);
        g_menuNavigation.Show(Page::Home);
        g_menuFeedback.clear();
        g_pendingZoomPress = previousPress;
        InterlockedExchange(&g_cameraSession, previousSession);
        InterlockedExchange(&g_zoomReleasePassPending, previousReleasePass);
        InterlockedExchange(&g_zoomKeyDown, previousKeyDown);
        InterlockedExchange(&g_shortcutNeedsRelease[zoomKey.vkCode], previousNeedsRelease);
        ApplyLiveZoomConfig(previousConfig);
        g_toolkitConfigPath = previousPath;
    }

    void TestLiveZoomRebindWhileHeld()
    {
        const auto previousConfig = g_zoomConfig;
        auto next = previousConfig;
        next.zoomKey = 'X';
        KBDLLHOOKSTRUCT keyboard{};
        keyboard.vkCode = static_cast<DWORD>(next.zoomKey);

        ZoomKeyboardHookProc(HC_ACTION, WM_KEYDOWN, reinterpret_cast<LPARAM>(&keyboard));
        ApplyLiveZoomConfig(next);
        ObserveShortcut(next.zoomKey, IsZoomKeyDown(), true);
        Check(IsZoomKeyDown() && ShortcutNeedsRelease(next.zoomKey),
            "worker sampling preserves the new held shortcut's release latch");
        ZoomKeyboardHookProc(HC_ACTION, WM_KEYDOWN, reinterpret_cast<LPARAM>(&keyboard));
        RAWINPUT raw{};
        raw.header.dwType = RIM_TYPEKEYBOARD;
        raw.data.keyboard.VKey = static_cast<USHORT>(next.zoomKey);
        FilterRawInputZoomKey(raw, true);
        Check(raw.data.keyboard.VKey == next.zoomKey && !ShouldHideZoomKeyFromGame(true),
            "the new Zoom shortcut passes auto-repeat through while held");

        ZoomKeyboardHookProc(HC_ACTION, WM_KEYUP, reinterpret_cast<LPARAM>(&keyboard));
        raw.data.keyboard.Flags = RI_KEY_BREAK;
        FilterRawInputZoomKey(raw, true);
        Check(raw.data.keyboard.VKey == next.zoomKey && !IsZoomKeyDown() && !ShortcutNeedsRelease(next.zoomKey),
            "key-up passes through to the game and clears the release latch");
        raw.data.keyboard.Flags = 0;
        FilterRawInputZoomKey(raw, true);
        Check(raw.data.keyboard.VKey == 0, "the next fresh press is captured for Zoom");
        ApplyLiveZoomConfig(previousConfig);
    }

    void TestToolkitConfig()
    {
        BuildIdentity supportedIdentity{L"Microsoft.MinecraftUWP_1.26.7101.0_x64__8wekyb3d8bbwe",
            true, true, IMAGE_FILE_MACHINE_AMD64, IMAGE_NT_OPTIONAL_HDR64_MAGIC, 0x6B1C57C1, 0x149EE000};
        Check(EvaluateBuildStartup(supportedIdentity, false) == BuildStartupMode::Supported,
            "supported package and PE identity pass strict startup");

        BuildIdentity otherPackageVersion = supportedIdentity;
        otherPackageVersion.packageFullName =
            L"Microsoft.MinecraftUWP_1.26.7003.0_x64__8wekyb3d8bbwe";
        Check(EvaluateBuildStartup(otherPackageVersion, false) == BuildStartupMode::Rejected &&
            EvaluateBuildStartup(otherPackageVersion, true) == BuildStartupMode::Supported,
            "package version mismatch is strict by default and opt-in only when PE identity matches");

        BuildIdentity previousBuild = otherPackageVersion;
        previousBuild.timestamp = 0x6AFF85C6;
        previousBuild.imageSize = 0x149C6000;
        Check(EvaluateBuildStartup(previousBuild, false) == BuildStartupMode::Rejected &&
            EvaluateBuildStartup(previousBuild, true) == BuildStartupMode::Diagnostic,
            "26.70 cannot use 26.71 feature profiles");

        BuildIdentity otherPeIdentity = supportedIdentity;
        ++otherPeIdentity.timestamp;
        Check(EvaluateBuildStartup(otherPeIdentity, false) == BuildStartupMode::Rejected,
            "PE identity mismatch is rejected in strict mode");
        const BuildStartupMode diagnosticMode = EvaluateBuildStartup(otherPeIdentity, true);
        Check(diagnosticMode == BuildStartupMode::Diagnostic &&
            !AllowsBuildFeatureInitialization(diagnosticMode),
            "opt-in PE mismatch starts diagnostic mode without enabling features");
        const bool previousSupportedBuild = g_supportedBuild;
        g_supportedBuild = AllowsBuildFeatureInitialization(diagnosticMode);
        fov::Target diagnosticTarget{};
        float diagnosticValues[5]{};
        Check(!ReadVerifiedTarget(0, diagnosticTarget, diagnosticValues) && !g_supportedBuild &&
            !InstallMinecraftGameUpdateHook() &&
            !nametag::ValidateProfile(g_gameModuleBase, g_supportedBuild),
            "PE-mismatch diagnostic mode disables feature and hook initialization");
        g_supportedBuild = previousSupportedBuild;

        BuildIdentity wrongFamily = otherPeIdentity;
        wrongFamily.packageFullName = L"Microsoft.MinecraftUWP_1.26.5204.0_x64__wrongfamily";
        Check(EvaluateBuildStartup(wrongFamily, true) == BuildStartupMode::Rejected,
            "opt-in never bypasses package-family identity");
        BuildIdentity wrongArchitecture = otherPeIdentity;
        wrongArchitecture.machine = IMAGE_FILE_MACHINE_I386;
        Check(EvaluateBuildStartup(wrongArchitecture, true) == BuildStartupMode::Rejected,
            "opt-in never bypasses PE architecture");
        BuildIdentity wrongOptionalHeader = otherPeIdentity;
        wrongOptionalHeader.optionalMagic = IMAGE_NT_OPTIONAL_HDR32_MAGIC;
        Check(EvaluateBuildStartup(wrongOptionalHeader, true) == BuildStartupMode::Rejected,
            "opt-in never bypasses PE optional-header architecture");
        BuildIdentity invalidHeaders = otherPeIdentity;
        invalidHeaders.peHeadersValid = false;
        Check(EvaluateBuildStartup(invalidHeaders, true) == BuildStartupMode::Rejected,
            "opt-in never bypasses invalid PE headers");
        BuildIdentity missingModule = otherPeIdentity;
        missingModule.gameModulePresent = false;
        Check(EvaluateBuildStartup(missingModule, true) == BuildStartupMode::Rejected,
            "opt-in never bypasses game module identity");

        Check(MayDetachUnsupportedBuild(true, true, true, false),
            "diagnostic mode can request safe detach from the foreground game window");
        Check(!MayDetachUnsupportedBuild(true, false, true, false) &&
            !MayDetachUnsupportedBuild(true, true, false, false) &&
            !MayDetachUnsupportedBuild(true, true, true, true) &&
            !MayDetachUnsupportedBuild(false, true, true, false),
            "diagnostic detach requires foreground, a new key press, and an unsupported-build session");
        TemporaryToolkitConfig config;
        Check(LoadZoomConfigFromPath(config.Path()), "load defaults without a config");
        Check(g_zoomConfig.firstPersonFov == 25.0f && g_zoomConfig.thirdPersonFov == 29.0f &&
            g_zoomConfig.transitionDurationMs == 200 && g_zoomConfig.sensitivityAtFov30 == -10.0f &&
            g_zoomConfig.sensitivityAtFov1 == -45.f && g_zoomConfig.easeOutStrength == 7 && g_zoomConfig.zoomOutDurationMs == 300 && g_zoomConfig.zoomKey == 'T', "requested Zoom defaults");
        Check(!g_zoomConfig.allowUnsupportedGameVersion, "unsupported game version is refused by default");
        Check(!g_zoomConfig.cameraSmoothingEnabled && g_zoomConfig.cameraSmoothingStrength == 5,
            "existing configurations keep camera rotation smoothing disabled");
        for (const auto key : {L"SensitivityAtFov25", L"SensitivityAtFov45"})
        {
            TemporaryToolkitConfig legacy;
            legacy.Set(L"Zoom", key, L"3");
            FovZoomState zoom;
            zoom.displayedValue = 1;
            Check(LoadZoomConfigFromPath(legacy.Path()) && SettingForRow(MenuSensitivity30).value == -47 &&
                SettingForRow(MenuSensitivity1).value == -47 && ZoomCameraScale(zoom, g_zoomConfig) == .03f,
                "legacy midpoint also supplies the missing deep sensitivity in the menu and camera");
            legacy.Set(L"Zoom", L"SensitivityOffsetAtFov30", L"-50");
            Check(LoadZoomConfigFromPath(legacy.Path()) && SettingForRow(MenuSensitivity30).value == -50 &&
                SettingForRow(MenuSensitivity1).value == -47, "editing the midpoint leaves the imported deep value intact");
            legacy.Set(L"Zoom", L"SensitivityOffsetAtFov1", L"50");
            Check(LoadZoomConfigFromPath(legacy.Path()) && ZoomCameraScale(zoom, g_zoomConfig) == 1,
                "explicit signed deep sensitivity remains independent");
        }
        for (const auto key : {L"ZoomInDurationMs", L"ZoomOutDurationMs",
            L"TransitionDurationMs", L"ZoomOutDurationAtFov1Ms"})
        {
            TemporaryToolkitConfig durations;
            durations.Set(L"Zoom", key, L"125");
            Check(LoadZoomConfigFromPath(durations.Path()), "load a valid duration before a bad edit");
            const auto previous = g_zoomConfig;
            durations.Set(L"Zoom", key, L"-4294967295");
            Check(!LoadZoomConfigFromPath(durations.Path()) &&
                g_zoomConfig.transitionDurationMs == previous.transitionDurationMs &&
                g_zoomConfig.zoomOutDurationMs == previous.zoomOutDurationMs,
                "a negative duration cannot wrap to one millisecond or replace the last valid settings");
        }
        {
            TemporaryToolkitConfig mixed;
            mixed.Set(L"Zoom", L"SensitivityOffsetAtFov100", L"obsolete");
            mixed.Set(L"Zoom", L"SensitivityAtFov45", L"14");
            mixed.Set(L"Zoom", L"SensitivityOffsetAtFov1", L"50");
            mixed.Set(L"Zoom", L"ZoomInDurationMs", L"0");
            ZoomConfig parsed;
            Check(ReadZoomConfig(mixed.Path(), parsed) && parsed.sensitivityAtFov30 == -36 && parsed.sensitivityAtFov1 == 50 &&
                parsed.transitionDurationMs == 0, "partially migrated settings retain the units of each key");
            for (const auto invalid : {L"-1", L"501", L"2.5"})
            {
                mixed.Set(L"Zoom", L"ZoomOutDurationMs", invalid);
                Check(!ReadZoomConfig(mixed.Path(), parsed), "reject invalid animation milliseconds");
            }
            mixed.Set(L"Zoom", L"ZoomOutDurationMs", L"500");
            mixed.Set(L"Zoom", L"SensitivityOffsetAtFov30", L"-50.1");
            Check(!ReadZoomConfig(mixed.Path(), parsed), "invalid signed midpoint cannot use a valid legacy fallback");
        }
        {
            TemporaryToolkitConfig utf8Config;
            std::ofstream file(utf8Config.Path(), std::ios::binary);
            file << "\xEF\xBB\xBF" "[Zoom]\r\nFirstPersonFov=15.5\r\nThirdPersonFov=28.5\r\n"
                "SensitivityAtFov25=12\r\nSensitivityAtFov1=2\r\n[Shortcuts]\r\nZoom=C\r\n";
            file.close();
            Check(file.good() && LoadZoomConfigFromPath(utf8Config.Path()) &&
                g_zoomConfig.firstPersonFov == 15.5f && g_zoomConfig.thirdPersonFov == 28.5f &&
                g_zoomConfig.sensitivityAtFov30 == -38.0f && g_zoomConfig.sensitivityAtFov1 == -48.0f &&
                g_zoomConfig.zoomKey == 'C', "load Zoom settings when the first section follows a UTF-8 BOM");
        }
        config.Set(L"Zoom", L"CameraSmoothingEnabled", L" TrUe ");
        config.Set(L"Zoom", L"CameraSmoothingStrength", L"7.25");
        Check(LoadZoomConfigFromPath(config.Path()) && g_zoomConfig.cameraSmoothingEnabled &&
            g_zoomConfig.cameraSmoothingStrength == 7.25f, "camera smoothing settings parsed independently");
        for (const auto invalid : {L"0.9", L"10.1", L"nan"})
        {
            config.Set(L"Zoom", L"CameraSmoothingStrength", invalid);
            Check(!LoadZoomConfigFromPath(config.Path()), "invalid camera smoothing strength rejected");
        }
        config.Set(L"Zoom", L"CameraSmoothingStrength", nullptr);
        config.Set(L"Zoom", L"CameraSmoothingEnabled", L"invalid");
        Check(!LoadZoomConfigFromPath(config.Path()), "invalid camera smoothing toggle rejected");
        config.Set(L"Zoom", L"CameraSmoothingEnabled", nullptr);
        config.Set(L"Compatibility", L"AllowUnsupportedGameVersion", L" TrUe ");
        Check(LoadZoomConfigFromPath(config.Path()) && g_zoomConfig.allowUnsupportedGameVersion,
            "unsupported game version opt-in accepts true case-insensitively");
        config.Set(L"Compatibility", L"AllowUnsupportedGameVersion", L"false");
        Check(LoadZoomConfigFromPath(config.Path()) && !g_zoomConfig.allowUnsupportedGameVersion,
            "unsupported game version opt-in can be disabled");
        config.Set(L"Zoom", L"FirstPersonFov", L"17.5");
        config.Set(L"Shortcuts", L"Zoom", L"Z");
        config.Set(L"Compatibility", L"AllowUnsupportedGameVersion", L"invalid");
        Check(LoadZoomConfigFromPath(config.Path()) && !g_zoomConfig.allowUnsupportedGameVersion &&
            g_zoomConfig.firstPersonFov == 17.5f && g_zoomConfig.zoomKey == 'Z',
            "invalid opt-in defaults to strict mode without discarding other settings");
        config.Set(L"Zoom", L"FirstPersonFov", nullptr);
        config.Set(L"Shortcuts", L"Zoom", nullptr);
        config.Set(L"Compatibility", L"AllowUnsupportedGameVersion", L"false");
        Check(LoadZoomConfigFromPath(config.Path()), "valid compatibility setting restores config loading");
        Check(g_zoomConfig.showNametagWhenHudHidden, "HUD-hidden nametag enabled by default");
        config.Set(L"nametag", L"show_when_hud_hidden", L" false ");
        Check(LoadZoomConfigFromPath(config.Path()) && !g_zoomConfig.showNametagWhenHudHidden,
            "HUD-hidden nametag can be disabled");
        config.Set(L"nametag", L"show_when_hud_hidden", L"invalid");
        Check(!LoadZoomConfigFromPath(config.Path()), "invalid nametag boolean rejected");
        config.Set(L"NAMETAG", L"SHOW_WHEN_HUD_HIDDEN", L" TrUe ");
        Check(LoadZoomConfigFromPath(config.Path()) && g_zoomConfig.showNametagWhenHudHidden,
            "nametag setting ignores case and surrounding whitespace");
        config.Set(L"Zoom", L"Fov", L"33.5");
        config.Set(L"Zoom", L"TransitionDurationMs", L"275");
        for (const auto invalid : {L"0", L"10001", L"1.5"})
        {
            config.Set(L"Zoom", L"ZoomOutDurationAtFov1Ms", invalid);
            Check(!LoadZoomConfigFromPath(config.Path()), "invalid deep zoom-out duration rejected");
        }
        config.Set(L"Zoom", L"ZoomOutDurationAtFov1Ms", L"830");
        config.Set(L"Zoom", L"SensitivityAtFov25", L"27.5");
        Check(LoadZoomConfigFromPath(config.Path()) && g_zoomConfig.sensitivityAtFov1 == -45.f,
            "existing INI files use the default deep turn percentage");
        for (const auto invalid : {L"-0.1", L"101", L"nan", L"inf", L"1.5x"})
        {
            config.Set(L"Zoom", L"SensitivityAtFov1", invalid);
            Check(!LoadZoomConfigFromPath(config.Path()), "invalid deep sensitivity rejected");
        }
        for (const auto endpoint : {L"0", L"27.5"})
        {
            config.Set(L"Zoom", L"SensitivityAtFov1", endpoint);
            Check(LoadZoomConfigFromPath(config.Path()), "deep sensitivity endpoint accepted");
        }
        config.Set(L"Zoom", L"SensitivityAtFov1", L"1.75");
        config.Set(L"Shortcuts", L"Zoom", L"Z");
        config.Set(L"Shortcuts", L"Nametag", L"F1");
        config.Set(L"Shortcuts", L"AlwaysDay", L"F2");
        config.Set(L"Shortcuts", L"FullBright", L"F3");
        config.Set(L"Shortcuts", L"StatusIndicator", L"F4");
        config.Set(L"Shortcuts", L"SafeDetach", L"F5");
        Check(LoadZoomConfigFromPath(config.Path()), "load [Zoom] and [Shortcuts]");
        Check(g_zoomConfig.firstPersonFov == 33.5f && g_zoomConfig.thirdPersonFov == 33.5f &&
            g_zoomConfig.transitionDurationMs == 275 && g_zoomConfig.zoomOutDurationMs == 500 &&
            g_zoomConfig.sensitivityAtFov30 == -22.5f && g_zoomConfig.sensitivityAtFov1 == -48.25f, "Zoom settings parsed");
        config.Set(L"Zoom", L"FirstPersonFov", L"15.5");
        Check(LoadZoomConfigFromPath(config.Path()) &&
            g_zoomConfig.firstPersonFov == 15.5f && g_zoomConfig.thirdPersonFov == 33.5f,
            "first-person FOV overrides only the legacy first-person fallback");
        config.Set(L"Zoom", L"ThirdPersonFov", L"28.5");
        Check(LoadZoomConfigFromPath(config.Path()) &&
            g_zoomConfig.firstPersonFov == 15.5f && g_zoomConfig.thirdPersonFov == 28.5f,
            "per-perspective FOV settings override the legacy fallback");

        float target = 0.0f;
        Check(ZoomFovForPerspective(g_zoomConfig, 0, target) && target == 15.5f,
            "first-person selects its configured FOV");
        Check(ZoomFovForPerspective(g_zoomConfig, 1, target) && target == 28.5f &&
            ZoomFovForPerspective(g_zoomConfig, 2, target) && target == 28.5f,
            "both third-person views select their configured FOV");
        Check(!ZoomFovForPerspective(g_zoomConfig, -1, target),
            "unknown camera perspective is refused");
        Check(g_zoomConfig.zoomKey == 'Z' && g_zoomConfig.nametagKey == VK_F1 &&
            g_zoomConfig.alwaysDayKey == VK_F2 && g_zoomConfig.fullBrightKey == VK_F3 &&
            g_zoomConfig.exitKey == VK_F5,
            "all shortcut keys parsed");

        config.Set(L"Shortcuts", L"StatusIndicator", L"NotAKey");
        Check(LoadZoomConfigFromPath(config.Path()) && IsMenuShortcut('2') && !IsMenuShortcut(VK_F4),
            "legacy menu binding is ignored");
        config.Set(L"Shortcuts", L"SafeDetach", L"6");
        Check(LoadZoomConfigFromPath(config.Path()) && IsMenuShortcut('2') && g_zoomConfig.exitKey == '6',
            "a saved shortcut on 6 remains available");
        config.Set(L"Shortcuts", L"ClientMenu", L"6");
        Check(!LoadZoomConfigFromPath(config.Path()), "explicit duplicate keys remain invalid");
        config.Set(L"Shortcuts", L"SafeDetach", L"K");
        config.Set(L"Shortcuts", L"ClientMenu", L"J");
        Check(LoadZoomConfigFromPath(config.Path()) && IsMenuShortcut('J') && !IsMenuShortcut('K') &&
            g_zoomConfig.exitKey == 'K', "K is available after rebinding Client Menu");
        config.Set(L"Shortcuts", L"SafeDetach", L"NotAKey");
        Check(!LoadZoomConfigFromPath(config.Path()), "unsupported shortcut rejected");
        config.Set(L"Shortcuts", L"SafeDetach", L"F3");
        Check(!LoadZoomConfigFromPath(config.Path()), "duplicate shortcuts rejected");
    }

    void TestDuplicateZoomSensitivityAtFov1()
    {
        TemporaryToolkitConfig config;
        {
            std::ofstream ini{std::filesystem::path(config.Path())};
            ini << "[Zoom]\nSensitivityAtFov1=1.5\nSensitivityAtFov1=2\n";
            ini.close();
            Check(ini.good(), "write duplicate deep sensitivity entries");
        }
        Check(LoadZoomConfigFromPath(config.Path()) && g_zoomConfig.sensitivityAtFov1 == -48.5f,
            "the first deep sensitivity entry takes precedence");
    }

    void TestWorkerClosing()
    {
        HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE completed = nullptr;
        std::thread starter([&] {
            completed = StartupThread();
            SetEvent(ready);
            WaitForSingleObject(release, 3000);
        });
        const bool waiting = WaitForSingleObject(ready, 2000) == WAIT_OBJECT_0 &&
            completed && !StartupComplete(completed, 0) && !StartupComplete(nullptr, 0);
        SetEvent(release);
        starter.join();
        Check(waiting,
            "an unfinished or unreadable startup is never treated as complete");
        Check(StartupComplete(completed, 0), "confirmed completion permits the worker to proceed");
        CloseHandle(ready);
        CloseHandle(release);
        CloseHandle(completed);
        GameWindowLifetime lifetime;
        const auto host = CreateWindowExW(0, L"STATIC", nullptr, WS_POPUP, 0, 0, 50, 50, nullptr, nullptr, nullptr, nullptr);
        Check(host && !lifetime.Ended(nullptr, 1) && !lifetime.Ended(host, 2) && !lifetime.Ended(nullptr, 5000),
            "idle startup and a still valid hidden window do not trigger shutdown");
        DestroyWindow(host);
        Check(!lifetime.Ended(nullptr, 5010) && !lifetime.Ended(nullptr, 5759) && lifetime.Ended(nullptr, 5760),
            "destruction without a replacement ends the worker even without WM_QUIT");
        Check(ClaimWorker() == 1 && ClaimWorker() == 2, "a running worker is reused without a second startup");
        MarkWorkerClosing();
        Check(ClaimWorker() == 3 && ClaimWorker() == 3, "pending restoration stays closing until unload");
        InterlockedExchange(&g_workerState, WorkerIdle);
    }

    void TestMenuStartup()
    {
        const HWND game = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP,
            -480, -90, 640, 360, nullptr, nullptr, nullptr, nullptr);
        const auto foreground = GetForegroundWindow();
        const auto dpi = GetThreadDpiAwarenessContext();
        g_workerActive = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        Check(game && g_workerActive && ClaimWorker() == 1, "start a session with a hidden test owner");
        MenuOverlay overlay;
        int attempts = 0;
        const auto unavailable = [&]
        {
            ++attempts;
            return overlay.Prepare(game, [](IDXGIDevice*, REFIID, void**) -> HRESULT { return E_ACCESSDENIED; });
        };
        const auto signaled = [] { return WaitForSingleObject(g_workerActive, 0) == WAIT_OBJECT_0; };
        MenuStartup failed{10000};
        Check(failed.Poll(0, true, true, false, unavailable) && !signaled() &&
            failed.composition == E_ACCESSDENIED && !overlay.Window() &&
            failed.Poll(249, true, true, false, unavailable) && attempts == 1 &&
            failed.Poll(250, true, true, false, unavailable) && attempts == 2 &&
            !failed.Poll(10000, true, true, false, unavailable) && !signaled() &&
            g_workerState == WorkerClosing && !overlay.Window(),
            "a rejected compositor never advertises startup and enters checked shutdown at the deadline");

        InterlockedExchange(&g_workerState, WorkerIdle);
        Check(ClaimWorker() == 1, "retry after the failed session is released");
        MenuStartup retry{10000};
        const auto prepare = [&] { return overlay.Prepare(game); };
        Check(retry.Poll(0, true, true, false, unavailable) && !signaled() &&
            retry.Poll(250, true, false, false, prepare) && !signaled() &&
            retry.Poll(251, true, true, false, prepare) && signaled() && overlay.Prepared(game) &&
            !IsWindowVisible(overlay.Window()) && !overlay.HasSurface() && !overlay.HasNotice() &&
            GetForegroundWindow() == foreground && AreDpiAwarenessContextsEqual(dpi, GetThreadDpiAwarenessContext()),
            "a hidden transparent commit confirms readiness without gameplay, focus or DPI changes");
        const auto popup = overlay.Window();
        ShowWindow(game, SW_SHOWMINNOACTIVE);
        Check(retry.Poll(20000, true, true, overlay.Prepared(game), unavailable) && signaled() &&
            overlay.Window() == popup && !IsWindowVisible(popup) && attempts == 3,
            "a minimized owner retains its verified composition target without another probe");
        ShowWindow(game, SW_SHOWNOACTIVATE);
        Check(retry.Poll(20100, true, false, overlay.Prepared(game), prepare) && !signaled() &&
            retry.Poll(20101, true, true, overlay.Prepared(game), prepare) && signaled() && overlay.Window() == popup,
            "a temporary input outage suspends reuse without discarding the checked target");
        auto image = std::make_shared<MenuPixels>();
        image->width = 640;
        image->height = 360;
        image->bgra.resize(640 * 360 * 4);
        Check(overlay.Present(game, image, 1, 0, [] { return true; }) == S_OK && overlay.Window() == popup &&
            overlay.VisibleMenu(), "the first real menu reuses the prepared device and target");
        overlay.Clear();
        Check(overlay.Prepared(game) && !overlay.HasSurface() && !IsWindowVisible(popup) && !overlay.Artwork(),
            "an idle menu retains its hidden target without keeping the full-size artwork");
        overlay.Hide();
        Check(retry.Poll(21000, true, true, false, unavailable) && !signaled() &&
            retry.Poll(21250, true, true, false, prepare) && signaled(),
            "losing the target revokes reuse until a fresh hidden commit succeeds");
        MarkWorkerClosing();
        overlay.Hide();
        DestroyWindow(game);
        CloseHandle(std::exchange(g_workerActive, nullptr));
        InterlockedExchange(&g_workerState, WorkerIdle);
    }

    void TestNoticePresentation()
    {
        NoticeSession session;
        Check(!session.TryPublish(false) && !session.animation.announced && session.retryAt != 0,
            "an unprepared painter leaves startup available for a later attempt");
        auto stale = std::make_shared<NoticePixels>();
        stale->animation.Update(true, false, 1);
        stale->presentationTimed = true;
        session.animation = stale->animation;
        session.gate = CreateMutexW(nullptr, TRUE, nullptr);
        std::atomic_store(&menupresent::noticePixels, std::shared_ptr<const NoticePixels>(stale));
        session.Startup(false);
        Check(!session.animation.announced && !session.gate && !std::atomic_load(&menupresent::noticePixels),
            "focus loss before presentation withdraws the pending banner without consuming it");
        stale->Presented(1, S_OK, S_OK, true, 50);
        auto delayed = std::make_shared<NoticePixels>();
        session.BeginAnimation(*delayed, false, {}, 100);
        delayed->Presented(delayed->Progress(150), S_OK, S_OK, true, 150);
        Check(delayed->Progress(8000) == 1, "a long stall at the leading edge cannot spend the hold");
        delayed->Presented(1, S_OK, S_OK, true, 8000);
        delayed->Presented(1, S_OK, S_OK, true, 8900);
        Check(delayed->Progress(13000) == 1 && delayed->Progress(13440) == 0,
            "a late full banner gets exactly one five-second hold");
        auto pixels = std::make_shared<NoticePixels>();
        pixels->animation.Update(true, false, 100);
        Check(pixels->Progress(600) == 1, "standalone composition can sample the fully visible startup hold");
        pixels->presentationTimed = true;
        session.animation = pixels->animation;
        const auto edge = pixels->Progress(100);
        pixels->Presented(0, S_OK, S_OK, true, 110);
        pixels->Presented(edge, E_FAIL, S_OK, true, 125);
        pixels->Presented(edge, S_OK, DXGI_STATUS_OCCLUDED, true, 140);
        pixels->Presented(edge, S_OK, E_FAIL, true, 160);
        pixels->Presented(edge, S_OK, S_OK, false, 180);
        session.Observe(pixels);
        Check(!session.animation.announced && pixels->Progress(500) == edge && Notification::Arrival(edge) > .15f && edge < .5f,
            "empty, failed, occluded or background frames cannot consume startup");
        pixels->Presented(edge, S_OK, S_OK, true, 500);
        pixels->Presented(1, S_OK, S_OK, true, 600);
        session.Observe(pixels);
        Check(session.animation.announced && session.animation.start == 500 &&
            pixels->Progress(610) == .25f && pixels->Progress(940) == 1 &&
            pixels->Progress(5940) == 1 && pixels->Progress(6380) == 0,
            "a 400 ms delay preserves one complete slide and five-second hold from the first presentation");
        session.animation.Update(true, true, 800);
        pixels->animation = session.animation;
        std::atomic_store(&menupresent::noticePixels, std::shared_ptr<const NoticePixels>(pixels));
        menupresent::lastFrame.store(0);
        Check(!session.ClosingVisible(900), "no Closing wait without a verified presentation");
        menupresent::lastFrame.store(890);
        Check(session.ClosingVisible(900) && !session.ClosingVisible(1250),
            "a healthy renderer keeps Closing alive and a stale one releases it");
        menupresent::lastFrame.store(1250);
        pixels->Presented(1, E_FAIL, S_OK, true, 1250);
        Check(!session.ClosingVisible(1250), "failed composition ends the presentation wait");
        session.gate = CreateMutexW(nullptr, TRUE, nullptr);
        Check(session.AdvanceClosing(1250, true), "keep the claim until the last banner frame has cleared");
        menupresent::lastClearFrame.store(1260);
        Check(!session.AdvanceClosing(1260, true), "a clear presentation frees the claim for ERROR");
        session.gate = CreateMutexW(nullptr, TRUE, nullptr);
        Check(!session.AdvanceClosing(1800, true), "a missing renderer cannot keep the claim");
        std::atomic_store(&menupresent::noticePixels, std::shared_ptr<const NoticePixels>{});
        menupresent::lastClearFrame.store(0);
        menupresent::lastFrame.store(0);
    }

    void TestResumedEntrance()
    {
        using namespace menupresent;
        NoticeSession session(nullptr);
        auto partial = std::make_shared<NoticePixels>();
        Check(session.Acquire() == NoticeSession::Claim::Owned, "claim a private startup gate");
        session.PublishClaimed(partial, false, 100);
        partial->Presented(partial->Progress(150), S_OK, S_OK, true, 150);
        partial->Presented(partial->Progress(240), S_OK, S_OK, true, 240);
        lastFrame.store(0);
        session.Startup(false);
        Check(session.animation.announced && session.resumeEntrance && !session.gate &&
            !std::atomic_load(&noticePixels), "interrupt a visible entrance and release its gate without replay");
        if (g_menuPainter.Ready()) session.Startup(true);
        else
        {
            Check(session.Acquire() == NoticeSession::Claim::Owned, "reclaim the startup gate without game fonts");
            session.PublishClaimed(std::make_shared<NoticePixels>(), false, 260);
        }
        const auto resumed = std::atomic_load(&noticePixels);
        Check(resumed && resumed != partial && session.gate && !session.resumeEntrance &&
            resumed->firstPresented == 150 && resumed->Progress(260) == .25f &&
            resumed->Progress(260) > partial->Displayed(), "resume the original entrance on a fresh foreground frame");
        partial->Presented(1, S_OK, S_OK, true, 370);
        Check(!resumed->firstFull && resumed->Progress(8000) == 1, "late stale frames cannot spend the hold");
        resumed->Presented(1, S_OK, S_OK, true, 8000);
        Check(resumed->Progress(13000) == 1 && resumed->Progress(13440) == 0,
            "resuming after a long interruption still gives the full message five seconds");
        session.Withdraw(13440);
        session.Startup(true);
        Check(!session.gate && !std::atomic_load(&noticePixels), "completed startup stays consumed");
    }

    void TestClosingGateContention()
    {
        using namespace menupresent;
        const auto name = L"Local\\BedrockLocalToolkit-Test-Notice-" + std::to_wstring(GetCurrentProcessId());
        const HANDLE owner = CreateMutexW(nullptr, TRUE, name.c_str());
        Check(owner && GetLastError() != ERROR_ALREADY_EXISTS, "create a private ERROR gate");
        NoticeSession session(name.c_str());
        auto closing = std::make_shared<NoticePixels>();
        // A Windows mutex is recursive for its owner. Run the competing
        // requests on a different thread with a simulated presentation clock.
        std::async(std::launch::async, [&]
        {
            lastFrame.store(1000);
            Check(session.QueueClosing(closing, 1000) && session.pendingClosing && !session.gate &&
                !std::atomic_load(&noticePixels), "Closing stays pending while ERROR owns the gate");
            const auto deadline = session.closingDeadline;
            Check(!session.QueueClosing(closing, 1020) && session.closingDeadline == deadline &&
                session.AdvanceClosing(1040, true) && session.retryAt == 1050,
                "repeated requests cannot restart the wait or defeat the retry interval");
            for (ULONGLONG now = 1050; now <= 6400; now += 50)
            {
                lastFrame.store(now);
                Check(session.AdvanceClosing(now, true) && session.pendingClosing && !session.gate &&
                    !std::atomic_load(&noticePixels), "healthy frames wait without overlapping ERROR");
            }
            NoticeSession timeout(name.c_str());
            Check(timeout.QueueClosing(closing, 6400), "queue against a permanently occupied gate");
            lastFrame.store(12399);
            Check(timeout.AdvanceClosing(12399, true) && !timeout.AdvanceClosing(12400, true) &&
                !timeout.pendingClosing && !timeout.gate && !timeout.QueueClosing(closing, 12401),
                "six seconds bounds contention even between retry ticks");
            for (const bool foreground : {false, true})
            {
                NoticeSession stopped(name.c_str());
                lastFrame.store(1000);
                Check(stopped.QueueClosing(closing, 1000) &&
                    !stopped.AdvanceClosing(foreground ? 1300 : 1010, foreground) &&
                    !stopped.pendingClosing && !stopped.gate,
                    "focus loss or a stale presenter cancels a pending close immediately");
            }
            lastFrame.store(0);
            NoticeSession missing(name.c_str());
            Check(!missing.QueueClosing(closing, 1000) && !missing.pendingClosing &&
                !missing.gate && !std::atomic_load(&noticePixels), "a missing renderer never waits on ERROR");
        }).get();
        Check(ReleaseMutex(owner), "ERROR releases its gate after a competing animation");
        lastFrame.store(6440);
        Check(session.AdvanceClosing(6440, true) && session.pendingClosing &&
            session.AdvanceClosing(6450, true) && !session.pendingClosing && session.gate &&
            std::atomic_load(&noticePixels) == closing && closing->animation.kind == Notice::Closing &&
            closing->animation.start == 6450, "the first free retry starts one complete Closing timeline");
        lastFrame.store(12320);
        Check(session.AdvanceClosing(12320, true) && closing->Progress(6890) == 1 &&
            closing->Progress(11890) == 1 && closing->Progress(12320) > 0 &&
            !session.TryPublish(true) && closing->animation.start == 6450,
            "gate contention consumes none of the slide, hold or dismissal");
        Check(session.AdvanceClosing(12330, true) && session.gate && !std::atomic_load(&noticePixels),
            "the last Closing frame still owns the gate");
        lastClearFrame.store(12340);
        Check(!session.AdvanceClosing(12340, true) && !session.gate && !session.pendingClosing,
            "a clear presentation frees the gate for subsequent notices");
        CloseHandle(owner);
        lastFrame.store(0);
        lastClearFrame.store(0);
    }

    void TestInterruptedStartup()
    {
        for (const int gap : {141, 156, 234})
        for (const bool exiting : {false, true})
        {
            NoticeSession session;
            auto startup = std::make_shared<NoticePixels>();
            session.BeginAnimation(*startup, false, {}, 100);
            const float edge = startup->Progress(200);
            startup->Presented(edge, S_OK, S_OK, true, 200, 1);
            const ULONGLONG shownAt = exiting ? 5500 : 200;
            if (exiting) startup->Presented(.4f, S_OK, S_OK, true, shownAt, 4);
            const float shown = exiting ? .4f : edge;
            startup->Presented(1, S_OK, E_FAIL, true, shownAt + 1, 5);
            startup->Presented(1, S_OK, S_OK, false, shownAt + 2, 6);
            startup->Presented(1, S_OK, DXGI_STATUS_OCCLUDED, true, shownAt + 3, 7);
            startup->Presented(1, E_FAIL, S_OK, true, shownAt + 4, 8);
            startup->Presented(1, S_OK, S_OK, true, shownAt + 5, 1);
            auto closing = std::make_shared<NoticePixels>();
            const double now = double(shownAt + gap);
            session.BeginAnimation(*closing, true, startup, now);
            const auto start = session.animation.start;
            Check(closing->outgoing == startup && session.animation.outgoing == shown &&
                std::abs(closing->Progress(now) - shown) < .00001f && closing->Progress(now + 10) < shown &&
                closing->Progress(start) == 0 && closing->Progress(start + 110) == .25f &&
                start + session.animation.Duration() <= now + 6320,
                "F10 dismisses from the last successful foreground progress before a bounded Closing slide");
        }
        NoticeSession session;
        auto pending = std::make_shared<NoticePixels>();
        session.BeginAnimation(*pending, false, {}, 100);
        auto closing = std::make_shared<NoticePixels>();
        session.BeginAnimation(*closing, true, pending, 300);
        Check(!closing->outgoing && closing->animation.start == 300 && closing->Progress(300) == 0,
            "an unpresented startup cannot flash during detach");
    }

    MenuInput FixtureInput(float offset, float opacity, const View* outgoing = nullptr)
    {
        const auto width = g_menuSize.cx, height = g_menuSize.cy;
        return {std::make_shared<MenuGeometry>(g_menuSession, width, height, MenuView(),
            Layout(width, height, g_menuNavigation, g_menuScroll, offset), g_homeMotion,
            offset, !g_menuEditing, outgoing), opacity};
    }

    MenuInput FixtureInput()
    {
        return FixtureInput(g_displayedPage ? g_displayedPage->offset : 0, menuOpacity.load());
    }

    menupresent::MenuFrame FixtureFrame(const MenuInput& input, uint64_t serial)
    {
        auto bitmap = std::make_shared<MenuPixels>();
        bitmap->geometry = input.geometry;
        return {std::move(bitmap), input.opacity, serial};
    }

    std::shared_ptr<const MenuPixels> PrepareFixtureBitmap()
    {
        auto bitmap = std::make_shared<MenuPixels>();
        bitmap->geometry = FixtureInput().geometry;
        bitmap->state = std::make_shared<MenuState>(MenuState{*g_displayedPage, g_outgoingPage,
            g_switchMotion, g_menuFrameTime, g_switchesMoving, g_menuHasSelection, g_menuKeyboardSelection,
            g_menuScrollVelocity, g_menuScrollRevision});
        std::atomic_store(&menupresent::pixels, std::shared_ptr<const MenuPixels>(bitmap));
        menupresent::drawing.store(true);
        return bitmap;
    }

    void PresentFixtureBitmap()
    {
        menupresent::presentedMenu.Complete(menupresent::presentedMenu.Begin(), S_OK, S_OK, true);
    }

    // Isolated control tests supply the exact layout used for their synthetic press.
    void UseFixtureMouse(MenuMouseEvent event)
    {
        event.input = FixtureInput();
        UseMenuMouseEvent(event);
    }

    void TestPresentationClock()
    {
        using namespace menupresent;
        PresentedMenu presentation;
        const auto oldPixels = std::atomic_load(&pixels);
        const auto oldDrawing = drawing.exchange(true);
        const auto oldOpacity = menuOpacity.exchange(1);
        for (const float direction : {-1.f, 1.f})
        {
            auto session = presentation.Reset();
            View view;
            view.navigation.Show(direction < 0 ? Page::Home : Page::Zoom);
            Layout layout(1280, 720, view.navigation);
            auto bitmap = std::make_shared<MenuPixels>();
            bitmap->geometry = std::make_shared<MenuGeometry>(session, 1280, 720, view, layout,
                HomeMotion{}, direction, true, nullptr);
            bitmap->background.resize(1);
            bitmap->slide = {direction, 0, 500 + direction, 150};
            std::atomic_store(&pixels, std::shared_ptr<const MenuPixels>(bitmap));
            presentation.Complete(presentation.Begin(0), S_OK, E_FAIL, true, 0);
            float previous = 2;
            for (int i = 0; i <= 9; ++i)
            {
                const double now = 500 + i * (1000. / 60);
                const auto rendered = presentation.Begin(now);
                Check(rendered.bitmap == bitmap && rendered.offset &&
                    std::abs(*rendered.offset) < previous &&
                    std::abs(*rendered.offset - direction * std::pow(1. - i / 9., 3)) < .00001,
                    "60 Hz presents reuse one bitmap and sample the mirrored curve after first success");
                previous = std::abs(*rendered.offset);
                presentation.Complete(rendered, S_OK, S_OK, true, now);
                const auto input = presentation.Read();
                const auto& rect = direction < 0 ? layout.Find(MenuNametag)->rect : layout.Find(ActivationKey)->rect;
                const int x = int(rect.X + rect.Width / 2 + PageTravel(*rendered.offset) * layout.panel.Width);
                const int y = int(rect.Y + rect.Height / 2);
                Check(input.Offset() == *rendered.offset && (input.Hit(x, y, 1280, 720) >= 0) == (i > 0),
                    "presented motion and hit testing use the same transform");
            }
            bitmap = std::make_shared<MenuPixels>(*bitmap);
            bitmap->slide.start += 50;
            std::atomic_store(&pixels, std::shared_ptr<const MenuPixels>(bitmap));
            presentation.Complete(presentation.Begin(700), S_OK, S_OK, true, 700);
            presentation.Complete(presentation.Begin(775), S_OK, S_OK, true, 775);
            PresentedMenu suspended;
            auto current = std::make_shared<MenuPixels>(*bitmap);
            current->geometry = std::make_shared<MenuGeometry>(suspended.Reset(), 1280, 720, view, layout,
                HomeMotion{}, direction, true, nullptr);
            MenuFrame confirmed{current, .6f, ++menuSerial, direction * .125f};
            suspended.Complete(confirmed, S_OK, S_OK, true);
            Check(suspended.BackgroundFrame().bitmap == current, "focus loss can precede worker suspension");
            MenuFrame last;
            suspended.Reset(&last);
            const auto passive = suspended.BackgroundFrame();
            Check(passive.bitmap == current && passive.offset == confirmed.offset && passive.opacity == confirmed.opacity &&
                !suspended.Read().geometry && !suspended.FirstShown() &&
                !suspended.Complete(passive, S_OK, S_OK, false),
                "the popup handoff retains the displayed image without stale input or recovery");
            auto passivePixels = std::make_shared<MenuPixels>();
            passivePixels->blur = 3;
            suspended.SetPassive(passivePixels, confirmed.opacity);
            Check(suspended.BackgroundFrame().bitmap == passivePixels &&
                suspended.BackgroundFrame().opacity == confirmed.opacity && !suspended.Read().geometry,
                "passive art has no interactive geometry");
            int attempts = 0;
            const auto retry = [&](const MenuFrame& image) -> HRESULT
            {
                Check(image.bitmap == passivePixels && image.opacity == .6f,
                    "retry preserves the suspended opening scale and opacity");
                return ++attempts == 1 ? E_FAIL : S_OK;
            };
            const auto previousResult = drawResult.load();
            Check(suspended.DrawScene({}, true, false, retry) == E_FAIL && drawResult == previousResult &&
                suspended.HasPassive() && suspended.DrawScene({}, true, false, retry) == S_OK && attempts == 2 &&
                !suspended.Read().geometry && !suspended.FirstShown(),
                "passive draw failure preserves foreground readiness, popup and retry");
            Check(suspended.DrawScene({}, true, true, retry) == S_OK && attempts == 3 &&
                !suspended.Read().geometry && suspended.HasPassive(),
                "a startup notice still includes the held menu blur during activation");
            auto startup = std::make_shared<NoticePixels>();
            startup->animation.kind = Notice::Started;
            Check(suspended.RetainNotice(startup) && !suspended.ForegroundNotice(startup).pixels,
                "the first arrival still requires a visible game presentation");
            startup->firstPresented.store(10);
            Check(suspended.RetainNotice(startup), "draw the returning banner over the already retained menu");
            const NoticeSample banner{startup, .84f, {640, 360}, true};
            const auto bannerSerial = ++menuSerial;
            suspended.ConfirmNotice(bannerSerial, banner, true);
            suspended.ConfirmNotice(bannerSerial - 1, {}, false);
            Check(suspended.ForegroundNotice(startup) == banner && !suspended.Read().geometry &&
                !suspended.ForegroundNotice({}).pixels, "use the verified notice before the first interactive return");
            suspended.ConfirmNotice(++menuSerial, banner, false);
            Check(!suspended.ForegroundNotice(startup).pixels, "failed or occluded presentation clears the correction");
            Check(suspended.RetainNotice(startup), "a missing sample cannot change the surface for the next notice");
            const auto retryBanner = NoticeSample{startup, .84f, {640, 360}, suspended.RetainNotice(startup)};
            suspended.ConfirmNotice(++menuSerial, retryBanner, true);
            const auto resumed = suspended.Reset(nullptr, true);
            Check(suspended.ForegroundNotice(startup) == banner, "resuming preserves confirmed banner progress");
            Check(suspended.BackgroundFrame().bitmap == passivePixels && !suspended.Read().geometry &&
                !suspended.Complete(confirmed, S_OK, S_OK, true),
                "the passive image spans resume without accepting stale completions");
            auto fresh = std::make_shared<MenuPixels>(*current);
            fresh->geometry = std::make_shared<MenuGeometry>(resumed, 1280, 720, view, layout,
                HomeMotion{}, direction, true, nullptr);
            MenuFrame first{fresh, confirmed.opacity, ++menuSerial, confirmed.offset};
            Check(!suspended.Complete(first, S_OK, E_FAIL, true) && suspended.HasPassive() &&
                !suspended.Read().geometry, "a failed return cannot grant input");
            first.serial = ++menuSerial;
            Check(!suspended.Submit(first, S_OK, S_OK, false) && !suspended.Submit(first, E_FAIL, S_OK, true) &&
                !suspended.Submit(first, S_OK, E_FAIL, true) && !suspended.Take().bitmap,
                "only successful foreground gameplay permits a new sharp image");
            Check(suspended.Submit(first, S_OK, S_OK, true) && !suspended.Submit(confirmed, S_OK, S_OK, true) &&
                !suspended.Read().geometry && suspended.HasPassive(), "a queued frame cannot grant input");
            const auto target = suspended.Take();
            Check(suspended.Complete(target, S_OK, S_OK, true) && !suspended.HasPassive() &&
                suspended.RetainNotice(startup) &&
                suspended.Read().geometry == fresh->geometry && suspended.Read().Offset() == *first.offset,
                "only the first successful slide is visible and interactive even with the next frame delayed");

            for (const HRESULT status : {HRESULT(E_FAIL), HRESULT(DXGI_STATUS_OCCLUDED)})
            {
                suspended.ConfirmNotice(++menuSerial, banner, status == S_OK);
                Check(!suspended.HasPassive() && !suspended.ForegroundNotice(startup).pixels &&
                    suspended.RetainNotice(startup),
                    "loss of the notice after interactive return must not route it behind the avatar");
                const auto next = NoticeSample{startup, .93f, {640, 360}, suspended.RetainNotice(startup)};
                suspended.ConfirmNotice(++menuSerial, next, true);
                Check(suspended.ForegroundNotice(startup).retained,
                    "the next successful frame restores the banner on the same surface");
            }
            first.serial = ++menuSerial;
            Check(suspended.Submit(first, S_OK, S_OK, true), "accept a fresh foreground frame");
            suspended.Reset(&last);
            Check(!suspended.ForegroundNotice(startup).pixels && !suspended.Take().bitmap &&
                !suspended.Submit(first, S_OK, S_OK, true) &&
                !suspended.Read().geometry && suspended.Opacity() == OpeningAlpha(first.opacity),
                "suspension retires the queued game frame while retaining the last committed opacity");

            const auto frozen = presentation.Freeze(session);
            Check(frozen.offset == direction * .125f && presentation.Begin(900).offset == frozen.offset,
                "closing retains the displayed page transform after the animation deadline");
        }
        std::atomic_store(&pixels, oldPixels);
        drawing.store(oldDrawing);
        menuOpacity.store(oldOpacity);
    }

    void TestCommittedMenuBlur()
    {
        using namespace menupresent;
        PresentedMenu presentation;
        auto session = presentation.Reset();
        View view;
        view.navigation.Show(Page::Home);
        Layout layout(640, 360, view.navigation);
        const auto makeFrame = [&](float opacity, float blur = 8)
        {
            auto image = std::make_shared<MenuPixels>();
            image->geometry = std::make_shared<MenuGeometry>(session, 640, 360, view, layout,
                HomeMotion{}, 0, true, nullptr);
            image->blur = blur;
            return MenuFrame{image, opacity, ++menuSerial};
        };
        const auto blurFor = [&](const MenuFrame& candidate, bool allowHeld = false, bool notice = false)
        {
            float strength = 0;
            bool called = false;
            const auto render = [&](const MenuFrame& scene)
            {
                called = true;
                const FrameBlur blur(scene.bitmap.get(), scene.opacity, notice);
                strength = blur.scene;
                Check(blur.notice == (notice ? kNoticeBlur : 0), "the notice blur is independent of the menu");
                return S_OK;
            };
            Check(presentation.DrawScene(candidate, allowHeld, notice, render) == S_OK &&
                called == (notice || strength > 0), "zero scene blur skips the effect without skipping a notice");
            return strength;
        };
        const auto first = makeFrame(.25f);
        Check(blurFor(first) == 0 && presentation.Submit(first, S_OK, S_OK, true) &&
            presentation.Complete(presentation.Take(), S_OK, S_OK, true),
            "an unconfirmed opening cannot blur the game");
        const auto later = makeFrame(.875f);
        const auto lastGameBlur = blurFor(later);
        Check(lastGameBlur == 8 * OpeningAlpha(.25f) && presentation.Submit(later, S_OK, S_OK, true) &&
            blurFor(later, false, true) == 8 * OpeningAlpha(.25f) && presentation.Read().opacity == first.opacity,
            "the second successful game frame keeps the visible pose while its worker commit is delayed");
        // No subsequent presentation can repair the game buffer after focus loss.
        MenuFrame held;
        session = presentation.Reset(&held);
        Check(!presentation.Take().bitmap && held.bitmap == first.bitmap && held.opacity == first.opacity &&
            lastGameBlur == FrameBlur(held.bitmap.get(), held.opacity, false).scene &&
            !presentation.Complete(later, S_OK, S_OK, true),
            "discarding the queued sample leaves the stopped game and sharp artwork at the same opening pose");
        Check(blurFor({}, true) == 8 * OpeningAlpha(.25f) && blurFor({}, false, true) == 0,
            "a suspended page blurs verified gameplay only");
        session = presentation.Reset(nullptr, true);
        const auto resumed = makeFrame(.75f);
        Check(blurFor(resumed) == 8 * OpeningAlpha(.25f) && !presentation.Submit(resumed, S_OK, DXGI_STATUS_OCCLUDED, true) &&
            blurFor(resumed) == 8 * OpeningAlpha(.25f) && presentation.Complete(resumed, S_OK, S_OK, true),
            "resuming or failing a presentation cannot advance the held blur");
        const auto previous = std::atomic_load(&pixels);
        const auto opacity = menuOpacity.load();
        auto fade = presentation.Freeze(session);
        fade.serial = ++menuSerial;
        fade.opacity = .375f;
        Check(blurFor(fade) == 8 * OpeningAlpha(.75f) && presentation.Submit(fade, S_OK, S_OK, true),
            "a frozen closing bitmap retains its visible blur after its input session expires");
        presentation.Complete(presentation.Take(), S_OK, S_OK, true);
        Check(!presentation.Read().geometry && blurFor(fade) == 8 * OpeningAlpha(.375f) && blurFor({}, true) == 0,
            "the next foreground fade uses the committed lower opacity without restoring input");
        fade.serial = ++menuSerial;
        fade.opacity = .125f;
        Check(presentation.Submit(fade, S_OK, S_OK, true) && presentation.Reopen() == .375f &&
            !presentation.Take().bitmap, "a reversal discards an uncommitted fade");
        const auto sharp = makeFrame(.5f, 0);
        Check(blurFor(sharp) == 8 * OpeningAlpha(.375f) && presentation.Complete(sharp, S_OK, S_OK, true) &&
            blurFor(sharp) == 0 && blurFor(sharp, false, true) == 0,
            "the zero setting leaves the scene sharp as soon as its artwork commits");
        presentation.Reset();
        Check(blurFor({}, true) == 0, "dismissal leaves no stale blur");
        std::atomic_store(&pixels, previous);
        menuOpacity.store(opacity);
    }

    void TestMovingNotice()
    {
        using namespace menupresent;
        PresentedMenu presentation;
        auto startup = std::make_shared<NoticePixels>();
        startup->animation.Update(true, false, 0);
        const auto session = presentation.Reset();
        View view;
        view.navigation.Show(Page::Home);
        Layout layout(640, 360, view.navigation);
        auto menu = std::make_shared<MenuPixels>();
        menu->geometry = std::make_shared<MenuGeometry>(session, 640, 360, view, layout,
            HomeMotion{}, 0, true, nullptr);
        MenuFrame sample{menu, .02f, ++menuSerial};
        Check(presentation.RetainNotice(startup) && !presentation.ForegroundNotice(startup).pixels,
            "standalone startup awaits the verified foreground frame");
        const NoticeSample original{startup, .35f, {640, 360}, presentation.RetainNotice(startup)};
        presentation.ConfirmNotice(sample.serial, original, false);
        Check(!presentation.ForegroundNotice(startup).pixels && !startup->firstPresented,
            "an occluded first frame cannot transfer the startup clock");
        sample.serial = ++menuSerial;
        presentation.ConfirmNotice(sample.serial, original, true);
        auto shown = presentation.ForegroundNotice(startup);
        Check(shown == original && !startup->firstPresented, "a game presentation alone cannot start the hold");
        shown.Committed(E_FAIL, true, 1);
        Check(!startup->firstPresented && startup->failed, "a failed overlay cannot start startup");
        sample.serial = ++menuSerial;
        presentation.ConfirmNotice(sample.serial, original, true);
        shown = presentation.ForegroundNotice(startup);
        shown.Committed(S_OK, false, 2);
        Check(!startup->firstPresented, "a background overlay cannot start startup");
        sample.serial = ++menuSerial;
        presentation.ConfirmNotice(sample.serial, original, true);
        shown = presentation.ForegroundNotice(startup);
        shown.Committed(S_OK, true, 3);
        Check(startup->firstPresented == 3 && !startup->failed && presentation.Submit(sample, S_OK, S_OK, true) &&
            presentation.Complete(presentation.Take(), S_OK, S_OK, true) &&
            presentation.ForegroundNotice(startup) == shown && shown.retained,
            "a visible first banner belongs to the same surface before and after the first Home commit");
        // Delay the next surface commit through multiple game frames.
        for (const float progress : {.52f, .8f, 1.f, .94f, .7f})
        {
            sample.serial = ++menuSerial;
            const NoticeSample banner{startup, progress, {640, 360}, presentation.RetainNotice(startup)};
            Check(banner.retained && presentation.Submit(sample, S_OK, S_OK, true),
                "ordinary notice motion never goes behind a committed Home page");
            presentation.ConfirmNotice(sample.serial, banner, true);
            Check(shown.retained && startup->Displayed() == original.progress &&
                presentation.ForegroundNotice(startup).retained,
                "every delayed frame keeps the complete last committed banner");
        }
        Check(presentation.Take().serial == sample.serial && presentation.ForegroundNotice(startup).progress == .7f,
            "the worker catches up to the latest coalesced notice and frame");
        auto closing = std::make_shared<NoticePixels>();
        closing->animation.kind = Notice::Closing;
        closing->firstPresented.store(10);
        Check(!presentation.RetainNotice(closing) && !presentation.ForegroundNotice(closing).pixels,
            "ordinary Closing does not inherit a startup sample");
        presentation.Reset();
        Check(presentation.RetainNotice(startup) && presentation.ForegroundNotice(startup).progress == .7f,
            "menu dismissal preserves the sharp banner");
        MenuFrame parked;
        presentation.Reset(&parked, false, true);
        Check(presentation.ForegroundNotice(startup).retained && !presentation.Read().geometry,
            "a native Minecraft screen keeps its foreground notice without menu input");
        closing->outgoing = startup;
        Check(presentation.RetainNotice(closing) && presentation.ForegroundNotice(closing).progress == .7f,
            "interruption preserves the outgoing startup surface until the first Closing frame");
        presentation.ConfirmNotice(++menuSerial, {}, false);
        Check(!presentation.ForegroundNotice(startup).pixels && !presentation.RetainNotice({}),
            "withdrawal clears the visible sample");
    }

    void TestPresentedMenuInput()
    {
        using namespace menupresent;
        TemporaryToolkitConfig config;
        const auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        const int previousBlur = g_menuBlur;
        for (const int width : {640, 1280, 1920})
        for (const float opacity : {.35f, 1.f})
        {
            ClearMenuFrame();
            g_menuOpen.store(true);
            drawing.store(true);
            const int height = width * 9 / 16;
            g_menuSize = {width, height};
            g_menuNavigation.Show(Page::General);
            g_menuBlur = 3;
            config.Set(L"ClientMenu", L"BackgroundBlurStrength", L"3");
            SetMenuScroll(0);
            View home;
            const auto visible = FixtureInput(.25f, opacity, &home);
            const auto next = FixtureInput(.15f, 1, &home);
            Check(!presentedMenu.Complete(FixtureFrame(visible, ++menuSerial), S_OK, E_FAIL, true) &&
                !presentedMenu.Complete(FixtureFrame(visible, ++menuSerial), S_OK, S_OK, false) &&
                !presentedMenu.Complete(FixtureFrame(visible, ++menuSerial), E_FAIL, S_OK, true) &&
                !presentedMenu.Read().geometry, "only a successful foreground presentation enables hit testing");
            const auto stale = ++menuSerial;
            Check(presentedMenu.Complete(FixtureFrame(visible, ++menuSerial), S_OK, S_OK, true),
                "the presented frame publishes clickable geometry");
            g_displayedPage = MenuPage{MenuView(), 0, .15f};
            g_pageSlide = {.15f, 0, ZoomTimeMs(), 22.5};
            menuOpacity.store(1);
            const auto& layout = visible.geometry->layout;
            const auto track = RowParts(layout.Find(BlurStrength)->rect, BlurStrength).track;
            const auto screen = [opacity](float coordinate, int extent)
            {
                return int(std::lround(extent * .5f + (coordinate - extent * .5f) * MenuScale(opacity)));
            };
            const int x = screen(track.X + track.Width * 3 / 8, width);
            const int y = screen(track.Y + track.Height / 2, height);
            const auto avatar = layout.Find(Avatar)->rect;
            const int ax = screen(avatar.X + avatar.Width / 2, width);
            const int ay = screen(avatar.Y + avatar.Height / 2, height);
            const auto press = presentedMenu.Read();
            Check(press.Hit(ax, ay, width, height) == 0 && (opacity == 1 || next.Hit(ax, ay, width, height) != 0) &&
                press.Hit(ax, ay, width + 1, height) < 0 && press.Hit(x, y, width, height) == 3,
                "cursor follows the visible avatar and slider even after the worker prepares a new offset");
            const auto revision = g_settingsRevision.load();
            QueueMenuMouse({MenuMouseEvent::Left, x, y, 0, press});
            Check(presentedMenu.Complete(FixtureFrame(next, ++menuSerial), S_OK, S_OK, true) &&
                !presentedMenu.Complete(FixtureFrame(visible, stale), S_OK, S_OK, true) &&
                presentedMenu.Read().geometry == next.geometry, "a late callback cannot rewind cursor geometry");
            DrainMenuMouse();
            Check(g_menuDrag && g_menuBlur == 3 && LoadMenuBlur(config.Path()) == 3 &&
                g_settingsRevision.load() == revision && g_pageSlide.from == .25f &&
                g_menuVisibility.from == opacity && g_outgoingPage && !g_menuMouseEvents[0].input.geometry,
                "a queued thumb grab freezes its presented offset and scale without writing a value");
            const int step = int(std::lround(track.Width * MenuScale(opacity) / 8));
            QueueMenuMouse({MenuMouseEvent::LeftUp, x + step, y, 0, presentedMenu.Read()});
            DrainMenuMouse();
            Check(!g_menuDrag && LoadMenuBlur(config.Path()) == 4 && g_pageSlide.to == 0,
                "release uses displacement from the captured track and resumes the slide");
            g_menuSession = presentedMenu.Reset();
            Check(!presentedMenu.Complete(FixtureFrame(visible, ++menuSerial), S_OK, S_OK, true) &&
                !presentedMenu.Read().geometry, "a closed session cannot republish its geometry");
            UseMenuMouseEvent({MenuMouseEvent::Left, x, y, 0, press});
            Check(!g_menuDrag && g_menuBlur == 4, "a queued press cannot cross a menu session boundary");
            CloseMenu();
        }
        g_menuBlur = previousBlur;
        g_toolkitConfigPath = previousPath;
        g_menuNavigation.Show(Page::Home);
        g_pageSlide = {};
        menuOpacity.store(1);
    }

    void TestMenuFocusRecovery()
    {
        using namespace menupresent;
        using screens::State;
        const auto previousFrame = lastFrame.exchange(100);
        const HWND game = CreateWindowExW(0, L"STATIC", L"Menu focus test", WS_POPUP,
            0, 0, 640, 360, nullptr, nullptr, nullptr, nullptr);
        Check(game != nullptr, "create a hidden game window for the focus test");
        const auto previousWindow = window.exchange(game);
        for (const auto page : {Page::Home, Page::Zoom})
        {
            ClearMenuFrame();
            g_menuSize = {640, 360};
            g_menuOpen.store(true);
            Check(GetGameWindow() == game && !MenuFocused(game) && !MenuCapturesInput(),
                "a hidden game retains its window identity without capturing input");
            g_menuNavigation = {page, page == Page::Zoom ? 9 : 2};
            const auto selected = g_menuNavigation.Selected();
            g_menuHasSelection = g_menuKeyboardSelection = true;
            g_menuEditing = page == Page::Zoom;
            g_menuEditValue = L"1.";
            const float scroll = page == Page::Zoom ? 74.5f : 0;
            SetMenuScroll(scroll);
            CommitMenuPage({MenuView(), scroll, 0});
            menuOpacity.store(1);
            for (int cycle = 0; cycle < 3; ++cycle)
            {
                PrepareFixtureBitmap();
                PresentFixtureBitmap();
                const auto old = presentedMenu.Read();
                g_menuKeysPending = {VK_ESCAPE};
                g_menuKeysDown[VK_LEFT] = g_menuKeysCaptured[VK_LEFT] = true;
                QueueMenuMouse({MenuMouseEvent::Left, 100, 100, 0, old});
                Check(!MenuHostAvailable(false, State::Gameplay, true, 200) && g_menuOpen && g_menuSuspended &&
                    !drawing && !presentedMenu.Read().geometry && g_menuKeysPending.empty() && !g_menuMouseCount &&
                    ObserveMenuKey(VK_LEFT, true) == MenuKeyEvent::Pass &&
                    ObserveMenuKey(VK_LEFT, false) == MenuKeyEvent::Pass,
                    "focus loss retires input even if gameplay and the last frame still look ready");
                Check(!MenuHostAvailable(true, State::Gameplay, true, 300) &&
                    !MenuHostAvailable(false, State::Uncertain, false, 5000) &&
                    !MenuHostAvailable(true, State::Uncertain, false, 9000) && g_menuOpen && g_menuSuspended,
                    "stale frames cannot resume the menu and background time cannot expire recovery");
                Check(!MenuHostAvailable(true, State::Uncertain, true, 9100), "uncertain return stays hidden");
                ++lastFrame;
                Check(!MenuHostAvailable(true, State::Gameplay, true, 9200),
                    "a foreground frame before gameplay recovery cannot resume the menu");
                resumeFrame.Complete(resumeFrame.Pending(), true, S_OK, true);
                Check(!MenuHostAvailable(true, State::Gameplay, false, 9250) &&
                    MenuHostAvailable(true, State::Gameplay, true, 9300),
                    "resuming requires verified gameplay, input and a new foreground frame");
                BeginMenuDrawing(nullptr);
                Check(g_menuOpen && drawing && !g_menuSuspended && g_menuDirty &&
                    old.geometry->session != g_menuSession && g_menuNavigation.page == page &&
                    g_menuNavigation.Selected() == selected && g_menuHasSelection && g_menuKeyboardSelection &&
                    g_menuScroll == scroll && g_menuEditing == (page == Page::Zoom) && g_menuEditValue == L"1.",
                    "repeated switches preserve selection, scroll and unfinished edits in a fresh input session");
            }
            PrepareFixtureBitmap();
            PresentFixtureBitmap();
            if (page == Page::Zoom)
            {
                ApplyMenuKey('5', true);
                Check(g_menuEditing && g_menuEditValue == L"1.5", "typing continues the resumed edit");
                ApplyMenuKey(VK_ESCAPE, true);
                const auto avatar = presentedMenu.Read().geometry->layout.Find(Avatar)->rect;
                UseFixtureMouse({MenuMouseEvent::Left, int(avatar.X + avatar.Width / 2), int(avatar.Y + avatar.Height / 2)});
                Check(g_menuNavigation.page == Page::Home, "the mouse navigates after resuming");
            }
            else
            {
                ApplyMenuKey(VK_RIGHT, true);
                Check(g_menuNavigation.index == 3, "the keyboard navigates from the retained Home selection");
            }
            Check(!MenuHostAvailable(true, State::Gameplay, false, 9500) && !g_menuOpen,
                "losing the renderer in active gameplay still dismisses immediately");
        }
        g_menuOpen.store(true);
        g_menuEditing = true;
        SuspendMenu();
        Check(!MenuHostAvailable(true, State::Gameplay, false, 100) &&
            !MenuHostAvailable(true, State::Gameplay, false, 1600) &&
            !g_menuOpen && !g_menuEditing && !g_menuSuspended && !drawing,
            "a failed return cannot leave an invisible menu blocking gameplay indefinitely");
        DestroyWindow(game);
        window.store(previousWindow);
        lastFrame.store(previousFrame);
        g_menuNavigation.Show(Page::Home);
        g_menuHasSelection = g_menuKeyboardSelection = false;
        g_menuEditValue.clear();
        SetMenuScroll(0);
    }

    void TestOpeningHomeMotion()
    {
        const auto size = g_menuSize;
        const auto oldMotion = g_homeMotion;
        const auto oldNavigation = g_menuNavigation;
        g_menuNavigation.Show(Page::Home);
        for (const int width : {640, 1920, 3840})
        {
            const int height = width * 9 / 16;
            g_menuSize = {width, height};
            g_homeMotion = {};
            const auto input = FixtureInput(0, .2f);
            const auto& rect = input.geometry->layout.Find(MenuZoom)->rect;
            const POINT pointer{LONG(std::ceil(rect.X + 1)), LONG(rect.Y + rect.Height / 2)};
            const POINT hovered{LONG(width / 2 + (rect.X + rect.Width / 2 - width / 2) * MenuScale(input.opacity)),
                LONG(height / 2 + (rect.Y + rect.Height / 2 - height / 2) * MenuScale(input.opacity))};
            auto future = input;
            future.opacity = 1;
            Check(input.Hit(pointer.x, pointer.y, width, height) != input.geometry->layout.Find(MenuZoom)->index &&
                future.Hit(pointer.x, pointer.y, width, height) == input.geometry->layout.Find(MenuZoom)->index,
                "opening pointer lies inside the future tile only");
            Check(!AdvanceHomeMotion({}, &pointer, width, height, 16) &&
                !AdvanceHomeMotion(input, &pointer, width + 1, height, 16),
                "an unconfirmed or resized page cannot start a hover");
            Check(AdvanceHomeMotion(input, &hovered, width, height, 16) && g_homeMotion.scale[MenuZoom] > 0,
                "a confirmed, partially open Home page animates hover");
            g_homeMotion.Press(MenuZoom, 20);
            Check(AdvanceHomeMotion(input, &hovered, width, height, 32) &&
                AdvanceHomeMotion(input, &hovered, width, height, 48) && g_homeMotion.scale[MenuZoom] < 0,
                "a press contracts before the opening finishes");
            Check(AdvanceHomeMotion(input, &hovered, width, height, 80) &&
                g_homeMotion.scale[MenuZoom] > 0 && g_homeMotion.pressed < 0,
                "the tile rebounds while opening");
            for (int time = 96; time <= 320; time += 16) AdvanceHomeMotion(input, &hovered, width, height, time);
            Check(!AdvanceHomeMotion(input, &hovered, width, height, 336),
                "a settled stationary pointer needs no new raster");
        }
        g_menuSize = size;
        g_homeMotion = oldMotion;
        g_menuNavigation = oldNavigation;
    }

    screens::State GameplayHost() { return screens::State::Gameplay; }

    void TestSuspendedHomeFeedback(HWND game)
    {
        using namespace menupresent;
        const auto valid = [] { return true; };
        const auto previous = g_homeMotion;
        for (const bool pressed : {false, true})
        {
            HomeMotion feedback;
            if (pressed) feedback.Press(MenuZoom, 1);
            feedback.Advance(MenuZoom, 20);
            Check(pressed ? feedback.scale[MenuZoom] < 0 : feedback.scale[MenuZoom] > 0,
                "prepare a visible press or hover");
            for (const bool neutralPending : {false, true})
            {
                ClearMenuFrame();
                g_menuOpen.store(true);
                g_menuNavigation.Show(Page::Home);
                const auto submit = [&](HomeMotion motion, float opacity)
                {
                    g_homeMotion = motion;
                    CommitMenuPage({MenuView(), 0, 0});
                    auto image = std::make_shared<MenuPixels>(*PrepareFixtureBitmap());
                    image->width = 640;
                    image->height = 360;
                    image->blur = float(g_menuBlur);
                    image->bgra.resize(640 * 360 * 4, BYTE{127});
                    Check(presentedMenu.Submit({image, opacity, ++menuSerial}, S_OK, S_OK, true),
                        "submit Home feedback");
                };
                submit(neutralPending ? feedback : HomeMotion{}, .42f);
                UpdateMenuOverlay(game, valid, GameplayHost);
                const auto committed = g_menuOverlay.Artwork();
                submit(neutralPending ? HomeMotion{} : feedback, .81f);
                SuspendMenu();
                Check(g_menuSuspended && !drawing && !presentedMenu.Read().geometry &&
                    !presentedMenu.Take().bitmap && presentedMenu.BackgroundFrame().bitmap == committed &&
                    g_menuVisibility.from == .42f && g_menuOverlay.Opacity() == .42f &&
                    g_homeMotion.pressed < 0 && !g_homeMotion.releaseAt && !g_homeMotion.lastFrame &&
                    !MenuView().scale[MenuZoom], "suspension retires the press and holds the committed panel transform");
                // An unavailable painter exposes whether the cached surface
                // was really invalidated, even if the latest frame was neutral.
                int requests = 0;
                Painter unavailable;
                const auto snapshot = [&] { ++requests; return MenuView(); };
                for (int attempt = 1; attempt <= 2; ++attempt)
                    Check(!g_menuOverlay.Refresh(game, unavailable, snapshot, 0, false, valid, g_menuBlur) &&
                        requests == attempt && g_menuOverlay.Artwork() == committed &&
                        !presentedMenu.Read().geometry, "retry a failed neutral redraw without restoring input");
                CloseMenu();
            }
        }
        g_homeMotion = previous;
    }

    std::shared_ptr<MenuPixels> PrepareOverlayFrame(bool paint = false)
    {
        using namespace menupresent;
        CommitMenuPage({MenuView(), g_menuScroll, 0});
        auto image = std::make_shared<MenuPixels>(*PrepareFixtureBitmap());
        image->width = 640;
        image->height = 360;
        image->blur = float(g_menuBlur);
        image->panel = float(g_panelBlur.Effective());
        image->rows = float(g_boxBlur.Effective());
        image->bgra.resize(640 * 360 * 4);
        if (paint)
            Check(MenuOverlay::Paint(image->bgra.data(), 640, 360, g_menuPainter, MenuView(), g_menuScroll, false),
                "paint the foreground fixture at its current scroll position");
        g_menuDirty = false;
        std::atomic_store(&pixels, std::shared_ptr<const MenuPixels>(image));
        return image;
    }

    void TestPendingMenuState(HWND game)
    {
        using namespace menupresent;
        const auto focused = [] { return true; };
        const auto oldConfig = g_zoomConfig;
        const int oldBlur = std::exchange(g_menuBlur, 3);
        enum Change { Drag, Released, Edit, Scroll, Toggle };
        for (const auto change : {Drag, Released, Edit, Scroll, Toggle})
        {
            ClearMenuFrame();
            g_menuSize = {640, 360};
            g_menuOpen.store(true);
            g_menuNavigation = {change <= Released ? Page::General : Page::Zoom, 2};
            g_menuEditing = change == Edit;
            g_menuEditValue = L"2";
            SetMenuScroll(0);
            g_menuHasSelection = g_menuKeyboardSelection = true;
            if (change <= Released) g_menuDrag = MenuDrag{BlurStrength, 0, 100, .375f, .415f};
            const auto first = PrepareOverlayFrame(g_menuPainter.Ready());
            Check(presentedMenu.Submit({first, .42f, ++menuSerial}, S_OK, S_OK, true),
                "submit the visible menu state");
            UpdateMenuOverlay(game, focused, GameplayHost);
            if (change == Released) FinishMenuDrag();
            if (change == Edit) ApplyMenuKey('5', true);
            if (change == Scroll)
            {
                for (int step = 0; step < 12; ++step) ApplyMenuKey(VK_DOWN, true);
                Check(g_menuScroll > 0, "keyboard navigation moves the viewport");
            }
            if (change == Toggle)
            {
                g_zoomConfig.zoomInEnabled = !oldConfig.zoomInEnabled;
                g_menuDirty = true;
            }
            if (change != Drag)
            {
                Check(g_menuDirty, "processed input needs new artwork");
                const auto pending = PrepareOverlayFrame();
                Check(presentedMenu.Submit({pending, .87f, ++menuSerial}, S_OK, S_OK, true),
                    "queue a corrected foreground bitmap without showing it");
            }
            const auto target = g_menuScroll;
            SuspendMenu();
            Check(!g_menuDrag && !presentedMenu.Take().bitmap && !presentedMenu.Read().geometry &&
                g_menuOverlay.Opacity() == .42f && g_menuScroll == target && g_menuVisibility.from == .42f,
                "suspension keeps the confirmed pose and accepted keyboard scroll");
            if (change <= Released)
                Check(MenuView().progress[BlurStrength] == .375f, "a fractional thumb settles on its saved step");
            if (change == Edit)
                Check(MenuView().values[MenuFirstFov] == L"25_", "the unfinished editor includes the latest digit");
            int snapshots = 0;
            Painter unavailable;
            Check(!g_menuOverlay.Refresh(game, unavailable, [&] { ++snapshots; return MenuView(); },
                target, true, focused, g_menuBlur, {}, g_menuSize) && snapshots == 1 &&
                g_menuOverlay.Artwork() == first, "same-size suspension repaints and preserves the old image on failure");
            if (g_menuPainter.Ready())
            {
                const auto expected = MenuView();
                std::vector<BYTE> pixelsAtRest(first->bgra.size());
                Check(MenuOverlay::Paint(pixelsAtRest.data(), 640, 360, g_menuPainter, expected, target, false) &&
                    pixelsAtRest != first->bgra, "the processed state is visibly different");
                UpdateMenuOverlay(game, [] { return false; }, GameplayHost);
                Check(g_menuOverlay.Artwork()->bgra == pixelsAtRest && g_menuOverlay.Opacity() == .42f &&
                    !presentedMenu.Read().geometry && !drawing && presentedMenu.HasPassive(),
                    "a retry without another game presentation shows the accepted state and grants no input");
            }
            CloseMenu();
        }
        g_menuBlur = oldBlur;
        g_zoomConfig = oldConfig;
        g_menuHasSelection = g_menuKeyboardSelection = false;
        g_menuEditValue.clear();
        SetMenuScroll(0);
        g_menuNavigation.Show(Page::Home);
    }

    void TestNativeScreenNotice(HWND game)
    {
        using namespace menupresent;
        using screens::State;
        const auto previousWindow = menupresent::window.exchange(game);
        const auto previousObserving = observing.exchange(true);
        const auto previousFrame = lastFrame.load();
        const auto focused = [] { return true; };
        auto startup = std::make_shared<NoticePixels>();
        startup->animation.kind = Notice::Started;
        startup->firstPresented.store(10);
        const auto previousNotice = std::atomic_exchange(&noticePixels, std::shared_ptr<const NoticePixels>(startup));
        const NoticeSample sample{startup, .8f, {640, 360}, true};
        enum Path { Initial, BeforeCommit, AfterCommit, Idle, Refresh, FinalGate, Closing, ClosingGate };
        for (const auto blocked : {State::Uncertain, State::MinecraftScreen})
        for (const auto path : {Initial, BeforeCommit, AfterCommit, Idle, Refresh, FinalGate, Closing, ClosingGate})
        {
            ClearMenuFrame();
            g_menuSize = {640, 360};
            g_menuOpen.store(true);
            g_menuNavigation.Show(Page::Home);
            const auto first = PrepareOverlayFrame();
            Check(presentedMenu.Submit({first, .4f, ++menuSerial}, S_OK, S_OK, true), "present initial Home");
            UpdateMenuOverlay(game, focused, GameplayHost);
            const auto popup = g_menuOverlay.Window();
            const bool closing = path == Closing || path == ClosingGate;
            if (closing)
            {
                DismissMenu(true);
                Check(!g_menuOpen && drawing && presentedMenu.Submit({first, .3f, ++menuSerial}, S_OK, S_OK, true),
                    "queue a frozen closing frame");
            }
            else if (path == Refresh)
            {
                SuspendMenu();
                Check(!MenuHostAvailable(true, State::Gameplay, true, 100), "queue a resume request");
                resumeFrame.Complete(resumeFrame.Pending(), true, S_OK, true);
            }
            else if (path == BeforeCommit || path == AfterCommit)
                Check(presentedMenu.Submit({first, .6f, ++menuSerial}, S_OK, S_OK, true),
                    "queue a foreground pose before the native transition");
            presentedMenu.ConfirmNotice(++menuSerial, sample, true);
            lastFrame.store(GetTickCount64());
            int probes = 0;
            const bool late = path == FinalGate || path == ClosingGate;
            const int transition = path == Initial ? 1 : path == BeforeCommit ? 3 : path == Refresh ? 5 : 4;
            UpdateMenuOverlay(game, focused, [&]
            {
                return late || ++probes < transition ? State::Gameplay : blocked;
            });
            Check(late ? g_menuOverlay.VisibleMenu() : probes == transition && !g_menuOverlay.VisibleMenu() &&
                !drawing && !presentedMenu.Read().geometry && !presentedMenu.HasPassive(),
                "the first observed screen change immediately removes gameplay artwork and input");
            Check(!MenuHostAvailable(true, blocked, true, 110, focused) &&
                !drawing && !presentedMenu.Read().geometry && !presentedMenu.Take().bitmap &&
                !presentedMenu.HasPassive() && !resumeFrame.Pending(),
                "the second worker check blocks input and retires all pending requests");
            if (closing)
                Check(!g_menuOpen && !g_menuSuspended && !g_menuOverlay.Artwork(),
                    "an interrupted close releases the frozen page without suspending it");
            else
                Check(g_menuOpen && g_menuSuspended && g_menuOverlay.Artwork() == first &&
                    g_menuOverlay.Opacity() == (path == AfterCommit ? .6f : .4f),
                    "the last committed pose stays parked behind the notice");
            UpdateStandaloneNotice(game, false, focused);
            Check(g_menuOverlay.Window() == popup && IsWindowVisible(popup) && !g_menuOverlay.VisibleMenu() &&
                g_menuOverlay.HasNotice() && presentedMenu.ForegroundNotice(startup) == sample,
                "the same foreground banner survives the complete worker tick without another game frame");
            if (path == FinalGate)
            {
                const auto next = blocked == State::Uncertain ? State::MinecraftScreen : State::Uncertain;
                UpdateMenuOverlay(game, focused, [next] { return next; });
                Check(!MenuHostAvailable(true, next, true, 120, focused) && !resumeFrame.Pending(),
                    "moving between native and uncertain states cannot authorize a resume");
                UpdateStandaloneNotice(game, false, focused);
                Check(!MenuHostAvailable(true, State::Gameplay, true, 130, focused) && resumeFrame.Pending() &&
                    !presentedMenu.Read().geometry && presentedMenu.ForegroundNotice(startup) == sample,
                    "return to gameplay still requires a new presentation, independent of the notice");
            }
            if (path == Initial) lastFrame.store(GetTickCount64() - 301);
            if (path == BeforeCommit) presentedMenu.ConfirmNotice(++menuSerial, sample, false);
            if (path == AfterCommit) observing.store(false);
            if (path == Idle) std::atomic_store(&noticePixels, std::shared_ptr<const NoticePixels>{});
            if (path == FinalGate || closing)
                Check(!MenuHostAvailable(false, blocked, true, 140, focused),
                    "a late loss while parked or dismissed cannot be undone by rapid refocus");
            UpdateStandaloneNotice(game, false, [&] { return path != Refresh; });
            Check(!IsWindowVisible(popup) && !g_menuOverlay.VisibleMenu() && !presentedMenu.Read().geometry &&
                !presentedMenu.ForegroundNotice(std::atomic_load(&noticePixels)).pixels,
                "expiry, occlusion, renderer loss, withdrawal and lost focus retire the standalone image");
            observing.store(true);
            std::atomic_store(&noticePixels, std::shared_ptr<const NoticePixels>(startup));
            presentedMenu.ConfirmNotice(++menuSerial, {}, false);
            CloseMenu();
        }
        // The same foreground and presentation checks apply with no menu
        // session at all, even if a screen stack cannot be classified.
        presentedMenu.ConfirmNotice(++menuSerial, sample, true);
        lastFrame.store(GetTickCount64());
        for (const auto screen : {State::Uncertain, State::MinecraftScreen, State::Uncertain})
        {
            UpdateMenuOverlay(game, focused, [screen] { return screen; });
            Check(!MenuHostAvailable(true, screen, false, 150, focused), "a standalone banner grants no input");
            UpdateStandaloneNotice(game, false, focused);
            Check(g_menuOverlay.HasNotice() && !g_menuOverlay.VisibleMenu() && !g_menuOverlay.Artwork() &&
                presentedMenu.ForegroundNotice(startup) == sample, "standalone startup survives a native transition");
        }
        presentedMenu.ConfirmNotice(++menuSerial, sample, true, g_menuOverlay.Window());
        UpdateStandaloneNotice(game, false, focused);
        Check(!g_menuOverlay.HasSurface() && !IsWindowVisible(g_menuOverlay.Window()) && !presentedMenu.ForegroundNotice(startup).pixels,
            "a different window cannot supply the foreground notice");
        presentedMenu.ConfirmNotice(++menuSerial, {}, false);
        std::atomic_store(&noticePixels, previousNotice);
        menupresent::window.store(previousWindow);
        observing.store(previousObserving);
        lastFrame.store(previousFrame);
    }

    void TestMenuResize(HWND game)
    {
        if (!g_menuPainter.Ready()) return;
        using namespace menupresent;
        using screens::State;
        const auto previousWindow = menupresent::window.exchange(game);
        const auto previousObserving = observing.exchange(true);
        const auto previousFrame = lastFrame.load();
        const int oldBlur = std::exchange(g_menuBlur, 3);
        const auto focused = [] { return true; };
        const auto resize = [&](int width, int height)
        {
            Check(SetWindowPos(game, nullptr, 20, 40, width, height, SWP_NOZORDER | SWP_NOACTIVATE),
                "resize the foreground client");
        };
        auto startup = std::make_shared<NoticePixels>();
        startup->animation.kind = Notice::Started;
        startup->firstPresented.store(10);
        const auto previousNotice = std::atomic_exchange(&noticePixels, std::shared_ptr<const NoticePixels>(startup));
        enum Path { Idle, Queued, BeforeCommit, AfterCommit, Late, Blocked, Background, Repeated };
        for (const auto path : {Idle, Queued, BeforeCommit, AfterCommit, Late, Blocked, Background, Repeated})
        {
            ClearMenuFrame();
            resize(640, 360);
            g_menuSize = {640, 360};
            g_menuOpen.store(true);
            g_menuNavigation.Show(Page::Home);
            const auto first = PrepareOverlayFrame(true);
            Check(presentedMenu.Submit({first, .4f, ++menuSerial}, S_OK, S_OK, true), "submit the original pose");
            UpdateMenuOverlay(game, focused, GameplayHost);
            const auto popup = g_menuOverlay.Window();
            const auto old = presentedMenu.Read();
            QueueMenuMouse({MenuMouseEvent::Left, 320, 80, 0, old});
            g_menuKeysPending = {VK_ESCAPE, VK_RETURN};
            if (path != Idle && path != Late)
                Check(presentedMenu.Submit({first, .7f, ++menuSerial}, S_OK, S_OK, true), "queue an old-size pose");
            const NoticeSample sample{startup, .8f, {640, 360}, true};
            const bool banner = path != Idle && path != Queued;
            if (banner) presentedMenu.ConfirmNotice(++menuSerial, sample, true);
            lastFrame.store(GetTickCount64());
            const bool race = path == BeforeCommit || path == AfterCommit;
            if (!race && path != Late) resize(800, 450);
            int probes = 0;
            UpdateMenuOverlay(game, focused, [&]
            {
                ++probes;
                if (race && probes == (path == BeforeCommit ? 3 : 4)) resize(800, 450);
                return path == Blocked && probes >= 4 ? State::MinecraftScreen : State::Gameplay;
            });
            if (path == Late) resize(800, 450);
            const auto screen = path == Blocked ? State::MinecraftScreen : State::Gameplay;
            Check(!MenuHostAvailable(true, screen, true, 100, focused) && g_menuOpen && g_menuSuspended &&
                !drawing && !presentedMenu.Read().geometry && !g_menuMouseCount && g_menuKeysPending.empty() &&
                !presentedMenu.Submit({first, .9f, ++menuSerial}, S_OK, S_OK, true),
                "resize retires stale input and rejects outstanding old-size submissions");
            if (path == Late) UpdateMenuOverlay(game, focused, GameplayHost);
            UpdateStandaloneNotice(game, false, focused);
            if (path == Blocked)
            {
                Check(!g_menuOverlay.VisibleMenu() && !presentedMenu.HasPassive() && g_menuOverlay.HasNotice() &&
                    !resumeFrame.Pending(), "a native screen during resize keeps only the verified notice");
                presentedMenu.ConfirmNotice(++menuSerial, {}, false);
                CloseMenu();
                continue;
            }

            const auto aligned = [&]
            {
                RECT target{}, actual{};
                return g_menuOverlay.Window() == popup && g_menuOverlay.VisibleMenu() &&
                    GetWindowRect(game, &target) && GetWindowRect(popup, &actual) && EqualRect(&target, &actual);
            };
            const float opacity = path == AfterCommit ? .7f : .4f;
            const auto scene = presentedMenu.BackgroundFrame();
            Check(aligned() && g_menuOverlay.Artwork()->width == 800 && g_menuOverlay.Artwork()->height == 450 &&
                g_menuOverlay.Opacity() == opacity && scene.opacity == opacity && scene.bitmap == g_menuOverlay.Artwork() &&
                scene.bitmap->blur == 3 && g_menuOverlay.HasNotice() == banner &&
                (!banner || presentedMenu.ForegroundNotice(startup) == sample),
                "a valid resize immediately retains the right pose, blur and notice without another presentation");
            if (path == Background)
            {
                resize(960, 540);
                UpdateMenuOverlay(game, [] { return false; }, GameplayHost);
                Check(!MenuHostAvailable(false, State::Gameplay, true, 120) && aligned() &&
                    !g_menuOverlay.HasNotice() && presentedMenu.HasPassive() && !resumeFrame.Pending(),
                    "background resize strips the notice and cancels recovery without hiding the menu");
                Check(!MenuHostAvailable(true, State::Gameplay, true, 130), "arm another foreground request");
            }
            presentedMenu.ConfirmNotice(++menuSerial, {}, false);
            resumeFrame.Complete(resumeFrame.Pending(), true, S_OK, true);
            Check(MenuHostAvailable(true, State::Gameplay, true, 140), "allow a fresh foreground render");
            BeginMenuDrawing(nullptr);
            Check(PublishClientMenu(game) && !presentedMenu.Read().geometry && aligned(),
                "preparing resized artwork does not restore interaction");
            const auto next = presentedMenu.Begin();
            Check(presentedMenu.Submit(next, S_OK, S_OK, true), "submit the resumed artwork");
            if (path == Repeated) resize(900, 600);
            UpdateMenuOverlay(game, focused, GameplayHost);
            if (path == Repeated)
            {
                Check(aligned() && !presentedMenu.Read().geometry &&
                    !MenuHostAvailable(true, State::Gameplay, true, 1599) && g_menuOpen &&
                    !MenuHostAvailable(true, State::Gameplay, true, 1600) && !g_menuOpen && !g_menuOverlay.HasSurface() && !IsWindowVisible(g_menuOverlay.Window()),
                    "another resize before the matching commit cannot reset the recovery timeout");
                continue;
            }
            Check(aligned() && presentedMenu.Read().geometry == next.bitmap->geometry &&
                presentedMenu.Read().geometry != old.geometry && presentedMenu.Read().opacity == opacity,
                "a matching visible commit restores only the new geometry at the retained pose");
            DismissMenu(true);
            resize(720, 480);
            Check(!g_menuOpen && drawing && presentedMenu.Submit({next.bitmap, .2f, ++menuSerial}, S_OK, S_OK, true),
                "queue a closing frame across a resize");
            UpdateMenuOverlay(game, focused, GameplayHost);
            Check(aligned() && !presentedMenu.Read().geometry && g_menuOverlay.Opacity() == .2f,
                "closing scales the frozen page without restoring input");
            if (path == Queued)
            {
                ReverseMenuClose(ZoomTimeMs());
                Check(PublishClientMenu(game) && menuOpacity.load() == .2f && !presentedMenu.Read().geometry,
                    "reversal preserves visible opacity while rebuilding at the current size");
                CloseMenu();
            }
            else AdvanceMenuClose(g_menuVisibility.start + g_menuVisibility.duration);
            Check(!g_menuOverlay.HasSurface() && !IsWindowVisible(g_menuOverlay.Window()) && !drawing, "resizing cannot extend the close");
        }
        resize(640, 360);
        g_menuBlur = oldBlur;
        std::atomic_store(&noticePixels, previousNotice);
        menupresent::window.store(previousWindow);
        observing.store(previousObserving);
        lastFrame.store(previousFrame);
        std::puts("Foreground and background resize, commit races and recovery checks passed.");
    }

    void TestIdleMenuOverlay()
    {
        using namespace menupresent;
        const auto game = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP,
            20, 40, 640, 360, nullptr, nullptr, nullptr, nullptr);
        Check(game != nullptr, "create a game client for idle menu ticks");
        ShowWindow(game, SW_SHOWNOACTIVATE);
        const auto previousSize = g_menuSize;
        const auto oldLastDraw = lastDraw.load();
        const auto valid = [] { return true; };
        for (const bool pending : {false, true})
        {
            for (const int loseAt : {1, 2, 3})
            {
                ClearMenuFrame();
                g_menuSize = {640, 360};
                g_menuOpen.store(true);
                g_menuNavigation.Show(Page::Home);
                CommitMenuPage({MenuView(), 0, 0});
                auto bitmap = std::make_shared<MenuPixels>(*PrepareFixtureBitmap());
                bitmap->width = 640;
                bitmap->height = 360;
                bitmap->blur = float(g_menuBlur);
                bitmap->bgra.resize(640 * 360 * 4, BYTE{127});
                g_menuDirty = false;
                std::atomic_store(&pixels, std::shared_ptr<const MenuPixels>(bitmap));
                MenuFrame frame{bitmap, .35f, ++menuSerial};
                Check(presentedMenu.Submit(frame, S_OK, S_OK, true), "submit the initial Home presentation");
                UpdateMenuOverlay(game, valid, GameplayHost);
                const auto old = presentedMenu.Read();
                const auto last = lastDraw.load();
                const auto popup = g_menuOverlay.Window();
                Check(old.geometry == bitmap->geometry && popup, "first presentation is interactive");
                Check(GetWindow(popup, GW_OWNER) == game && !(GetWindowLongPtrW(popup, GWL_EXSTYLE) & WS_EX_TOPMOST),
                    "the menu belongs to the game and is not globally topmost");
                const HWND cover = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", nullptr,
                    WS_POPUP | WS_VISIBLE, 200, 150, 100, 100, nullptr, nullptr, nullptr, nullptr);
                Check(cover && SetWindowPos(cover, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE),
                    "put another window above the game and menu");
                for (const POINT pt : {POINT{-400, -70}, POINT{200, 150}})
                {
                    Check(SetWindowPos(game, nullptr, pt.x, pt.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE),
                        "move the foreground client without another submission");
                    UpdateMenuOverlay(game, valid, GameplayHost);
                    RECT target{}, actual{};
                    Check(GetWindowRect(game, &target) && GetWindowRect(popup, &actual) && EqualRect(&target, &actual) &&
                        g_menuOverlay.Artwork() == bitmap && g_menuOverlay.Opacity() == .35f &&
                        presentedMenu.Read().geometry == old.geometry && lastDraw.load() == last,
                        "an idle foreground move preserves the presented artwork, input and clocks");
                    Check(GetWindow(game, GW_HWNDPREV) == popup && GetWindow(popup, GW_HWNDPREV) == cover,
                        "the covering window stays above the menu when the game moves");
                }
                DestroyWindow(cover);

                QueueMenuMouse({MenuMouseEvent::Left, 320, 80, 0, old});
                g_menuKeysPending = {VK_ESCAPE, VK_RETURN};
                frame.serial = ++menuSerial;
                frame.opacity = .85f;
                if (pending) Check(presentedMenu.Submit(frame, S_OK, S_OK, true), "queue a newer image");
                int checks = 0;
                const auto focused = [&] { return ++checks != loseAt; };
                UpdateMenuOverlay(game, focused, GameplayHost);
                Check(checks == loseAt && g_menuSuspended && !drawing && !g_menuMouseCount &&
                    g_menuKeysPending.empty() && !presentedMenu.Read().geometry && !presentedMenu.Take().bitmap &&
                    g_menuOverlay.Opacity() == .35f && IsWindowVisible(popup),
                    "any observed focus loss retires queued mouse, keyboard and pending artwork immediately");
                Check(!MenuHostAvailable(focused(), screens::State::Gameplay, true, 100) &&
                    !presentedMenu.Read().geometry, "same-tick refocus must still wait for a fresh presentation");
                const auto request = resumeFrame.Pending();
                resumeFrame.Complete(request, true, S_OK, true);
                auto startup = std::make_shared<NoticePixels>();
                startup->animation.kind = Notice::Started;
                startup->firstPresented.store(10);
                const auto previous = std::atomic_exchange(&noticePixels, std::shared_ptr<const NoticePixels>(startup));
                presentedMenu.ConfirmNotice(++menuSerial, {startup, .85f, {640, 360}, true}, true);
                checks = 0;
                if (pending) UpdateMenuOverlay(game, valid, [&]
                {
                    return focused() ? screens::State::Gameplay : screens::State::Uncertain;
                });
                else UpdateMenuOverlay(game, focused, GameplayHost);
                Check(checks >= loseAt && !MenuHostAvailable(true, screens::State::Gameplay, true, 110) &&
                    !presentedMenu.ForegroundNotice(startup).pixels && !presentedMenu.Read().geometry,
                    "losing focus or host eligibility during a notice refresh invalidates a completed resume request");
                std::atomic_store(&noticePixels, previous);
                resumeFrame.Complete(resumeFrame.Pending(), true, S_OK, true);
                Check(MenuHostAvailable(true, screens::State::Gameplay, true, 120), "a new frame can resume");
                BeginMenuDrawing(nullptr);
                CommitMenuPage({MenuView(), 0, 0});
                bitmap = std::make_shared<MenuPixels>(*bitmap);
                bitmap->geometry = FixtureInput().geometry;
                std::atomic_store(&pixels, std::shared_ptr<const MenuPixels>(bitmap));
                frame = {bitmap, .35f, ++menuSerial};
                Check(presentedMenu.Submit(frame, S_OK, S_OK, true), "submit the resumed frame");
                UpdateMenuOverlay(game, valid, GameplayHost);
                DismissMenu(true);
                frame.serial = ++menuSerial;
                frame.opacity = .15f;
                Check(!g_menuOpen && drawing && presentedMenu.Submit(frame, S_OK, S_OK, true),
                    "ordinary close can still submit a frozen frame");
                UpdateMenuOverlay(game, valid, GameplayHost);
                UpdateMenuOverlay(game, valid, GameplayHost);
                Check(!presentedMenu.Read().geometry && drawing && g_menuOverlay.Opacity() == .15f,
                    "a closing menu updates opacity and stays noninteractive across idle ticks");
                if (pending) UpdateMenuOverlay(game, [] { return false; }, GameplayHost);
                else AdvanceMenuClose(g_menuVisibility.start + g_menuVisibility.duration);
                Check(!drawing && !g_menuOverlay.HasSurface() && !IsWindowVisible(g_menuOverlay.Window()) && !g_menuSuspended,
                    "completion and interrupted close both release the surface");
            }
        }
        TestSuspendedHomeFeedback(game);
        TestPendingMenuState(game);
        if (g_menuPainter.Ready()) std::puts("Suspended drag, edit, keyboard scroll and toggle bitmap checks passed.");
        TestNativeScreenNotice(game);
        TestMenuResize(game);
        g_menuOverlay.Hide();
        DestroyWindow(game);
        g_menuSize = previousSize;
        lastDraw.store(oldLastDraw);
    }

    void TestMenuCommitFocusLoss()
    {
        using namespace menupresent;
        using screens::State;
        const HWND game = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP,
            20, 40, 640, 360, nullptr, nullptr, nullptr, nullptr);
        Check(game != nullptr, "create a game client for post-commit focus loss");
        ShowWindow(game, SW_SHOWNOACTIVATE);
        const auto previousSize = g_menuSize;
        const auto oldLastDraw = lastDraw.load();
        const auto valid = [] { return true; };
        for (const int loss : {2, 3, 4})
        {
            ClearMenuFrame();
            g_menuSize = {640, 360};
            g_menuOpen.store(true);
            g_menuNavigation.Show(Page::Zoom);
            SetMenuScroll(12);
            g_menuScrollTarget = 100;
            const auto makeFrame = [&](float opacity, float scroll, float velocity, float offset)
            {
                g_menuScroll = scroll;
                g_menuScrollVelocity = velocity;
                CommitMenuPage({MenuView(), scroll, offset});
                auto bitmap = std::make_shared<MenuPixels>(*PrepareFixtureBitmap());
                bitmap->width = 640;
                bitmap->height = 360;
                bitmap->bgra.resize(640 * 360 * 4, BYTE{127});
                MenuFrame frame{bitmap, opacity, ++menuSerial, offset};
                Check(presentedMenu.Submit(frame, S_OK, S_OK, true), "submit a verified foreground frame");
                return presentedMenu.Take();
            };
            const auto first = makeFrame(.25f, 12, 1, .6f);
            PresentMenuSurface(game, first, {}, valid, valid);
            const auto second = makeFrame(.67f, 49, 3, .18f);
            Check(presentedMenu.Read().geometry == first.bitmap->geometry &&
                !presentedMenu.RetainCommit(first), "a stale serial cannot change the confirmed image or input");
            const auto old = presentedMenu.Read();
            QueueMenuMouse({MenuMouseEvent::Wheel, 250, 250, WHEEL_DELTA, old});
            g_menuKeysPending = {VK_ESCAPE};
            const auto committed = loss != 2;
            const auto& expected = committed ? second : first;
            int checks = 0;
            const auto eligible = [&]
            {
                ++checks;
                // Fail only after Present successfully updated the real surface.
                if (loss != 2) return g_menuOverlay.Artwork() != second.bitmap;
                return checks < 2;
            };
            PresentMenuSurface(game, second, {}, eligible, [&]
            {
                InterruptMenuOverlay(game, [&] { return loss != 4; });
            });
            Check(checks == (committed ? 3 : 2) && g_menuOverlay.Artwork() == expected.bitmap &&
                g_menuOverlay.Opacity() == expected.opacity && g_menuSuspended && !drawing &&
                !presentedMenu.Read().geometry && !presentedMenu.FirstShown() &&
                !g_menuMouseCount && g_menuKeysPending.empty(), "loss retires input even on a post-commit bounce");
            Check(g_menuVisibility.from == expected.opacity && g_menuScroll == expected.bitmap->state->primary.scroll &&
                g_menuScrollVelocity == expected.bitmap->state->scrollVelocity,
                "suspension tracks only the committed opacity, scroll and velocity");
            if (loss == 4)
                Check(!IsWindowVisible(g_menuOverlay.Window()) && !presentedMenu.HasPassive(),
                    "a blocked screen parks even a successfully committed menu");
            else
                Check(presentedMenu.BackgroundFrame().bitmap == expected.bitmap &&
                    presentedMenu.BackgroundFrame().offset == expected.offset, "the retained slide is the committed one");
            MenuFrame stale = second;
            stale.serial = ++menuSerial;
            Check(!presentedMenu.RetainCommit(stale) && !presentedMenu.Submit(stale, S_OK, S_OK, true) &&
                !MenuHostAvailable(true, State::Gameplay, true, 100),
                "immediate refocus cannot reuse the previous session or its pending input");
            const auto request = resumeFrame.Pending();
            resumeFrame.Complete(request, true, DXGI_STATUS_OCCLUDED, true);
            Check(!MenuHostAvailable(true, State::Gameplay, true, 110), "an occluded return cannot restore input");
            resumeFrame.Complete(request, true, S_OK, true);
            Check(MenuHostAvailable(true, State::Gameplay, true, 120), "a fresh foreground presentation allows return");
            BeginMenuDrawing(nullptr);
            const auto resumed = makeFrame(menuOpacity.load(), g_menuScroll, g_menuScrollVelocity, 0);
            PresentMenuSurface(game, resumed, {}, valid, valid);
            Check(presentedMenu.Read().geometry == resumed.bitmap->geometry &&
                presentedMenu.Read().opacity == expected.opacity && presentedMenu.Read().Offset() == 0 &&
                presentedMenu.Read().state->primary.scroll == expected.bitmap->state->primary.scroll,
                "first return matches the committed scale and scroll on the settled page");
            DismissMenu(true);
            ReverseMenuClose(ZoomTimeMs());
            Check(menuOpacity.load() == expected.opacity && !presentedMenu.Read().geometry,
                "reversing close retains the displayed scale without reviving old input");
            CloseMenu();
        }
        g_menuOverlay.Hide();
        DestroyWindow(game);
        g_menuSize = previousSize;
        g_menuNavigation.Show(Page::Home);
        SetMenuScroll(0);
        menuOpacity.store(1);
        lastDraw.store(oldLastDraw);
    }

    void TestNativePackBridges()
    {
        using namespace packs::native;
        // An executable fixture supplies the same post-prologue stack layout
        // and incoming controller registers as each profiled decision.
        auto* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        Check(memory != nullptr, "pack bridge allocation");
        const auto start = reinterpret_cast<uintptr_t>(memory);
        auto* data = reinterpret_cast<State*>(memory + 4096);
        static unsigned calls;
        static bool permit;
        static Gate expected;
        static uintptr_t receiver;
        data->accept = reinterpret_cast<void*>(+[](uintptr_t object, Gate gate, uintptr_t caller, uintptr_t source) -> bool {
            ++calls;
            return permit && object == receiver && gate == expected &&
                (gate != Gate::Available || (caller == 123 && source == 456)) &&
                (gate != Gate::Move || source == receiver);
        });
        std::array<unsigned char, 0x1100> owner{};
        receiver = reinterpret_cast<uintptr_t>(owner.data());
        std::memcpy(owner.data() + 8, &receiver, 8);
        for (size_t i = 0; i < std::size(gates); ++i)
        {
            DWORD old{};
            Check(VirtualProtect(memory, 4096, PAGE_READWRITE, &old), "prepare pack site");
            expected = Gate(i);
            const auto& gate = gates[i];
            const auto base = start + 1024 - gate.address - gate.length;
            nametag::Code code(start);
            code.Emit({0x56,0x57,0x48,0x81,0xEC,0x48,0x01,0,0,0x48,0x89,0xCE,0x48,0x89,0xCF,
                0x48,0x89,0xD0,0x4C,0x89,0x44,0x24,0x48,0x4C,0x89,0x44,0x24,0x78,0x4C,0x89,0x4C,0x24,0x70});
            const auto offset = code.Size();
            Emit(code, expected, base, data);
            Check(code.Size() - offset <= 512, "gate fits its reserved executable slot");
            code.Finish(memory);
            const auto ret = [&](uintptr_t address, unsigned char allowed) {
                nametag::Code result(address);
                if (expected == Gate::Capture) result.Emit({0x48,0x8B,0x44,0x24,0x20});
                else result.Emit({0xB8,allowed,0,0,0});
                result.Emit({0x48,0x81,0xC4,0x48,0x01,0,0,0x5F,0x5E,0xC3});
                result.Finish(reinterpret_cast<void*>(address));
            };
            nametag::Code continuation(start + 1024);
            continuation.Rip({0xE9}, start + 2048);
            continuation.Finish(memory + 1024);
            ret(start + 2048, 1);
            if (gate.skipped) ret(base + gate.skipped, 0);
            Check(VirtualProtect(memory, 4096, PAGE_EXECUTE_READ, &old) &&
                FlushInstructionCache(GetCurrentProcess(), memory, 4096), "publish synthetic native gate");
            const auto run = reinterpret_cast<uintptr_t(*)(uintptr_t,uintptr_t,uintptr_t,uintptr_t)>(memory);
            calls = 0;
            if (expected == Gate::Capture)
                Check(run(receiver, receiver, 0, 0) == receiver && !calls, "capture the actual row callback");
            else if (expected == Gate::Move)
            {
                permit = true;
                Check(run(receiver, receiver, 0, 0) && calls == 1, "the native movement is observed only");
            }
            else
            {
                owner[0x108A] = 1;
                Check(run(receiver, 1, 0, 0) && !calls, "successful native decisions bypass the exception");
                owner[0x108A] = 0;
                permit = false;
                Check(!run(receiver, 0, 123, 456) && calls == 1, "a refused check preserves the original branch");
                permit = true;
                Check(run(receiver, 0, 123, 456) == (expected != Gate::Exit) && calls == 2,
                    "Back never enables the main-menu writer even after a successful capture");
                if (expected == Gate::Available)
                    Check(!run(receiver, 0, 987, 456), "the callback sees the native return address");
                if (expected == Gate::Available)
                    Check(!run(receiver, 0, 123, 999), "the shared callback cannot confuse the two row sources");
            }
            Check(data->active == 0, "native gate always drains");
        }
        Check(VirtualFree(memory, 0, MEM_RELEASE), "release synthetic pack gates");
    }

    void TestPackOwner()
    {
        using namespace packs::native;
        const auto oldBase = std::exchange(screens::moduleBase, uintptr_t(0x140000000));
        const auto oldValid = std::exchange(screens::profileValid, true);
        std::array<unsigned char, 0xF00> general{}, pack{}, model{};
        std::array<unsigned char, 0x100> rows{};
        const auto store = [](auto& object, size_t offset, uintptr_t value) {
            std::memcpy(object.data() + offset, &value, sizeof(value));
        };
        const auto address = [](const auto& object) { return reinterpret_cast<uintptr_t>(object.data()); };
        const auto path = std::filesystem::path(L"C:\\fixture\\global_resource_packs.json");
        auto text = path.generic_u8string();
        store(rows, 0, address(text));
        store(rows, 0x10, text.size());
        store(rows, 0x18, text.capacity());
        store(model, 0, screens::moduleBase + 0x103EE300);
        store(model, 0x20, 1);
        store(model, 0x38, address(rows));
        store(model, 0x40, address(rows) + rows.size());
        store(general, 0, screens::moduleBase + 0x105671A0);
        store(general, 0xDC8, 123);
        store(general, 0xDD0, address(model));
        store(pack, 0, screens::moduleBase + 0x1056FC70);
        store(pack, 0xD60, 123);
        store(pack, 0xDC8, 3);
        pack[0xDA0] = 1;
        Check(Global(address(pack), 123) && !Global(address(pack), 124), "only this global pack manager");
        for (const int suffix : {0, 2, 4})
        {
            pack[0xDA0] = static_cast<unsigned char>(suffix);
            Check(!Global(address(pack), 123), "world and addon lists keep their native decisions");
        }
        Snapshot snapshot;
        const auto allowed = [&] { return Selection(address(general), 123, path.wstring(), snapshot); };
        Check(allowed() && !Selection(address(general), 124, path.wstring(), snapshot) &&
            !Selection(address(general), 123, L"C:\\other\\global_resource_packs.json", snapshot),
            "only one writable global path belonging to the active profile");
        std::array<unsigned char, 0x390> active{}, inactive{}, meta{}, states{}, previous{}, refs{};
        store(rows, 0x30, address(refs));
        store(rows, 0x38, address(refs) + 32);
        store(refs, 0, address(inactive));
        store(refs, 16, address(active));
        store(inactive, 0x378, address(states));
        store(active, 0x378, address(states) + 16);
        store(active, 0x90, address(meta));
        store(states, 16, 1);
        store(states, 24, 74);
        store(meta, 0x150, 0x472a174cd44142b9);
        store(meta, 0x158, 0xbc4bad367a0a23db);
        store(meta, 0x160, 0x000300020001);
        store(rows, 0x60, address(previous));
        store(rows, 0x68, address(previous) + 0x50);
        store(previous, 0, 42);
        store(previous, 0x48, 15);
        Check(allowed() && snapshot.previous.size() == 1 && snapshot.previous[0].id.high == 42 &&
            snapshot.active.size() == 1 && snapshot.active[0].priority == 74 &&
            Identifier(snapshot.active[0].id) == L"472a174c-d441-42b9-bc4b-ad367a0a23db" &&
            VersionOf(snapshot.active[0].id) == L"[1,2,3]", "copy native previous and active rows at Back");
        store(meta, 0x150, 0);
        Check(snapshot.active[0].id.high == 0x472a174cd44142b9, "no borrowed pointer survives Back");
        std::array<unsigned char, 0x90> variants{};
        store(active, 0x310, address(variants));
        store(active, 0x318, address(variants) + variants.size());
        const auto name = [&](auto& object, size_t offset, const std::string& value) {
            if (value.size() < 16)
                std::memcpy(object.data() + offset, value.c_str(), value.size() + 1);
            else store(object, offset, address(value));
            store(object, offset + 0x10, value.size());
            store(object, offset + 0x18, (std::max)(value.size(), size_t(15)));
        };
        name(variants, 0, "wrong");
        for (std::string value : { "HD", "a long subpack name", "Caf\xC3\xA9" })
        {
            name(variants, 0x48, value);
            name(previous, 0x30, value);
            store(states, 16, (uint64_t(1) << 32) | 1);
            Check(allowed() && snapshot.previous[0].subpack == value && snapshot.active[0].offersVariants &&
                snapshot.active[0].subpack == value, "match the native index and previous selection by value");
            const auto original = value;
            value[0] = '!';
            previous[0x30] = variants[0x48] = '!';
            Check(snapshot.previous[0].subpack == original && snapshot.active[0].subpack == original,
                "neither inline nor heap-backed subpack names depend on native storage after Back");
        }
        name(previous, 0x30, "");
        store(states, 16, (uint64_t(2) << 32) | 1);
        Check(allowed() && snapshot.active[0].offersVariants && snapshot.active[0].subpack.empty(),
            "a variant list can use the native empty default");
        store(states, 16, (uint64_t(UINT32_MAX) << 32) | 1);
        Check(!allowed(), "a negative index with variants would omit the native row");
        store(states, 16, 1);
        store(active, 0x318, address(variants) + 0x49);
        Check(!allowed(), "reject misaligned variant ranges");
        store(active, 0x318, address(variants) + 513 * 0x48);
        Check(!allowed(), "reject excessive variant ranges even for index zero");
        store(active, 0x318, address(variants) + 0x48);
        for (const auto& malformed : {std::string("a\0b", 3), std::string("\xc0\x80"), std::string(1025, 'x')})
        {
            name(variants, 0, malformed);
            Check(!allowed(), "reject invalid or oversized active names");
            name(variants, 0, "HD");
            name(previous, 0x30, malformed);
            Check(!allowed(), "reject invalid or oversized previous names");
            name(previous, 0x30, "");
        }
        variants[2] = '!';
        Check(!allowed(), "missing name terminator");
        store(variants, 0x18, 1);
        Check(!allowed(), "invalid inline capacity");
        store(variants, 0x18, 16);
        store(variants, 0, 0);
        Check(!allowed(), "unreadable heap-backed name");
        store(active, 0x310, 0);
        Check(!allowed(), "missing variant range start");
        store(active, 0x318, 0);
        store(states, 16, (uint64_t(UINT32_MAX) << 32) | 1);
        Check(allowed() && !snapshot.active[0].offersVariants && snapshot.active[0].subpack.empty(),
            "a negative index without variants is an ordinary pack");
        store(rows, 0x38, address(refs) + 31);
        Check(!allowed(), "reject malformed vectors");
        store(rows, 0x38, address(refs) + 32);
        general[0xD61] = 1;
        Check(!allowed(), "the native main-menu reload path is never enabled in gameplay");
        general[0xD61] = 0;
        std::memcpy(rows.data() + 0x80, rows.data(), 0x20);
        Check(!allowed(), "ambiguous serializer paths are refused");
        screens::moduleBase = oldBase;
        screens::profileValid = oldValid;
    }

    void TestDeferredPackChecks()
    {
        constexpr size_t count = std::size(packs::profile::stages);
        struct Suspension
        {
            size_t lostAt, unexpectedAt, calls = 0, resumes = 0;
            bool Verified() const { return calls != lostAt; }
            bool Suspend(uintptr_t method)
            {
                Check(calls < count && packs::profile::stages[calls].method == method,
                    "suspend in the exact profiled order");
                return calls++ != unexpectedAt;
            }
            bool Resume() { ++resumes; return true; }
        };
        for (size_t i = 0; i <= count; ++i)
        {
            packs::Runtime runtime;
            const char* reason{};
            Suspension lost{i, count};
            Check(!runtime.SuspendAndResume(lost, reason) && lost.calls == i && !lost.resumes,
                "loss of the owner before any stage or resume stops all native work");
            Suspension checked{count + 1, i};
            Check(runtime.SuspendAndResume(checked, reason) == (i == count) &&
                checked.calls == (i < count ? i + 1 : count) && checked.resumes == (i == count ? 1u : 0u),
                "only a complete suspension authorizes exactly one graphics resume");
        }
        struct Steps
        {
            int mismatch;
            uintptr_t loader = 1;
            mutable int calls = 0;
            bool Verified() const { return calls != mismatch; }
            void Build() const { Check(calls++ == 0, "build only after verification"); }
            bool Complete(unsigned job) const
            {
                Check(job == unsigned(5 + calls++), "check each atlas job in order");
                return true;
            }
            bool Refresh() const { Check(calls++ == 3, "refresh only after both jobs"); return true; }
        };
        for (int mismatch = 0; mismatch <= 4; ++mismatch)
        {
            packs::Runtime runtime;
            packs::Request request;
            const char* reason{};
            Steps steps{mismatch};
            auto result = runtime.FinishResume(request, steps, reason);
            if (result == packs::Phase::Resuming) result = runtime.FinishResume(request, steps, reason);
            Check(steps.calls == mismatch && runtime.disabled == (mismatch < 4) &&
                result == (mismatch < 4 ? packs::Phase::TimedOut : packs::Phase::Finished),
                "a changed profile stops deferred pack work before the affected call");
        }
        struct Jobs
        {
            uintptr_t loader = 1;
            bool pending = true;
            mutable int builds = 0, polls = 0, refreshes = 0;
            bool Verified() const { return true; }
            void Build() const { ++builds; }
            bool Complete(unsigned job) const { ++polls; return job == 6 || !pending; }
            bool Refresh() const { ++refreshes; return true; }
        };
        for (const int replaceAfter : {0, 1, 2})
        {
            packs::Runtime runtime;
            packs::Request request;
            Jobs jobs;
            const char* reason{};
            Check(runtime.FinishResume(request, jobs, reason) == packs::Phase::Resuming &&
                request.atlasLoader == jobs.loader && jobs.builds == 1, "remember the atlas submission loader");
            if (replaceAfter)
                Check(runtime.FinishResume(request, jobs, reason) == packs::Phase::Resuming &&
                    jobs.polls == 2 && !jobs.refreshes, "a pending job defers refresh without resubmitting");
            jobs.pending = false;
            const int priorPolls = jobs.polls;
            if (replaceAfter < 2) ++jobs.loader;
            const auto result = runtime.FinishResume(request, jobs, reason);
            if (replaceAfter < 2)
                Check(result == packs::Phase::TimedOut && runtime.disabled && jobs.builds == 1 &&
                    jobs.polls == priorPolls && !jobs.refreshes, "never poll a replacement loader's jobs");
            else
                Check(result == packs::Phase::Finished && jobs.builds == 1 && jobs.polls == 4 &&
                    jobs.refreshes == 1, "only the submitting loader completes a deferred refresh");
        }
    }

    void TestSelectionOwnership(const std::filesystem::path& path)
    {
        const auto name = path.wstring();
        const auto backup = name + L".blt.bak";
        const auto other = name + L".other";
        const std::string old = "[ ]", edited = "[]";
        packs::Selection before;
        before.file = name;
        const auto refused = [&](const std::optional<std::string>& expected) {
            before.original = expected;
            try { packs::ReplaceSelection(before, "[  ]"); return false; }
            catch (const std::runtime_error&) { return true; }
        };
        { std::ofstream(path) << old; }
        packs::ReadSelection(before);
        Check(before.profile == packs::ProfileScope(name).identities, "repeated reads identify the same profile");
        auto stale = before;
        stale.profile.clear();
        bool denied = false;
        try { packs::ReplaceSelection(stale, edited); }
        catch (const std::runtime_error&) { denied = true; }
        Check(denied && packs::ReadFileBytes(name) == old && !std::filesystem::exists(backup),
            "an unverified profile cannot change the selection");
        Check(refused(std::nullopt) && refused(edited) && packs::ReadFileBytes(name) == old,
            "a competing creation or edit wins before the exclusive open");
        { std::ofstream(std::filesystem::path(other)) << "external"; }
        {
            const packs::ProfileScope scope(name);
            packs::SelectionFile locked(scope, old);
            const auto writer = CreateFileW(name.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE |
                FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (writer != INVALID_HANDLE_VALUE) CloseHandle(writer);
            Check(writer == INVALID_HANDLE_VALUE && !DeleteFileW(name.c_str()) &&
                !MoveFileExW(other.c_str(), name.c_str(), MOVEFILE_REPLACE_EXISTING),
                "comparison and write exclude competing writes, deletes and replacements");
            Check(locked.Change(edited), "truncate and flush the verified selection");
        }
        Check(packs::ReadFileBytes(name) == edited && packs::ReadFileBytes(other) == "external",
            "failed competing replacement preserves both files");
        {
            const packs::ProfileScope scope(name);
            packs::SelectionFile held(scope, std::nullopt, true);
            Check(refused(edited) && packs::ReadFileBytes(name) == edited, "busy backup aborts the save");
        }
        std::filesystem::remove(backup);
        std::filesystem::create_hard_link(path, backup);
        Check(refused(edited) && packs::ReadFileBytes(name) == edited, "never write through a hard link");
        std::filesystem::remove(backup);
        packs::ReadSelection(before);
        auto written = packs::ReplaceSelection(before, old);
        Check(written.reader && packs::ReadFileBytes(name) == old && !DeleteFileW(name.c_str()) &&
            !MoveFileExW(other.c_str(), name.c_str(), MOVEFILE_REPLACE_EXISTING) &&
            !std::ofstream(path, std::ios::app),
            "dispatch keeps the saved selection readable and stable");
        written.Release();
        { std::ofstream(path) << edited; }
        bool rejected = false;
        try { written.Guard(packs::ProfileScope(name)); }
        catch (const std::runtime_error&) { rejected = true; }
        Check(rejected && !written.reader && !written.scope, "a superseding edit refuses dispatch");
        Check(!packs::Restore(before, written) && packs::ReadFileBytes(name) == edited,
            "rollback cannot overwrite a subsequent edit");
        before.original.reset();
        Check(!packs::Restore(before, written) && packs::ReadFileBytes(name) == edited,
            "rollback cannot delete a subsequent edit");
        {
            const packs::ProfileScope scope(name);
            packs::SelectionFile locked(scope, edited);
            Check(!MoveFileExW(other.c_str(), name.c_str(), MOVEFILE_REPLACE_EXISTING) && locked.Remove(),
                "delete the verified file without a pathname race");
        }
        Check(!std::filesystem::exists(path) && packs::ReadFileBytes(other) == "external",
            "checked deletion preserves the competing file");
        { std::ofstream(path) << old; }
        Check(!packs::Restore(before, written) && packs::ReadFileBytes(name) == old,
            "a later file with matching content is not the recorded write");
        std::filesystem::remove(path);
        std::filesystem::remove(other);
        std::filesystem::remove(backup);
    }

    void TestPackScanCompleteness(const std::filesystem::path& root, const std::filesystem::path& packsRoot,
        const std::filesystem::path& selectionFile)
    {
        const auto backup = selectionFile.wstring() + L".blt.bak";
        const auto manifest = packsRoot / "Base/manifest.json";
        const auto duplicate = packsRoot / "Missing/manifest.json";
        { std::ofstream(selectionFile) << "[]"; }
        { std::ofstream(std::filesystem::path(backup)) << "[ ]"; }
        const auto unchanged = [&] {
            return packs::ReadFileBytes(selectionFile.wstring()) == "[]" && packs::ReadFileBytes(backup) == "[ ]";
        };
        const auto lock = [](const std::filesystem::path& path) {
            const auto h = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            Check(h != INVALID_HANDLE_VALUE, "cannot lock test manifest");
            return winrt::handle(h);
        };
        auto staged = packs::Scan(root.wstring());
        Check(staged.Toggle(0), "stage the candidate before its manifest becomes busy");
        {
            packs::Apartment apartment;
            auto held = lock(manifest);
            int scans = 0;
            bool refused = false;
            try
            {
                packs::SaveChecked(staged, [&] {
                    ++scans;
                    auto result = packs::ScanInApartment(root.wstring());
                    held.close(); // A second scan would now succeed.
                    return result;
                });
            }
            catch (const packs::ScanError&) { refused = true; }
            Check(refused && scans == 1 && unchanged(), "a transient manifest failure stops before PNG validation");
        }
        bool invalid = false;
        try { packs::Save(root.wstring(), staged); } catch (const packs::TextureError&) { invalid = true; }
        Check(invalid && unchanged(), "retry validates the recovered pack and rejects its corrupt PNG");
        std::filesystem::remove(packsRoot / "Base/textures/blocks/stone.png");
        for (int changed : {1, 2})
        {
            packs::Apartment apartment;
            int scans = 0;
            bool refused = false;
            try
            {
                packs::SaveChecked(staged, [&] {
                    auto result = packs::ScanInApartment(root.wstring());
                    if (++scans == changed) result.entries.at(0).source += " ";
                    return result;
                });
            }
            catch (const packs::ScanError&) { refused = true; }
            Check(refused && scans == changed && unchanged(), "both scans must match the staged manifest bytes");
        }
        std::filesystem::copy_file(manifest, duplicate);
        {
            auto held = lock(duplicate);
            auto blocked = packs::Scan(root.wstring());
            Check(!blocked.ready && !blocked.Toggle(0) && !blocked.CanApply() && blocked.Rows().size() == 1 &&
                blocked.Rows().front() == L"Cannot read pack manifest   /   Reopen to retry",
                "an unreadable duplicate cannot leave a partial inventory editable");
            bool refused = false;
            try { packs::Save(root.wstring(), staged); } catch (const packs::ScanError&) { refused = true; }
            Check(refused && unchanged(), "a persistent manifest failure blocks saving an earlier request");
        }
        auto recovered = packs::Scan(root.wstring());
        Check(recovered.ready && recovered.entries.size() == 3 && !recovered.Toggle(0) &&
            !recovered.Toggle(1) && unchanged(), "the recovered duplicate disables both matching packs");
        std::filesystem::remove(duplicate);
        std::filesystem::remove(selectionFile);
        std::filesystem::remove(backup);
    }

    void TestSaveDuringBusyRenderer(const std::wstring& roaming, const std::wstring& options,
        const packs::native::Snapshot& snapshot, const std::string& expected)
    {
        using packs::Phase;
        // Substitute only the image, policy function and graphics call. Use
        // the production field reads, phase transitions and disk transaction.
        static bool excluded;
        static unsigned dispatches;
        static bool immediate;
        struct Access
        {
            static bool Matches(uintptr_t base) { return base == 0x140000000; }
            static bool Excluded(uintptr_t, uintptr_t) { return excluded; }
            static Phase Dispatch(packs::Runtime&, uintptr_t, const packs::Request& op, const char*&)
            {
                ++dispatches;
                if (immediate) *reinterpret_cast<BYTE*>(op.game + 0x2DC) = 2;
                return Phase::Resuming;
            }
        };
        constexpr uintptr_t base = 0x140000000;
        std::array<unsigned char, 0x1500> memory{};
        std::array<unsigned char, 0x200> manager{};
        std::array<unsigned char, 0x50> loader{};
        const auto game = reinterpret_cast<uintptr_t>(memory.data());
        const auto set = [](auto& object, size_t offset, uintptr_t value) {
            std::memcpy(object.data() + offset, &value, sizeof(value));
        };
        set(memory, 0, base + 0x10346FC0);
        set(memory, 0x38, base + 0x10347810);
        set(memory, 0x90, base + 0x10347940);
        set(memory, 0xC0, base + 0x10347AF0);
        set(memory, 0x6A8, reinterpret_cast<uintptr_t>(loader.data()));
        set(memory, 0x14D0, 1);
        set(memory, 0x14D8, 1);
        set(manager, 0x138, 1);
        set(manager, 0x58, 1);
        manager[0x18A] = 1;
        const auto never = +[] { return false; };
        enum class Scenario { Renderer, PendingLoad, LoaderUnavailable, Recovered, Immediate, ReplacedManager };
        for (const auto scenario : {Scenario::Renderer, Scenario::PendingLoad,
            Scenario::LoaderUnavailable, Scenario::Recovered, Scenario::Immediate, Scenario::ReplacedManager})
        {
            auto original = std::make_shared<PackBaseline>();
            original->path = options;
            original->selection = packs::Scan(roaming, options);
            const auto& file = original->selection.file;
            const auto old = original->selection.original;
            Check(old == "[]", "begin with an existing empty selection");
            packs::Runtime runtime;
            packs::Request request;
            NativePackChange transaction;
            transaction.baseline = original;
            transaction.snapshot = snapshot;
            excluded = false;
            dispatches = 0;
            immediate = scenario == Scenario::Immediate;
            const char* reason{};
            set(memory, 0x230, reinterpret_cast<uintptr_t>(manager.data()));
            memory[0x2DC] = 3;
            loader[0x40] = 0;
            loader[0x48] = 1;
            Check(runtime.CanOpenSettings<Access>(base, game, reason) && runtime.GraphicsReady(game),
                "allow the initial global move");
            if (scenario == Scenario::PendingLoad) loader[0x40] = 1;
            else if (scenario == Scenario::LoaderUnavailable) loader[0x48] = 0;
            else memory[0x2DC] = 2;
            Check(!runtime.GraphicsReady(game) && runtime.CanOpenSettings<Access>(base, game, reason),
                "busy renderer or loader between Move and Back preserves the selection context");
            request.phase.store(Phase::Requested);
            const auto advance = [&](ULONGLONG age, bool gameplay) {
                return runtime.Advance<Access>(request, base, game, age, gameplay, reason);
            };
            excluded = true;
            Check(!runtime.CanOpenSettings<Access>(base, game, reason) && advance(0, false) == Phase::Refused,
                "global exclusion is still checked before saving");
            excluded = false;
            manager[0x18A] = 0;
            Check(advance(0, false) == Phase::Refused, "an ineligible global manager cannot save");
            manager[0x18A] = 1;
            Check(advance(60000, false) == Phase::Refused &&
                transaction.Save(roaming, [] { return true; }) == Phase::Refused &&
                packs::ReadFileBytes(file) == old, "an expired or cancelled capture cannot save");
            request.phase.store(advance(1, false));
            Check(request.phase.load() == Phase::Save && !dispatches,
                "Back reaches the worker even with a busy renderer and the HUD covered");
            request.phase.store(transaction.Save(roaming, never));
            Check(request.phase.load() == Phase::Written && transaction.committed && transaction.written.reader &&
                packs::ReadFileBytes(file) == expected && packs::ReadFileBytes(file + L".blt.bak") == old,
                "the validated selection and backup commit independently of graphics");
            Check(advance(50, false) == Phase::Written && advance(100, true) == Phase::Written &&
                advance(59997, true) == Phase::Written && !dispatches, "graphics wait without resaving");
            const auto savedIdentity = transaction.written.identity;
            if (scenario == Scenario::Recovered || immediate || scenario == Scenario::ReplacedManager)
            {
                memory[0x2DC] = 3;
                Check(advance(59998, false) == Phase::Written && !dispatches,
                    "recovery alone cannot dispatch over a different screen");
                auto replacement = manager;
                if (scenario == Scenario::ReplacedManager)
                    set(memory, 0x230, reinterpret_cast<uintptr_t>(replacement.data()));
                request.phase.store(advance(59999, true));
                if (scenario == Scenario::ReplacedManager)
                    Check(request.phase.load() == Phase::Refused && !dispatches,
                        "a different manager cannot reload the committed selection");
                else if (immediate)
                    Check(request.phase.load() == Phase::Resuming && dispatches == 1 && request.began,
                        "state 2 on return from dispatch is retained even before the next update");
                else
                    Check(request.phase.load() == Phase::Resuming && !request.began &&
                        advance(60001, true) == Phase::Resuming && !request.began &&
                        dispatches == 1, "eligible gameplay queues the recovered renderer once");
            }
            else
            {
                request.phase.store(advance(60000, true));
                Check(request.phase.load() == Phase::TimedOut && !dispatches && !runtime.disabled,
                    "only the undelivered refresh expires");
            }
            transaction.Retire();
            packs::FileIdentity finalIdentity;
            Check(!transaction.written.reader &&
                packs::ReadFileBytes(file, packs::SelectionFile::limit, &finalIdentity) == expected &&
                finalIdentity == savedIdentity && packs::ReadFileBytes(file + L".blt.bak") == old,
                "refresh, refusal and timeout release the guard without a second save or a rollback");
            { std::ofstream(std::filesystem::path(file)) << *old; }
        }
    }

    void TestNativeSubpackPersistence(const std::filesystem::path& root, const std::filesystem::path& packsRoot,
        const std::filesystem::path& file, const packs::Text& options, packs::native::PackKey base,
        packs::native::PackKey variant)
    {
        using namespace packs::native;
        const auto folder = packsRoot / "Variants";
        std::filesystem::create_directory(folder);
        std::ofstream(folder / "manifest.json") << R"({
            "format_version":2,
            "header":{"name":"Variants","version":[1,2,3],"uuid":"773b3bb4-45ed-4126-93fa-972c24507b18"},
            "modules":[{"type":"resources","uuid":"77cc6043-008f-4702-b068-c12027a5abc6"}],
            "subpacks":[{"folder_name":"HD"},{"folder_name":"a long subpack name"}]
        })";
        const auto backup = file.wstring() + L".blt.bak";
        const auto never = +[] { return false; };
        const auto scan = [&] { return packs::Scan(root.wstring(), options); };
        const auto reject = [&](const packs::Selection& before, const Snapshot& snapshot) {
            const auto priorBackup = packs::ReadFileBytes(backup);
            bool refused = false;
            try { SaveSnapshot(root.wstring(), options, before, snapshot, never); }
            catch (...) { refused = true; }
            Check(refused && packs::ReadFileBytes(file.wstring()) == before.original &&
                packs::ReadFileBytes(backup) == priorBackup, "rejected variant changes leave both files intact");
        };
        const std::string prefix = R"([{"pack_id":"773b3bb4-45ed-4126-93fa-972c24507b18",)"
            R"("version":[1,2,3],"extra":"keep")";
        for (const std::string name : {"HD", "a long subpack name", ""})
        {
            const auto field = name.empty() ? std::string{} : R"(,"subpack":")" + name + '"';
            { std::ofstream(file) << prefix << field << "}]"; }
            const auto before = scan();
            Check(before.ready && before.saved == std::vector<packs::Text>{Identifier(variant)} &&
                std::any_of(before.entries.begin(), before.entries.end(), [&](const auto& entry) {
                    return entry.id == Identifier(variant) && !entry.supported;
                }), "the installed variant pack remains outside the editable inventory");
            const Choice keep{variant, 2, name, true};
            const Snapshot enable{{{variant, name}}, {keep, {base, 1}}};
            auto wrong = enable;
            wrong.previous[0].subpack = "different";
            reject(before, wrong);
            wrong.active[0].subpack = "different";
            reject(before, wrong); // Previous and active agree but differ from disk.
            wrong = enable;
            wrong.active[0].subpack = "different";
            reject(before, wrong);
            wrong = enable;
            ++wrong.active[0].id.version[2];
            reject(before, wrong);
            wrong = enable;
            wrong.active.erase(wrong.active.begin());
            reject(before, wrong);
            wrong = enable;
            wrong.active[1].offersVariants = true;
            reject(before, wrong); // A new native variant list cannot use a plain manifest to gain support.
            const auto save = [&](const packs::Selection& original, Snapshot captured, bool activating) {
                auto saved = SaveSnapshot(root.wstring(), options, original, std::move(captured), never);
                saved.Release();
                const auto after = scan();
                Check(after.ready && after.original == saved.bytes && packs::ReadFileBytes(backup) == original.original &&
                    after.saved == (activating ? std::vector<packs::Text>{Identifier(base), Identifier(variant)}
                        : std::vector<packs::Text>{Identifier(variant)}), "only the supported pack changes and Back backs up the old list");
                packs::Apartment apartment;
                const auto rows = packs::json::JsonArray::Parse(packs::Decode(saved.bytes));
                const auto row = rows.GetObjectAt(activating ? 1 : 0);
                Check(row.GetNamedString(L"extra") == L"keep" && packs::Version(row) == L"[1,2,3]" &&
                    (name.empty() ? !row.HasKey(L"subpack") : winrt::to_string(row.GetNamedString(L"subpack")) == name),
                    "an unrelated native change preserves the variant, version and custom metadata");
                return after;
            };
            const auto both = save(before, enable, true);
            save(both, {{{base}, {variant, name}}, {keep}}, false);
            { std::ofstream(file) << "[]"; }
            reject(scan(), {{}, {{base, 1}, keep}});
        }
        { std::ofstream(file) << prefix << R"(,"subpack":false}])"; }
        reject(scan(), {{{variant}}, {{base, 1}, {variant, 2, "", true}}});
        std::filesystem::remove(folder / "manifest.json");
        std::filesystem::remove(folder);
    }

    void TestMenuTabsAndPacks()
    {
        TemporaryToolkitConfig temp;
        const std::filesystem::path root = temp.Path() + L"-test";
        const auto shared = root / L"Minecraft Bedrock/Users/Shared/games/com.mojang";
        const auto packsRoot = shared / L"resource_packs";
        std::filesystem::create_directories(packsRoot);
        const auto empty = packs::Discover(root.wstring());
        Check(empty.complete && empty.rows.size() == 2 && empty.rows.front() == L"Shared pack folders" &&
            empty.rows.back() == L"No unpacked resource packs found", "a missing optional pack folder is allowed");
        std::filesystem::create_directories(packsRoot / "Base");
        std::filesystem::create_directories(packsRoot / "Incomplete");
        std::filesystem::create_directories(shared / L"development_resource_packs/Trial");
        std::filesystem::create_directories(packsRoot / "Missing");
        std::ofstream(packsRoot / "Incomplete/manifest.json") << "{}";
        std::ofstream(packsRoot / "Base/manifest.json") << R"({
            "format_version":2,
            "header":{"name":"Base","description":"Example","version":[1,0,0],"min_engine_version":[1,20,0],
                "uuid":"472a174c-d441-42b9-bc4b-ad367a0a23db"},
            "modules":[{"type":"resources","version":[1,0,0],"uuid":"77cc6043-008f-4702-b068-c12027a5abc6"}]
        })";
        std::ofstream(shared / "development_resource_packs/Trial/manifest.json") << "{}";
        const auto interrupted = packs::Discover(root.wstring(), [](HANDLE, LPWIN32_FIND_DATAW) -> BOOL {
            SetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        });
        Check(!interrupted.complete, "unexpected enumeration failure cannot finish a scan");
        const auto rows = packs::Discover(root.wstring()).rows;
        Check(rows.size() == 4 && rows[1] == L"Development folder / Trial" &&
            rows[2] == L"Resource folder / Base" && rows[3] == L"Resource folder / Incomplete",
            "valid and incomplete manifests label only their folders and missing manifests stay hidden");
        std::filesystem::remove(shared / "development_resource_packs/Trial/manifest.json");
        const auto retry = packs::Discover(root.wstring()).rows;
        Check(retry.size() == 3 && retry[1] == rows[2] && retry.back() == rows.back() && !std::filesystem::exists(shared / "global_resource_packs.json"),
            "loss of a candidate cannot mutate the saved selection or hide another directory");
        const auto profileDir = root / "Minecraft Bedrock" / "Users" / "Test" / "games" / "com.mojang" / "minecraftpe";
        std::filesystem::create_directories(profileDir);
        const auto selectionFile = profileDir / "global_resource_packs.json";
        TestSelectionOwnership(selectionFile);
        std::fputs("Pack Switcher: scanning manifests\n", stderr);
        auto selection = packs::Scan(root.wstring());
        Check(selection.ready && selection.entries.size() == 2 && !selection.original &&
            selection.Toggle(0) && !selection.Toggle(1), "only a valid unpacked resource pack can be staged");
        std::fputs("Pack Switcher: reopening on a fresh worker\n", stderr);
        const auto reopened = std::async(std::launch::async, [&] { return packs::Scan(root.wstring()); }).get();
        Check(reopened.ready && reopened.entries.size() == 2 && reopened.entries[0].supported &&
            reopened.entries[0].id == selection.entries[0].id, "a fresh worker can parse the same manifest");
        std::fputs("Pack Switcher: checking texture rejection\n", stderr);
        const auto textureDir = packsRoot / "Base/textures/blocks";
        std::filesystem::create_directories(textureDir);
        const auto stone = textureDir / "stone.png";
        std::ofstream(stone, std::ios::binary) << "Not a PNG";
        bool rejected = false;
        try { packs::Save(root.wstring(), selection); } catch (const packs::TextureError&) { rejected = true; }
        Check(rejected && !std::filesystem::exists(selectionFile), "corrupt texture rejected before writing");
        using namespace packs::native;
        const PackKey baseKey{0x472a174cd44142b9, 0xbc4bad367a0a23db, {1, 0, 0}};
        const Snapshot enable{{}, {{baseKey, 7}}};
        const auto firstOptions = (profileDir / "options.txt").wstring();
        const auto never = +[] { return false; };
        const auto refuses = [&](const auto& baseline, const auto& captured, const auto& options) {
            try { SaveSnapshot(root.wstring(), options, baseline, captured, never); }
            catch (...) { return true; }
            return false;
        };
        Check(refuses(selection, enable, firstOptions) && !std::filesystem::exists(selectionFile),
            "native activate validates PNGs before creating the selection");
        TestPackScanCompleteness(root, packsRoot, selectionFile);
        const auto backupFile = selectionFile.wstring() + L".blt.bak";
        { std::ofstream(std::filesystem::path(backupFile)) << "[  ]"; }
        { std::ofstream(selectionFile) << "[ ]"; }
        Check(refuses(selection, enable, firstOptions) && packs::ReadFileBytes(selection.file) == "[ ]" &&
            packs::ReadFileBytes(backupFile) == "[  ]", "competing creation wins and the existing backup survives");
        std::filesystem::remove(selectionFile);
        // Simulate each competing writer after the last clean inventory
        // read, immediately before SaveChecked opens the exclusive target.
        for (int race = 0; race < 3; ++race)
        {
            if (race) { std::ofstream(selectionFile) << "[]"; }
            auto before = packs::Scan(root.wstring(), firstOptions);
            Check(before.Toggle(0), "prepare native selection for a late writer");
            packs::Apartment apartment;
            int scans = 0;
            bool failed = false;
            const auto replacement = profileDir / L"competing.json";
            packs::FileIdentity competitor;
            try
            {
                packs::SaveChecked(before, [&] {
                    auto clean = packs::ScanInApartment(root.wstring(), firstOptions);
                    if (++scans == 2)
                    {
                        if (race == 2)
                        {
                            { std::ofstream(replacement) << "[]"; }
                            Check(MoveFileExW(replacement.c_str(), selectionFile.c_str(), MOVEFILE_REPLACE_EXISTING),
                                "install a competing file with identical bytes");
                        }
                        else { std::ofstream(selectionFile) << "[ ]"; }
                        packs::ReadFileBytes(before.file, packs::SelectionFile::limit, &competitor);
                    }
                    return clean;
                });
            }
            catch (const std::runtime_error&) { failed = true; }
            packs::FileIdentity actual;
            const auto bytes = packs::ReadFileBytes(before.file, packs::SelectionFile::limit, &actual);
            Check(failed && scans == 2 && actual == competitor && (race != 2 || !(actual == before.source)) &&
                bytes == (race == 2 ? "[]" : "[ ]") && packs::ReadFileBytes(backupFile) == "[  ]",
                "last-moment create, edit or identical-byte replacement preserves both files");
            std::filesystem::remove(selectionFile);
        }
        auto invalidChoice = enable;
        invalidChoice.active[0].id.version[0] = 2;
        Check(refuses(selection, invalidChoice, firstOptions), "activation requires a matching manifest version");
        invalidChoice = enable;
        invalidChoice.active.push_back({baseKey, 3});
        Check(refuses(selection, invalidChoice, firstOptions), "duplicate native rows are rejected");
        const auto manifest = packsRoot / "Base/manifest.json";
        const auto contents = packs::ReadFileBytes(manifest.wstring()).value();
        { std::ofstream(manifest, std::ios::binary) << contents.substr(0, contents.rfind('}')) <<
            R"(,"dependencies":[{}]})"; }
        Check(refuses(packs::Scan(root.wstring()), enable, firstOptions) && !std::filesystem::exists(selectionFile) &&
            packs::ReadFileBytes(backupFile) == "[  ]", "dependency rejection happens before any write");
        { std::ofstream(manifest, std::ios::binary) << contents; }
        std::filesystem::remove(backupFile);
        std::fputs("Pack Switcher: checking save and recovery\n", stderr);
        // Back publishes only value data. Finish the callback while the
        // worker is deliberately stopped before any backup or disk access.
        std::promise<void> start;
        auto work = std::async(std::launch::async, [&, captured = enable, gate = start.get_future()] {
            gate.wait();
            return SaveSnapshot(root.wstring(), firstOptions, selection, captured, never);
        });
        const bool untouched = !std::filesystem::exists(selectionFile) && !std::filesystem::exists(backupFile);
        start.set_value();
        auto selected = work.get();
        const auto& selectedBytes = selected.bytes;
        Check(untouched && selected.reader && packs::ReadFileBytes(selection.file) == selectedBytes,
            "an immediate Back does not need worker preflight to capture and later save");
        selected.Release();
        for (int i = 0; i < 2; ++i)
            Check(packs::Scan(root.wstring()).saved == selection.order,
                "independent profile readers see the same saved global selection");
        auto active = packs::Scan(root.wstring());
        Check(active.saved == selection.order && active.Toggle(0) && active.order.empty(),
            "a newly selected pack can be turned off");
        const Snapshot disable{{{baseKey}}, {}};
        Check(refuses(active, enable, firstOptions), "a stale previous model cannot drive another save");
        {
            const auto pretty = std::string("\n[\n\t\n\t{\n\t\t\"pack_id\" : \"472a174c-d441-42b9-bc4b-ad367a0a23db\",") +
                "\n\t\t\"version\" : [ 1, 0, 0 ]\n\t}\n]\n";
            auto prior = std::make_shared<PackBaseline>();
            prior->path = firstOptions;
            prior->selection = active;
            const auto overwrite = [&](const std::string& bytes) { std::ofstream(selectionFile, std::ios::binary) << bytes; };
            const auto refuse = [&](std::string bytes) {
                overwrite(bytes);
                auto copy = active;
                bool refused = false;
                try { RefreshFormatting(copy); }
                catch (const packs::ScanError&) { refused = true; }
                Check(refused && copy.original == selectedBytes && packs::ReadFileBytes(active.file) == bytes,
                    "never adopt changed selection tokens");
            };
            refuse("[]");
            refuse(pretty.substr(0, pretty.find('}')) + ",\"extra\":1}]");
            Check(SelectionTokens(R"(["a\" b"])") != SelectionTokens(R"(["a\"b"])"),
                "spaces in quoted metadata survive normalization even after escaped quotes");
            overwrite(pretty);
            NativePackChange edit;
            edit.baseline = prior;
            edit.snapshot = disable;
            Check(edit.Save(root.wstring(), never) == packs::Phase::Written &&
                edit.written.bytes == "[]" && prior->selection.original == selectedBytes &&
                edit.baseline->selection.original == pretty && packs::ReadFileBytes(backupFile) == pretty,
                "deactivation after native reformatting preserves the exact pre-write backup");
            edit.committed = false;
            edit.Retire();
            Check(packs::ReadFileBytes(active.file) == pretty, "a cancelled write restores the reformatted generation");
            overwrite(selectedBytes);
        }
        auto cleared = SaveSnapshot(root.wstring(), firstOptions, active, disable, never);
        Check(cleared.bytes == "[]" && packs::ReadFileBytes(active.file + L".blt.bak") == selectedBytes &&
            packs::Restore(active, cleared), "selection backup and checked restoration");
        { std::ofstream(selectionFile) << "[]"; }
        Check(!packs::Restore(selection, selected), "restoration respects a subsequent external edit");
        const auto prefix = selectedBytes.substr(0, selectedBytes.size() - 1) + ",";
        const std::string unlisted = R"({"pack_id":"773b3bb4-45ed-4126-93fa-972c24507b18","extra":"keep")";
        for (const auto& invalid : {prefix + selectedBytes.substr(1), prefix + "{}]", prefix + unlisted + "}]",
            prefix + unlisted + R"(,"version":[1,-1,0]}])"})
        {
            { std::ofstream(selectionFile) << invalid; }
            const auto broken = packs::Scan(root.wstring());
            Check(!broken.ready && !broken.CanApply() && broken.saved.empty() && broken.order.empty() &&
                broken.Rows().front() == L"Cannot read saved pack selection",
                "a duplicate or malformed second entry preserves the error without partial selection state");
        }
        const auto validUnlisted = unlisted + R"(,"version":[1,2,3]})";
        { std::ofstream(selectionFile) << prefix << validUnlisted << "]"; }
        // Native model iteration order is unrelated to enabled priority.
        // Keep the unlisted item intact and sort by unsigned rank.
        const PackKey otherKey{0x773b3bb445ed4126, 0x93fa972c24507b18, {1, 2, 3}};
        const Snapshot reordered{{{baseKey}, {otherKey}}, {{baseKey, UINT64_MAX - 1}, {otherKey, 3}}};
        {
            const auto before = packs::Scan(root.wstring(), firstOptions);
            auto invalid = reordered;
            invalid.active[0].priority = 3;
            Check(refuses(before, invalid, firstOptions), "ambiguous priority cannot determine a native order");
            invalid = reordered;
            invalid.active.pop_back();
            Check(refuses(before, invalid, firstOptions), "an unrelated row cannot be removed");
            auto ordered = SaveSnapshot(root.wstring(), firstOptions, before, reordered, never);
            const auto after = packs::Scan(root.wstring(), firstOptions);
            Check(after.saved == std::vector<packs::Text>{Identifier(otherKey), Identifier(baseKey)} &&
                ordered.bytes.find("keep") != std::string::npos && packs::ReadFileBytes(backupFile) == before.original,
                "sort by ascending unsigned priority and preserve unlisted metadata");
            auto baseline = std::make_shared<PackBaseline>();
            baseline->selection = before;
            NativePackChange transaction;
            transaction.baseline = baseline;
            transaction.written = std::move(ordered);
            transaction.committed = true;
            transaction.Retire();
            Check(packs::ReadFileBytes(before.file) == after.original,
                "navigation or a rendering refusal after commit cannot reverse the selection");
            baseline->selection = after;
            transaction.baseline = baseline;
            transaction.written = SaveSnapshot(root.wstring(), firstOptions, after,
                {{{otherKey}, {baseKey}}, {{baseKey, 1}, {otherKey, 2}}}, never);
            const auto priorStatus = g_packSaveUnconfirmed.load();
            transaction.Retire();
            Check(g_packSaveUnconfirmed.load() && packs::ReadFileBytes(before.file) == after.original,
                "rollback is limited to an uncommitted write cancelled before publication");
            g_packSaveUnconfirmed.store(priorStatus);
            { std::ofstream(selectionFile) << *before.original; }
        }
        auto mixed = packs::Scan(root.wstring());
        Check(mixed.ready && mixed.saved.size() == 2 && mixed.Toggle(0),
            "valid unlisted selections permit editing a discovered pack");
        auto retained = packs::Save(root.wstring(), mixed);
        retained.Release();
        {
            packs::Apartment apartment;
            const auto rows = packs::json::JsonArray::Parse(packs::Decode(retained.bytes));
            const auto row = rows.GetObjectAt(0);
            Check(rows.Size() == 1 && packs::Text(row.GetNamedString(L"pack_id")) == mixed.saved[1] &&
                row.GetNamedString(L"extra") == L"keep" && packs::Version(row) == L"[1,2,3]",
                "saving preserves a valid unlisted pack's version and metadata");
        }
        TestNativeSubpackPersistence(root, packsRoot, selectionFile, firstOptions, baseKey, otherKey);
        std::filesystem::remove(selectionFile);
        std::filesystem::copy_file(packsRoot / "Base/manifest.json", packsRoot / "Missing/manifest.json");
        auto duplicate = packs::Scan(root.wstring());
        Check(!duplicate.Toggle(0) && !duplicate.Toggle(2), "duplicate pack identity excluded");
        bool stale = false;
        try { packs::Save(root.wstring(), selection); } catch (...) { stale = true; }
        Check(stale && !std::filesystem::exists(selectionFile), "stale inventory rejected before writing");
        std::filesystem::remove(packsRoot / "Missing/manifest.json");
        std::filesystem::create_directories(root / "Minecraft Bedrock/Users/Second/games/com.mojang/minecraftpe");
        Check(!packs::Scan(root.wstring()).ready, "ambiguous account cannot be edited");
        const auto other = root / "Minecraft Bedrock/Users/Second/games/com.mojang/minecraftpe";
        const auto secondOptions = (other / "options.txt").wstring();
        const auto otherFile = other / "global_resource_packs.json";
        { std::ofstream(otherFile) << selectedBytes; std::ofstream(selectionFile) << "[]"; }
        const auto first = packs::Scan(root.wstring(), firstOptions);
        const auto second = packs::Scan(root.wstring(), secondOptions);
        Check(first.ready && second.ready && first.saved.empty() && second.saved == selection.order &&
            !packs::Scan(root.wstring(), L"C:\\unknown\\options.txt").ready,
            "profiles with different saved selections resolve only through active options");
        {
            Check(refuses(first, enable, secondOptions) && packs::ReadFileBytes(otherFile.wstring()) == selectedBytes,
                "account changes cannot replay a selection into the new account");
            { std::ofstream(std::filesystem::path(backupFile)) << "[  ]"; }
            { std::ofstream(selectionFile) << "[ ]"; }
            Check(refuses(first, enable, firstOptions) && packs::ReadFileBytes(first.file) == "[ ]" &&
                packs::ReadFileBytes(backupFile) == "[  ]", "concurrent edits preserve the live selection and backup");
            { std::ofstream(selectionFile) << "[]"; }
            TestSaveDuringBusyRenderer(root.wstring(), firstOptions, enable, selectedBytes);
            auto pinned = SaveSnapshot(root.wstring(), firstOptions, first, enable, never);
            Check(pinned.reader && pinned.bytes == selectedBytes && packs::ReadFileBytes(backupFile) == "[]",
                "only the captured account is updated with a backup of its previous bytes");
            pinned.Release();
        }
        // Symbolic links require Developer Mode or the create-link privilege.
        std::error_code linkError;
        std::filesystem::create_directory_symlink(packsRoot / "Base", packsRoot / "Link", linkError);
        if (!linkError)
            Check(packs::Discover(root.wstring()).rows == retry, "a linked pack directory is excluded");
        else
            std::cout << "Skipped pack directory link test: " << linkError.value() << '\n';
        std::filesystem::create_symlink(packsRoot / "Base/manifest.json", packsRoot / "Missing/manifest.json", linkError);
        if (!linkError)
            Check(packs::Discover(root.wstring()).rows == retry, "a linked manifest is excluded");
        else
            std::cout << "Skipped manifest link test: " << linkError.value() << '\n';
        // Keep the fixture within the Win32 path budget even under long worktree paths.
        const auto overhead = (packsRoot / "Z/manifest.json").native().size();
        const std::wstring longName((std::min<size_t>)(96, MAX_PATH > overhead ? MAX_PATH - overhead : 1), L'Z');
        std::filesystem::create_directories(packsRoot / longName);
        std::ofstream(packsRoot / longName / "manifest.json") << "invalid";
        const auto withLongName = packs::Discover(root.wstring()).rows;
        Check(withLongName.size() == 4 && withLongName.back() == L"Resource folder / " + longName,
            "a long folder label with malformed content is still only a discovery result");
        for (int i = 0; i < 260; ++i)
            std::ofstream(packsRoot / std::to_wstring(i)) << "junk";
        const auto limited = packs::Discover(root.wstring());
        Check(!limited.complete && limited.rows.front() == empty.rows.front() && limited.rows.back() == L"Scan limit reached",
            "non-pack entries also consume the shared scan budget");
        std::filesystem::remove_all(root);
        std::fputs("Pack Switcher: checking menu input\n", stderr);
        ClearMenuFrame();
        g_menuSize = {1280, 720};
        g_menuOpen.store(true);
        g_menuNavigation = {};
        SetMenuScroll(0);
        auto press = [](int key) { ApplyMenuKey(key, false, FixtureInput(0, 1)); };
        const bool exact = std::exchange(g_autoReqExactBuild, false);
        const bool verified = std::exchange(g_minecraftGameUpdateReplacementVerified, true);
        const bool ready = g_packSettingsReady.exchange(true);
        const auto packTile = Layout(1280, 720, g_menuNavigation).Find(MenuPacks)->rect;
        const auto toggle = [&] {
            UseMenuMouseEvent({MenuMouseEvent::Left, int(packTile.X + packTile.Width / 2),
                int(packTile.Y + packTile.Height / 2), 0, FixtureInput(0, 1)});
            Check(g_menuNavigation.page == Page::Home && !g_menuNavigation.OpenSettings(),
                "Pack Switcher has no custom selection page");
        };
        toggle();
        Check(!MenuView().enabled[MenuPacks], "unsupported builds cannot enable pack switching");
        g_autoReqExactBuild = true;
        toggle();
        Check(MenuView().enabled[MenuPacks], "Home enables native pack switching");
        toggle();
        Check(!MenuView().enabled[MenuPacks], "Home disables native pack switching");
        g_autoReqExactBuild = exact;
        g_minecraftGameUpdateReplacementVerified = verified;
        g_packSettingsReady.store(ready);
        g_menuNavigation.Show(Page::Home);
        press(VK_TAB);
        Check(g_menuNavigation.page == Page::Favorites, "Tab opens empty Favorites");
        for (int arrow : {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT})
        {
            g_menuKeysPending = {arrow, VK_RETURN};
            DrainMenuKeys(false);
            Check(g_menuOpen.load() && g_menuNavigation.page == Page::Favorites &&
                !g_menuHasSelection && !g_menuKeyboardSelection && !g_menuEditing,
                "arrows and Enter cannot activate a hidden avatar on Favorites");
        }
        press(VK_APPS);
        press(VK_TAB);
        Check(g_menuNavigation.page == Page::General, "Tab still leaves Favorites for Settings");
        press(VK_TAB);
        press(VK_TAB);
        press(VK_ESCAPE);
        Check(!g_menuOpen.load(), "Escape still dismisses the menu from Favorites");
        CloseMenu();
        for (auto tab : {1, 2, 0})
        {
            ClearMenuFrame();
            g_menuSize = {1280, 720};
            g_menuOpen.store(true);
            g_menuNavigation.Show(tab ? Page::Home : Page::Sneak);
            auto input = FixtureInput(0, 1);
            const auto& rect = input.geometry->layout.tabs[tab];
            UseMenuMouseEvent({MenuMouseEvent::Left, int(rect.X + rect.Width / 2), int(rect.Y + rect.Height / 2), 0, input});
            Check(g_menuNavigation.page == kTabs[tab], "the visible tab opens its own page");
            ApplyMenuKey(VK_TAB, false, input);
            Check(g_menuNavigation.page == kTabs[(tab + 1) % 3], "Tab follows the latest requested destination");
            CloseMenu();
        }
        g_menuNavigation = {};
    }

    void TestGridPresentationClock()
    {
        using namespace menupresent;
        for (const auto source : {Page::Home, Page::Favorites})
        {
            constexpr int width = 1280, height = 720;
            PresentedMenu presentation;
            const auto session = presentation.Reset();
            const auto destination = source == Page::Home ? Page::Favorites : Page::Home;
            View view;
            view.navigation.SetFavorites((1u << MenuDay) | (1u << MenuFps));
            SwitchMotion motion;
            const auto prepare = [&](Page page, double now)
            {
                view.navigation.Show(page);
                presentation.AnchorGrid(motion.grid);
                const bool moving = motion.Sample(view, now);
                auto layout = GridLayout(Layout(width, height, view.navigation), view);
                auto bitmap = std::make_shared<MenuPixels>();
                bitmap->SetBlurMasks(layout, view);
                bitmap->geometry = std::make_shared<MenuGeometry>(session, width, height, view,
                    std::move(layout), HomeMotion{}, 0.f, true, nullptr);
                bitmap->state = std::make_shared<MenuState>(MenuState{{view, 0, 0}, {}, motion, now, moving});
                return MenuFrame{bitmap, 1, ++menuSerial};
            };
            const auto tile = [](const MenuFrame& frame)
            {
                return frame.bitmap->geometry->layout.Find(MenuFps)->rect;
            };
            const auto commit = [&](const MenuFrame& frame, double now)
            {
                Check(presentation.Complete(frame, S_OK, S_OK, true, now), "confirm grid frame");
                const auto input = presentation.Read();
                const auto rect = tile(frame);
                const auto gear = Layout::Gear(rect, MenuFps);
                const int x = int(gear.X + gear.Width / 2), y = int(gear.Y + gear.Height / 2);
                const auto& masks = frame.bitmap->incomingBoxes;
                bool matched = false;
                for (UINT i = 0; i < masks.count; ++i)
                    matched |= masks.shapes[i].rect.left == rect.X && masks.shapes[i].rect.top == rect.Y;
                Check(matched && input.Hit(x, y, width, height) == input.geometry->layout.Find(MenuFps)->index &&
                    input.GearAt(MenuFps, x, y), "grid blur and hit follow the committed gear");
            };

            const auto original = prepare(source, 0);
            commit(original, 0);
            const auto first = prepare(destination, 10);
            presentation.Complete(first, S_OK, E_FAIL, true, 20);
            presentation.Complete(first, S_OK, S_OK, false, 40);
            presentation.Complete(first, E_FAIL, S_OK, true, 60);
            const auto delayed = prepare(destination, 220);
            Check(tile(first).Equals(tile(original)) && tile(delayed).Equals(tile(original)) && motion.grid.pending,
                "a 200 ms delay and failed or passive presents cannot consume grid travel");
            commit(delayed, 250);
            Check(!presentation.Complete(first, S_OK, S_OK, true, 260), "ignore late first bitmap");
            commit(prepare(destination, 250), 270);
            const auto middle = prepare(destination, 327.5);
            commit(middle, 330);
            const auto endpoint = prepare(destination, 405);
            const auto from = tile(original), half = tile(middle), to = tile(endpoint);
            Check(!from.Equals(to) && std::abs(half.X - (from.X + to.X) / 2) < .01f &&
                std::abs(half.Y - (from.Y + to.Y) / 2) < .01f && !view.movingTiles,
                "the first confirmed destination anchors the full 155 ms grid movement");

            // The newer endpoint was prepared but never shown. A queued
            // reversal restores the displayed motion, just as AnimatePageChange does.
            motion = presentation.Read().state->switches;
            const auto reverse = prepare(source, 420);
            const auto held = prepare(source, 620);
            Check(tile(reverse).Equals(half) && tile(held).Equals(half) && motion.grid.pending,
                "a delayed reversal starts from the displayed midpoint");
            commit(held, 650);
            const auto returning = prepare(source, 727.5);
            commit(returning, 730);
            Check(std::abs(tile(returning).X - (from.X + half.X) / 2) < .01f &&
                std::abs(tile(returning).Y - (from.Y + half.Y) / 2) < .01f,
                "the reverse movement has its own confirmed start");
            const auto finish = prepare(source, 805);
            commit(finish, 805);
            Check(tile(finish).Equals(from) && !view.movingTiles, "the reversal reaches its original cell");
        }
    }

    void TestGridMotion()
    {
        for (const int width : {640, 1280, 2566})
        {
            View view;
            const int height = width * 9 / 16;
            view.navigation.SetFavorites((1u << MenuDay) | (1u << MenuFps));
            SwitchMotion motion;
            const auto sample = [&](Page page, double now)
            {
                view.navigation.Show(page);
                motion.Sample(view, now);
                motion.grid.Confirm(now);
                return GridLayout(Layout(width, height, view.navigation), view);
            };
            const auto home = sample(Page::Home, 0);
            const auto first = sample(Page::Favorites, 10);
            const auto middle = sample(Page::Favorites, 87.5);
            const auto tile = middle.Find(MenuFps)->rect;
            Check(first.items.size() == 3 && !first.Find(MenuAutoReq) && !first.Find(MenuBright) &&
                first.Find(MenuFps)->rect.Equals(home.Find(MenuFps)->rect) &&
                middle.Find(Avatar)->rect.Equals(home.Find(Avatar)->rect) &&
                middle.Find(MenuDay)->rect.Equals(home.Find(MenuDay)->rect) &&
                tile.X > first.Find(MenuFps)->rect.X && tile.Y < first.Find(MenuFps)->rect.Y,
                "only shared modules change position as Favorites compacts");
            MenuPixels bitmap;
            bitmap.SetBlurMasks(middle, view);
            MenuInput input;
            input.geometry = std::make_shared<MenuGeometry>(1, width, height, view, middle, HomeMotion{}, 0.f, true, nullptr);
            input.opacity = 1;
            const auto gear = Layout::Gear(tile, MenuFps);
            const int x = int(gear.X + gear.Width / 2), y = int(gear.Y + gear.Height / 2);
            Check(bitmap.incomingBoxes.count == 2 && bitmap.incomingBoxes.shapes[1].rect.left == tile.X && bitmap.incomingBoxes.shapes[1].rect.top == tile.Y &&
                input.Hit(x, y, width, height) == 2 && input.GearAt(MenuFps, x, y),
                "moving box, blur and retained pointer geometry agree");
            const auto reverse = sample(Page::Home, 125);
            Check(reverse.Find(MenuFps)->rect.Equals(tile) && !reverse.Find(MenuAutoReq) &&
                input.Hit(x, y, width, height) == 2, "reversal retains the presented position and queued input");
            const auto end = sample(Page::Home, 280);
            Check(end.items.size() == home.items.size() && end.Find(MenuFps)->rect.Equals(home.Find(MenuFps)->rect),
                "Home reveals vacated slots and returns modules to their original locations");
            view.navigation.SetFavorites((1u << MenuDay) | (1u << MenuFps) | (1u << MenuBright));
            for (int step = 0; step <= 60; ++step)
            {
                const auto grid = sample(Page::Favorites, 290 + step * 155. / 60);
                const auto& fps = grid.Find(MenuFps)->rect;
                const auto& bright = grid.Find(MenuBright)->rect;
                Gdiplus::RectF overlap;
                Check(!Gdiplus::RectF::Intersect(overlap, fps, bright) ||
                    overlap.Width * overlap.Height < .4f * fps.Width * fps.Height,
                    "exchanging columns never obscures a shared module");
            }
            view.navigation.SetFavorites(0);
            const auto empty = sample(Page::Favorites, 460);
            Check(empty.items.size() == 1 && empty.Find(Avatar)->rect.Equals(home.Find(Avatar)->rect),
                "empty Favorites retains only the decorative portrait");
        }
    }

    void TestMovingGridInput()
    {
        using namespace menupresent;
        TemporaryToolkitConfig config;
        const auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        ClearMenuFrame();
        g_menuSize = {1280, 720};
        g_menuOpen.store(true);
        menuOpacity.store(1);
        g_homeMotion = {};
        g_menuNavigation = {};
        const auto present = [](Page page, double now)
        {
            if (page != g_menuNavigation.page) g_menuNavigation.Show(page);
            auto view = MenuView();
            SampleMenuSwitches(view, 0, now);
            CommitMenuPage({view, 0, 0});
            auto bitmap = std::make_shared<MenuPixels>();
            bitmap->geometry = std::make_shared<MenuGeometry>(g_menuSession, 1280, 720, view,
                GridLayout(Layout(1280, 720, view.navigation), view), g_homeMotion, 0.f, true, nullptr);
            bitmap->state = std::make_shared<MenuState>(MenuState{*g_displayedPage, {}, g_switchMotion, now, g_switchesMoving});
            Check(presentedMenu.Complete({bitmap, 1, ++menuSerial}, S_OK, S_OK, true, now), "present grid input fixture");
            presentedMenu.AnchorGrid(g_switchMotion.grid);
            return presentedMenu.Read();
        };
        g_menuNavigation.SetFavorites((1u << MenuDay) | (1u << MenuFps) | (1u << MenuBright));
        present(Page::Home, 0);
        present(Page::Favorites, 10);
        const auto middle = present(Page::Favorites, 87.5);
        const auto& layout = middle.geometry->layout;
        const auto& front = *layout.Find(MenuBright);
        const auto& rear = *layout.Find(MenuFps);
        const float u = front.rect.Height / 86;
        const auto hit = [&](float x, float y, const HomeMotion* home = nullptr)
        {
            return layout.Hit(front.rect.X + x * u, front.rect.Y + y * u, home);
        };
        Check(hit(5, 5) == rear.index && hit(40, 10) == front.index,
            "a clear rounded corner exposes FPS while a solid overlap belongs to Full Bright");
        HomeMotion home;
        home.scale[MenuBright] = -.02f;
        Check(hit(5, 14, &home) == rear.index && hit(3, 43, &home) == front.index,
            "contraction cannot steal a visible rear hit but keeps the isolated press edge");
        home.scale[MenuBright] = .032f;
        Check(hit(-5, 43, &home) == front.index && hit(-5, 1, &home) == -1,
            "expanded fill accepts its new edge but keeps the rounded corner clear");

        const auto click = [&](float x, float y)
        {
            UseMenuMouseEvent({MenuMouseEvent::Left, int(std::lround(x)), int(std::lround(y)), 0, middle});
        };
        const auto gear = Layout::Gear(rear.rect, MenuFps);
        click(gear.X + gear.Width / 2, gear.GetBottom() - 3 * u);
        Check(g_menuNavigation.page == Page::Favorites && g_homeMotion.pressed == MenuBright,
            "a covered gear cannot open the obscured module");
        click(gear.X + gear.Width / 2, gear.Y + gear.Height / 2);
        Check(g_menuNavigation.page == Page::Fps, "the exposed part of a moving gear opens its own settings");

        const auto returning = [&](unsigned mask)
        {
            ClearMenuFrame();
            g_homeMotion = {};
            g_menuHasSelection = g_menuKeyboardSelection = false;
            g_menuNavigation.SetFavorites(mask);
            present(Page::Favorites, 100);
            return present(Page::Home, 110);
        };
        constexpr unsigned fps = 1u << MenuFps;
        auto held = returning(fps);
        Check(!held.geometry->layout.Find(MenuDay) && held.geometry->layout.Find(MenuFps),
            "the first Home frame withholds Always Day while FPS occupies the slot");
        g_menuKeysPending = {VK_DOWN, VK_RETURN};
        present(Page::Home, 265);
        DrainMenuKeys(false);
        Check(!g_menuHasSelection && g_homeMotion.pressed < 0,
            "a delayed Down and Enter cannot activate a tile absent when the keys were captured");
        g_menuKeysPending = {VK_DOWN, VK_RETURN};
        DrainMenuKeys(false);
        Check(g_menuHasSelection && g_homeMotion.pressed == MenuDay,
            "new keyboard selection and activation work after the slot clears");

        for (const int arrow : {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT})
        {
            returning(fps);
            g_menuHasSelection = true;
            const int start = arrow == VK_UP ? 3 : arrow == VK_DOWN || arrow == VK_RIGHT ? 9 : 2;
            g_menuNavigation.index = start;
            g_menuKeysPending = {arrow};
            present(Page::Home, 265);
            DrainMenuKeys(false);
            Check(g_menuNavigation.index == start, "queued arrows reject a withheld destination");
        }
        returning(fps);
        g_menuHasSelection = true;
        g_menuKeysPending = {VK_RETURN, 'F'};
        present(Page::Home, 265);
        DrainMenuKeys(false);
        Check(g_homeMotion.pressed < 0 && g_menuNavigation.favorites == fps,
            "Enter and F independently reject an already selected but hidden tile");
        g_menuKeysPending = {'F'};
        DrainMenuKeys(false);
        Check(g_menuNavigation.Favorite(MenuDay), "fresh F pins the revealed tile");

        held = returning(fps | (1u << MenuBright));
        Check(!held.geometry->layout.Find(MenuAutoReq), "Full Bright initially covers the Auto RQ slot");
        g_menuHasSelection = true;
        g_menuNavigation.index = 2;
        g_menuKeysPending = {VK_APPS};
        present(Page::Home, 265);
        DrainMenuKeys(false);
        Check(g_menuNavigation.page == Page::Home, "queued Apps cannot open an unseen settings gear");
        g_menuKeysPending = {VK_APPS};
        DrainMenuKeys(false);
        Check(g_menuNavigation.page == Page::AutoReq, "fresh Apps opens settings after the slot clears");

        ClearMenuFrame();
        g_menuNavigation.SetFavorites(fps);
        present(Page::Favorites, 400);
        g_menuHasSelection = true;
        g_menuKeysPending = {VK_RETURN, 'F', VK_APPS};
        g_menuNavigation.SetFavorites(1u << MenuZoom);
        present(Page::Favorites, 410);
        DrainMenuKeys(false);
        Check(g_menuNavigation.page == Page::Favorites && g_menuNavigation.Favorite(MenuZoom) &&
            g_homeMotion.pressed < 0, "a different module at the same Favorites index cannot inherit queued keys");
        CloseMenu();
        g_menuNavigation = {};
        g_toolkitConfigPath = previousPath;
    }

    void TestIconMenu()
    {
        TemporaryToolkitConfig config;
        const auto previous = std::exchange(g_toolkitConfigPath, config.Path());
        Check(LoadFavorites(config.Path()) == ((1u << MenuDay) | (1u << MenuBright) | (1u << MenuNametag) | (1u << MenuZoom)),
            "only the four default modules are pinned when the list is missing");
        config.Set(L"ClientMenu", L"Favorites", L"");
        Check(!LoadFavorites(config.Path()), "an explicitly empty list survives an upgrade");
        const auto enabled = std::exchange(g_blurEnabled, true);
        const auto blur = std::exchange(g_menuBlur, 6);
        const bool zoom = g_zoomEnabled;
        ClearMenuFrame();
        g_menuSize = {1280,720};
        g_menuOpen.store(true);
        g_menuNavigation = {};
        const auto ready = InterlockedExchange(&g_zoomReadiness, 2);
        menuOpacity.store(.35f);
        ActivateMenuControl(MenuZoom);
        AdvanceToast(177, Motion{0,1,0,340}.At(177,true));
        Check(g_zoomEnabled != zoom && MenuView().toast.empty(),
            "an early module press applies immediately without clipping feedback during opening");
        menuOpacity.store(1);
        AdvanceToast(340, 1);
        Check(!MenuView().toast.empty() && ToastOpacity(340) == 0 && ToastOpacity(450) == 1,
            "early feedback gets its full entrance after the menu settles");
        g_zoomEnabled.store(zoom);
        InterlockedExchange(&g_zoomReadiness, ready);
        g_homeMotion = {};
        SetMenuScroll(0);
        const auto click = [](Gdiplus::RectF rect, MenuMouseEvent::Kind kind = MenuMouseEvent::Left)
        {
            UseFixtureMouse({kind, int(rect.X + rect.Width/2), int(rect.Y + rect.Height/2)});
        };
        auto settle = [] { CommitMenuPage({MenuView(),0,0}); };
        settle();
        const Layout home(1280,720,g_menuNavigation);
        const auto gear = Layout::Gear(home.Find(MenuZoom)->rect, MenuZoom);
        g_menuHasSelection = false;
        PrepareFixtureBitmap();
        PresentFixtureBitmap();
        click(gear);
        Check(g_menuNavigation.page == Page::Zoom && zoom == g_zoomEnabled, "gear never toggles the module");
        settle();
        PrepareFixtureBitmap(); // Zoom prepared, but Home is still on screen.
        g_menuKeysPending = {'F'};
        PresentFixtureBitmap();
        DrainMenuKeys(false);
        Check(!g_menuNavigation.Favorite(MenuZoom) && !LoadFavorites(config.Path()),
            "F queued on unselected Home cannot favorite prepared Zoom");
        g_menuKeysPending = {'F'};
        DrainMenuKeys(false);
        Check(g_menuNavigation.Favorite(MenuZoom), "fresh F on presented Zoom works");
        const Layout settings(1280,720,g_menuNavigation);
        const auto track = settings.scrollTrack;
        const int x = int(track.X + track.Width / 2);
        const int bottom = int(track.GetBottom() - 1);
        Check(FixtureInput().ScrollAt(x,bottom,1280,720), "track advertises a hand cursor");
        UseFixtureMouse({MenuMouseEvent::Wheel,x,bottom,-WHEEL_DELTA});
        Check(g_menuScrollTarget == 78, "wheel over the track retains its normal rate");
        UseFixtureMouse({MenuMouseEvent::Left,x,bottom});
        Check(g_menuDrag && g_menuScroll == settings.maxScroll, "scroll track click reaches bottom");
        UseFixtureMouse({MenuMouseEvent::LeftUp,x,bottom});
        const Layout last(1280,720,g_menuNavigation,g_menuScroll);
        const int y = int(last.scrollThumb.Y + 5);
        UseFixtureMouse({MenuMouseEvent::Left,x,y});
        Check(g_menuDrag && g_menuScroll == settings.maxScroll, "thumb grab preserves pointer offset");
        MoveMenuDrag(y - int(std::lround(last.ScrollTravel()/2)));
        Check(std::abs(g_menuScroll - settings.maxScroll/2.f) < 4, "thumb drag reaches middle");
        UseFixtureMouse({MenuMouseEvent::LeftUp,x,int(track.Y - 1)});
        Check(!g_menuDrag && !g_menuScroll && !g_menuScrollTarget, "drag release clamps to top");
        click(settings.favorite);
        Check(!g_menuNavigation.Favorite(MenuZoom), "star removes keyboard favorite");
        click(settings.favorite);
        Check(g_menuNavigation.Favorite(MenuZoom) && LoadFavorites(config.Path()) == (1u << MenuZoom) &&
            zoom == g_zoomEnabled && MenuView().toast == L"Added to FAVORITES", "star saves independently");
        click(settings.Find(Avatar)->rect);
        settle();
        click(home.tabs[1]);
        settle();
        Check(g_menuNavigation.Items() == std::vector<Control>{Avatar,MenuZoom}, "favorites filter the registry");
        click(Layout::Gear(Layout(1280,720,g_menuNavigation).Find(MenuZoom)->rect, MenuZoom));
        settle();
        Check(g_menuNavigation.page == Page::Zoom && g_menuNavigation.Tab() == 1, "preserve Favorites as origin");
        click(settings.favorite);
        click(settings.Find(Avatar)->rect);
        settle();
        Check(g_menuNavigation.page == Page::Favorites && g_menuNavigation.Items().empty() &&
            !LoadFavorites(config.Path()), "the last unfavorited item disappears on return");
        click(gear);
        UseFixtureMouse({MenuMouseEvent::Wheel,640,390,-WHEEL_DELTA});
        Check(!g_menuScrollTarget && g_menuNavigation.page == Page::Favorites, "empty favorites have no mouse targets");
        click(home.tabs[2]);
        settle();
        click(settings.Find(Avatar)->rect);
        settle();
        Check(g_menuNavigation.page == Page::Favorites, "the Settings arrow returns to the originating grid");
        click(home.tabs[0]);
        settle();
        click(home.Find(MenuDay)->rect, MenuMouseEvent::Right);
        Check(g_menuNavigation.Favorite(MenuDay), "a module without settings can be pinned");
        click(home.tabs[2]);
        settle();
        const Layout general(1280,720,g_menuNavigation);
        const auto toggle = RowParts(general.Find(BlurStrength)->rect, BlurStrength).toggle;
        const auto slider = RowParts(general.Find(BlurStrength)->rect, BlurStrength);
        click(toggle);
        click(slider.track);
        click(slider.value);
        Check(!g_blurEnabled && !LoadBlurEnabled(config.Path()) && !EffectiveBlur() &&
            g_menuBlur == 6 && !g_menuDrag && !g_menuEditing, "disabled blur keeps its level and rejects input");
        click(toggle);
        Check(EffectiveBlur() == 6 && LoadBlurEnabled(config.Path()), "restoring blur restores the saved level");
        click(slider.track);
        Check(g_menuDrag && g_menuBlur == 4, "restored slider accepts a track press");
        FinishMenuDrag();
        CloseMenu();
        g_menuNavigation = {};
        g_toast.clear();
        g_menuBlur = blur;
        g_blurEnabled = enabled;
        g_toolkitConfigPath = previous;
    }

    void TestMenuReset()
    {
        TemporaryToolkitConfig config;
        const auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        const auto original = g_zoomConfig;
        const auto originalBlur = g_menuBlur;
        const auto originalEnabled = g_blurEnabled;
        const auto panel = g_panelBlur, boxes = g_boxBlur;
        const auto color = g_mainColor;
        const fpscounter::Settings fps{g_menuFpsEnabled, g_menuFpsSize, g_menuFpsPosition};
        const auto binding = g_sneakBinding.exchange({});
        config.Set(L"ClientMenu", L"BackgroundBlurEnabled", L"false");
        config.Set(L"ClientMenu", L"BackgroundBlurStrength", L"7");
        config.Set(L"ClientMenu", L"AnimationDurationMs", L"500");
        config.Set(L"ClientMenu", L"Favorites", L"FPS");
        config.Set(L"ClientMenu", L"MainColor", L"#112233");
        config.Set(L"Shortcuts", L"ClientMenu", L"P");
        config.Set(L"Shortcuts", L"TabList", L"6");
        config.Set(L"TabList", L"Enabled", L"true");
        config.Set(L"TabList", L"RowsPerColumn", L"3");
        config.Set(L"Shortcuts", L"Zoom", L"Z");
        config.Set(L"Shortcuts", L"Nametag", L"T");
        config.Set(L"Zoom", L"FirstPersonFov", L"41");
        config.Set(L"fps_counter", L"font_size", L"19");
        config.Set(L"Diagnostics", L"Enabled", L"true");
        LoadMenuSession(config.Path());
        Check(!EffectiveBlur() && !g_panelBlur.Effective() && !g_boxBlur.Effective(),
            "old disabled blur applies to all inherited layers");
        Check(SaveMenuNumber(BlurEnabled, 1) && SaveMenuNumber(BlurStrength, 2) &&
            SaveMenuNumber(PanelEnabled, 1) && SaveMenuNumber(BoxStrength, 5), "write independent blur levels");
        ReloadMenuBlur(config.Path());
        Check(EffectiveBlur() == 2 && g_panelBlur.Effective() == 7 && !g_boxBlur.Effective() &&
            g_boxBlur.strength == 5 && SaveMenuNumber(BoxEnabled, 1) && SaveMenuNumber(BlurEnabled, 0) &&
            !EffectiveBlur() && g_boxBlur.Effective() == 5 && g_panelBlur.Effective() == 7,
            "neither a legacy migration nor disabling one layer changes the other two");
        ZoomConfig saved;
        Check(!RestoreMenuDefaults(Page::Zoom) && ReadZoomConfig(config.Path(), saved) &&
            saved.zoomKey == 'Z' && saved.firstPersonFov == 41 && saved.nametagKey == 'T',
            "a shortcut conflict cannot partially reset the module");
        config.Set(L"Shortcuts", L"Nametag", L"F9");
        Check(RestoreMenuDefaults(Page::Zoom) && ReadZoomConfig(config.Path(), saved) &&
            saved.firstPersonFov == 25 && saved.cameraSmoothingEnabled && saved.zoomKey == 'T' &&
            saved.menuKey == 'P' && saved.nametagKey == VK_F9 && fpscounter::LoadSettings(config.Path()).fontSize == 19 &&
            saved.tabList.enabled && saved.tabList.rows == 3 && saved.tabList.key == '6',
            "module defaults persist independently of other module and launcher settings");
        g_menuNavigation.Show(Page::General);
        g_menuSize = {1280,720};
        g_menuOpen.store(true);
        BeginMenuOpening(100);
        Check(g_menuVisibility.duration == 500, "open with the configured session duration");
        CommitMenuPage({MenuView(), 0, 0});
        PrepareFixtureBitmap();
        menuOpacity.store(1);
        PresentFixtureBitmap();
        ActivateMenuControl(ResetSettings);
        ActivateMenuControl(ResetSettings);
        Check(g_confirmReset && LoadMainColor(config.Path()) == 0x112233,
            "a queued second activation cannot confirm an unseen reset");
        ApplyMenuKey(VK_ESCAPE, true);
        Check(!g_confirmReset && g_menuOpen && g_zoomConfig.menuKey == 'P', "Escape cancels reset");
        ActivateMenuControl(ResetSettings);
        auto state = std::make_shared<MenuState>();
        state->primary.view = MenuView();
        MenuInput confirmed;
        confirmed.state = state;
        ActivateMenuControl(ResetSettings, confirmed);
        Check(MenuPreference(config.Path(), L"AnimationDurationMs").empty() &&
            MenuPreference(config.Path(), L"BackgroundBlurStrength") == L"0" &&
            MenuPreference(config.Path(), L"MenuBlurStrength") == L"3" &&
            MenuPreference(config.Path(), L"BoxBlurStrength") == L"6", "reset persists paired timing and blur defaults");
        Check(!g_confirmReset && EffectiveBlur() == 0 && g_panelBlur.Effective() == 3 && g_boxBlur.Effective() == 6 &&
            LoadMainColor(config.Path()) == kDefaultMainColor && g_zoomConfig.menuKey == '2' &&
            g_menuFpsSize == fpscounter::kDefaultFontSize && LoadFavorites(config.Path()) == (1u << MenuFps) &&
            ReadZoomConfig(config.Path(), saved) && saved.nametagKey == VK_F9 && saved.menuKey == '2' &&
            tablist::Same(saved.tabList, {}) && tablist::Same(g_zoomConfig.tabList, {}) &&
            g_toast == L"All settings reset", "a confirmed reset restores all menu settings and reassigns keys together");
        std::wstring preserved;
        Check(ReadToolkitConfigValue(L"Diagnostics", L"Enabled", preserved, config.Path()) && preserved == L"true",
            "other INI sections survive reset");
        DismissMenu(true);
        Check(g_menuVisibility.duration == 500, "reset does not shorten the matching close");
        const auto half = g_menuVisibility.start + 250;
        AdvanceMenuClose(half);
        PresentFixtureBitmap();
        ReloadMenuBlur(config.Path());
        ReverseMenuClose(half);
        Check(g_menuVisibility.duration == 250 && g_menuVisibility.from == .5f,
            "a frozen reversal retains the remaining half of the 500 ms opening");
        CloseMenu();
        LoadMenuSession(config.Path());
        g_menuOpen.store(true);
        BeginMenuOpening(half);
        Check(g_menuVisibility.duration == 340, "a fresh opening uses the reset opening duration");
        CommitMenuPage({MenuView(), 0, 0});
        PrepareFixtureBitmap();
        menuOpacity.store(1);
        PresentFixtureBitmap();
        DismissMenu(true);
        Check(g_menuVisibility.duration == 140, "the reset close uses its own shorter duration");
        CloseMenu();
        g_toolkitConfigPath.clear();
        const auto revision = g_settingsRevision.load();
        Check(!RestoreMenuDefaults(Page::Fps) && revision == g_settingsRevision.load() &&
            g_toast == L"Could not save settings", "a failed reset is not applied or reported as successful");
        CloseMenu();
        g_menuNavigation = {};
        g_toolkitConfigPath = previousPath;
        ApplyLiveZoomConfig(original);
        g_sneakBinding.store(binding);
        g_menuBlur = originalBlur;
        g_blurEnabled = originalEnabled;
        g_panelBlur = panel;
        g_boxBlur = boxes;
        g_mainColor = color;
        g_menuFpsEnabled = fps.enabled;
        g_menuFpsSize = fps.fontSize;
        g_menuFpsPosition = fps.position;
    }

    void TestKeyPromptFade()
    {
        TemporaryToolkitConfig config;
        const auto previous = std::exchange(g_toolkitConfigPath, config.Path());
        const auto original = g_zoomConfig;
        for (const auto& [key, visible] : {std::pair{VK_ESCAPE, .4f}, {VK_ESCAPE, 1.f},
            {int('U'), .4f}, {int('J'), 1.f}})
        {
            ClearMenuFrame();
            g_menuSize = {640,360};
            g_menuOpen.store(true);
            menuOpacity.store(1);
            g_menuNavigation.Show(Page::Zoom);
            ActivateMenuControl(ActivationKey);
            auto view = MenuView();
            view.toastOpacity = visible;
            g_menuFrameTime = g_toastStart + 80;
            CommitMenuPage({view,0,0});
            PrepareFixtureBitmap();
            PresentFixtureBitmap();
            // A pending bitmap with a different opacity is not yet visible.
            view.toastOpacity = .7f;
            CommitMenuPage({view,0,0});
            PrepareFixtureBitmap();
            ApplyMenuKey(key, false);
            const double start = g_toastFade.start;
            Check(!g_menuEditing && g_menuOpen && g_zoomConfig.zoomKey == (key == VK_ESCAPE ? original.zoomKey : key),
                "key capture ends immediately on cancel or successful reassignment");
            Check(MenuView().toast == L"Press a key" && ToastOpacity(start) == visible &&
                ToastOpacity(start + 100) == visible * .5f && ToastOpacity(start + 200) == 0,
                "key feedback fades from the committed opacity instead of the pending bitmap");
            CloseMenu();
            g_toast.clear();
        }
        g_toolkitConfigPath = previous;
        ApplyLiveZoomConfig(original);
        g_menuNavigation = {};
    }

    void TestHomeScroll()
    {
        auto overflow = Controls(Page::Home);
        overflow.insert(overflow.end(), {Settings, MenuDay, MenuBright});
        for (const int width : {480, 960, 1920})
        {
            ClearMenuFrame();
            g_menuSize = {width, width * 9 / 16};
            g_menuOpen.store(true);
            g_menuNavigation = {Page::Home, 1, overflow};
            g_menuHasSelection = true;
            SetMenuScroll(0);
            menuOpacity.store(1);
            const auto view = FixtureInput(0, 1);
            const auto& layout = view.geometry->layout;
            const auto& avatar = layout.items[0].rect;
            UseFixtureMouse({MenuMouseEvent::Wheel, width / 2, int(avatar.Y + avatar.Height / 2), -WHEEL_DELTA});
            Check(!g_menuScrollTarget && g_menuHasSelection, "the fixed avatar ignores Home wheel events");
            UseFixtureMouse({MenuMouseEvent::Wheel, width / 2, int(layout.viewport.Y + 2), -2 * WHEEL_DELTA});
            const double start = g_menuScrollPaintedAt;
            Check(!g_menuHasSelection && g_menuScrollTarget == WHEEL_DELTA && !g_menuScroll &&
                AdvanceMenuScroll(start + 24) && g_menuScroll > 0 && g_menuScroll < WHEEL_DELTA,
                "Home eases from the current position and retires a stale selection");
            Check(AdvanceMenuScroll(start + 500) && g_menuScroll == WHEEL_DELTA,
                "Home motion settles at the bounded last row");
            const auto bottom = FixtureInput(0, 1);
            const auto& last = bottom.geometry->layout.Find(MenuSneak)->rect;
            const POINT pointer{int(last.X + last.Width / 2), int(last.Y + last.Height / 2)};
            g_homeMotion = {};
            Check(AdvanceHomeMotion(bottom, &pointer, width, g_menuSize.cy, 20) &&
                g_homeMotion.scale[MenuSneak] > 0, "the visible tile receives hover feedback");
            SetMenuScroll(0);
            UseMenuMouseEvent({MenuMouseEvent::Left, pointer.x, pointer.y, 0, bottom});
            Check(g_sneakEnabled && g_menuNavigation.Selected() == MenuSneak,
                "queued press activates the displayed tile from the displayed frame");
            ActivateMenuControl(MenuSneak);
            CloseMenu();
        }
        g_menuNavigation = {};
        g_homeMotion = {};
        SetMenuScroll(0);
    }

    void TestSuspendedMenuScroll()
    {
        using namespace menupresent;
        for (const bool settleBeforeSwitch : {false, true})
        {
            ClearMenuFrame();
            g_menuSize = {960, 540};
            g_menuOpen.store(true);
            g_menuNavigation.Show(Page::Zoom);
            SetMenuScroll(0);
            menuOpacity.store(1);
            UseFixtureMouse({MenuMouseEvent::Wheel, 480, 300, -WHEEL_DELTA});
            const auto start = g_menuScrollPaintedAt;
            const auto target = g_menuScrollTarget;
            Check(AdvanceMenuScroll(start + 24), "start a wheel animation before losing focus");
            const auto visible = g_menuScroll;
            const auto velocity = g_menuScrollVelocity;
            CommitMenuPage({MenuView(), visible, 0});
            PrepareFixtureBitmap();
            PresentFixtureBitmap();
            Check(AdvanceMenuScroll(start + 48), "prepare the next scroll sample without presenting it");
            const auto expected = g_menuScroll;
            if (settleBeforeSwitch) AdvanceMenuScroll(start + 500);
            CommitMenuPage({MenuView(), g_menuScroll, 0});
            PrepareFixtureBitmap();
            const auto late = presentedMenu.Begin();
            SuspendMenu();
            BeginMenuDrawing(nullptr);
            presentedMenu.Complete(late, S_OK, S_OK, true);
            Check(!AdvanceMenuScroll(start + 5000) && g_menuScroll == visible &&
                g_menuScrollVelocity == velocity && g_menuScrollTarget == target,
                "focus loss restores the displayed position and velocity even if the worker has settled");
            SuspendMenu();
            BeginMenuDrawing(nullptr);
            CommitMenuPage({MenuView(), g_menuScroll, 0});
            PrepareFixtureBitmap();
            presentedMenu.Complete(presentedMenu.Begin(), S_OK, E_FAIL, true);
            Check(!AdvanceMenuScroll(start + 10000) && g_menuScroll == visible,
                "interrupted recovery and a failed presentation keep the wheel animation paused");
            PresentFixtureBitmap();
            const auto resumed = PerformanceTimeMs(presentedMenu.FirstShown().value());
            Check(presentedMenu.Read().state->primary.scroll == visible &&
                !AdvanceMenuScroll(resumed) && AdvanceMenuScroll(resumed + 24) &&
                std::abs(g_menuScroll - expected) < .001f,
                "the first resumed frame matches the last visible one and motion excludes time away");
            // A new editor can deliberately reveal a different row before
            // that change is presented. Its position takes precedence.
            SetMenuScroll(0);
            g_menuEditing = true;
            SuspendMenu();
            Check(g_menuEditing && g_menuScroll == 0 && g_menuScrollTarget == 0,
                "a deliberate editor scroll is not replaced by an older wheel sample");
            CloseMenu();
        }
        g_menuNavigation.Show(Page::Home);
        menuOpacity.store(1);
    }

    void TestPresentedMenuOpening()
    {
        using namespace menupresent;
        for (const int width : {640, 1280, 1920})
        {
            ClearMenuFrame();
            g_menuSize = {width, width * 9 / 16};
            g_menuOpen.store(true);
            g_menuNavigation.Show(Page::Home);
            SetMenuScroll(0);
            CommitMenuPage({MenuView(), 0, 0});
            const int duration = width == 640 ? 500 : kDefaultMenuOpenMs;
            g_menuOpenMs = duration;
            BeginMenuOpening(100);
            PrepareFixtureBitmap();
            const auto late = presentedMenu.Begin();
            presentedMenu.Complete(presentedMenu.Begin(), E_FAIL, S_OK, true);
            presentedMenu.Complete(presentedMenu.Begin(), S_OK, E_FAIL, true);
            presentedMenu.Complete(presentedMenu.Begin(), S_OK, S_OK, false);
            presentedMenu.Complete(late, S_OK, S_OK, false);
            const float entry = SampleMenuVisibility(300);
            Check(!presentedMenu.FirstShown() && entry == 0 && MenuScale(entry) == .85f,
                "a delayed first menu frame waits at 85% size and zero opacity");
            PresentFixtureBitmap();
            Check(!presentedMenu.Read().geometry, "transparent composition cannot accept mouse input");
            const auto start = PerformanceTimeMs(presentedMenu.FirstShown().value());
            PresentFixtureBitmap();
            const float middle = SampleMenuVisibility(start + 25);
            Check(g_menuVisibility.start == start && middle > entry && middle < 1 &&
                MenuScale(middle) > MenuScale(entry) && MenuScale(middle) < 1 &&
                SampleMenuVisibility(start + duration - 1) < 1 && SampleMenuVisibility(start + duration) == 1, "only the first successful frame starts the opening");
            menuOpacity.store(middle);
            PresentFixtureBitmap();
            const auto beforeSuspend = presentedMenu.Begin();
            g_pageSlide = {-1, 0, start, 150};
            SuspendMenu();
            Check(!g_pageSlide.from && !g_outgoingPage && presentedMenu.Opacity() == OpeningAlpha(middle) &&
                !presentedMenu.Read().geometry, "suspension settles an empty entrance without finishing the opening");
            g_menuSuspended = false;
            g_menuSession = presentedMenu.Reset(nullptr, true);
            PrepareFixtureBitmap();
            presentedMenu.Complete(beforeSuspend, S_OK, S_OK, true);
            Check(!presentedMenu.FirstShown() && SampleMenuVisibility(start + 500) == middle,
                "focus loss holds the last visible scale and invalidates earlier frames");
            PresentFixtureBitmap();
            const double resume = PerformanceTimeMs(presentedMenu.FirstShown().value());
            Check(SampleMenuVisibility(resume) == middle && SampleMenuVisibility(resume + 25) > middle,
                "resume continues the remaining fade from the first new presentation");
            DismissMenu(true);
            Check(!g_menuOpen && g_menuVisibility.from == middle && !g_menuOpeningPending,
                "early dismissal releases input and fades from the displayed sample");
            menuOpacity.store(.005f);
            PresentFixtureBitmap();
            ReverseMenuClose(resume + 30);
            Check(!presentedMenu.FirstShown() && SampleMenuVisibility(resume + 500) == .005f,
                "reversing a faint closing frame preserves even sub-entry opacity");
            PrepareFixtureBitmap();
            PresentFixtureBitmap();
            const double reopened = PerformanceTimeMs(presentedMenu.FirstShown().value());
            Check(SampleMenuVisibility(reopened + duration) == 1, "a confirmed reversal can finish opening");
            CloseMenu();
            g_menuOpenMs = kDefaultMenuOpenMs;
            g_menuOpen.store(true);
            BeginMenuOpening(100);
            CommitMenuPage({MenuView(), 0, 0});
            PrepareFixtureBitmap();
            const auto unseen = presentedMenu.Begin();
            Check(presentedMenu.Submit(unseen, S_OK, S_OK, true), "queue an uncommitted opening");
            SuspendMenu();
            Check(!presentedMenu.HasPassive() && !presentedMenu.Take().bitmap && !presentedMenu.FirstShown() &&
                !g_menuOverlay.Artwork(), "focus loss before first artwork commit must leave the opening pending");
            BeginMenuDrawing(nullptr);
            PrepareFixtureBitmap();
            DismissMenu(true);
            Check(!g_menuOpen && !g_menuOpeningPending && !drawing && !std::atomic_load(&pixels),
                "dismissal before the first successful frame cancels a pending opening immediately");
        }
        menuOpacity.store(1);
    }

    void TestPresentedMenuClose()
    {
        using namespace menupresent;
        const auto open = [](int width)
        {
            ClearMenuFrame();
            g_menuSize = {width, width * 9 / 16};
            g_menuOpen.store(true);
            g_menuNavigation.Show(Page::Home);
            SetMenuScroll(0);
            CommitMenuPage({MenuView(), 0, 0});
            g_menuVisibility = {1, 1};
            menuOpacity.store(1);
        };
        for (const int width : {640, 1280, 1920})
        for (const float opacity : {.24f, 1.f})
        for (const bool showFade : {false, true})
        for (const auto page : {Page::Home, Page::General, Page::Zoom})
        {
            open(width);
            const float scroll = page == Page::Zoom ? 178.25f : 0.f;
            const float offset = page == Page::Home ? 0.f : .25f;
            g_menuNavigation.Show(page);
            SetMenuScroll(scroll);
            CommitMenuPage({MenuView(), scroll, offset});
            g_menuFrameTime = 100;
            menuOpacity.store(opacity);
            const auto bitmap = PrepareFixtureBitmap();
            const auto stale = presentedMenu.Begin();
            PresentFixtureBitmap();

            g_menuNavigation.Show(Page::General);
            SetMenuScroll(0);
            CommitMenuPage({MenuView(), 0, .15f});
            menuOpacity.store(1);
            PrepareFixtureBitmap();
            presentedMenu.Complete(presentedMenu.Begin(), E_FAIL, S_OK, true);
            presentedMenu.Complete(presentedMenu.Begin(), S_OK, S_OK, false);
            presentedMenu.Complete(presentedMenu.Begin(), S_OK, E_FAIL, true);
            const auto late = presentedMenu.Begin();
            DismissMenu(true);
            Check(!g_menuOpen && drawing && std::atomic_load(&pixels) == bitmap &&
                g_menuVisibility.from == opacity && menuOpacity.load() == opacity &&
                g_menuNavigation.page == page && g_menuScroll == scroll &&
                g_displayedPage->offset == offset && (!offset || (g_outgoingPage &&
                g_outgoingPage->view.navigation.page == Page::Home)) && !presentedMenu.Read().geometry,
                "close freezes the last shown bitmap, layers, scroll and opacity without preserving input");
            presentedMenu.Complete(late, S_OK, S_OK, true);
            const double half = g_menuVisibility.start + g_menuVisibility.duration / 2;
            AdvanceMenuClose(half);
            const auto fade = presentedMenu.Begin();
            Check(fade.bitmap && std::abs(fade.bitmap->Scale(fade.opacity) - MenuScale(opacity / 2)) < .001f &&
                std::abs(fade.bitmap->Alpha(fade.opacity) - OpeningAlpha(opacity / 2)) < .001f,
                "partial close retraces the opening from the last displayed scale and opacity");
            if (showFade) presentedMenu.Complete(fade, S_OK, S_OK, true);
            presentedMenu.Complete(stale, S_OK, S_OK, true);
            ReverseMenuClose(half);
            const auto expected = showFade ? fade.opacity : opacity;
            Check(g_menuOpen && menuOpacity.load() == expected && g_menuVisibility.from == expected &&
                g_pageSlide.from == offset && g_menuScroll == scroll && g_menuNavigation.page == page &&
                !presentedMenu.Read().geometry,
                "only a confirmed closing frame can change the opacity used when reopening");
            presentedMenu.Complete(fade, S_OK, S_OK, true);
            DismissMenu(true);
            Check(g_menuVisibility.from == expected && std::atomic_load(&pixels) == bitmap &&
                std::abs(bitmap->Scale(expected) - MenuScale(expected)) < .001f,
                "reclosing before repaint ignores a late completion from the previous fade");
            CloseMenu();
        }
        for (int cycle = 0; cycle != 16; ++cycle)
        {
            open(1280);
            g_menuNavigation.Show(Page::Zoom);
            CommitMenuPage({MenuView(), 0, 0});
            PrepareFixtureBitmap();
            PresentFixtureBitmap();
            const auto bar = presentedMenu.Read().geometry->layout.tabs[2];
            QueueMenuMouse({MenuMouseEvent::Left, int(bar.X + bar.Width / 2), int(bar.Y + bar.Height / 2), 0,
                presentedMenu.Read()});
            DrainMenuMouse();
            Check(g_menuNavigation.page == Page::General && !g_pendingNavigation,
                "a module's Settings tab selects General without an intermediate Home page");
            CommitMenuPage({MenuView(), 0, 0});
            menuOpacity.store(cycle & 8 ? .4f : 1.f);
            PrepareFixtureBitmap();
            PresentFixtureBitmap();
            const auto shown = presentedMenu.Read();
            const auto& layout = shown.geometry->layout;
            const auto& glass = cycle & 4 ? layout.bar : layout.panel;
            const auto radius = cycle & 4 ? layout.BarRadius() : layout.PanelRadius();
            const auto x = [&](float distance) { return cycle & 1 ? glass.GetRight() - distance : glass.X + distance; };
            const auto y = [&](float distance) { return cycle & 2 ? glass.GetBottom() - distance : glass.Y + distance; };
            Check(!layout.OnGlass(x(radius * .2f), y(radius * .2f)) &&
                layout.OnGlass(x(radius * .4f), y(radius * .4f)), "round corners distinguish glow from painted glass");
            const float scale = MenuScale(shown.opacity);
            const auto screen = [scale](float value, int extent) {
                return int(std::lround((value - extent / 2.f) * scale + extent / 2.f));
            };
            const auto outside = MenuMouseEvent{cycle & 8 ? MenuMouseEvent::Left : MenuMouseEvent::Right,
                screen(x(2), shown.geometry->width), screen(y(2), shown.geometry->height), 0, shown};
            const auto key = g_zoomConfig.menuKey;
            g_menuNavigation.index = 1;
            if (cycle & 1) ActivateMenuControl(OpenKey);
            g_menuKeysPending = {VK_RETURN, key};
            auto click = outside;
            if (cycle & 1) click.input = FixtureInput(0, shown.opacity);
            UseMenuMouseEvent(click);
            Check(!g_menuOpen && !g_menuEditing && g_zoomConfig.menuKey == key && drawing &&
                !presentedMenu.Read().geometry && g_menuVisibility.to == 0 &&
                g_menuKeysPending.size() == 1 && g_menuKeysPending.front().key == key,
                "outside click fades, retires stale actions and retains the next menu edge");
            g_menuKeysPending.clear();
            ReverseMenuClose(ZoomTimeMs());
            Check(g_menuOpen && !g_menuSuspended && !g_menuEditing && g_menuNavigation.page == Page::General,
                "reopen during the fade has fresh input and retains the shown page");
            CloseMenu();
        }
        for (const bool submit : {false, true})
        {
            open(1280);
            PrepareFixtureBitmap();
            if (submit)
            {
                menuOpacity.store(0);
                PresentFixtureBitmap();
            }
            DismissMenu(true);
            Check(!g_menuOpen && !drawing && !g_displayedPage && !std::atomic_load(&pixels),
                "closing before a visible presentation cannot flash a prepared menu");
        }
        menuOpacity.store(1);
        g_pageSlide = {};
    }

    void TestMenuBlur()
    {
        const auto& mask = NoticePixels::StartupMask();
        for (int i = 0; i < 32; ++i)
        {
            const auto alpha = mask[i * NoticePixels::maskWidth + NoticePixels::maskWidth / 2];
            // Horizontal symmetry is measured across a half-pixel
            // displacement from the center of the rounded end caps.
            Check(std::abs(int(alpha) - mask[132 * NoticePixels::maskWidth + i]) <= 1 &&
                mask[132 * NoticePixels::maskWidth + i] == mask[132 * NoticePixels::maskWidth + NoticePixels::maskWidth - 1 - i] &&
                alpha == mask[(263 - i) * NoticePixels::maskWidth + NoticePixels::maskWidth / 2] &&
                alpha <= mask[(i + 1) * NoticePixels::maskWidth + NoticePixels::maskWidth / 2] &&
                (i || !alpha) && (i != 31 || (alpha >= 254 && mask[32 * NoticePixels::maskWidth + NoticePixels::maskWidth / 2] == 255)),
                "startup blur follows the same continuous symmetric glow at every edge");
        }
        MenuPixels menu{};
        for (const float strength : {0.f, 3.f, 8.f})
        {
            menu.blur = strength;
            for (const float opacity : {0.f, .5f, 1.f})
            {
                const FrameBlur blur(&menu, opacity, true);
                Check(blur.scene == strength * OpeningAlpha(opacity) && blur.notice == kNoticeBlur &&
                    FrameBlur(&menu, opacity, false).notice == 0,
                    "the notice keeps its local blur independently of menu strength and opacity");
            }
        }
        for (int maskBits = 0; maskBits < 8; ++maskBits)
        {
            menu.blur = maskBits & 1 ? 2.f : 0.f;
            menu.panel = maskBits & 2 ? 3.f : 0.f;
            menu.rows = maskBits & 4 ? 5.f : 0.f;
            const FrameBlur blur(&menu, 1, false);
            Check(menu.HasBlur() == (maskBits != 0) && blur.scene == menu.blur &&
                blur.Active() == menu.HasBlur() && blur.panel == menu.panel && blur.rows == menu.rows,
                "every blur layer remains independently selectable");
        }
        Check(FrameBlur(nullptr, 0, true).scene == 0 && FrameBlur(nullptr, 0, true).notice == kNoticeBlur,
            "a standalone notice leaves the rest of the scene sharp");
        Check(std::abs(StartupHeight(960, 540) - 72.9f) < .001f, "native banner height is in physical pixels");
        TemporaryToolkitConfig config;
        const auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        LoadMenuSession(config.Path());
        Check(!EffectiveBlur() && g_panelBlur.Effective() == 3 && g_boxBlur.Effective() == 6 &&
            g_menuOpenMs == 340 && g_menuCloseMs == 140, "missing menu values use independent defaults");
        for (const int ms : {0, 500, -1, 501, 300})
        {
            config.Set(L"ClientMenu", L"AnimationDurationMs", std::to_wstring(ms).c_str());
            LoadMenuSession(config.Path());
            const bool invalid = ms < 0 || ms > 500;
            Check(g_menuOpenMs == (invalid ? 340 : ms) && g_menuCloseMs == (invalid ? 140 : ms),
                "an explicit valid duration overrides both directions, including zero and the old default");
        }
        config.Set(L"ClientMenu", L"AnimationDurationMs", nullptr);
        LoadMenuSession(config.Path());
        config.Set(L"ClientMenu", L"BackgroundBlurStrength", L"3");
        Check(LoadMenuBlur(config.Path()) == 3, "an existing blur strength survives the new default");
        for (const wchar_t* invalid : {L"-1", L"9", L"2.5", L"4px"})
        {
            config.Set(L"ClientMenu", L"BackgroundBlurStrength", invalid);
            Check(LoadMenuBlur(config.Path()) == kDefaultBlur, "invalid blur uses the default");
        }
        g_menuNavigation.Show(Page::General);
        g_menuSize = {640, 360};
        const bool savedOpen = g_menuOpen.exchange(true);
        const unsigned savedColor = g_mainColor;
        Check(LoadMainColor(config.Path()) == 0x00baff, "missing Main Color defaults to #00BAFF");
        g_menuNavigation.Show(Page::Sneak);
        const Layout sneakLayout(640, 360, g_menuNavigation);
        const auto toggle = RowParts(sneakLayout.Find(UseCustomKey)->rect, UseCustomKey).toggle;
        const bool initial = g_sneakEnabled;
        for (const bool enabled : {false, true})
        {
            UseFixtureMouse({MenuMouseEvent::Left, int(toggle.X + toggle.Width / 2), int(toggle.Y + toggle.Height / 2)});
            ZoomConfig saved;
            Check(g_sneakEnabled == initial && MenuView().enabled[MenuSneak] == initial &&
                Available(SneakKey) == enabled && MenuView().enabled[UseCustomKey] == enabled &&
                ReadZoomConfig(config.Path(), saved) && saved.useCustomKey == enabled,
                "Use Custom Key persists and gates only the selector");
        }
        g_menuNavigation.Show(Page::General);
        for (const wchar_t* invalid : {L"000000", L"#ABCDE", L"#GGGGGG", L"#AA 123", L"#1234567"})
        {
            config.Set(L"ClientMenu", L"MainColor", invalid);
            Check(LoadMainColor(config.Path()) == kDefaultMainColor, "invalid color uses the default");
        }
        config.Set(L"ClientMenu", L"MainColor", L"#aAbBcC");
        g_mainColor = LoadMainColor(config.Path());
        Check(g_mainColor == 0xaabbcc && MenuView().values[MainColor] == L"#AABBCC", "mixed case HEX round-trip");
        const Layout general(640, 360, g_menuNavigation);
        const RowParts color(general.Find(MainColor)->rect, MainColor);
        UseFixtureMouse({MenuMouseEvent::Left, int(color.value.X + 8), int(color.value.Y + 8)});
        Check(g_menuEditing && g_menuNavigation.Selected() == MainColor, "the color chip starts editing");
        const auto typed = [&](int vk, bool shift, wchar_t symbol)
        {
            KBDLLHOOKSTRUCT press{};
            press.vkCode = DWORD(vk);
            press.scanCode = 4;
            const auto layout = reinterpret_cast<HKL>(1);
            const bool previousShift = std::exchange(g_menuKeysDown[VK_LSHIFT], shift);
            QueueMenuPress(press, layout);
            g_menuKeysDown[VK_LSHIFT] = previousShift;
            bool translated = false;
            DrainMenuKeys(true, [&](UINT key, UINT scan, const BYTE* state, wchar_t* buffer, int, UINT flags, HKL inputLayout)
            {
                Check(key == press.vkCode && scan == press.scanCode && inputLayout == layout &&
                    bool(state[VK_SHIFT] & 0x80) == shift && flags == 4,
                    "translate with the captured layout and modifier without changing keyboard state");
                translated = true;
                buffer[0] = symbol;
                return 1;
            });
            return translated;
        };
        typed('3', true, L'#');
        typed('4', true, L'$');
        typed('3', false, L'\u0161');
        Check(g_menuEditValue == L"#", "a prefix and non-HEX symbols cannot inject virtual-key digits");
        typed('3', true, L'3');
        Check(g_menuEditValue == L"#3", "a layout with shifted digits accepts Shift+3 as a digit");
        ApplyMenuKey(VK_BACK, true);
        for (wchar_t c : std::wstring(L"ff88Z")) typed(int(std::towupper(c)), false, c);
        ApplyMenuKey(VK_RETURN, true);
        Check(g_menuEditing && g_mainColor == 0xaabbcc && LoadMainColor(config.Path()) == 0xaabbcc,
            "short or malformed input cannot change the active or saved color");
        typed(VK_NUMPAD0, false, L'0');
        typed('0', false, L'0');
        Check(g_menuEditing && MenuView().mainColor == 0xff8800 && LoadMainColor(config.Path()) == 0xff8800,
            "six typed digits update and save the accent without waiting for Enter");
        EditMenuValue(MainColor, 'V', true, 0, [] { return std::wstring(L"#00BaFF"); });
        Check(g_menuEditValue == L"#00BAFF" && MenuView().mainColor == 0x00baff &&
            LoadMainColor(config.Path()) == 0x00baff, "Ctrl+V replaces existing digits and immediately updates the accent");
        for (const auto invalid : {L"#12", L"###1234", L"#11223X", L"11223344", L"#123456x", L""})
            Check(!PasteMenuColor(invalid) && g_menuEditValue == L"#00BAFF", "invalid paste leaves the value intact");
        EditMenuValue(MainColor, 'V', true, 0, [] { return std::wstring(L"FF8800"); });
        ApplyMenuKey(VK_RETURN, true);
        Check(!g_menuEditing && MenuView().mainColor == 0xff8800 && LoadMainColor(config.Path()) == 0xff8800,
            "confirmation changes the live accent and saves the HEX value");
        g_menuHasSelection = true;
        g_menuKeysPending.emplace_back(VK_RETURN);
        Check(typed('3', true, L'3') && g_menuEditing && g_menuEditValue == L"#3",
            "Enter and a shifted digit queued before the same drain start the edit with the captured digit");
        for (const wchar_t c : std::wstring(L"ABC12")) typed(c, false, c);
        Check(g_mainColor == 0x3abc12 && LoadMainColor(config.Path()) == 0x3abc12,
            "all six digits including the queued first digit update and save the accent");
        g_menuKeysPending.emplace_back(VK_ESCAPE);
        Check(!typed('4', false, L'4') && !g_menuEditing && g_mainColor == 0x3abc12,
            "a digit queued after Escape is not translated outside the color editor");
        const auto displayed = g_displayedPage;
        const bool drawing = menupresent::drawing.exchange(true);
        g_displayedPage = MenuPage{MenuView(), 0, 0};
        for (const bool paste : {false, true})
        for (const bool clickFirst : {true, false})
        {
            const auto click = [&]
            {
                QueueMenuMouse({MenuMouseEvent::Left, int(color.value.X + 8), int(color.value.Y + 8), 0, FixtureInput()});
            };
            if (clickFirst) click();
            KBDLLHOOKSTRUCT press{};
            press.vkCode = paste ? 'V' : 'A';
            const bool ctrl = std::exchange(g_menuKeysDown[VK_LCONTROL], paste);
            QueueMenuPress(press, reinterpret_cast<HKL>(1));
            g_menuKeysDown[VK_LCONTROL] = ctrl;
            if (!clickFirst) click();
            DrainMenuKeys(true, [](UINT, UINT, const BYTE*, wchar_t* buffer, int, UINT, HKL)
            {
                buffer[0] = L'a';
                return 1;
            }, [] { return std::wstring(L"#112233"); });
            DrainMenuMouse();
            Check(g_menuEditing && g_menuEditValue == (!clickFirst ? L"#" : paste ? L"#112233" : L"#A"),
                "click, typed digit and Ctrl+V retain their order across both queues");
            if (paste && clickFirst)
                Check(g_mainColor == 0x112233 && LoadMainColor(config.Path()) == 0x112233,
                    "an immediate paste after a click updates and saves the accent");
            ApplyMenuKey(VK_ESCAPE, true);
        }
        g_displayedPage = displayed;
        menupresent::drawing.store(drawing);
        g_mainColor = savedColor;
        g_menuOpen.store(savedOpen);
        const RowParts blur(general.Find(BlurStrength)->rect, BlurStrength);
        const auto track = blur.track;
        UseFixtureMouse({MenuMouseEvent::Left, int(track.X), int(track.Y)});
        Check(g_menuDrag && g_menuBlur == 0, "blur previews on pointer down");
        UseFixtureMouse({MenuMouseEvent::LeftUp, int(track.GetRight()), int(track.Y)});
        Check(!g_menuDrag && LoadMenuBlur(config.Path()) == kMaxBlur,
            "a drag completed between worker frames saves the release position");
        const int right = int(track.GetRight());
        UseFixtureMouse({MenuMouseEvent::Left, right, int(track.Y)});
        const auto revision = g_settingsRevision.load();
        for (int dx : {1, 2, 3})
        {
            g_menuDirty = false;
            MoveMenuDrag(right - dx);
            const auto view = MenuView();
            Check(g_menuDirty && std::abs(view.progress[BlurStrength] - (1 - dx / blur.Travel())) < .0001f &&
                view.values[BlurStrength] == L"8" && g_menuBlur == 8 && g_settingsRevision.load() == revision,
                "blur thumb and fill follow each pixel within the same discrete step without saving");
        }
        g_menuDirty = false;
        UseFixtureMouse({MenuMouseEvent::LeftUp, right - 3, int(track.Y)});
        Check(g_menuDirty && !g_menuDrag && MenuView().progress[BlurStrength] == 1 &&
            LoadMenuBlur(config.Path()) == 8, "stationary release repaints the saved blur step");
        g_toolkitConfigPath.clear();
        UseFixtureMouse({MenuMouseEvent::Left, int(track.X), int(track.Y)});
        Check(MenuView().progress[BlurStrength] == 1 && g_menuBlur == 8 &&
            g_menuFeedback == L"Could not save bedrock-toolkit.ini", "failed saves retain the accepted position");
        FinishMenuDrag();
        g_toolkitConfigPath = config.Path();
        for (const auto interrupt : {CloseMenu, +[] { SuspendMenu(); }})
        {
            config.Set(L"ClientMenu", L"BackgroundBlurStrength", L"3");
            g_menuOpen.store(true);
            menupresent::drawing.store(true);
            UseFixtureMouse({MenuMouseEvent::Left, int(track.X), int(track.Y)});
            MoveMenuDrag(int(track.X) + 3);
            Check(MenuView().progress[BlurStrength] > 0 && g_menuBlur == 0, "blur previews between steps");
            QueueMenuMouse({MenuMouseEvent::LeftUp, int(track.GetRight()), int(track.Y)});
            // A later click belongs to another gesture and must not supersede this release.
            QueueMenuMouse({MenuMouseEvent::Left, int(track.X), int(track.Y)});
            QueueMenuMouse({MenuMouseEvent::LeftUp, int(track.X), int(track.Y)});
            interrupt();
            Check(!g_menuDrag && g_menuMouseCount == 0 && LoadMenuBlur(config.Path()) == kMaxBlur &&
                MenuView().progress[BlurStrength] == 1,
                "closing or suspending before the next frame saves the active drag's queued release");
            CloseMenu();
        }
        g_toolkitConfigPath = previousPath;
        g_menuNavigation.Show(Page::Home);
    }

    void TestScrolledPageReversal()
    {
        g_menuOpen.store(true);
        menuOpacity.store(1);
        g_menuSize = {1280, 720};
        const auto click = [](const Gdiplus::RectF& rect, MenuMouseEvent::Kind kind)
        {
            UseFixtureMouse({kind, int(rect.X + rect.Width / 2), int(rect.Y + rect.Height / 2)});
        };
        g_menuNavigation.Show(Page::Zoom);
        const float bottom = static_cast<float>(Layout(1280, 720, g_menuNavigation).maxScroll);
        for (const float scroll : {178.25f, bottom})
        {
            g_menuNavigation.Show(Page::Zoom);
            SetMenuScroll(scroll);
            const Layout zoom(1280, 720, g_menuNavigation, scroll);
            g_displayedPage = MenuPage{MenuView(), scroll, 0};
            click(zoom.Find(Avatar)->rect, MenuMouseEvent::Left);
            Check(g_menuNavigation.page == Page::Home && OutgoingMenuPage() && OutgoingMenuPage()->scroll == scroll,
                "returning by avatar preserves the scrolled outgoing Zoom view");

            ApplyMenuKey(VK_DOWN, true);
            ApplyMenuKey(VK_LEFT, true);
            ApplyMenuKey(VK_APPS, true);
            Check(g_menuNavigation.page == Page::Zoom && !g_outgoingPage && g_menuScroll == scroll &&
                g_menuScrollTarget == scroll, "keyboard reversal before repaint keeps the original rows");

            g_displayedPage = MenuPage{MenuView(), scroll, 0};
            click(zoom.Find(Avatar)->rect, MenuMouseEvent::Left);
            constexpr float homeOffset = -.03f;
            CommitMenuPage({MenuView(), 0, homeOffset});
            const Layout home(1280, 720, g_menuNavigation, 0, homeOffset);
            click(home.Find(MenuZoom)->rect, MenuMouseEvent::Right);
            const Layout reversed(1280, 720, g_menuNavigation, g_menuScroll, g_pageSlide.from);
            Check(g_menuNavigation.page == Page::Zoom && !g_pendingNavigation &&
                g_pageSlide.from == 1 && g_menuScroll == scroll && g_menuScrollTarget == scroll &&
                g_menuScrollVelocity == 0 && reversed.scrollThumb.Y == zoom.scrollThumb.Y &&
                reversed.Find(MenuSensitivity30) && reversed.Find(MenuSensitivity30)->rect.Y ==
                    zoom.Find(MenuSensitivity30)->rect.Y,
                "right-clicking the incoming Zoom tile keeps the visible row and thumb positions");

            CommitMenuPage({MenuView(), scroll, 0});
            click(zoom.Find(Avatar)->rect, MenuMouseEvent::Left);
            CommitMenuPage({MenuView(), 0, homeOffset});
            click(home.tabs[2], MenuMouseEvent::Left);
            Check(!g_pendingNavigation && g_menuNavigation.page == Page::General && g_menuScroll == 0,
                "Settings directly replaces an in-flight return to Home");
            CommitMenuPage({MenuView(), 0, 0});
            PrepareFixtureBitmap();
            PresentFixtureBitmap();
            ContinueNavigation();
            Check(g_menuNavigation.page == Page::General && g_menuScroll == 0,
                "a different settings page starts at the top");
            ClearMenuFrame();
        }
        g_menuOpen.store(false);
        g_menuNavigation.Show(Page::Home);
        g_pageSlide = {};
    }

    void TestPresentedPageReversal()
    {
        using namespace menupresent;
        const auto prepare = [](float offset, double now)
        {
            auto view = MenuView();
            SampleMenuSwitches(view, offset, now);
            CommitMenuPage({std::move(view), g_menuScroll, offset});
            g_menuFrameTime = now;
            PrepareFixtureBitmap();
        };
        const auto queue = [](Control control, MenuMouseEvent::Kind kind)
        {
            const auto input = presentedMenu.Read();
            auto rect = control == Settings ? input.geometry->layout.tabs[2] : input.geometry->layout.Find(control)->rect;
            if (control == MenuZoom && kind == MenuMouseEvent::Left) rect = Layout::Gear(rect, control);
            QueueMenuMouse({kind, int(rect.X + rect.Width / 2), int(rect.Y + rect.Height / 2), 0, input});
        };
        const auto open = [&](Page page, int width, float scroll)
        {
            ClearMenuFrame();
            g_menuSize = {width, width * 9 / 16};
            g_menuOpen.store(true);
            g_menuVisibility = {1, 1};
            menuOpacity.store(1);
            g_menuNavigation.Show(page);
            SetMenuScroll(scroll);
            prepare(0, 100);
            PresentFixtureBitmap();
        };
        const auto returnToGrid = [&]
        {
            queue(Avatar, MenuMouseEvent::Left);
            DrainMenuMouse();
            prepare(-.03f, 185);
            PresentFixtureBitmap();
            prepare(0, 245);
            Check(!g_outgoingPage && presentedMenu.Read().state->outgoing,
                "the prepared endpoint can discard a settings layer that is still visible");
        };
        enum class Request { Mouse, Keyboard, Profile };
        for (const int width : {640, 1280, 1920})
        for (const bool presentedAfterQueue : {false, true})
        {
            for (const float scroll : {178.25f, 360.f})
            for (const auto request : {Request::Mouse, Request::Keyboard, Request::Profile})
            {
                open(Page::Zoom, width, scroll);
                returnToGrid();
                if (request == Request::Keyboard) g_menuKeysPending = {VK_DOWN, VK_LEFT, VK_APPS};
                else if (request == Request::Profile) queue(Settings, MenuMouseEvent::Left);
                else queue(MenuZoom, MenuMouseEvent::Right);
                if (presentedAfterQueue) PresentFixtureBitmap();
                DrainMenuKeys(true);
                DrainMenuMouse();
                if (request == Request::Profile)
                {
                    Check(!g_pendingNavigation && g_menuNavigation.page == Page::General &&
                        g_pageSlide.from == 1 && g_menuScroll == 0,
                        "Settings immediately selects General even while a scrolled module is leaving");
                    prepare(.5f, 260);
                    PresentFixtureBitmap();
                    ContinueNavigation();
                    Check(!g_pendingNavigation && g_menuNavigation.page == Page::General,
                        "the next presentation cannot redirect General to Home");
                    continue;
                }
                Check(g_menuNavigation.page == Page::Zoom && !g_pendingNavigation &&
                    g_pageSlide.from == 1 && g_menuScroll == scroll &&
                    g_menuScrollTarget == scroll && g_menuScrollVelocity == 0 &&
                    OutgoingMenuPage()->view.navigation.page == Page::Home,
                    "mouse and keyboard reenter Zoom from the right with its captured rows");
                prepare(.2f, 280);
                PresentFixtureBitmap();
                prepare(0, 320);
                queue(Avatar, MenuMouseEvent::Left);
                if (presentedAfterQueue) PresentFixtureBitmap();
                DrainMenuMouse();
                Check(g_menuNavigation.page == Page::Home && g_pageSlide.from == -1 &&
                    OutgoingMenuPage()->scroll == scroll,
                    "the avatar press starts a mirrored Home entrance");
                g_menuKeysPending = {VK_DOWN, VK_LEFT, VK_APPS};
                DrainMenuKeys(true);
                Check(g_menuNavigation.page == Page::Zoom && g_menuScroll == scroll &&
                    g_pageSlide.from == (presentedAfterQueue ? 0.f : .2f),
                    "a repeated reversal before repaint follows the last frame seen by its own keys");
            }
            const bool previous = g_zoomConfig.showNametagWhenHudHidden;
            for (const bool target : {false, true})
            {
                g_zoomConfig.showNametagWhenHudHidden = !target;
                open(Page::Nametag, width, 0);
                g_zoomConfig.showNametagWhenHudHidden = target;
                prepare(0, 125);
                PresentFixtureBitmap();
                returnToGrid();
                queue(MenuNametag, MenuMouseEvent::Right);
                if (presentedAfterQueue) PresentFixtureBitmap();
                DrainMenuMouse();
                auto view = MenuView();
                SampleMenuSwitches(view, g_pageSlide.from, g_pageSlide.start);
                Check(g_switchesMoving && view.switchPosition[MenuNametagHud] == .5f,
                    "the returning switch keeps the midpoint from the outgoing layer seen at the press");
                SampleMenuSwitches(view, 0, g_pageSlide.start + 60);
                Check(!g_switchesMoving && view.switchPosition[MenuNametagHud] == float(target),
                    "the restored switch completes only its remaining travel");
            }
            g_zoomConfig.showNametagWhenHudHidden = previous;

            const auto navigation = g_menuNavigation;
            for (Page grid : {Page::Home, Page::Favorites})
            {
                g_menuNavigation.SetFavorites((1u << MenuAutoReq) | (1u << MenuZoom));
                g_menuNavigation.Show(grid);
                constexpr float scroll = 0;
                open(Page::AutoReq, width, scroll);
                returnToGrid();
                queue(MenuZoom, MenuMouseEvent::Left);
                if (presentedAfterQueue) PresentFixtureBitmap();
                DrainMenuMouse();
                Check(g_pendingNavigation && g_pendingNavigation->page == Page::Zoom &&
                    g_menuNavigation.page == grid && g_outgoingPage && g_outgoingPage->scroll == scroll,
                    "the Zoom gear waits for the originating grid while Auto RQ leaves");
                prepare(-.02f, 260);
                PresentFixtureBitmap();
                prepare(0, 280);
                ContinueNavigation();
                Check(g_pendingNavigation && g_menuNavigation.page == grid,
                    "the queued gear waits for a presented grid endpoint");
                PresentFixtureBitmap();
                ContinueNavigation();
                Check(!g_pendingNavigation && g_menuNavigation.page == Page::Zoom &&
                    g_menuNavigation.parent == grid && g_pageSlide.from == 1 &&
                    g_menuScroll == 0 && g_menuScrollTarget == 0 &&
                    Layout(width, g_menuSize.cy, g_menuNavigation, g_menuScroll).Find(ActivationKey),
                    "Zoom opens at the Activation key after Home or Favorites settles");
            }
            g_menuNavigation = navigation;
        }
        open(Page::General, 1280, 0);
        g_menuNavigation.index = int(Controls(Page::General).size()) - 1;
        g_menuHasSelection = g_menuEditing = true;
        prepare(0, 150);
        PresentFixtureBitmap();
        g_menuKeysPending = {VK_ESCAPE, VK_DOWN, VK_RETURN};
        DrainMenuKeys(true);
        Check(!g_menuEditing && g_menuNavigation.page == Page::Home && g_pageSlide.from == -1,
            "keyboard navigation resumes before the editor's mouse targets are repainted");
        CloseMenu();
        g_menuNavigation.Show(Page::Home);
        g_pageSlide = {};
    }

    void TestQueuedHomeDestinations()
    {
        using namespace menupresent;
        const auto readiness = InterlockedExchange(&g_zoomReadiness, 2);
        const auto queue = [](Control control, MenuMouseEvent::Kind kind)
        {
            auto input = presentedMenu.Read();
            const auto rect = control == Settings ? input.geometry->layout.tabs[2] : input.geometry->layout.Find(control)->rect;
            QueueMenuMouse({kind, int(rect.X + rect.Width / 2), int(rect.Y + rect.Height / 2), 0, input});
        };
        struct Destination { Control target; MenuMouseEvent::Kind button; Page expected; };
        constexpr Destination destinations[] = {
            {MenuZoom, MenuMouseEvent::Right, Page::Zoom},
            {MenuNametag, MenuMouseEvent::Right, Page::Nametag},
            {MenuFps, MenuMouseEvent::Right, Page::Fps},
            {MenuSneak, MenuMouseEvent::Right, Page::Sneak},
            {Settings, MenuMouseEvent::Left, Page::General},
        };
        enum class Timing { Together, Separate, Prepared, PresentedAfterQueue };
        for (const int width : {640, 1280, 1920})
        for (const auto timing : {Timing::Together, Timing::Separate, Timing::Prepared, Timing::PresentedAfterQueue})
        for (const auto& [target, button, expected] : destinations)
        {
            ClearMenuFrame();
            g_menuSize = {width, width * 9 / 16};
            g_menuOpen.store(true);
            g_menuVisibility = {1, 1};
            menuOpacity.store(1);
            g_menuNavigation.Show(Page::Home);
            SetMenuScroll(0);
            CommitMenuPage({MenuView(), 0, 0});
            PrepareFixtureBitmap();
            PresentFixtureBitmap();
            const auto zoom = g_zoomEnabled.load();
            const auto blur = g_menuBlur;
            if (target == Settings) queue(MenuZoom, MenuMouseEvent::Right);
            else queue(Settings, MenuMouseEvent::Left);
            if (timing != Timing::Together) DrainMenuMouse();
            if (timing == Timing::Prepared || timing == Timing::PresentedAfterQueue)
            {
                CommitMenuPage({MenuView(), 0, .6f});
                PrepareFixtureBitmap();
            }
            queue(target, button);
            queue(MenuZoom, MenuMouseEvent::Left);
            queue(MenuDay, MenuMouseEvent::Right);
            queue(Avatar, MenuMouseEvent::Right);
            if (timing == Timing::PresentedAfterQueue) PresentFixtureBitmap();
            DrainMenuMouse();
            Check(g_menuNavigation.page == expected && !g_pendingNavigation && g_pageSlide.from == 1 &&
                OutgoingMenuPage() && OutgoingMenuPage()->view.navigation.page == Page::Home &&
                !g_menuHasSelection && !g_menuDrag && !g_menuEditing && g_menuBlur == blur && g_zoomEnabled == zoom,
                "distinct navigation follows the clicked Home frame without applying stale controls");
            if (timing != Timing::Prepared || target != Settings) continue;
            const auto clickZoom = [&]
            {
                queue(MenuZoom, MenuMouseEvent::Right);
                DrainMenuMouse();
                Check(g_menuNavigation.page == Page::General && !g_pendingNavigation,
                    "invalidated Home clicks cannot replace a destination");
            };
            ++g_menuSize.cx;
            clickZoom();
            --g_menuSize.cx;
            g_menuEditing = true;
            clickZoom();
            g_menuEditing = false;
            g_menuDrag = MenuDrag{BlurStrength, 0, 100, 0, 0};
            clickZoom();
            Check(g_menuDrag.has_value(), "a stale Home click leaves an active slider grab intact");
            g_menuDrag.reset();
            queue(MenuZoom, MenuMouseEvent::Right);
            g_menuSession = presentedMenu.Reset();
            DrainMenuMouse();
            Check(g_menuNavigation.page == Page::General, "a queued destination cannot cross sessions");
        }
        InterlockedExchange(&g_zoomReadiness, readiness);
        CloseMenu();
        g_menuNavigation.Show(Page::Home);
        g_pageSlide = {};
    }

    void TestQueuedMenuNavigation()
    {
        constexpr float scroll = 178.25f;
        std::shared_ptr<const MenuPixels> bitmap;
        const auto showZoom = [&](float offset)
        {
            ClearMenuFrame();
            g_menuSize = {1280, 720};
            g_menuOpen.store(true);
            g_menuVisibility = {1, 1};
            menuOpacity.store(1);
            g_menuHasSelection = g_menuKeyboardSelection = true;
            g_menuNavigation.Show(Page::Home);
            CommitMenuPage({MenuView(), 0, 0});
            g_menuNavigation.Show(Page::Zoom);
            g_menuNavigation.index = 0;
            SetMenuScroll(scroll);
            CommitMenuPage({MenuView(), scroll, offset});
            bitmap = PrepareFixtureBitmap();
            PresentFixtureBitmap();
        };
        for (const float offset : {0.f, .25f})
        {
            showZoom(offset);
            g_menuKeysPending = {VK_RETURN, VK_DOWN, VK_DOWN, VK_APPS};
            DrainMenuKeys(true);
            Check(g_pendingNavigation && g_pendingNavigation->page == Page::Nametag &&
                g_menuNavigation.page == Page::Home && g_pageSlide.from == -1 &&
                OutgoingMenuPage()->view.navigation.page == Page::Zoom && OutgoingMenuPage()->scroll == scroll,
                "queued Nametag request preserves Zoom until the first Home paint");
            CommitMenuPage({MenuView(), 0, -.25f});
            ContinueNavigation();
            Check(g_menuNavigation.page == Page::Home && g_outgoingPage->view.navigation.page == Page::Zoom &&
                g_outgoingPage->scroll == scroll && g_pendingNavigation,
                "Zoom state is retained while Home is still arriving");
            CommitMenuPage({MenuView(), 0, 0});
            PrepareFixtureBitmap();
            PresentFixtureBitmap();
            ContinueNavigation();
            Check(!g_pendingNavigation && g_menuNavigation.page == Page::Nametag &&
                OutgoingMenuPage()->view.navigation.page == Page::Home && g_pageSlide.from == 1 &&
                PageOffset(g_pageSlide, g_pageSlide.start + 75) == .125f,
                "Nametag enters from the right only after Home settles");
            CommitMenuPage({MenuView(), 0, 0});
            Check(!g_outgoingPage && g_displayedPage->view.navigation.page == Page::Nametag,
                "queued navigation finishes with only Nametag visible");

            showZoom(offset);
            g_menuKeysPending = {VK_RETURN, VK_ESCAPE, VK_RIGHT};
            DrainMenuKeys(true);
            const auto start = g_menuVisibility.start;
            Check(!g_menuOpen && g_menuKeysPending.empty() && menupresent::drawing &&
                std::atomic_load(&menupresent::pixels) == bitmap && g_menuVisibility.duration == kDefaultMenuCloseMs &&
                g_menuNavigation.page == Page::Zoom && g_menuScroll == scroll &&
                g_displayedPage->offset == offset && g_outgoingPage.has_value() == (offset != 0),
                "closing before Home paints releases input and retains the exact published Zoom layers");
            AdvanceMenuClose(start + kDefaultMenuCloseMs / 2);
            PresentFixtureBitmap();
            Check(menuOpacity.load() == .5f && std::atomic_load(&menupresent::pixels) == bitmap,
                "the last bitmap still fades and scales halfway through close");
            ReverseMenuClose(start + kDefaultMenuCloseMs / 2);
            Check(g_menuOpen && g_pageSlide.from == offset && g_menuNavigation.page == Page::Zoom &&
                g_menuScroll == scroll && menuOpacity.load() == .5f &&
                (!offset || g_outgoingPage->view.navigation.page == Page::Home),
                "reopen resumes both layers at the published offset and scroll");
            CloseMenu();
            Check(!menupresent::drawing && !std::atomic_load(&menupresent::pixels) && !g_displayedPage &&
                !g_outgoingPage, "forced dismissal during reopen releases both layers immediately");
        }
        showZoom(0);
        g_menuKeysPending = {VK_RETURN, VK_DOWN, VK_DOWN, VK_APPS, VK_ESCAPE};
        DrainMenuKeys(true);
        Check(!g_pendingNavigation && !g_menuOpen && menupresent::drawing,
            "closing a queued settings change cancels the destination");
        AdvanceMenuClose(g_menuVisibility.start + kDefaultMenuCloseMs);
        Check(!menupresent::drawing && !std::atomic_load(&menupresent::pixels) && !g_displayedPage,
            "ordinary close clears the published frame at the end of the fade");
        showZoom(0);
        std::atomic_store(&menupresent::pixels, std::shared_ptr<const MenuPixels>{});
        DismissMenu(true);
        Check(!menupresent::drawing && !g_displayedPage && !g_menuOpen,
            "a missing bitmap cannot keep a failed renderer drawing");
        g_menuNavigation.Show(Page::Home);
        SetMenuScroll(0);
        menuOpacity.store(1);
        g_pageSlide = {};
    }

    void TestQueuedSwitchNavigation()
    {
        TemporaryToolkitConfig config;
        const auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        const auto previousConfig = g_zoomConfig;
        const auto paint = [](double now, float offset = 0.f)
        {
            auto view = MenuView();
            SampleMenuSwitches(view, offset, now);
            CommitMenuPage({std::move(view), 0, offset});
            g_menuFrameTime = now;
        };
        for (const bool target : {false, true})
        {
            for (const bool partialHome : {false, true})
            {
                ClearMenuFrame();
                g_zoomConfig.showNametagWhenHudHidden = !target;
                g_menuSize = {1280, 720};
                g_menuVisibility = {1, 1};
                menuOpacity.store(1);
                g_menuOpen.store(true);
                g_menuHasSelection = g_menuKeyboardSelection = true;
                g_menuNavigation.Show(Page::Nametag);
                paint(100);
                ApplyMenuKey(VK_RETURN, true);
                paint(200);
                paint(260);
                Check(g_switchesMoving && g_displayedPage->view.switchPosition[MenuNametagHud] == .5f,
                    "the Nametag HUD switch reaches its midpoint before navigation");
                g_menuKeysPending = {VK_UP, VK_RETURN};
                if (partialHome)
                {
                    DrainMenuKeys(true);
                    paint(268, -.98f);
                    const auto position = g_outgoingPage->view.switchPosition[MenuNametagHud];
                    Check(position && *position > 0 && *position < 1 && (*position > .5f) == target,
                        "the outgoing switch continues moving in its original direction");
                }
                g_menuKeysPending.push_back(VK_DOWN);
                g_menuKeysPending.push_back(VK_DOWN);
                g_menuKeysPending.push_back(VK_APPS);
                DrainMenuKeys(true);
                Check(g_menuNavigation.page == Page::Nametag && !g_pendingNavigation,
                    "the queued context key reverses to the same settings page");
                paint(276, g_pageSlide.from);
                PrepareFixtureBitmap();
                PresentFixtureBitmap();
                const auto position = g_displayedPage->view.switchPosition[MenuNametagHud];
                Check(g_switchesMoving && position && *position == Motion{target ? 0.f : 1.f,
                    target ? 1.f : 0.f, 200, 120}.At(276),
                    "the reversed switch follows the original 120 ms curve without snapping");
                paint(340);
                PrepareFixtureBitmap();
                ApplyMenuKey(VK_ESCAPE, true);
                const auto reopen = g_menuVisibility.start + 80;
                AdvanceMenuClose(reopen);
                Check(g_displayedPage && g_menuFrameTime == 276 && g_switchesMoving,
                    "the last shown switch frame replaces an unseen settled bitmap");
                PresentFixtureBitmap();
                ReverseMenuClose(reopen);
                paint(reopen, g_pageSlide.from);
                Check(g_switchesMoving && g_displayedPage->view.switchPosition[MenuNametagHud] == position,
                    "reopening the frozen frame preserves the switch position and tint");
                paint(reopen + 44);
                Check(g_displayedPage->view.switchPosition[MenuNametagHud] == float(target),
                    "the switch finishes after only its remaining time");
                paint(reopen + 155);
                Check(!g_switchesMoving, "navigation tint also settles after reversal");
                CloseMenu();
            }
        }
        ApplyLiveZoomConfig(previousConfig);
        g_toolkitConfigPath = previousPath;
        g_menuNavigation.Show(Page::Home);
        menuOpacity.store(1);
        g_pageSlide = {};
    }

    void TestMenuSliders()
    {
        TemporaryToolkitConfig config;
        const auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        const auto previousConfig = g_zoomConfig;
        g_zoomConfig = {};
        g_menuSize = {1280, 720};
        g_menuNavigation.Show(Page::Zoom);
        SetMenuScroll(0);
        const Layout zoom(1280, 720, g_menuNavigation);
        const RowParts fov(zoom.Find(MenuFirstFov)->rect, MenuFirstFov);
        Check(DurationLabel(10) == L"1" && DurationLabel(200) == L"20" && DurationLabel(250) == L"25" &&
            DurationLabel(125) == L"13" && DurationLabel(500) == L"50", "whole menu units map to 10 milliseconds");
        Check(SaveMenuNumber(MenuEaseStrength, 10) && !SaveMenuNumber(MenuEaseStrength, 10.1) &&
            ReadZoomConfig(config.Path(), g_zoomConfig) && g_zoomConfig.easeOutStrength == 10,
            "easing strength persists and rejects invalid values");
        Check(SaveMenuNumber(MenuFpsX, 100) && SaveMenuNumber(MenuFpsY, 62) &&
            !SaveMenuNumber(MenuFpsX, 101) && !SaveMenuNumber(MenuFpsY, -1) &&
            fpscounter::LoadSettings(config.Path()).position.x == 100 &&
            fpscounter::LoadSettings(config.Path()).position.y == 62, "FPS positions have safe ranges and persist");
        for (auto key : {MenuEaseOut, MenuShowCurrentFov})
        {
            const bool before = MenuView().enabled[key];
            ActivateMenuControl(key);
            ZoomConfig reloaded;
            Check(MenuView().enabled[key] != before && ReadZoomConfig(config.Path(), reloaded) &&
                (key == MenuEaseOut ? reloaded.easeOut : reloaded.showCurrentFov) != before,
                "new Zoom switches apply and persist");
            ActivateMenuControl(key);
        }
        TemporaryToolkitConfig legacy;
        legacy.Set(L"Zoom", L"Fov", L"0.5");
        legacy.Set(L"Zoom", L"ThirdPersonFov", L"140");
        legacy.Set(L"Zoom", L"ZoomInDurationMs", L"7");
        legacy.Set(L"Zoom", L"ZoomOutDurationMs", L"137");
        ZoomConfig migrated;
        Check(ReadZoomConfig(legacy.Path(), migrated) && migrated.firstPersonFov == kZoomMinimumFov &&
            migrated.thirdPersonFov == kZoomMaximumFov && migrated.transitionDurationMs == 7 &&
            migrated.zoomOutDurationMs == 137, "old INIs saturate presets without losing timing precision");
        g_menuOpen.store(true);
        g_menuHasSelection = true;
        g_menuNavigation.index = zoom.Find(MenuTransition)->index;
        g_zoomConfig.transitionDurationMs = 125;
        ApplyMenuKey(VK_RIGHT, true, {});
        Check(g_zoomConfig.transitionDurationMs == 140 && MenuView().values[MenuTransition] == L"14",
            "keyboard editing advances one whole unit from the displayed legacy duration");
        ActivateMenuControl(MenuTransition);
        ApplyMenuKey('2', true, {});
        ApplyMenuKey(VK_DECIMAL, true, {});
        Check(g_menuOpen && g_menuEditing && g_menuEditValue == L"2",
            "the menu shortcut types a digit during duration editing and ignores decimal points");
        ApplyMenuKey(VK_RETURN, true, {});
        Check(g_zoomConfig.transitionDurationMs == 20 && !g_menuEditing, "two units save as 20 ms");
        g_menuOpen.store(false);
        g_menuNavigation.Show(Page::Zoom);
        const auto initial = g_zoomConfig.firstPersonFov;
        menuOpacity.store(.25f);
        g_displayedPage = MenuPage{MenuView(), 0, .1f};
        const float visibleThumb = fov.ThumbCenter(SettingForRow(MenuFirstFov).Progress()) + .1f * kPageTravel * zoom.panel.Width;
        const int pressedX = int(640 + (visibleThumb - 640) * MenuScale(.25f));
        UseFixtureMouse({MenuMouseEvent::Left, pressedX, int(360 + (fov.track.Y - 360) * MenuScale(.25f))});
        Check(g_menuDrag && g_menuDrag->control == MenuFirstFov, "the animated thumb accepts a press at its visible position");
        menuOpacity.store(1);
        g_displayedPage.reset();
        MoveMenuDrag(pressedX);
        FinishMenuDrag(pressedX);
        Check(g_zoomConfig.firstPersonFov == initial, "a stationary grab during slide and scale preserves the exact value");
        menuOpacity.store(.25f);
        g_displayedPage = MenuPage{MenuView(), 0, .1f};
        g_menuVisibility = {0, 1, 0, 340};
        g_pageSlide = {1, 0, 0, 150};
        UseFixtureMouse({MenuMouseEvent::Left, pressedX, int(360 + (fov.track.Y - 360) * MenuScale(.25f))});
        MoveMenuDrag(pressedX + 4);
        const auto movingProgress = MenuView().progress[MenuFirstFov];
        const auto movingValue = g_zoomConfig.firstPersonFov;
        Check(g_menuVisibility.At(ZoomTimeMs() + 500, true) == .25f && g_pageSlide.At(ZoomTimeMs() + 500) == .1f,
            "a held drag keeps the displayed thumb under the grab point beyond the original animation deadline");
        MoveMenuDrag(pressedX + 4);
        Check(MenuView().progress[MenuFirstFov] == movingProgress && g_zoomConfig.firstPersonFov == movingValue,
            "a paused drag keeps its value");
        MoveMenuDrag(pressedX + 5);
        const float expected = movingProgress + 1.f / (MenuScale(.25f) * fov.Travel());
        Check(std::abs(MenuView().progress[MenuFirstFov] - expected) < .0001f &&
            g_zoomConfig.firstPersonFov == SettingForRow(MenuFirstFov).SliderValue(expected),
            "one more pixel changes progress by one pixel after the pause");
        FinishMenuDrag(pressedX + 5);
        const auto releasedAt = g_menuVisibility.start;
        Check(g_menuVisibility.from == .25f && g_pageSlide.from == .1f &&
            g_menuVisibility.duration == 255 && g_menuVisibility.Linear(releasedAt + 200) < 1 &&
            g_menuVisibility.Linear(releasedAt + 255) == 1 && g_pageSlide.At(releasedAt + 15) == 0,
            "release resumes the remaining slide and scale from the displayed position");
        menuOpacity.store(1);
        g_displayedPage.reset();
        const int center = int(std::lround(fov.ThumbCenter((70.f - kZoomMinimumFov) / (kZoomMaximumFov - kZoomMinimumFov))));
        UseFixtureMouse({MenuMouseEvent::Left, center, int(fov.track.Y)});
        Check(g_menuDrag && g_zoomConfig.firstPersonFov == 70 && MenuView().values[MenuFirstFov] == L"70",
            "track click applies FOV and updates its value box");
        MoveMenuDrag(0);
        Check(g_zoomConfig.firstPersonFov == kZoomMinimumFov && MenuView().progress[MenuFirstFov] == 0,
            "a drag beyond the left end applies the minimum immediately");
        UseFixtureMouse({MenuMouseEvent::LeftUp, 1280, 0});
        ZoomConfig saved;
        Check(!g_menuDrag && ReadZoomConfig(config.Path(), saved) && saved.firstPersonFov == kZoomMaximumFov &&
            MenuView().progress[MenuFirstFov] == 1, "drag release saves the maximum");
        const int rowY = int(fov.value.Y + fov.value.Height / 2);
        UseFixtureMouse({MenuMouseEvent::Left, int(fov.label.X + 4), rowY});
        UseFixtureMouse({MenuMouseEvent::Left, int(fov.value.X - 2), rowY});
        Check(!g_menuEditing && !g_menuDrag, "the label and row background cannot start editing");
        UseFixtureMouse({MenuMouseEvent::Left, int(fov.value.X + fov.value.Width / 2), rowY});
        Check(g_menuEditing && !g_menuDrag, "clicking the number retains precise editing");
        g_menuEditing = false;

        SetMenuScroll(static_cast<float>(zoom.maxScroll));
        const Layout bottom(1280, 720, g_menuNavigation, g_menuScroll);
        const RowParts smoothing(bottom.Find(MenuSmoothingStrength)->rect, MenuSmoothingStrength);
        const bool original = g_zoomConfig.cameraSmoothingEnabled;
        UseFixtureMouse({MenuMouseEvent::Left, int(smoothing.toggle.X + 3), int(smoothing.toggle.Y + 3)});
        Check(!g_menuDrag && !g_menuEditing && g_menuNavigation.Selected() == MenuSmoothing &&
            MenuView().enabled[MenuSmoothing] != original && ReadZoomConfig(config.Path(), saved) &&
            saved.cameraSmoothingEnabled != original, "the switch saves and updates independently of its slider");
        UseFixtureMouse({MenuMouseEvent::Left, int(smoothing.track.X), int(smoothing.track.Y)});
        UseFixtureMouse({MenuMouseEvent::LeftUp, 1280, 0});
        Check(g_menuNavigation.Selected() == MenuSmoothingStrength && ReadZoomConfig(config.Path(), saved) &&
            saved.cameraSmoothingEnabled != original && saved.cameraSmoothingStrength == 10,
            "the last scrolled slider saves without changing its switch");
        const int x = int(smoothing.track.GetRight());
        UseFixtureMouse({MenuMouseEvent::Left, x, int(smoothing.track.Y)});
        MoveMenuDrag(x - 5);
        Check(MenuView().progress[MenuSmoothingStrength] < 1 && MenuView().values[MenuSmoothingStrength] == L"10" &&
            ReadZoomConfig(config.Path(), saved) && saved.cameraSmoothingStrength == 10,
            "smoothing moves within the saved step");
        MoveMenuDrag(x - int(std::lround(.2f * smoothing.Travel())));
        Check(MenuView().values[MenuSmoothingStrength] == L"8" && ReadZoomConfig(config.Path(), saved) &&
            saved.cameraSmoothingStrength == 8 && std::abs(MenuView().progress[MenuSmoothingStrength] - .8f) < .01f,
            "crossing a step updates the value without snapping the drag");
        FinishMenuDrag();
        Check(std::abs(MenuView().progress[MenuSmoothingStrength] - 7.f / 9) < .0001f,
            "interruption realigns the smoothing slider");
        g_menuNavigation.Move(0, -1);
        Check(g_menuNavigation.Selected() == MenuSmoothing, "keyboard can select both parts of the shared row");
        for (auto control : {MenuSensitivity30, MenuSensitivity1})
        {
            const auto slider = SettingForRow(control);
            Check(slider.SliderValue(0) == -50 && slider.SliderValue(.5f) == 0 && slider.SliderValue(1) == 50,
                "every sensitivity slider covers the full signed range");
            Check(SaveMenuNumber(control, -12.345678) && MenuView().values[control] == L"-12.345678" &&
                std::abs(MenuView().progress[control] - .37654322f) < .000001f,
                "fractional signed keyboard values retain their precision and track position");
        }
        SetMenuScroll(0);
        for (auto control : {MenuTransition, MenuZoomOutDuration})
        {
            const auto slider = SettingForRow(control);
            Check(slider.SliderValue(0) == 10 && slider.SliderValue(.25f) == 130 && slider.SliderValue(1) == 500,
                "animation duration maps linearly to milliseconds");
            const auto toggle = RowParts(zoom.Find(control)->rect, control).toggle;
            UseFixtureMouse({MenuMouseEvent::Left, int(toggle.X + 3), int(toggle.Y + 3)});
            Check(g_menuNavigation.Selected() == RowSwitch(control) && !g_menuDrag && !g_menuEditing &&
                ReadZoomConfig(config.Path(), saved) && !saved.zoomInEnabled &&
                saved.zoomOutEnabled == (control == MenuTransition) && SettingForRow(control).value == slider.value,
                "animation switches persist separately without losing configured durations");
            g_menuNavigation.Move(0, 1);
            Check(g_menuNavigation.Selected() == control, "keyboard reaches the slider after its switch");
        }
        g_menuNavigation.Show(Page::Home);
        g_displayedPage = MenuPage{MenuView(), 0, 0};
        const auto avatar = Layout(1280, 720, g_menuNavigation).Find(Avatar)->rect;
        UseFixtureMouse({MenuMouseEvent::Left, int(avatar.X + avatar.Width / 2), int(avatar.Y + avatar.Height / 2)});
        Check(g_menuNavigation.page == Page::Home, "the portrait does not navigate");
        const auto generalTab = Layout(1280,720,g_menuNavigation).tabs[2];
        UseFixtureMouse({MenuMouseEvent::Left, int(generalTab.X + generalTab.Width/2), int(generalTab.Y + generalTab.Height/2)});
        Check(g_menuNavigation.page == Page::General, "the settings icon opens General immediately");
        Check(OutgoingMenuPage() && OutgoingMenuPage()->view.navigation.page == Page::Home &&
            PageOffset(g_pageSlide, g_pageSlide.start + 75) == .125f, "Home yields to the incoming General page");
        g_menuNavigation.Show(Page::Home);
        AnimatePageChange();
        Check(!g_outgoingPage && g_pageSlide.At(g_pageSlide.start) == 0,
            "returning before a paint cancels the queued slide");
        g_menuNavigation.Show(Page::General);
        g_displayedPage = MenuPage{MenuView(), 0, .25f};
        g_menuNavigation.Show(Page::Home);
        AnimatePageChange();
        Check(g_pageSlide.from == -1 && g_pageSlide.to == 0, "return animation starts at the mirrored edge");
        CommitMenuPage({MenuView(), 0, -.3f});
        const auto shownTab = Layout(1280, 720, g_menuNavigation, 0, -.3f).tabs[2];
        g_outgoingPage->view.navigation.Show(Page::Zoom);
        UseFixtureMouse({MenuMouseEvent::Left, int(shownTab.X + shownTab.Width / 2),
            int(shownTab.Y + shownTab.Height / 2)});
        Check(!g_pendingNavigation && g_menuNavigation.page == Page::General &&
            OutgoingMenuPage()->view.navigation.page == Page::Home && g_pageSlide.from == 1,
            "a visible Settings click goes directly to General as Zoom leaves");
        CommitMenuPage({MenuView(), 0, .35f});
        g_menuVisibility = {1, 0, 100, 140};
        const float before = CloseProgress(g_menuVisibility, 160);
        menuOpacity.store(before);
        PrepareFixtureBitmap();
        PresentFixtureBitmap();
        ReverseMenuClose(160);
        Check(g_menuOpen && g_menuNavigation.page == Page::General && menuOpacity.load() == before &&
            g_displayedPage && g_pageSlide.from == .35f && g_menuVisibility.At(500, true) == 1,
            "reopening a closing settings page preserves its content, offset and opacity");
        g_menuOpen.store(false);
        menuOpacity.store(1);
        ClearMenuFrame();
        g_pageSlide = {};
        ApplyLiveZoomConfig(previousConfig);
        g_toolkitConfigPath = previousPath;
        g_menuNavigation.Show(Page::Home);
        SetMenuScroll(0);
    }

    void TestFpsCounterConfig()
    {
        TemporaryToolkitConfig config;
        Check(!fpscounter::LoadSettings(config.Path()).enabled, "FPS counter is disabled by default");
        Check(fpscounter::LoadSettings(config.Path()).fontSize == 32,
            "missing FPS font size defaults to 32 pixels");
        config.Set(L"FPS_COUNTER", L"ENABLED", L" false ");
        Check(!fpscounter::LoadSettings(config.Path()).enabled, "FPS counter accepts case and surrounding whitespace");
        config.Set(L"fps_counter", L"enabled", L"true");
        config.Set(L"fps_counter", L"font_size", L"36");
        config.Set(L"Zoom", L"FirstPersonFov", L"invalid");
        const ZoomConfig original = g_zoomConfig;
        Check(fpscounter::LoadSettings(config.Path()).enabled && fpscounter::LoadSettings(config.Path()).fontSize == 36 &&
            g_zoomConfig.firstPersonFov == original.firstPersonFov &&
            g_zoomConfig.zoomKey == original.zoomKey,
            "live FPS settings are independent of invalid Zoom and shortcut settings");
        config.Set(L"fps_counter", L"font_size", L"12");
        Check(fpscounter::LoadSettings(config.Path()).fontSize == 12, "FPS font size accepts its minimum");
        config.Set(L"fps_counter", L"font_size", L"48");
        Check(fpscounter::LoadSettings(config.Path()).fontSize == 48, "FPS font size accepts its maximum");
        for (const wchar_t* invalid : {L"", L"11", L"49", L"36px", L"invalid"})
        {
            config.Set(L"fps_counter", L"font_size", invalid);
            Check(fpscounter::LoadSettings(config.Path()).fontSize == fpscounter::kDefaultFontSize,
                "invalid FPS font size uses the default");
        }
        for (const wchar_t* invalid : {L"", L"yes", L"1", L"true-but-truncated", L"invalid"})
        {
            config.Set(L"fps_counter", L"enabled", invalid);
            Check(!fpscounter::LoadSettings(config.Path()).enabled, "invalid FPS counter boolean fails closed");
        }
        config.Set(L"fps_counter", L"enabled", nullptr);
        Check(!fpscounter::LoadSettings(config.Path()).enabled, "removed FPS counter setting uses the disabled default");

        TemporaryToolkitConfig utf8Config;
        std::ofstream file(utf8Config.Path(), std::ios::binary);
        file << "\xEF\xBB\xBF" "[fps_counter]\r\nenabled=false\r\nfont_size=36\r\n";
        file.close();
        const auto settings = fpscounter::LoadSettings(utf8Config.Path());
        Check(file.good() && !settings.enabled && settings.fontSize == 36,
            "load live FPS settings when the first section follows a UTF-8 BOM");
    }

    void TestFpsCounterPresentation()
    {
        Check(fpscounter::FpsValue(60, 1000) == 60 && fpscounter::FpsValue(30, 1000) == 30 &&
            fpscounter::FpsValue(1, 50) == 20 && fpscounter::FpsValue(1, 0) == -1 &&
            fpscounter::FpsValue(2000, 1000) == 1000,
            "FPS measurement uses elapsed time and clamps implausibly high values");
        const RECT panel = fpscounter::PanelRect({-1920, 100, 0, 1180}, 100, 32);
        Check(panel.left == -1912 && panel.bottom == 1172 && panel.right == -1812 && panel.top == 1140,
            "FPS counter anchors to the game client's bottom-left, including other monitors");
        Check(fpscounter::Pixel(0) == 0xA6000000 && fpscounter::Pixel(255) == 0xFFFFFFFF,
            "background has 65 percent opacity without fading the white text");
        const RECT scaled = fpscounter::PanelRect({0, 0, 2560, 1440}, 100, 32, 144);
        Check(scaled.left == 12 && scaled.bottom == 1428 && fpscounter::RasterHeight(31, 144) == 186,
            "DIP fonts and client margins follow monitor scaling");
        for (const UINT dpi : {96u, 120u, 144u, 192u})
        {
            const RECT client{-1920, -50, 0, 1030};
            const LONG margin = fpscounter::Dip(8, dpi);
            const auto corner = fpscounter::PanelRect(client, 140, 50, dpi, {100, 0});
            const auto top = fpscounter::PanelRect(client, 112, 50, dpi, {200, 200}, &corner);
            const auto low = fpscounter::PanelRect(client, 112, 50, dpi, {200, -1}, &corner);
            Check(corner.right == client.right - margin && corner.bottom == client.bottom - margin &&
                top.right == corner.right && top.top == client.top + margin &&
                low.right + margin == corner.left && low.bottom == corner.bottom,
                "position limits reserve the mirrored FOV and preserve margins across DPI changes");
        }
        const uint32_t pixel = fpscounter::Pixel(128);
        Check((pixel >> 24) >= (pixel & 0xFF), "text edge pixels use premultiplied alpha");
        uint32_t mask[5 * 5]{};
        mask[0] = 128;
        mask[5] = 255;
        SIZE size{};
        Check(fpscounter::CenterText(mask, 5, 5, size, 1) && size.cx == 3 && size.cy == 4 && mask[6] == pixel &&
            mask[11] == fpscounter::Pixel(255) && mask[0] == fpscounter::Pixel(0),
            "FPS ink is moved to the center of the display area");
        uint32_t tinted[5 * 5]{255, 255, 255};
        Check(fpscounter::CenterText(tinted, 5, 5, size, 1, 1, 1, {}, 2, 0xff8800) &&
            tinted[6] == 0xffff8800 && tinted[7] == 0xffff8800 && tinted[8] == 0xffffffff,
            "a custom FPS prefix with zero blue preserves the white numeric value");
    }

    void TestFpsCounterOverlayLifecycle()
    {
        TemporaryToolkitConfig config;
        constexpr DWORD style = WS_POPUP | WS_VISIBLE;
        constexpr DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        HWND gameWindow = CreateWindowExW(exStyle, L"STATIC", L"FPS counter test game", style,
            32, 32, 320, 120, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(gameWindow != nullptr, "counter test creates a target window for its DPI context");
        static HWND foregroundWindow;
        foregroundWindow = CreateWindowExW(exStyle, L"STATIC", L"FPS counter test foreground",
            style, 384, 32, 320, 120, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(foregroundWindow != nullptr, "counter test creates a separate foreground window");
        struct WindowScope
        {
            HWND window;
            ~WindowScope() { if (window != nullptr) DestroyWindow(window); }
        } windowScope{ gameWindow };
        WindowScope foregroundWindowScope{ foregroundWindow };
        Check(fpscounter::IsGameForegroundWindow(foregroundWindow, gameWindow),
            "foreground windows owned by the game process keep the counter visible");
        Check(!fpscounter::IsGameForegroundWindow(nullptr, gameWindow),
            "counter hides when no foreground window exists");
        struct CounterScope
        {
            // CI can draw a layered window without Minecraft fonts or owning desktop focus.
            fpscounter::Counter counter{[] { return foregroundWindow; }, [](HDC, int size) {
                return CreateFontW(-size, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, nullptr);
            }};
            ~CounterScope()
            {
                counter.BeginShutdown();
                while (!counter.FinishShutdown()) Sleep(1);
            }
        } scope;
        auto& counter = scope.counter;
        const auto waitFor = [](auto condition, const char* message)
        {
            const auto deadline = GetTickCount64() + 5'000;
            while (!condition())
            {
                Check(GetTickCount64() < deadline, message);
                Sleep(1);
            }
        };
        static std::atomic<unsigned int> sampleReports{0};
        static std::atomic<bool> drawFailure{false};
        sampleReports.store(0);
        drawFailure.store(false);
        const auto firstEvent = g_zoomLogEventCount;
        config.Set(L"fps_counter", L"enabled", L"true");
        Check(counter.Start(GetModuleHandleW(nullptr), config.Path(), [](const char* event, bool error)
        {
            LogZoomStatus(event, error);
            if (std::strcmp(event, "fps-sample-ready") == 0 && !error) sampleReports.fetch_add(1);
            if (std::strcmp(event, "fps-overlay-draw-failed") == 0) drawFailure.store(true);
        }), "counter thread starts");
        counter.Publish(gameWindow, true, false);
        waitFor([&] { return counter.Window() != nullptr; }, "counter creates its independent overlay");
        waitFor([&] { return counter.Enabled(); }, "counter thread loads its saved enabled setting");
        const ULONGLONG noSourceDeadline = GetTickCount64() + 1'100;
        while (GetTickCount64() < noSourceDeadline) Sleep(16);
        Check(!IsWindowVisible(counter.Window()) && counter.Enabled() && sampleReports.load() == 0,
            "active gameplay without a verified frame source stays hidden and never reports an FPS sample");
        config.Set(L"fps_counter", L"enabled", L"false");
        waitFor([&] { return !counter.Enabled(); }, "counter thread reloads disabled without restarting");
        counter.Publish(gameWindow, true, true, .35f, 0, {}, 0xff8800, true);
        waitFor([&] { return fpscounter::background.Read(gameWindow).Fits(320, 120); },
            "FPS preview publishes a client-relative background while disabled");
        Check(!counter.Enabled() && !fpscounter::background.Read(foregroundWindow).alpha &&
            !fpscounter::background.Read(gameWindow).Fits(640, 240), "preview does not enable FPS or leak to another target");
        counter.Publish(gameWindow, true, true, .5f, 25.5f);
        waitFor([&] { return !fpscounter::background.Read(gameWindow).alpha; }, "FOV alone has no FPS blur");
        waitFor([&] { return IsWindowVisible(counter.FovWindow()); }, "Zoom shows FOV independently of FPS");
        counter.Publish(gameWindow, true, true, 1, 25.5f);
        waitFor([&] { return !IsWindowVisible(counter.FovWindow()); }, "a fully open menu hides the FOV counter");
        counter.Publish(gameWindow, false, false);
        config.Set(L"fps_counter", L"enabled", L"true");
        waitFor([&] { return counter.Enabled(); }, "counter thread reloads enabled without restarting");
        // F11 can move the game in front of the hidden overlay before screen discovery finishes.
        Check(GetWindow(counter.Window(), GW_OWNER) == gameWindow &&
            SetWindowPos(gameWindow, HWND_TOP, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE),
            "the hidden FPS popup belongs to the game during a display change");
        counter.Publish(gameWindow, true, true);
        waitFor([&] { return IsWindowVisible(counter.Window()); }, "verified source shows the FPS panel");
        Check(GetWindow(counter.Window(), GW_OWNER) == gameWindow &&
            (GetWindowLongPtrW(counter.Window(), GWL_EXSTYLE) & WS_EX_NOACTIVATE) &&
            !(GetWindowLongPtrW(gameWindow, GWL_EXSTYLE) & WS_EX_TOPMOST),
            "showing the owned non-activating FPS popup does not promote the game");
        counter.Publish(gameWindow, true, true, 0, 25.5f, {100, 100});
        waitFor([&] {
            RECT fps{}, fov{}, client{};
            return IsWindowVisible(counter.FovWindow()) && GetWindowRect(counter.Window(), &fps) &&
                GetWindowRect(counter.FovWindow(), &fov) && GetWindowRect(gameWindow, &client) &&
                fps.right == client.right - 8 && fps.top == client.top + 8 &&
                fov.right == client.right - 8 && fov.bottom == client.bottom - 8;
        }, "live position updates move only FPS and leave the FOV window at bottom right");
        counter.Publish(gameWindow, true, true);
        waitFor([&] { return !IsWindowVisible(counter.FovWindow()); }, "the FOV window hides independently");
        const HWND firstPanel = counter.Window();
        RECT anchor{};
        Check(GetWindowRect(firstPanel, &anchor) &&
            SetWindowPos(firstPanel, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOMOVE),
            "simulate a demoted FPS panel");
        waitFor([&] { return GetWindowLongPtrW(firstPanel, GWL_EXSTYLE) & WS_EX_TOPMOST; },
            "a visible FPS panel returns to the topmost band");
        Check(SetWindowPos(firstPanel, nullptr, anchor.left + 120, anchor.top, 0, 0,
            SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOZORDER), "simulate a displaced FPS panel");
        waitFor([&] {
            RECT actual{};
            return GetWindowRect(firstPanel, &actual) && EqualRect(&actual, &anchor);
        }, "an unchanged game rect and frame rate still recover the visible FPS panel");
        counter.Publish(gameWindow, false, true);
        waitFor([&] { return !IsWindowVisible(firstPanel); }, "suppression hides the visible FPS panel");
        Check(counter.Window() == firstPanel && IsWindow(firstPanel), "suppression keeps the overlay alive");
        counter.Publish(nullptr, true, true);
        waitFor([&] { return counter.Window() == nullptr; }, "losing the target releases its overlay");
        const auto previousReports = sampleReports.load();
        counter.Publish(foregroundWindow, false, true);
        waitFor([&] {
            Check(!IsWindowVisible(counter.Window()), "replacement panel stays hidden while sampling");
            counter.NoteFrame();
            return sampleReports.load() > previousReports;
        }, "suppressed replacement panel completes a new sample");
        counter.Publish(foregroundWindow, true, true);
        waitFor([&] { return IsWindowVisible(counter.Window()); }, "replacement target shows the FPS panel");
        RECT panel{}, target{};
        Check(GetWindow(counter.Window(), GW_OWNER) == foregroundWindow &&
            GetWindowRect(counter.Window(), &panel) && GetWindowRect(foregroundWindow, &target) &&
            panel.left == target.left + 8 && panel.bottom == target.bottom - 8,
            "replacement panel is anchored inside the new target");
        Check(SetWindowPos(foregroundWindow, nullptr, 0, 0, 1, 1, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE),
            "shrink the client so the panel cannot be drawn");
        waitFor([&] { return drawFailure.load() && !IsWindowVisible(counter.Window()); },
            "draw failure hides the panel and reports a status");
        counter.BeginShutdown();
        waitFor([&] { return counter.FinishShutdown(); }, "counter drains before module unload");
        Check(!counter.Window() && !counter.FovWindow(), "both HUD windows are destroyed before shutdown completes");
        Check(g_zoomLogEventCount == firstEvent + 1 && g_zoomLogEvents[firstEvent].error &&
            std::strcmp(g_zoomLogEvents[firstEvent].name, "fps-overlay-draw-failed") == 0,
            "default logging keeps the FPS drawing error and omits routine status messages");
        g_zoomLogEventCount = firstEvent;
    }

    struct SuspendedTestThread
    {
        HANDLE handle = nullptr;
        CONTEXT initial{};

        SuspendedTestThread()
        {
            handle = CreateThread(nullptr, 0, [](void*) -> DWORD { return 0; },
                nullptr, CREATE_SUSPENDED, nullptr);
            Check(handle != nullptr, "create suspended thread for instruction-pointer checks");
            initial.ContextFlags = CONTEXT_CONTROL;
            if (!GetThreadContext(handle, &initial))
            {
                ResumeThread(handle);
                CloseHandle(handle);
                handle = nullptr;
                Check(false, "read suspended thread's initial context");
            }
        }

        ~SuspendedTestThread()
        {
            // Synthetic instruction pointers are inspected only while suspended.
            // Restore the native startup context so the thread exits normally.
            if (handle != nullptr)
            {
                SetThreadContext(handle, &initial);
                ResumeThread(handle);
                WaitForSingleObject(handle, 5'000);
                CloseHandle(handle);
            }
        }

        void ParkAt(uintptr_t address)
        {
            CONTEXT context = initial;
            context.Rip = address;
            Check(SetThreadContext(handle, &context) != FALSE, "park thread at synthetic hook instruction");
        }

        uintptr_t InstructionPointer() const
        {
            CONTEXT context{};
            context.ContextFlags = CONTEXT_CONTROL;
            Check(GetThreadContext(handle, &context) != FALSE, "read relocated thread instruction pointer");
            return context.Rip;
        }
    };

    struct DelayedMouseReading final : IGameInputReading
    {
        HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE resume = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ULONG references = 1;
        bool guardedRelease = false;

        ~DelayedMouseReading()
        {
            CloseHandle(entered);
            CloseHandle(resume);
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** object) override
        {
            *object = nullptr;
            if (id != __uuidof(IGameInputReading) && id != __uuidof(IUnknown)) return E_NOINTERFACE;
            *object = this;
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
        ULONG STDMETHODCALLTYPE Release() override
        {
            guardedRelease = InterlockedCompareExchange(&g_inputCallbacks, 0, 0) > 0;
            return --references;
        }
        void STDMETHODCALLTYPE GetDevice(IGameInputDevice** device) override
        {
            *device = nullptr;
            SetEvent(entered);
            WaitForSingleObject(resume, 5000);
        }
        GameInputKind STDMETHODCALLTYPE GetInputKind() override { return GameInputKindMouse; }
        uint64_t STDMETHODCALLTYPE GetSequenceNumber(GameInputKind) override { return 1; }
        uint64_t STDMETHODCALLTYPE GetTimestamp() override { return 1; }
        bool STDMETHODCALLTYPE GetRawReport(IGameInputRawDeviceReport**) override { return false; }
        uint32_t STDMETHODCALLTYPE GetControllerAxisCount() override { return 0; }
        uint32_t STDMETHODCALLTYPE GetControllerAxisState(uint32_t, float*) override { return 0; }
        uint32_t STDMETHODCALLTYPE GetControllerButtonCount() override { return 0; }
        uint32_t STDMETHODCALLTYPE GetControllerButtonState(uint32_t, bool*) override { return 0; }
        uint32_t STDMETHODCALLTYPE GetControllerSwitchCount() override { return 0; }
        uint32_t STDMETHODCALLTYPE GetControllerSwitchState(uint32_t, GameInputSwitchPosition*) override { return 0; }
        uint32_t STDMETHODCALLTYPE GetKeyCount() override { return 0; }
        uint32_t STDMETHODCALLTYPE GetKeyState(uint32_t, GameInputKeyState*) override { return 0; }
        bool STDMETHODCALLTYPE GetMouseState(GameInputMouseState*) override { return false; }
        uint32_t STDMETHODCALLTYPE GetTouchCount() override { return 0; }
        uint32_t STDMETHODCALLTYPE GetTouchState(uint32_t, GameInputTouchState*) override { return 0; }
        bool STDMETHODCALLTYPE GetMotionState(GameInputMotionState*) override { return false; }
        bool STDMETHODCALLTYPE GetArcadeStickState(GameInputArcadeStickState*) override { return false; }
        bool STDMETHODCALLTYPE GetFlightStickState(GameInputFlightStickState*) override { return false; }
        bool STDMETHODCALLTYPE GetGamepadState(GameInputGamepadState*) override { return false; }
        bool STDMETHODCALLTYPE GetRacingWheelState(GameInputRacingWheelState*) override { return false; }
        bool STDMETHODCALLTYPE GetUiNavigationState(GameInputUiNavigationState*) override { return false; }
    };

    __declspec(noinline) bool STDMETHODCALLTYPE FixtureMouseV0(IGameInputReading*, GameInputMouseState* state)
    {
        state->wheelY = 480;
        state->positionX = 217;
        return true;
    }

    __declspec(noinline) bool STDMETHODCALLTYPE FixtureMouseV2(void*, GameInputMouseStateV2Compat* state)
    {
        state->wheelY = -240;
        state->positionX = -901;
        return true;
    }

    __declspec(noinline) uint32_t STDMETHODCALLTYPE FixtureKeysV2(void*, uint32_t count, GameInputKeyState* keys)
    {
        if (keys && count) keys->virtualKey = 'A';
        return keys ? count : 0;
    }

    void TestMouseReadingLifetime()
    {
        const auto module = GetModuleHandleW(nullptr);
        const auto base = reinterpret_cast<uintptr_t>(module);
        const auto size = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base +
            reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew)->OptionalHeader.SizeOfImage;
        const auto restore = [&] { return RestoreInputHooks(module, size); };
        auto user = GetModuleHandleW(L"user32.dll");
        for (auto name : {"GetRawInputData", "GetKeyboardState"})
        {
            auto method = reinterpret_cast<void*>(GetProcAddress(user, name));
            std::array<BYTE, 16> entry{};
            Check(method && nametag::Read(reinterpret_cast<uintptr_t>(method), entry.data(), entry.size()),
                "read the system input entry");
            if (entry[0] == 0xff && entry[1] == 0x25)
            {
                auto expected = InputHook::ExpectedForwarder(method, user);
                Check(GraphicsHook::VerifiedForwarder(method, user, entry, expected) &&
                    !GraphicsHook::VerifiedForwarder(method, user, entry, nullptr) &&
                    !GraphicsHook::VerifiedForwarder(method, user, entry, GetProcAddress(user, name)) &&
                    !GraphicsHook::VerifiedForwarder(method, module, entry, expected),
                    "accept only the expected forwarding target in the owning system image");
            }
        }
        Check(MH_Initialize() == MH_OK, "initialize local mouse reading fixtures");
        auto& v0 = g_mouseReadingV0;
        auto& v2 = g_mouseReadingV2;
        const auto installV0 = [&]
        {
            return v0.Install(reinterpret_cast<void*>(&FixtureMouseV0),
                reinterpret_cast<void*>(&FilteredGameInputGetMouseState), g_originalGameInputGetMouseState);
        };
        Check(installV0() && !v2.Install(reinterpret_cast<void*>(&FixtureMouseV0),
            reinterpret_cast<void*>(&FilteredGameInputV2GetMouseState), g_originalGameInputV2GetMouseState) &&
            !v2.runtime && !v2.entry.target && !g_originalGameInputV2GetMouseState && restore(),
            "a rejected second installation leaves the first independently restorable");
        Check(installV0() && v2.Install(reinterpret_cast<void*>(&FixtureMouseV2),
            reinterpret_cast<void*>(&FilteredGameInputV2GetMouseState), g_originalGameInputV2GetMouseState),
            "install both real MinHook trampolines on local synthetic readings");
        DelayedMouseReading first, second;
        const bool open = g_menuOpen.exchange(true);
        GameInputMouseState state{};
        GameInputMouseStateV2Compat newer{};
        auto primary = std::async(std::launch::async, [&] { return FilteredGameInputGetMouseState(&first, &state); });
        auto secondary = std::async(std::launch::async, [&] { return FilteredGameInputV2GetMouseState(&second, &newer); });
        HANDLE entered[]{first.entered, second.entered};
        Check(WaitForMultipleObjects(2, entered, TRUE, 3000) == WAIT_OBJECT_0 && g_inputCallbacks == 2,
            "both real callbacks are blocked in metadata lookup");
        g_menuOpen.store(false);
        v0.entry.installed[1] ^= 1;
        Check(!restore() && v0.entry.enabled && !v2.entry.enabled,
            "refuse changed entry ownership and independently disable the other version");
        v0.entry.installed[1] ^= 1;
        Check(!restore() && !v0.entry.enabled && !v2.entry.enabled &&
            g_originalGameInputGetMouseState && g_originalGameInputV2GetMouseState,
            "disabled hooks retain both originals while metadata lookups are pending");
        SetEvent(first.resume);
        Check(primary.get() && state.wheelY == 480 && state.positionX == 217 && first.guardedRelease &&
            first.references == 1 && g_inputCallbacks == 1 && !restore(),
            "a completed V0 preserves state and the pending V2 keeps restoration blocked");
        SetEvent(second.resume);
        Check(secondary.get() && newer.wheelY == -240 && newer.positionX == -901 &&
            second.guardedRelease && second.references == 1 && !g_inputCallbacks,
            "V2 finishes its COM release before leaving the callback guard");
        v2.entry.before[1] ^= 1;
        Check(!restore() && v0.entry.target && v2.entry.target, "verify restored bytes before freeing either hook");
        v2.entry.before[1] ^= 1;
        {
            SuspendedTestThread parked;
            parked.ParkAt(reinterpret_cast<uintptr_t>(v2.entry.trampoline));
            Check(!restore() && v0.entry.target && v2.entry.target,
                "a parked thread in the trampoline allocation prevents removal after the callbacks drain");
        }
        // Simulate a removal failure after the first hook was removed.
        // Leave the actual disabled record untouched for the retry.
        const auto disabled = v2.entry;
        v2.entry.target = v0.entry.target;
        v2.entry.before = v0.entry.before;
        Check(!restore() && !v0.entry.target && !g_originalGameInputGetMouseState &&
            v2.runtime && g_originalGameInputV2GetMouseState, "retain the remaining original on failed removal");
        v2.entry = disabled;
        Check(restore() && restore() && !v0.runtime && !v2.runtime && !v2.entry.target &&
            !g_originalGameInputV2GetMouseState && MH_Uninitialize() == MH_OK,
            "retry removes exactly the remaining disabled hook and releases runtime ownership");
        for (int launch = 0; launch < 3; ++launch)
        {
            Check(MH_Initialize() == MH_OK && g_keysV2.Install(reinterpret_cast<void*>(&FixtureKeysV2),
                reinterpret_cast<void*>(&FilteredGameInputV2GetKeyState), g_originalGameInputV2GetKeyState),
                "a fresh keyboard hook can start in the same process");
            {
                InputCallback pending;
                Check(!restore() && !g_keysV2.entry.enabled && g_originalGameInputV2GetKeyState && g_keysV2.runtime,
                    "an outstanding input call keeps disabled keyboard code and runtime alive");
            }
            Check(restore() && !g_keysV2.entry.target && !g_originalGameInputV2GetKeyState && !g_keysV2.runtime &&
                MH_Uninitialize() == MH_OK, "detach drains keyboard code before reinitialization");
        }
        Check(MH_Initialize() == MH_OK && g_keysV2.Install(reinterpret_cast<void*>(&FixtureKeysV2),
            reinterpret_cast<void*>(&FilteredGameInputV2GetKeyState), g_originalGameInputV2GetKeyState),
            "start an independent keyboard hook alongside an import fallback");
        const auto original = reinterpret_cast<GetRawInputDataFunction>(GetProcAddress(user, "GetRawInputData"));
        g_originalGetRawInputData = original;
        alignas(4096) static uintptr_t slots[4096 / sizeof(uintptr_t)]{1, 2};
        DWORD protection = 0;
        Check(VirtualProtect(slots, sizeof(slots), PAGE_READONLY, &protection),
            "prepare a shared read-only import page");
        const auto replaceSecond = [&](uintptr_t value)
        {
            DWORD prior = 0;
            Check(VirtualProtect(slots, sizeof(slots), PAGE_READWRITE, &prior) && prior == PAGE_READONLY,
                "each retry restores the original protection of the shared page");
            slots[1] = value;
            Check(VirtualProtect(slots, sizeof(slots), PAGE_READONLY, &prior), "restore the test page");
        };
        Check(!ReplaceImportAddress(slots, 2, &first) && ReplaceImportAddress(slots, 1, &first) &&
            ReplaceImportAddress(slots + 1, 2, &second), "record independent imports on one page");
        replaceSecond(3);
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            MEMORY_BASIC_INFORMATION memory{};
            Check(!restore() && slots[0] == 1 && slots[1] == 3 && g_inputImportPatchCount == 1 &&
                g_inputImportPatches[0].slot == slots + 1 && g_inputImportPatches[0].owner &&
                !g_keysV2.entry.enabled && g_keysV2.runtime && original && g_originalGetRawInputData == original &&
                VirtualQuery(slots, &memory, sizeof(memory)) && memory.Protect == PAGE_READONLY,
                "a blocked import retains only its own record while other input paths are restored");
            if (!attempt) Check(ReplaceImportAddress(slots, 1, &first),
                "also test the blocked slot before an independent one");
        }
        Check(ReplaceImportAddress(slots, 1, &first), "reinstall the independent slot on the read-only page");
        DWORD prior = 0;
        Check(VirtualProtect(slots, sizeof(slots), PAGE_READWRITE, &prior) && prior == PAGE_READONLY,
            "a different owner changes the shared page to writable");
        slots[1] = 4;
        MEMORY_BASIC_INFORMATION memory{};
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            Check(!restore() && VirtualQuery(slots, &memory, sizeof(memory)) && memory.Protect == PAGE_READWRITE &&
                slots[0] == 1 && slots[1] == 4 && g_inputImportPatchCount == 1 &&
                g_inputImportPatches[0].slot == slots + 1 && !g_inputImportPatches[0].pendingProtection,
                "restore the independent slot without changing a newer pointer or page protection");
        }
        slots[1] = reinterpret_cast<uintptr_t>(&second);
        Check(restore() && slots[0] == 1 && slots[1] == 2 && g_inputImportPatchCount == 0 && !g_originalGetRawInputData &&
            !g_keysV2.entry.target && !g_keysV2.runtime && MH_Uninitialize() == MH_OK &&
            VirtualQuery(slots, &memory, sizeof(memory)) && memory.Protect == PAGE_READWRITE,
            "recovered ownership permits retry without reverting the other owner's protection");

        Check(ReplaceImportAddress(slots, 1, &first), "record a slot for a pending protection retry");
        // Simulate a successful pointer restore followed by a failed return
        // to read-only protection. A later unreadable page must remain intact.
        slots[0] = 1;
        g_inputImportPatches[0].pendingProtection = PAGE_READONLY;
        Check(VirtualProtect(slots, sizeof(slots), PAGE_NOACCESS, &prior) && !RestoreInputImports() &&
            g_inputImportPatchCount == 1 && g_inputImportPatches[0].pendingProtection == PAGE_READONLY &&
            VirtualQuery(slots, &memory, sizeof(memory)) && memory.Protect == PAGE_NOACCESS,
            "keep protection cleanup pending while access is uncertain");
        Check(VirtualProtect(slots, sizeof(slots), PAGE_READWRITE, &prior) && RestoreInputImports() &&
            !g_inputImportPatchCount && slots[0] == 1, "retry finishes the toolkit's own protection restore");

        // Simulate losing the install comparison and then losing access to
        // the page. Even a matching pointer belongs to the other writer.
        HMODULE owner = nullptr;
        Check(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(slots), &owner) &&
            VirtualProtect(slots, sizeof(slots), PAGE_READWRITE, &prior) && prior == PAGE_READONLY,
            "prepare a protection-only install retry");
        slots[0] = reinterpret_cast<uintptr_t>(&first);
        DWORD ignored = 0;
        Check(VirtualProtect(slots, sizeof(slots), PAGE_NOACCESS, &ignored) &&
            !RecordInputImport({ slots, 1, &first, prior, owner, false }) && g_inputImportPatchCount == 1 &&
            !g_inputImportPatches[0].installed && g_inputImportPatches[0].pendingProtection == PAGE_READONLY &&
            !RestoreInputImports(), "a lost install comparison retains outstanding protection cleanup");
        Check(VirtualProtect(slots, sizeof(slots), PAGE_READWRITE, &prior) && prior == PAGE_NOACCESS &&
            RestoreInputImports() && !g_inputImportPatchCount && slots[0] == reinterpret_cast<uintptr_t>(&first),
            "a protection-only retry leaves the other writer's pointer intact");
        Check(VirtualProtect(slots, sizeof(slots), protection, &prior) && prior == PAGE_READONLY,
            "the last restored import leaves its page read-only");
        g_menuOpen.store(open);
    }

    struct SyntheticFpsHook
    {
        unsigned char* target = nullptr;
        bool initialized = false;
        HMODULE previousModule = g_module;

        SyntheticFpsHook()
        {
            try
            {
                Check(g_minecraftGameUpdateTarget == nullptr, "synthetic FPS hook starts without an installed hook");
                target = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096,
                    MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
                Check(target != nullptr, "allocate synthetic FPS entry");
                std::memcpy(target, fpsprofile::kMinecraftGameUpdateEntry.data(),
                    fpsprofile::kMinecraftGameUpdateEntry.size());
                DWORD previousProtection = 0;
                Check(VirtualProtect(target, 4096, PAGE_EXECUTE_READ, &previousProtection) != FALSE,
                    "protect synthetic FPS entry");
                FlushInstructionCache(GetCurrentProcess(), target, 4096);
                Check(MH_Initialize() == MH_OK, "initialize local MinHook test runtime");
                initialized = true;
                Check(MH_CreateHook(target, reinterpret_cast<void*>(&CountMinecraftGameUpdate),
                    reinterpret_cast<void**>(&g_originalMinecraftGameUpdate)) == MH_OK,
                    "create real MinHook trampoline and relay for synthetic FPS entry");
                Check(MH_EnableHook(target) == MH_OK, "enable synthetic FPS hook");
                g_module = GetModuleHandleW(nullptr);
                g_minecraftGameUpdateTarget = target;
                g_minecraftGameUpdateReplacementVerified = nametag::Read(reinterpret_cast<uintptr_t>(target),
                    g_minecraftGameUpdateReplacement.data(), g_minecraftGameUpdateReplacement.size());
                Check(g_minecraftGameUpdateReplacementVerified, "record installed synthetic FPS patch");
            }
            catch (...)
            {
                Cleanup();
                throw;
            }
        }

        ~SyntheticFpsHook() { Cleanup(); }

        void Cleanup()
        {
            if (initialized) MH_Uninitialize();
            if (target != nullptr) VirtualFree(target, 0, MEM_RELEASE);
            g_module = previousModule;
            g_minecraftGameUpdateTarget = nullptr;
            g_originalMinecraftGameUpdate = nullptr;
            g_minecraftGameUpdateReplacementVerified = false;
            g_minecraftGameUpdateDisabled = false;
        }

        uintptr_t Relay() const
        {
            Check(target[0] == 0xE9, "synthetic FPS hook uses a relative jump to the x64 relay");
            int32_t relative = 0;
            std::memcpy(&relative, target + 1, sizeof(relative));
            return static_cast<uintptr_t>(reinterpret_cast<intptr_t>(target + 5) + relative);
        }
    };

    void TestFpsHookSafety()
    {
        const bool supportedBuild = g_supportedBuild;
        const uintptr_t moduleBase = g_gameModuleBase;
        g_supportedBuild = false;
        Check(!InstallMinecraftGameUpdateHook(), "unsupported build cannot supply FPS measurements");
        g_supportedBuild = true;
        g_gameModuleBase = 0;
        Check(!InstallMinecraftGameUpdateHook(), "rejected FPS profile cannot supply FPS measurements");
        Check(g_minecraftGameUpdateTarget == nullptr && g_originalMinecraftGameUpdate == nullptr,
            "failed FPS installation leaves no frame source");
        g_supportedBuild = supportedBuild;
        g_gameModuleBase = moduleBase;

        SyntheticFpsHook hook;
        SuspendedTestThread relayThread;
        SuspendedTestThread trampolineThread;
        const uintptr_t target = reinterpret_cast<uintptr_t>(hook.target);
        const uintptr_t trampoline = reinterpret_cast<uintptr_t>(g_originalMinecraftGameUpdate);
        relayThread.ParkAt(hook.Relay());
        trampolineThread.ParkAt(trampoline + 1); // Second profiled push instruction.
        Check(MH_DisableHook(hook.target) == MH_OK, "disable one installed MinHook hook");
        Check(relayThread.InstructionPointer() == target &&
            trampolineThread.InstructionPointer() == target + 1,
            "single-hook disable relocates both relay and trampoline instruction pointers to original code");
        Check(nametag::Matches(target, fpsprofile::kMinecraftGameUpdateEntry.data(),
            fpsprofile::kMinecraftGameUpdateEntry.size()), "disable restores the complete original FPS entry");
        g_minecraftGameUpdateDisabled = true;

        // Simulate an instruction pointer that disable-time relocation could not
        // move. A zero callback count must not authorize freeing this allocation.
        trampolineThread.ParkAt(trampoline);
        Check(!RestoreMinecraftGameUpdateHook() && g_minecraftGameUpdateTarget == hook.target,
            "FPS detach retains the hook while a thread is in the trampoline allocation");
        trampolineThread.ParkAt(target);
        InterlockedExchange(&g_fpsHookCallbacks, 1);
        Check(!RestoreMinecraftGameUpdateHook(), "FPS detach waits for active callbacks");
        InterlockedExchange(&g_fpsHookCallbacks, 0);
        Check(RestoreMinecraftGameUpdateHook() && g_minecraftGameUpdateTarget == nullptr &&
            g_originalMinecraftGameUpdate == nullptr,
            "FPS detach releases the drained hook and clears its frame source");
    }

    void TestZoomTransitionInterpolation()
    {
        const auto originalDuration = g_zoomConfig.transitionDurationMs;
        FovZoomState zoom;
        zoom.displayedValue = 70.0f;
        g_zoomConfig.transitionDurationMs = 75;
        StartZoomTransition(zoom, 25.0f, 0);
        Check(zoom.transitionDurationMs == 75 && InterpolateZoomFov(zoom, 0) == 70.0f &&
            InterpolateZoomFov(zoom, 75) == 25.0f, "regular Zoom takes the configured time");

        for (const double timeFraction : {.25, .5, .75})
        {
            const double start = 70;
            const double target = 25;
            const double sample = InterpolateZoomFov(zoom, timeFraction * 75.0);
            const double eased = zoom::motion::KeyCurve(timeFraction).progress;
            Check(std::abs((LogFovProjection(float(sample)) - LogFovProjection(float(start))) /
                (LogFovProjection(float(target)) - LogFovProjection(float(start))) - eased) < 0.000001,
                "magnification starts changing immediately and eases into the target");
        }

        const float quarter = InterpolateZoomFov(zoom, 18.75);
        g_zoomConfig.transitionDurationMs = 125;
        StartZoomTransition(zoom, 25.0f, 0);
        Check(zoom.transitionDurationMs == 125 && InterpolateZoomFov(zoom, 31.25) == quarter,
            "Zoom follows the same path at the longer configured duration");

        zoom.displayedValue = 25.0f;
        StartZoomTransition(zoom, 25.0f, 0);
        Check(zoom.transitionDurationMs == 0 && InterpolateZoomFov(zoom, 0) == 25.0f,
            "identical FOV endpoints complete immediately");
        Check(ScheduleZoomWheelTransition(zoom, 1, 0) && zoom.transitionDurationMs == 125,
            "a matching preset still allows a wheel transition at the configured duration");
        for (float fov : {kZoomMinimumFov, 13.f, 25.f, 69.5f, 100.f, kZoomMaximumFov})
            for (const bool release : {false, true})
            {
                zoom.displayedValue = release ? fov : 70.f;
                const float end = release ? 70.f : fov;
                StartZoomTransition(zoom, end, 0, release ? ZoomTransition::Restore : ZoomTransition::Preset);
                const auto distance = [&](float angle) { return zoom.projectedKey ? LogFovProjection(angle) : double(angle); };
                double last = distance(zoom.transitionStartValue);
                double speed = 0;
                for (int step = 1; step <= 20; ++step)
                {
                    const double sample = distance(InterpolateZoomFov(zoom, step * zoom.transitionDurationMs / 20));
                    const double delta = (sample - last) / (distance(zoom.transitionTargetValue) - distance(zoom.transitionStartValue));
                    Check(delta > 0 && (step == 1 || delta < speed),
                        "press and release slow down from the first step");
                    speed = delta;
                    last = sample;
                }
                Check(InterpolateZoomFov(zoom, zoom.transitionDurationMs) == end, "exact endpoint after ease-out");
            }
        g_zoomConfig.transitionDurationMs = originalDuration;
    }

    void TestMenuFrameSubmissions()
    {
        using namespace clientmenu::menupresent;
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> warp;
        ComPtr<ID3D12Device> device;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
            FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) ||
            FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
        {
            std::puts("Client Menu queue test skipped (D3D12 WARP unavailable).");
            return;
        }
        D3D12_COMMAND_QUEUE_DESC desc{};
        Queue first, second;
        Check(SUCCEEDED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&first))) &&
            SUCCEEDED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&second))), "create test queues");
        DXGI_SWAP_CHAIN_DESC1 surface{};
        surface.Width = 640;
        surface.Height = 360;
        surface.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        surface.SampleDesc.Count = 1;
        surface.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        surface.BufferCount = 2;
        surface.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        ComPtr<IDXGISwapChain1> chain;
        ComPtr<IDXGISwapChain3> chain3;
        if (SUCCEEDED(factory->CreateSwapChainForComposition(first.Get(), &surface, nullptr, &chain)) &&
            SUCCEEDED(chain.As(&chain3)))
        {
            DxgiPainter testPainter;
            auto banner = std::make_shared<NoticePixels>();
            banner->animation.Update(true, false, double(GetTickCount64()) - 500);
            Check(SUCCEEDED(testPainter.Draw(chain3.Get(), first.Get(), {}, banner)),
                "render a rounded notification over the scene without opening Client Menu");
            auto menu = std::make_shared<MenuPixels>();
            menu->width = 320;
            menu->height = 180;
            menu->blur = 3;
            menu->bgra.resize(menu->width * menu->height * 4);
            menuOpacity.store(.5f);
            const auto render = presentedMenu.Begin();
            menuOpacity.store(1);
            Check(SUCCEEDED(testPainter.Draw(chain3.Get(), first.Get(), menu, banner, nullptr, render.opacity)) &&
                render.opacity == .5f, "the submitted frame retains its opening scale through composition");
            menuOpacity.store(1);
            Check(SUCCEEDED(testPainter.Draw(chain3.Get(), first.Get(), menu, banner, nullptr, .47f, 0, false)),
                "startup notice and held partial blur share the verified game buffer without menu artwork");
            menu->blur = 0;
            Check(SUCCEEDED(testPainter.Draw(chain3.Get(), first.Get(), menu, banner)),
                "render a locally blurred notice with zero menu blur");
            Check(SUCCEEDED(testPainter.Draw(chain3.Get(), first.Get(), menu, {})),
                "menu continues after a notification leaves");
            testPainter.Reset();
            std::puts("Client Menu D3D12 WARP composition tests passed.");
        }
        else std::puts("Client Menu composition skipped (composition swap chain unavailable).");

        RecordSubmission(first.Get());
        bool isolated = false;
        std::thread worker([&] {
            const bool startedEmpty = !TakeSubmission();
            RecordSubmission(second.Get());
            RecordSubmission(second.Get());
            isolated = startedEmpty && TakeSubmission().Get() == second.Get();
        });
        worker.join();
        Check(isolated && TakeSubmission().Get() == first.Get() && !TakeSubmission(),
            "interleaved workers each consume their own frame once");
        RecordSubmission(first.Get());
        RecordSubmission(second.Get());
        Check(!TakeSubmission(), "two direct queues on one worker refuse that frame");
        RecordSubmission(second.Get());
        Check(TakeSubmission().Get() == second.Get(), "a subsequent unambiguous frame recovers");
        RecordSubmission(first.Get());
        for (size_t i = 0; i < pendingQueues.size(); ++i)
            std::thread([&] { RecordSubmission(second.Get()); }).join();
        Check(!TakeSubmission(), "an evicted worker cannot consume its replacement's queue");
        RecordSubmission(first.Get());
        Check(TakeSubmission().Get() == first.Get(), "abandoned frames cannot permanently block Client Menu");
        pendingQueues = {};
        std::puts("Client Menu interleaved D3D12 submission tests passed.");
    }

    void TestMenuWheel()
    {
        g_menuNavigation.Show(Page::Zoom);
        g_menuSize = {500, 260};
        SetMenuScroll(0);
        const Layout layout(g_menuSize.cx, g_menuSize.cy, g_menuNavigation, g_menuScroll);
        const auto row = layout.items[1].rect;
        UseFixtureMouse({MenuMouseEvent::Wheel, 0, 0, -WHEEL_DELTA});
        Check(g_menuScroll == 0, "wheel outside the list is ignored");
        const POINT cursor{static_cast<LONG>(row.X + row.Width / 2), static_cast<LONG>(row.Y + row.Height / 2)};
        g_menuOpen.store(true);
        menupresent::drawing.store(true);
        for (const bool pointer : {false, true})
        {
            for (const UINT type : {WM_MOUSEWHEEL, WM_POINTERWHEEL, WM_MOUSEHWHEEL, WM_POINTERHWHEEL})
            {
                MSG message{};
                message.hwnd = GetDesktopWindow();
                message.message = type;
                message.lParam = MAKELPARAM(cursor.x, cursor.y);
                message.wParam = MAKEWPARAM(0, -WHEEL_DELTA / 2);
                FilterMenuWheelMessage(message, pointer, FixtureInput());
                Check(message.message == WM_NULL, "menu consumes every wheel representation");
            }
            Check(g_menuMouseCount == 1, "paired mouse and pointer messages yield one vertical event");
            const auto event = g_menuMouseEvents[0];
            Check(event.x == cursor.x && event.y == cursor.y && event.delta == -WHEEL_DELTA / 2,
                "wheel event retains its own location and signed partial delta");
            g_menuMouseCount = 0;
        }
        g_menuOpen.store(false);
        menupresent::drawing.store(false);
        UseFixtureMouse({MenuMouseEvent::Wheel, cursor.x, cursor.y, -WHEEL_DELTA / 2});
        const auto startedAt = g_menuScrollPaintedAt;
        Check(g_menuScroll == 0 && g_menuScrollTarget == 39, "partial notch targets a fractional row");
        Check(AdvanceMenuScroll(startedAt + 12) && g_menuScroll > 0 && g_menuScroll < 39,
            "scroll starts gradually");
        const auto initial = g_menuScroll;
        Check(AdvanceMenuScroll(startedAt + 24) && g_menuScroll - initial > initial, "scroll accelerates");
        UseFixtureMouse({MenuMouseEvent::Wheel, cursor.x, cursor.y, -WHEEL_DELTA / 2});
        Check(g_menuScrollTarget == 78 && g_menuScrollVelocity > 0, "new input keeps the current velocity");
        Check(AdvanceMenuScroll(startedAt + 180) && g_menuScroll > 75 && g_menuScroll < 78,
            "scroll decelerates near the intended stop");
        Check(AdvanceMenuScroll(startedAt + 400) && g_menuScroll == 78, "scroll settles between rows");
        SetMenuScroll(1.5f * WHEEL_DELTA);
        const Layout moving(g_menuSize.cx, g_menuSize.cy, g_menuNavigation, g_menuScroll);
        const auto clipped = moving.items[1].rect;
        Check(moving.items[1].control == MenuFirstFov && clipped.Y < moving.viewport.Y &&
            clipped.GetBottom() > moving.viewport.Y, "the numeric row is partially visible");
        const auto valueBox = RowParts(clipped, MenuFirstFov).value;
        const int rowX = static_cast<int>(valueBox.X + valueBox.Width / 2);
        const int rowY = static_cast<int>(std::ceil(moving.viewport.Y));
        UseFixtureMouse({MenuMouseEvent::Wheel, rowX, rowY, -4 * WHEEL_DELTA});
        Check(g_menuScrollTarget > g_menuScroll, "a pending animation would move the row out of view");
        UseFixtureMouse({MenuMouseEvent::Left, rowX, rowY});
        const Layout editing(g_menuSize.cx, g_menuSize.cy, g_menuNavigation, g_menuScroll);
        Check(g_menuEditing && g_menuNavigation.Selected() == MenuFirstFov &&
            editing.items[1].control == MenuFirstFov && editing.viewport.Contains(editing.items[1].rect),
            "clicking a partial row fully reveals its numeric editor");
        UseFixtureMouse({MenuMouseEvent::Wheel, rowX, rowY, -WHEEL_DELTA});
        Check(g_menuScroll == g_menuScrollTarget && !AdvanceMenuScroll(g_menuScrollPaintedAt + 400),
            "the editor cancels the old animation and stays visible while handling keys");
        g_menuEditing = false;
        g_menuNavigation.Show(Page::Home);
        SetMenuScroll(0);
    }

    struct DiagnosticWriterScope
    {
        HANDLE releaseOnShutdown = nullptr;

        DiagnosticWriterScope() { Check(g_diagnosticWriter.Start(), "diagnostic writer starts"); }
        DiagnosticWriterScope(diagnostics::Writer::Sink sink, void* context, HANDLE release)
            : releaseOnShutdown(release)
        {
            Check(g_diagnosticWriter.Start(sink, context), "test diagnostic writer starts");
        }

        void Stop()
        {
            if (releaseOnShutdown != nullptr) SetEvent(releaseOnShutdown);
            g_diagnosticWriter.BeginShutdown();
            const ULONGLONG deadline = GetTickCount64() + 5000;
            while (!g_diagnosticWriter.FinishShutdown())
            {
                Check(GetTickCount64() < deadline, "diagnostic writer finishes shutdown");
                Sleep(1);
            }
        }

        ~DiagnosticWriterScope()
        {
            if (releaseOnShutdown != nullptr) SetEvent(releaseOnShutdown);
            g_diagnosticWriter.BeginShutdown();
            while (!g_diagnosticWriter.FinishShutdown()) Sleep(1);
        }
    };

    void TestAutoReqLogging()
    {
        TemporaryToolkitConfig log;
        DiagnosticWriterScope writer;
        const auto originalPath = std::exchange(g_autoReqLogPath, log.Path());
        const auto originalBuild = std::exchange(g_autoReqExactBuild, true);
        const auto originalCount = g_autoReqLines.exchange(0);
        const auto originalLogging = g_autoReqLogging.exchange(false);
        kAutoReqTrace.Note("stage=test decision=hidden");
        SetAutoReqLogging({false, 2, true, true});
        SetAutoReqLogging({});
        kAutoReqTrace.Note("stage=test decision=hidden");
        Check(g_autoReqLines.load() == 1, "disabled trace submits nothing");
        g_autoReqLines.store(511);
        SetAutoReqLogging({false, 2, true});
        kAutoReqTrace.Note("stage=test decision=hidden");
        writer.Stop();
        std::ifstream input(log.Path());
        const std::string text((std::istreambuf_iterator<char>(input)), {});
        Check(text.find("record=1 stage=startup decision=invalid-delay") != std::string::npos &&
            text.find("record=512 stage=startup decision=disabled") != std::string::npos &&
            text.find("hidden") == std::string::npos, "dedicated asynchronous trace honors opt-in and cap");
        g_autoReqLogging.store(originalLogging);
        g_autoReqLines.store(originalCount);
        g_autoReqExactBuild = originalBuild;
        g_autoReqLogPath = originalPath;
    }

    void TestDeferredZoomDiagnostics()
    {
        TemporaryToolkitConfig log;
        DiagnosticWriterScope writer;
        const std::wstring originalPath = g_statusLogPath;
        g_statusLogPath = log.Path();
        g_zoomLogEventCount = 0;
        g_verboseDiagnostics = false;
        LogZoomStatus("normal-startup");
        Check(g_zoomLogEventCount == 0, "routine diagnostics are disabled by default");
        g_verboseDiagnostics = true;
        LogZoomStatus("deferred-test");
        WIN32_FILE_ATTRIBUTE_DATA attributes{};
        Check(GetFileAttributesExW(log.path, GetFileExInfoStandard, &attributes) &&
            attributes.nFileSizeHigh == 0 && attributes.nFileSizeLow == 0,
            "input diagnostic does not open or write a file");
        AcquireSRWLockExclusive(&g_zoomLogLock);
        LogZoomStatus("contended-test");
        ReleaseSRWLockExclusive(&g_zoomLogLock);
        Check(g_zoomLogEventCount == 1, "contended diagnostics return without blocking input");
        for (int i = 0; i < 100; ++i) LogZoomStatus("overflow-test");
        Check(g_zoomLogEventCount == g_zoomLogEvents.size(), "diagnostic backlog is bounded");
        FlushZoomStatusLogs();
        writer.Stop();
        Check(g_zoomLogEventCount == 0 &&
            GetFileAttributesExW(log.path, GetFileExInfoStandard, &attributes) && attributes.nFileSizeLow > 0,
            "file writer drains queued diagnostics before completing shutdown");
        g_statusLogPath = originalPath;
        g_verboseDiagnostics = false;
    }

    struct BlockedDiagnosticSink
    {
        HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::vector<diagnostics::Record> records;
        DWORD threadId = 0;

        BlockedDiagnosticSink()
        {
            Check(entered != nullptr && release != nullptr, "blocked diagnostic sink events");
        }

        ~BlockedDiagnosticSink()
        {
            CloseHandle(entered);
            CloseHandle(release);
        }

        static void Write(const diagnostics::Record& record, void* context)
        {
            auto& self = *static_cast<BlockedDiagnosticSink*>(context);
            self.threadId = GetCurrentThreadId();
            self.records.push_back(record);
            if (self.records.size() == 1)
            {
                SetEvent(self.entered);
                WaitForSingleObject(self.release, INFINITE);
            }
        }
    };

    void TestBlockedDiagnosticWriter()
    {
        BlockedDiagnosticSink sink;
        DiagnosticWriterScope writer(BlockedDiagnosticSink::Write, &sink, sink.release);
        wchar_t path[] = L"snapshot.log";
        char line[] = "original snapshot\r\n";
        Check(g_diagnosticWriter.Submit(path, "block\r\n", 7) &&
            WaitForSingleObject(sink.entered, 5000) == WAIT_OBJECT_0, "writer enters simulated slow I/O");
        Check(g_diagnosticWriter.Submit(path, line, std::strlen(line)),
            "producer returns while file writer is blocked");
        path[0] = L'X';
        line[0] = 'X';
        for (size_t i = 1; i < diagnostics::Writer::kCapacity; ++i)
            Check(g_diagnosticWriter.Submit(L"snapshot.log", "queued\r\n", 8), "fill bounded writer queue");
        Check(!g_diagnosticWriter.Submit(L"snapshot.log", "overflow\r\n", 10),
            "slow I/O cannot create an unbounded backlog or block the producer");
        g_diagnosticWriter.BeginShutdown();
        Check(!g_diagnosticWriter.FinishShutdown(), "blocked writer prevents module unload");
        Check(!g_diagnosticWriter.Submit(L"snapshot.log", "late\r\n", 6), "shutdown rejects new records");
        writer.Stop();
        Check(sink.threadId != GetCurrentThreadId() && sink.records.size() == diagnostics::Writer::kCapacity + 1,
            "all accepted records drain on the dedicated thread before shutdown completes");
        Check(std::wcscmp(sink.records[1].path.data(), L"snapshot.log") == 0 &&
            std::strcmp(sink.records[1].line.data(), "original snapshot\r\n") == 0,
            "writer owns immutable path and text snapshots");
    }

    void TestPendingRestoreDiagnostics()
    {
        BlockedDiagnosticSink sink;
        DiagnosticWriterScope writer(BlockedDiagnosticSink::Write, &sink, sink.release);
        Check(g_diagnosticWriter.Submit(L"block.log", "block\r\n", 7) &&
            WaitForSingleObject(sink.entered, 5000) == WAIT_OBJECT_0, "hold diagnostic writer");
        const std::wstring originalPath = g_statusLogPath;
        const FovScanResult originalResult = g_fovScan.result;
        g_statusLogPath = L"pending-restore.log";
        g_fovScan.result = FovScanResult::ReadFailure;
        g_zoomLogEventCount = 0;
        g_zoom.transitionActive = true;
        g_zoomRestorePending = false;
        LogZoomStatus("pending-restore-test", true);
        UpdateZoomDiagnostics();
        Check(g_zoomLogEventCount == 1, "advancing transition still defers diagnostic formatting");
        g_zoomRestorePending = true;
        UpdateZoomDiagnostics();
        Check(g_zoomLogEventCount == 0, "blocked restoration submits diagnostics despite transitionActive");
        // Mutate the owner state while its accepted snapshot awaits the sink.
        g_statusLogPath = L"changed.log";
        g_fovScan.result = FovScanResult::Unique;
        writer.Stop();
        Check(sink.records.size() == 2 &&
            std::wcscmp(sink.records[1].path.data(), L"pending-restore.log") == 0 &&
            std::strstr(sink.records[1].line.data(), "event=pending-restore-test result=7 ") != nullptr,
            "pending restoration diagnostics retain the captured worker state");
        g_statusLogPath = originalPath;
        g_fovScan.result = originalResult;
        g_zoom.transitionActive = false;
        g_zoomRestorePending = false;
    }

    struct MessageThread
    {
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE thread = nullptr;
        HWND window = nullptr;
        DWORD id = 0;

        static DWORD WINAPI Run(void* context)
        {
            auto& self = *static_cast<MessageThread*>(context);
            self.window = CreateWindowExW(0, L"STATIC", L"Input hook test", 0,
                0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
            SetEvent(self.ready);
            MSG message{};
            while (GetMessageW(&message, nullptr, 0, 0) > 0)
                DispatchMessageW(&message);
            if (self.window != nullptr) DestroyWindow(self.window);
            return 0;
        }

        MessageThread()
        {
            Check(ready != nullptr, "message thread event");
            thread = CreateThread(nullptr, 0, Run, this, 0, &id);
            Check(thread != nullptr && WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0 && window != nullptr,
                "synthetic window and message thread start");
        }

        ~MessageThread()
        {
            PostThreadMessageW(id, WM_QUIT, 0, 0);
            WaitForSingleObject(thread, 5000);
            CloseHandle(thread);
            CloseHandle(ready);
        }
    };

    void TestMessageHookOwnership()
    {
        MessageThread first, replacement;
        Check(InstallGameInputMessageHooks(first.window) == 1 && g_gameInputHooks.size() == 1 &&
            g_gameInputHooks.front().threadId == first.id,
            "message filtering hooks only the owning game window thread");
        const HHOOK hook = g_gameInputHooks.front().handle;
        Check(InstallGameInputMessageHooks(first.window) == 0 && g_gameInputHooks.front().handle == hook,
            "repeated maintenance keeps the existing hook");
        Check(InstallGameInputMessageHooks(nullptr) == 0 && g_gameInputHooks.front().handle == hook,
            "missing window does not install hooks on unrelated threads");
        Check(InstallGameInputMessageHooks(replacement.window) == 1 && g_gameInputHooks.size() == 1 &&
            g_gameInputHooks.front().threadId == replacement.id,
            "window owner replacement retires the old hook");
        UnhookWindowsHookEx(g_gameInputHooks.front().handle);
        g_gameInputHooks.clear();
    }

    void TestWorkerWaitMessages()
    {
        // A queued message must interrupt both normal and fallback waits;
        // otherwise the low-level keyboard hook waits for the timer.
        MSG message{};
        PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
        HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr,
            CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_MODIFY_STATE | SYNCHRONIZE);
        Check(timer != nullptr, "high-resolution worker timer");
        for (HANDLE waitTimer : {timer, static_cast<HANDLE>(nullptr)})
        {
            Check(PostThreadMessageW(GetCurrentThreadId(), WM_APP, 0, 0) != FALSE, "queue worker message");
            const double started = ZoomTimeMs();
            WaitForWorkerInput(waitTimer, 2000);
            Check(ZoomTimeMs() - started < 1000.0 &&
                PeekMessageW(&message, nullptr, WM_APP, WM_APP, PM_REMOVE),
                "worker wait wakes for input before its deadline");
        }
        CancelWaitableTimer(timer);
        CloseHandle(timer);
    }

    struct Fixture
    {
        unsigned char* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x9000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        fov::Target target;
        void Pointer(size_t offset, uintptr_t value) { std::memcpy(memory + offset, &value, 8); }
        void String(size_t offset, const char* value)
        {
            const size_t length = std::strlen(value);
            if (length < 16)
            {
                std::memcpy(memory + offset, value, length + 1);
                Pointer(offset + 24, 15);
            }
            else
            {
                const size_t externalOffset = 0x5000 + offset;
                std::memcpy(memory + externalOffset, value, length + 1);
                Pointer(offset, reinterpret_cast<uintptr_t>(memory + externalOffset));
                Pointer(offset + 24, 31);
            }
            Pointer(offset + 16, length);
        }

        Fixture()
        {
            Check(memory != nullptr, "fixture allocation");
            const uintptr_t start = reinterpret_cast<uintptr_t>(memory);
            target = {start, start + 1040, start + 512};
            Pointer(0, g_gameModuleBase + fov::kOptionsVtableRva);
            Pointer(fov::kFovOptionOffset, start + 1024);
            Pointer(1024, g_gameModuleBase + fov::kValueVtableRva);
            Pointer(1032, target.owner);
            String(512 + fov::kKeyOffset, "gfx_field_of_view");
            String(512 + fov::kDisplayNameOffset, "fieldOfView");
            String(512 + fov::kCaptionOffset, "options.fov");
            const float values[] = {30, 110, 70, 60, .001f};
            std::memcpy(memory + 1040, values, sizeof(values));
        }
        ~Fixture() { VirtualFree(memory, 0, MEM_RELEASE); }
        Fixture(const Fixture&) = delete;
        Fixture& operator=(const Fixture&) = delete;
        float Value() const { float value; std::memcpy(&value, memory + 1048, 4); return value; }
        void Value(float value) { std::memcpy(memory + 1048, &value, 4); }
    };

    void TestReadinessLossWhileZooming()
    {
        Fixture fixture;
        g_workerActive = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        MenuStartup startup{10000};
        Check(g_workerActive && ClaimWorker() == 1 &&
            startup.Poll(0, true, true, false, [] { return S_OK; }) && startup.confirmed &&
            startup.Poll(100, true, true, false, [] { return E_ACCESSDENIED; }) && !startup.confirmed,
            "losing an active compositor starts its retry period");

        const auto previousConfig = g_zoomConfig;
        g_zoomConfig = {};
        g_zoomConfig.transitionDurationMs = 200;
        g_zoomConfig.zoomOutDurationMs = 300;
        Check(CompareExchangeFloat(fixture.target.pattern, 30, kZoomMinimumFov), "own the test minimum");
        g_zoom = {fixture.target, 70, true};
        g_zoom.displayedValue = 70;
        g_zoomRestorePending = false;
        InterlockedExchange(&g_zoomKeyDown, 1);
        StartZoomPreset(25, 0);
        AdvanceZoomTransition(80);
        g_pendingZoomPress.Observe(reinterpret_cast<HWND>(1), true, true, 80);
        QueueZoomWheel(WHEEL_DELTA + 60);
        Check(g_zoom.transitionActive && fixture.Value() < 70 && g_captureZoomWheel.load() &&
            g_pendingZoomWheel.steps == 1 && g_zoomWheelRemainder == 60,
            "Zoom is moving with a held key, a queued notch and partial wheel travel");
        Check(!startup.Poll(10100, true, true, false, [] { return E_ACCESSDENIED; }) &&
            g_workerState == WorkerClosing && g_zoom.restoring && g_zoom.transition == ZoomTransition::ForcedRestore &&
            !g_captureZoomWheel.load() && !g_pendingZoomPress.window && !g_pendingZoomWheel.steps && !g_zoomWheelRemainder,
            "a compositor timeout immediately retires Zoom input and starts forced restoration");

        const double start = g_zoom.transitionStartedAt;
        auto next = g_zoomConfig;
        next.firstPersonFov = next.thirdPersonFov = 10;
        for (int elapsed = 25; elapsed <= 300; elapsed += 25)
        {
            QueueZoomWheel(WHEEL_DELTA + 60);
            g_pendingSettings = LiveSettings{next, {}, 0, g_settingsRevision.load()};
            ApplyPendingSettings();
            Check(!g_pendingZoomWheel.steps && !g_zoomWheelRemainder && !g_pendingSettings &&
                g_zoomConfig.firstPersonFov != 10 && g_zoom.transitionStartedAt == start &&
                g_zoom.transitionTargetValue == 70, "late wheel and settings updates cannot retarget shutdown");
            AdvanceZoomTransition(start + elapsed);
        }
        float values[5]{};
        Check(IsZoomKeyDown() && !g_zoom.transitionActive && RestoreGameplayFeatures() &&
            !g_zoom.active && !g_zoomRestorePending && ReadFovPattern(fixture.target.pattern, values) &&
            values[0] == 30 && values[1] == 110 && values[2] == 70 &&
            fullbright::stopping && alwaysday::stopping && nametag::stopping,
            "the owned FOV and bounds settle and feature teardown completes before key release");
        InterlockedExchange(&g_zoomKeyDown, 0);
        g_zoomConfig = previousConfig;
        g_zoom = {};
        CloseHandle(std::exchange(g_workerActive, nullptr));
        InterlockedExchange(&g_workerState, WorkerIdle);
    }

    void TestWindowLossWithPendingZoom()
    {
        Fixture fixture;
        const auto game = CreateWindowExW(0, L"STATIC", nullptr, WS_POPUP, 0, 0, 50, 50, nullptr, nullptr, nullptr, nullptr);
        Check(game != nullptr, "create a temporary game window");
        GameWindowLifetime lifetime{game};
        Check(CompareExchangeFloat(fixture.target.pattern, 30, kZoomMinimumFov), "own the test minimum");
        g_zoom = {fixture.target, 70, true};
        g_zoom.displayedValue = 70;
        g_zoomRestorePending = false;
        StartZoomPreset(25, 0);
        DWORD previous = 0;
        Check(VirtualProtect(fixture.memory, 4096, PAGE_NOACCESS, &previous), "simulate a failed checked write");
        AdvanceZoomTransition(500);
        DestroyWindow(game);
        Check(!lifetime.Ended(nullptr, 1) && lifetime.Ended(nullptr, 751) && g_zoom.active &&
            g_zoomRestorePending && !g_zoom.transitionActive && !g_captureZoomWheel.load(),
            "a failed write retires interpolation and permits shutdown after window destruction");
        Check(!RestoreGameplayFeatures() && g_zoomRestorePending &&
            fullbright::stopping && alwaysday::stopping && nametag::stopping,
            "an unreadable FOV blocks unload but not independent feature teardown");
        Check(VirtualProtect(fixture.memory, 4096, previous, &previous), "recover the FOV fixture");
        float values[5]{};
        Check(RestoreGameplayFeatures() && !g_zoom.active && !g_zoomRestorePending &&
            ReadFovPattern(fixture.target.pattern, values) && values[0] == 30 && values[2] == 70,
            "shutdown restores the owned minimum and FOV without another foreground frame");
        g_zoom = {};
        ClearZoomWheelInput();
    }

    void TestZoomMouseSensitivityInterpolation()
    {
        FovZoomState zoom;
        ZoomConfig wide;
        for (const auto& [fov, scale] : {std::pair{.5f, .05f}, {1.f, .05f}, {15.5f, .225f}, {30.f, .4f},
            {65.f, .4f}, {100.f, .4f}})
        {
            zoom.displayedValue = fov;
            const auto turn = ScaleZoomTurn({8, -4}, ZoomCameraScale(zoom, wide));
            Check(turn.yaw == 8 * scale && turn.pitch == -4 * scale, "both axes follow the signed sensitivity curve");
        }
        wide.sensitivityAtFov30 = -50;
        zoom.displayedValue = 30;
        Check(ZoomCameraScale(zoom, wide) == 0, "the minimum midpoint stops rotation at exactly 30 FOV");
        wide.sensitivityAtFov30 = -20;
        zoom.displayedValue = 65;
        Check(ZoomCameraScale(zoom, wide) == .3f, "the customized midpoint holds at higher FOVs");

        const auto previous = std::exchange(g_zoomConfig, ZoomConfig{});
        Fixture fixture;
        g_zoom = {};
        g_zoom.target = fixture.target;
        Check(CompareExchangeFloat(fixture.target.pattern, 30, kZoomMinimumFov), "lower sensitivity fixture minimum");
        g_zoom.active = true;
        g_zoom.originalValue = g_zoom.displayedValue = 70;
        g_zoomRestorePending = false;
        g_cameraTurnScale.store(1);
        const auto sample = [&](double now) {
            AdvanceZoomTransition(now);
            const float scale = g_zoom.active ? ZoomCameraScale(g_zoom, g_zoomConfig) : 1.f;
            g_cameraTurnScale.store(scale);
            return scale;
        };
        StartZoomPreset(25, 0);
        const float atPreset = .4f - .35f * 5 / 29;
        Check(sample(0) == 1 && sample(1) < 1 &&
            std::abs(sample(100) - (1 + (atPreset - 1) *
                zoom::motion::KeyCurve(.5).progress)) < 1e-6 &&
            std::abs(sample(200) - atPreset) < 1e-6,
            "sensitivity follows the same projection progress from native to preset");

        const auto start = [&](float native, float preset, bool ease) {
            g_zoomConfig.easeOut = ease;
            g_zoomConfig.easeOutStrength = 7;
            g_zoom.originalValue = g_zoom.displayedValue = native;
            fixture.Value(native);
            g_cameraTurnScale.store(1);
            StartZoomPreset(preset, 0);
        };
        const auto checkMotion = [&](int begin, int end, bool widening) {
            auto last = ScaleZoomTurn({8, -4}, g_cameraTurnScale.load());
            float lastFov = fixture.Value();
            for (int ms = begin; ms <= end; ++ms)
            {
                const auto turn = ScaleZoomTurn({8, -4}, sample(ms));
                Check(widening ? fixture.Value() >= lastFov && turn.yaw >= last.yaw && turn.pitch <= last.pitch :
                    fixture.Value() <= lastFov && turn.yaw <= last.yaw && turn.pitch >= last.pitch,
                    "both axes track the displayed angle through direction changes");
                if (fixture.Value() == lastFov)
                    Check(turn.yaw == last.yaw && turn.pitch == last.pitch, "an unchanged angle retains both axes");
                last = turn;
                lastFov = fixture.Value();
            }
        };
        for (const bool ease : {false, true})
        {
            for (const SHORT notches : {SHORT{1}, SHORT{8}})
            {
                start(70, 25, ease);
                checkMotion(0, 40, false);
                QueueZoomWheel(-150);
                Check(TakeZoomWheelInput().steps == -1 && g_zoomWheelRemainder == -30,
                    "outward input can retarget key entry after leaving native FOV");
                QueueZoomWheel(notches * WHEEL_DELTA);
                auto inward = TakeZoomWheelInput();
                inward.receivedAt = 40;
                Check(inward.Schedule(g_zoom) && g_zoom.transitionTargetValue < 25 &&
                    (g_zoom.transitionTargetValue == 5) == (notches == 8),
                    "entry accepts both intermediate and saturated destinations");
                PublishWheelLimit(g_zoom);
                checkMotion(40, 60, false);
                const auto shown = fixture.Value();
                const auto scale = g_cameraTurnScale.load();
                Check(shown > 25, "reversal occurs before crossing the preset");
                QueueZoomWheel(-60);
                Check(!TakeZoomWheelInput().steps && g_zoomWheelRemainder == -60,
                    "an unfinished counter-notch survives a drain during entry");
                QueueZoomWheel(-60);
                const int drain = notches == 1 ? 239 : 60;
                AdvanceZoomTransition(drain);
                Check(fixture.Value() == shown, "a queued reversal prevents a delayed write past the preset");
                auto outward = TakeZoomWheelInput();
                outward.receivedAt = 60;
                Check(outward.Schedule(g_zoom) && g_zoom.transitionTargetValue > shown &&
                    g_zoom.transitionStartValue == shown && ZoomCameraScale(g_zoom, g_zoomConfig) == scale,
                    "the counter-notch cancels depth without jumping angle or sensitivity");
                PublishWheelLimit(g_zoom);
                checkMotion(drain, 360, true);
                Check(fixture.Value() > shown && !g_zoom.transitionActive && g_cameraTurnScale.load() > scale,
                    "the interrupted entry finishes wider on the Out deadline");
            }

            start(70, 25, ease);
            const int notch = ease ? 115 : 180;
            const int reverse = notch + (ease ? 65 : 90);
            checkMotion(0, notch, false);
            Check(fixture.Value() > 25 && ScheduleZoomWheelTransition(g_zoom, 1, notch),
                "an inward notch interrupts key entry above the preset");
            checkMotion(notch, reverse, false);
            const float crossed = fixture.Value();
            Check(crossed < 25 && g_cameraTurnScale.load() == ConfiguredTurnScale(crossed, g_zoomConfig) &&
                ScheduleZoomWheelTransition(g_zoom, -1, reverse),
                "crossing the preset consumes the native sensitivity blend before a reversal");
            checkMotion(reverse, reverse + 300, true);
            Check(fixture.Value() > 25 && g_cameraTurnScale.load() > atPreset,
                "the first outward notch crosses preset sensitivity without a jump");

            Check(ScheduleZoomWheelTransition(g_zoom, 100, 600), "start a deep re-press scenario");
            checkMotion(600, 800, false);
            BeginZoomRestoreTransition(800);
            checkMotion(800, 830, true);
            Check(fixture.Value() < 25, "re-press starts below the preset");
            StartZoomPreset(25, 830);
            checkMotion(830, 890, true);
            Check(ScheduleZoomWheelTransition(g_zoom, 1, 890), "reverse while re-pressing at depth");
            checkMotion(890, 920, false);
            Check(ScheduleZoomWheelTransition(g_zoom, -1, 920), "reverse a second time during the same burst");
            checkMotion(920, 1220, true);

            for (const float native : {30.f, 70.f, 110.f})
            {
                start(native, kZoomMaximumFov, ease);
                Check(sample(0) == 1 && ScheduleZoomWheelTransition(g_zoom, 1, 0),
                    "a capped native preset starts at native sensitivity");
                checkMotion(0, 20, false);
                Check(g_cameraTurnScale.load() < 1 && ScheduleZoomWheelTransition(g_zoom, -1, 20),
                    "the last native notch reverses without a delayed scale");
                checkMotion(20, 320, true);
                Check(g_cameraTurnScale.load() == 1, "the native ceiling reaches full scale before restoration");
            }
        }
        start(70, 25, true);
        sample(200);
        // Reverse a multi-notch burst before it settles. A time-only turn
        // blend can still be decreasing while the displayed FOV is widening.
        for (const auto preset : {25.f, 45.f, 70.f})
        for (const int strength : {0, 1, 5, 7, 10})
        {
            g_zoomConfig.easeOut = strength != 0;
            g_zoomConfig.easeOutStrength = strength ? float(strength) : 7.f;
            StartZoomPreset(preset, 0);
            const auto initial = sample(200);
            Check(ScheduleZoomWheelTransition(g_zoom, 100, 200) && sample(200) == initial,
                "wheel starts continuously from a normal or native preset");
            if (preset == 45)
                Check(sample(205) == .4f, "wheel holds the 30 FOV anchor at wider zoom levels");
            if (preset == 70)
            {
                const auto leaving = sample(201);
                Check(leaving < 1 && leaving > .4f && ScheduleZoomWheelTransition(g_zoom, -1, 201) &&
                    sample(201) == leaving && sample(202) > leaving && sample(501) == 1,
                    "reversing near a capped preset smoothly returns to the native scale");
                Check(ScheduleZoomWheelTransition(g_zoom, 100, 501), "repeat inward burst from native");
            }
            const double reversal = preset == 70 ? 601 : 300;
            const auto scale = sample(reversal);
            const auto shown = fixture.Value();
            Check(scale < initial && ScheduleZoomWheelTransition(g_zoom, -1, reversal) &&
                sample(reversal) == scale && fixture.Value() == shown, "reversal keeps angle and scale continuous");
            auto last = ScaleZoomTurn({8, -4}, scale);
            for (int ms = 1; ms <= 300; ++ms)
            {
                const auto turn = ScaleZoomTurn({8, -4}, sample(reversal + ms));
                Check(turn.yaw >= last.yaw && turn.pitch <= last.pitch,
                    "outward wheel reversal never reduces either default sensitivity axis");
                last = turn;
            }
            Check(last.yaw > 8 * scale && fixture.Value() > shown && !g_zoom.transitionActive,
                "both axes finish wider on the Out deadline");
        }
        g_zoomConfig = {};
        StartZoomPreset(70, 0);
        sample(200);
        StartZoomPreset(25, 200);
        const auto interrupted = sample(225);
        Check(ScheduleZoomWheelTransition(g_zoom, 100, 225) && sample(225) == interrupted,
            "a wheel notch during entry starts at the last applied scale");
        float lastScale = interrupted;
        for (int ms = 1; ms <= 200; ++ms)
        {
            const auto scale = sample(225 + ms);
            Check(scale <= lastScale && scale >= ConfiguredTurnScale(5, g_zoomConfig),
                "interrupted entry rejoins the configured wheel mapping continuously");
            lastScale = scale;
        }
        StartZoomPreset(25, 0);
        sample(200);
        Check(ScheduleZoomWheelTransition(g_zoom, 1, 200), "wheel sensitivity starts");
        const auto halfway = sample(300);
        Check(halfway < atPreset && ScheduleZoomWheelTransition(g_zoom, 1, 300) && sample(300) == halfway,
            "continued wheel travel retains the published turn scale");
        const auto deeper = sample(400);
        Check(deeper < halfway && ScheduleZoomWheelTransition(g_zoom, -1, 400) && sample(400) == deeper,
            "wheel reversal starts at the last applied turn scale");
        const auto returning = sample(550);
        Check(returning > deeper, "outward scroll increases the turn scale during motion");
        BeginZoomRestoreTransition(550);
        const auto duration = g_zoom.transitionDurationMs;
        Check(sample(550) == returning && sample(550 + duration / 2) > returning && g_cameraTurnScale.load() < 1,
            "release starts without a jump and moves toward native sensitivity");
        const auto restart = g_cameraTurnScale.load();
        StartZoomPreset(25, 550 + duration / 2);
        Check(sample(550 + duration / 2) == restart, "re-press preserves the scale during restoration");
        sample(800 + duration / 2);
        BeginZoomRestoreTransition(1000);
        Check(sample(1200) == 1 && !g_zoom.active, "the last restored FOV uses native turn sensitivity");
        g_zoom = {};
        ClearZoomWheelInput();
        g_zoomConfig = previous;
    }

    void TestZoomWheelTransitionRetargeting()
    {
        Fixture fixture;
        const ULONGLONG originalDuration = g_zoomConfig.transitionDurationMs;
        fixture.Value(50.0f);
        g_zoom = {};
        g_zoom.target = fixture.target;
        g_zoom.originalValue = 70.0f;
        g_zoom.active = true;
        g_zoom.originalMinimumValue = kZoomMinimumFov;
        g_zoom.displayedValue = 50.0f;
        g_zoomConfig.transitionDurationMs = 100;
        g_zoomRestorePending = false;
        StartZoomTransition(g_zoom, 45.0f, 1000.0);

        Check(ScheduleZoomWheelTransition(g_zoom, 1, 1025.0),
            "wheel step schedules a new transition");
        Check(g_zoom.displayedValue == 50.0f && fixture.Value() == 50.0f,
            "wheel step leaves the displayed FOV unchanged immediately");
        const float target = g_zoom.transitionTargetValue;
        Check(target > 39 && target < 41 && g_zoom.transitionActive &&
            g_zoom.transitionStartValue == 50.0f,
            "wheel step retargets the active transition from the displayed FOV");

        AdvanceZoomTransition(1075.0);
        Check(fixture.Value() > target && fixture.Value() < 50.0f,
            "retargeted transition advances toward its new target");

        AdvanceZoomTransition(1125.0);
        Check(fixture.Value() == target && g_zoom.displayedValue == target &&
            !g_zoom.transitionActive,
            "retargeted transition reaches and records its new target");
        g_zoom = {};
        g_zoomConfig.transitionDurationMs = originalDuration;
        g_zoomRestorePending = false;
    }

    void TestSessionLimitsAndEasing()
    {
        const auto old = std::exchange(g_zoomConfig, ZoomConfig{});
        for (float normal : {30.f, 50.f, 71.5f, 107.4f, 110.f})
        {
            FovZoomState state;
            state.originalValue = normal;
            state.displayedValue = 15;
            ClearZoomWheelInput();
            state.presetValue = (std::min)(normal, 45.f);
            const auto limit = normal;
            Check(ScheduleZoomWheelTransition(state, -100, 0) && state.transitionTargetValue == limit,
                "outward travel stops at the normal FOV");
            state.displayedValue = limit;
            state.transitionActive = false;
            PublishWheelLimit(state);
            QueueZoomWheel(-260);
            Check(!TakeZoomWheelInput().steps && !g_zoomWheelRemainder &&
                !ScheduleZoomWheelTransition(state, -1, 200) && !state.transitionActive,
                "no hidden travel or animation at each session ceiling");
            QueueZoomWheel(120);
            Check(TakeZoomWheelInput().Schedule(state) && state.transitionTargetValue < limit,
                "the first inward notch responds at the session ceiling");
        }
        ClearZoomWheelInput();
        FovZoomState wide;
        wide.originalValue = wide.displayedValue = 30;
        StartZoomTransition(wide, 90, 0);
        Check(wide.presetValue == 30 && !ScheduleZoomWheelTransition(wide, -1, 0) &&
            ScheduleZoomWheelTransition(wide, 1, 0) && wide.transitionStartValue == 30 && wide.transitionTargetValue < 30,
            "a wide preset cannot increase the native view and still permits inward travel");
        for (float preset : {7.f, 25.f, 29.f, 45.f, 70.f, 107.4f})
        {
            float fov = preset;
            int steps = 0;
            double first = 0;
            while (fov > kZoomMinimumFov)
            {
                const float next = zoom::motion::WheelTarget(fov, kZoomMinimumFov, 1);
                Check(next < fov && next >= kZoomMinimumFov && ++steps < 30, "finite, bounded wheel range");
                const double change = LogFovProjection(fov) - LogFovProjection(next);
                if (!first) first = change;
                if (preset == 25)
                    Check(std::abs(change - first) < 1e-6 && steps <= 8,
                        "eight equal projection notches cover the default range without a short last notch");
                fov = next;
            }
            Check(preset != 25 || steps == 8, "eight notches cover 25 to 5 degrees");
            Check(zoom::motion::WheelTarget(preset, kZoomMinimumFov, LONG_MAX) == kZoomMinimumFov &&
                zoom::motion::WheelTarget(kZoomMinimumFov, preset, LONG_MIN) == preset,
                "large wheel batches stop exactly at the dynamic limits");
        }
        for (auto mode : {ZoomTransition::Preset, ZoomTransition::Wheel, ZoomTransition::Restore})
        {
            double previous = 0;
            for (int strength = 1; strength <= 10; ++strength)
            {
                FovZoomState state;
                state.displayedValue = 70;
                g_zoomConfig.easeOutStrength = float(strength);
                StartZoomTransition(state, 25, 0, mode);
                const auto progress = SampleZoomCurve(state, .5).progress;
                Check(progress > previous &&
                    SampleZoomCurve(state, 0).progress == 0 &&
                    SampleZoomCurve(state, 1).progress == 1 && SampleZoomCurve(state, 1).slope >= 0,
                    "each strength progressively increases easing and retains the endpoints");
                previous = progress;
                if (mode == ZoomTransition::Wheel)
                {
                    Check(std::abs(progress - zoom::motion::KeyCurve(.5, strength).progress) < .026,
                        "the terminal taper preserves the selected strength near the midpoint");
                    for (const auto inherited : {0., .001, 1.5, 4.})
                    {
                        state.initialSlope = inherited;
                        auto last = SampleZoomCurve(state, 0);
                        Check(last.slope >= 2 && last.slope <= 4,
                            "wheel motion starts at a bounded speed");
                        for (int i = 1; i <= 1000; ++i)
                        {
                            const auto next = SampleZoomCurve(state, i / 1000.);
                            Check(next.slope >= 0 && next.progress >= last.progress &&
                                next.slope <= last.slope,
                                "wheel travel is monotonic and slows continuously even at a retarget");
                            last = next;
                        }
                        Check(last.progress == 1 && last.slope == 0 &&
                            1 - SampleZoomCurve(state, .99999).progress < 1.01e-10 &&
                            InterpolateZoomFov(state, 199.999) != 25 && InterpolateZoomFov(state, 200) == 25,
                            "all enabled wheel curves settle smoothly at the deadline");
                    }
                }
            }
            g_zoomConfig.easeOut = false;
            FovZoomState linear;
            linear.displayedValue = 70;
            StartZoomTransition(linear, 25, 0, mode);
            Check(SampleZoomCurve(linear, .5).progress == .5,
                "the switch bypasses both wheel and key easing");
            g_zoomConfig.easeOut = true;
        }
        g_zoomConfig = old;
    }

    void TestZoomWheelBursts()
    {
        const auto previous = g_zoomConfig;
        g_zoomConfig = {};
        g_zoomConfig.transitionDurationMs = 125;
        for (const LONG direction : {-1L, 1L})
        {
            FovZoomState burst;
            burst.displayedValue = direction < 0 ? kZoomMinimumFov : 90.f;
            const auto start = burst.displayedValue;
            auto batch = burst;
            Check(ScheduleZoomWheelTransition(batch, direction * 8, 0), "eight notches scheduled together");
            for (int i = 0; i < 8; ++i)
            {
                const auto shown = burst.displayedValue;
                const auto before = burst;
                Check(ScheduleZoomWheelTransition(burst, direction, i * 20.) &&
                    burst.transitionStartValue == shown, "each new step starts from the displayed value");
                if (!i)
                {
                    const auto projection = [&](double t) {
                        return (InterpolateZoomFov(burst, t * burst.transitionDurationMs) -
                            burst.transitionStartValue) / (burst.transitionTargetValue - burst.transitionStartValue);
                    };
                    Check(std::abs(projection(.25) - zoom::motion::KeyCurve(.25).progress) < .005 &&
                        std::abs(projection(.75) - zoom::motion::KeyCurve(.75).progress) < .013,
                        "both wheel directions preserve the key curve with a short terminal taper");
                }
                else
                {
                    // Measure the derivative independently on both sides of
                    // the retarget so a stale slope formula cannot pass.
                    const auto velocity = [](const FovZoomState& state, double ms) {
                        const double t = ms / state.transitionDurationMs;
                        const double dt = .000001;
                        const double speed = (SampleZoomCurve(state, t + dt).progress -
                            SampleZoomCurve(state, t).progress) / dt;
                        return speed * (state.transitionTargetValue - state.transitionStartValue) /
                            state.transitionDurationMs;
                    };
                    Check(burst.initialSlope > 0 && velocity(before, 20) * velocity(burst, 0) > 0 &&
                        std::abs(velocity(burst, 0)) <= 4 * std::abs(burst.transitionTargetValue - shown) / burst.transitionDurationMs,
                        "same-direction ticks preserve direction and bound the angular speed");
                }
                burst.displayedValue = InterpolateZoomFov(burst, 20);
                Check((shown - burst.displayedValue) * direction > 0, "rapid wheel motion advances between ticks");
            }
            Check(burst.transitionTargetValue == batch.transitionTargetValue && burst.displayedValue != start,
                "separate ticks preserve the same bounded travel as a single batch");
            const auto last = burst.displayedValue;
            Check(ScheduleZoomWheelTransition(burst, -direction, 160) && burst.initialSlope == 0 &&
                (burst.transitionTargetValue - last) * direction > 0, "the first reverse notch discards the burst");
            StartZoomTransition(burst, 70, 161, ZoomTransition::Restore);
            Check(burst.restoring && burst.transition != ZoomTransition::Wheel && burst.transitionStartValue == last &&
                InterpolateZoomFov(burst, burst.transitionDurationMs) == 70, "release cancels the burst at the visible FOV");
        }
        ClearZoomWheelInput();
        QueueZoomWheel(WHEEL_DELTA);
        const double first = g_pendingZoomWheel.receivedAt;
        QueueZoomWheel(WHEEL_DELTA);
        Check(g_pendingZoomWheel.steps == 2 && g_pendingZoomWheel.receivedAt == first,
            "a batch retains its first complete notch time");
        QueueZoomWheel(-WHEEL_DELTA);
        Check(TakeZoomWheelInput().steps == -1, "a reversal survives coalescing into one worker tick");
        g_zoomConfig = previous;
    }

    void TestZoomWheelPartialReversals()
    {
        for (const SHORT blocked : {SHORT{-1}, SHORT{1}})
        {
            const float stop = blocked > 0 ? kZoomMinimumFov : kZoomMaximumFov;
            for (const bool split : {false, true})
            for (const bool drain : {false, true})
            {
                ClearZoomWheelInput();
                FovZoomState zoom;
                zoom.displayedValue = stop;
                QueueZoomWheel(blocked * 30);
                if (split)
                {
                    QueueZoomWheel(-blocked * 90);
                    Check(!TakeZoomWheelInput().steps, "a worker drain retains unfinished movement");
                }
                QueueZoomWheel(-blocked * (split ? 30 : WHEEL_DELTA));
                const double completed = g_pendingZoomWheel.receivedAt;
                if (drain) Check(TakeZoomWheelInput().Schedule(zoom), "complete notch moves away from stop");
                QueueZoomWheel(blocked * 30);
                const auto pending = TakeZoomWheelInput();
                Check(drain ? !pending.steps : pending.steps == -blocked && pending.receivedAt == completed &&
                    pending.Schedule(zoom), "opposite partial input cannot erase or delay a complete notch");
                Check(zoom.transitionActive && (zoom.transitionTargetValue - stop) * blocked > 0 &&
                    zoom.transitionStartedAt == completed, "both stops move on the first full reverse notch");
                QueueZoomWheel(blocked * 90);
                Check(TakeZoomWheelInput().steps == blocked, "the opposite partial completes on the next packet");
            }

            ClearZoomWheelInput();
            FovZoomState zoom;
            zoom.displayedValue = 40;
            auto expected = zoom;
            ScheduleZoomWheelTransition(expected, blocked, 0);
            ScheduleZoomWheelTransition(zoom, blocked * 3, 0);
            QueueZoomWheel(-blocked * WHEEL_DELTA);
            QueueZoomWheel(blocked * WHEEL_DELTA);
            Check(TakeZoomWheelInput().Schedule(zoom) && zoom.transitionTargetValue == expected.transitionTargetValue,
                "a double reversal cancels stale travel before scheduling the last notch");
        }
        ClearZoomWheelInput();
    }

    void TestZoomWheelLimits()
    {
        Fixture fixture;
        const auto previous = g_zoomConfig;
        g_zoomConfig = {};
        g_zoom = {};
        g_zoom.target = fixture.target;
        g_zoom.active = true;
        g_zoomRestorePending = false;
        g_zoom.originalValue = g_zoom.displayedValue = 70;
        StartZoomPreset(25, 0);
        AdvanceZoomTransition(20);
        QueueZoomWheel(4 * WHEEL_DELTA);
        QueueZoomWheel(-60);
        AdvanceZoomTransition(40);
        QueueZoomWheel(-60);
        const auto cancelled = TakeZoomWheelInput();
        Check(cancelled.steps == -1 && cancelled.Schedule(g_zoom) &&
            g_zoom.transitionTargetValue > g_zoom.displayedValue && g_zoom.transitionTargetValue <= 70,
            "a reversal during entry widens from the visible angle toward the original FOV");
        AdvanceZoomTransition(g_zoom.transitionStartedAt + g_zoom.transitionDurationMs);
        Check(fixture.Value() > 25 && fixture.Value() <= 70, "outward travel continues above the preset");

        fixture.Value(70);
        g_zoom.displayedValue = 70;
        StartZoomPreset(25, 0);
        AdvanceZoomTransition(40);
        QueueZoomWheel(4 * WHEEL_DELTA);
        const auto burst = TakeZoomWheelInput();
        QueueZoomWheel(-WHEEL_DELTA);
        Check(burst.Schedule(g_zoom), "start a deeper burst with a reversal queued during validation");
        PublishWheelLimit(g_zoom);
        QueueZoomWheel(WHEEL_DELTA);
        PublishWheelLimit(g_zoom);
        Check(TakeZoomWheelInput().Schedule(g_zoom) &&
            g_zoom.transitionTargetValue == zoom::motion::WheelTarget(g_zoom.displayedValue, 5, 1),
            "a same-tick turn back starts fresh without the old burst");
        PublishWheelLimit(g_zoom);
        QueueZoomWheel(-WHEEL_DELTA);
        Check(TakeZoomWheelInput().Schedule(g_zoom) && g_zoom.transitionTargetValue > g_zoom.displayedValue,
            "a whole counter-notch cancels the fresh destination before its first write");
        g_zoom = {};
        g_zoom.target = fixture.target;
        g_zoom.active = true;
        for (const SHORT direction : {SHORT{-1}, SHORT{1}})
        {
            ClearZoomWheelInput();
            const auto stop = direction > 0 ? kZoomMinimumFov : kZoomMaximumFov;
            // The input thread can complete a reversal after the worker's drain
            // but before the worker gets to a delayed animation sample.
            for (const bool turnBack : {false, true})
            {
                fixture.Value(60);
                g_zoom.displayedValue = 60;
                Check(ScheduleZoomWheelTransition(g_zoom, direction * 100, 0), "schedule a delayed approach");
                PublishWheelLimit(g_zoom);
                Check(!TakeZoomWheelInput().steps, "drain the queue before the endpoint write");
                QueueZoomWheel(-direction * 60);
                QueueZoomWheel(-direction * 60);
                if (turnBack) QueueZoomWheel(direction * WHEEL_DELTA);
                AdvanceZoomTransition(g_zoom.transitionDurationMs);
                Check(fixture.Value() == 60 && g_zoom.displayedValue == 60,
                    "a completed reversal prevents the stale endpoint write");
                FovZoomState expected;
                expected.displayedValue = 60;
                Check(ScheduleZoomWheelTransition(expected, turnBack ? direction : -direction, 0) &&
                    TakeZoomWheelInput().Schedule(g_zoom) && g_zoom.transitionTargetValue == expected.transitionTargetValue,
                    "the last notch starts from the written FOV after a delayed drain");
                PublishWheelLimit(g_zoom);
                AdvanceZoomTransition(g_zoom.transitionStartedAt + g_zoom.transitionDurationMs);
                Check(fixture.Value() == expected.transitionTargetValue, "the fresh target reaches the option");
            }
            // The deadline owns the exact endpoint even for very short travel.
            g_zoom.displayedValue = stop + direction * .005f;
            fixture.Value(g_zoom.displayedValue);
            Check(ScheduleZoomWheelTransition(g_zoom, direction, 0), "schedule a notch close to the limit");
            PublishWheelLimit(g_zoom);
            AdvanceZoomTransition(g_zoom.transitionDurationMs * .99999);
            Check(fixture.Value() != stop && g_zoom.transitionActive, "rounding cannot finish a transition early");
            AdvanceZoomTransition(g_zoom.transitionDurationMs);
            Check(fixture.Value() == stop && g_zoom.displayedValue == stop, "the option reaches the exact bound on time");
            QueueZoomWheel(-direction * WHEEL_DELTA);
            QueueZoomWheel(direction * WHEEL_DELTA);
            Check(TakeZoomWheelInput().Schedule(g_zoom), "excess input at the rounded limit cannot erase a reverse notch");
            PublishWheelLimit(g_zoom);
            AdvanceZoomTransition(g_zoom.transitionStartedAt + g_zoom.transitionDurationMs);
            Check((fixture.Value() - stop) * direction > 0 && g_zoom.displayedValue == fixture.Value(),
                "the first reverse notch moves the option away from the rounded limit");
            ClearZoomWheelInput();
            for (const bool queuedDuringValidation : {false, true})
            {
                fixture.Value(60);
                g_zoom.displayedValue = 60;
                Check(ScheduleZoomWheelTransition(g_zoom, direction * 100, 0), "target the wheel limit");
                AdvanceZoomTransition(g_zoom.transitionDurationMs / 10);
                const float interior = fixture.Value();
                Check(interior == g_zoom.displayedValue && interior != stop && g_zoom.transitionTargetValue == stop,
                    "the option is still moving toward a saturated target");
                if (!queuedDuringValidation) PublishWheelLimit(g_zoom);
                QueueZoomWheel(-direction * WHEEL_DELTA);
                QueueZoomWheel(direction * WHEEL_DELTA);
                if (queuedDuringValidation) PublishWheelLimit(g_zoom);
                FovZoomState expected;
                expected.displayedValue = interior;
                Check(ScheduleZoomWheelTransition(expected, direction, 0) && TakeZoomWheelInput().Schedule(g_zoom) &&
                    g_zoom.transitionTargetValue == expected.transitionTargetValue && g_zoom.initialSlope == 0,
                    "the last complete reversal during approach starts a fresh notch from the written FOV");
                AdvanceZoomTransition(g_zoom.transitionStartedAt + g_zoom.transitionDurationMs);
                Check(fixture.Value() == expected.transitionTargetValue && fixture.Value() == g_zoom.displayedValue,
                    "the option follows the final notch without carrying the earlier burst");
                ClearZoomWheelInput();
            }
            fixture.Value(60);
            g_zoom.displayedValue = 60;
            Check(ScheduleZoomWheelTransition(g_zoom, direction * 100, 0), "schedule a saturated wheel burst");
            QueueZoomWheel(direction * (WHEEL_DELTA + 60));
            PublishWheelLimit(g_zoom);
            Check(!TakeZoomWheelInput().steps && !g_zoomWheelRemainder,
                "reaching the target bound clears excess whole and partial travel");
            QueueZoomWheel(-direction * 60);
            AdvanceZoomTransition(g_zoom.transitionDurationMs);
            Check(fixture.Value() == stop && g_zoom.displayedValue == stop && g_zoom.transitionTargetValue == stop,
                "synthetic Minecraft option, displayed value and target agree at the limit");
            for (int repeat = 0; repeat < 20; ++repeat) QueueZoomWheel(direction * 150);
            Check(!TakeZoomWheelInput().steps && g_zoomWheelRemainder == -direction * 60,
                "arrival and excess scrolling preserve an unfinished notch away from the limit");
            QueueZoomWheel(direction * WHEEL_DELTA);
            QueueZoomWheel(-direction * 60);
            Check(TakeZoomWheelInput().Schedule(g_zoom), "a reverse notch survives interleaved excess scroll");
            PublishWheelLimit(g_zoom);
            QueueZoomWheel(direction * 150);
            Check(!TakeZoomWheelInput().steps && !g_zoomWheelRemainder,
                "a scheduled departure keeps whole and fractional input into the actual stop inert");
            AdvanceZoomTransition(g_zoom.transitionStartedAt + 1);
            Check((fixture.Value() - stop) * direction > 0 && g_zoom.displayedValue == fixture.Value(),
                "the first millisecond of the opposite notch moves the actual option away from the limit");
            QueueZoomWheel(direction * WHEEL_DELTA);
            Check(TakeZoomWheelInput().steps == direction, "the first interior write permits a return notch");
            AdvanceZoomTransition(g_zoom.transitionStartedAt + g_zoom.transitionDurationMs);
        }
        g_zoomConfig = previous;
        g_zoom = {};
        ClearZoomWheelInput();
    }

    void TestAnimationSwitches()
    {
        const auto previous = g_zoomConfig;
        for (const bool in : {false, true})
        for (const bool out : {false, true})
        for (const int duration : {0, 125})
        {
            g_zoomConfig.zoomInEnabled = in;
            g_zoomConfig.zoomOutEnabled = out;
            g_zoomConfig.transitionDurationMs = duration;
            g_zoomConfig.zoomOutDurationMs = 2 * duration;
            for (const auto mode : {ZoomTransition::Preset, ZoomTransition::Wheel, ZoomTransition::Restore})
            for (const auto target : {15.f, 30.f, 100.f})
            {
                FovZoomState state;
                state.displayedValue = 30;
                state.presetValue = state.displayedValue;
                const bool useOut = mode == ZoomTransition::Restore || (mode == ZoomTransition::Wheel && target > 30);
                const int expected = target == 30 ? 0 : mode == ZoomTransition::Restore ? (out ? duration : 0) :
                    useOut ? (out ? duration * 2 : 0) : (in ? duration : 0);
                StartZoomTransition(state, target, 0, mode);
                Check(state.transitionDurationMs == expected && InterpolateZoomFov(state, expected) == target &&
                    state.restoring == (mode == ZoomTransition::Restore) &&
                    (expected == 0 || InterpolateZoomFov(state, 0) == 30),
                    "each direction honors its own switch and exact duration, including zero");
            }
        }
        g_zoomConfig.zoomOutEnabled = true;
        g_zoomConfig.transitionDurationMs = 200;
        g_zoomConfig.zoomOutDurationMs = 300;
        for (const auto fov : {25.f, 20.f, 15.f, 10.f, 5.f})
        {
            FovZoomState state;
            state.displayedValue = 70;
            StartZoomTransition(state, 25, 0);
            state.displayedValue = fov;
            ScheduleZoomWheelTransition(state, 2, 200);
            StartZoomTransition(state, 70, 220, ZoomTransition::Restore);
            Check(state.transitionDurationMs == 200 + (25 - fov) * 5 && InterpolateZoomFov(state, 0) == fov,
                "release uses the last visible depth between the configured endpoints");
        }
        for (const auto depth : {0., .25, .5, .75, 1.})
            Check(zoom::motion::ReleaseDuration(float(45 - 35 * depth), 45, 10, 100, 500) == 100 + 400 * depth,
                "alternate FOV and duration endpoints use the same proportional calculation");
        Check(zoom::motion::ReleaseDuration(5.1f, 107.4f, 5.1f, 100, 500) == 500 &&
            zoom::motion::ReleaseDuration(5.1f, 107.4f, 5.1f, 500, 0) == 0 &&
            zoom::motion::ReleaseDuration(15, 25, 5, 300, 400) == 350,
            "fractional endpoints are exact even for a zero Out duration");
        using zoom::motion::KeyCurve;
        Check(KeyCurve(.5, 1).progress == .75 && KeyCurve(.5, 10).progress == .9375 &&
            KeyCurve(1, 1).slope == 0 && KeyCurve(1, 10).slope == 0,
            "strength ranges from quadratic through quartic ease-out");
        g_zoomConfig.transitionDurationMs = g_zoomConfig.zoomOutDurationMs = 150;
        for (int strength = 1; strength <= 10; ++strength)
        {
            auto last = KeyCurve(0, strength);
            Check(last.slope > 1, "every enabled strength starts faster than linear");
            for (int step = 1; step <= 100; ++step)
            {
                const auto sample = KeyCurve(step / 100., strength);
                const double speed = (sample.progress - last.progress) * 100;
                Check(last.slope > speed && speed > sample.slope && sample.slope >= 0,
                    "angular speed decreases continuously from the first step through the last");
                last = sample;
            }
            for (const bool ease : {false, true})
            for (const bool release : {false, true})
            {
                g_zoomConfig.easeOut = ease;
                g_zoomConfig.easeOutStrength = float(strength);
                FovZoomState state;
                const float from = release ? 25.f : 70.f, to = release ? 70.f : 25.f;
                state.displayedValue = from;
                StartZoomTransition(state, to, 1000, release ? ZoomTransition::Restore : ZoomTransition::Preset);
                Check(state.transitionStartedAt == 1000 && state.transitionDurationMs == 150 &&
                    InterpolateZoomFov(state, 149.999) != to && InterpolateZoomFov(state, 150) == to,
                    "the key edge owns exactly 150 ms for every curve and direction");
                for (int ms = 1; ms < 150; ++ms)
                {
                    const double progress = ease ? KeyCurve(ms / 150., strength).progress : ms / 150.;
                    const float expected = zoom::motion::ProjectedFov(LogFovProjection(from), LogFovProjection(to), progress);
                    Check(InterpolateZoomFov(state, ms) == (expected == to ? std::nextafter(to, from) : expected),
                        "both key directions follow the configured magnification graph at every millisecond");
                }
            }
        }
        for (const bool ease : {false, true})
        {
            g_zoomConfig.easeOut = ease;
            FovZoomState state;
            state.displayedValue = 70;
            for (auto mode : {ZoomTransition::Preset, ZoomTransition::Wheel, ZoomTransition::Restore})
            {
                StartZoomTransition(state, mode == ZoomTransition::Restore ? 70.f : 25.f, 0, mode);
                Check(SampleZoomCurve(state, .5).progress >= .5 &&
                    SampleZoomCurve(state, .9).slope <= 1 &&
                    (ease || SampleZoomCurve(state, .5).progress == .5), "Ease out selects deceleration or linear motion");
                state.displayedValue = 25;
            }
        }
        g_zoomConfig.zoomOutDurationMs = 300;
        for (const float preset : {20.f, 50.f})
            for (const double fraction : {0., .1, .5, .9, 1.})
            {
                FovZoomState state;
                state.displayedValue = 70;
                StartZoomTransition(state, preset, 100);
                state.displayedValue = static_cast<float>(70 + (preset - 70) * fraction);
                StartZoomTransition(state, 70, 200, ZoomTransition::Restore);
                Check(std::abs(state.transitionDurationMs - (fraction ? 150 : 0)) < .001,
                    "a partial release uses the full In duration");
            }
        g_zoomConfig = previous;
    }

    void TestWideZoomPreset()
    {
        Fixture fixture;
        const auto previous = g_zoomConfig;
        const auto previousBase = nametag::imageBase;
        nametag::imageBase = g_gameModuleBase;
        fixture.Pointer(nametag::kPerspectiveOffset, fixture.target.options + 2048);
        fixture.Pointer(2048, g_gameModuleBase + nametag::kEnumVtableRva);
        fixture.Pointer(2056, fixture.target.options + 3072);
        const int firstPerson[] = {2, 0, 0, 0};
        std::memcpy(fixture.memory + 2064, firstPerson, sizeof(firstPerson));
        fixture.String(3072 + fov::kKeyOffset, "game_thirdperson");
        g_zoom = {};
        g_zoom.active = true;
        g_zoom.target = fixture.target;
        g_zoom.originalValue = g_zoom.displayedValue = fixture.Value();
        g_zoomRestorePending = false;
        g_zoomConfig.firstPersonFov = 100;
        g_zoomConfig.zoomInEnabled = g_zoomConfig.zoomOutEnabled = true;
        g_zoomConfig.transitionDurationMs = 125;
        g_zoomConfig.zoomOutDurationMs = 400;

        StartZoomTransition(g_zoom, 100, 0);
        Check(g_zoom.transitionDurationMs == 0 && g_zoom.presetValue == 70,
            "a wider preset cannot widen the original view");
        AdvanceZoomTransition(400);
        Check(fixture.Value() == 70 && !ScheduleZoomWheelTransition(g_zoom, -1, 400),
            "the capped preset blocks outward scrolling");
        auto next = g_zoomConfig;
        next.firstPersonFov = 105;
        next.zoomOutEnabled = false;
        ApplyLiveZoomConfig(next);
        Check(g_zoom.transitionTargetValue == 70 && g_zoom.transitionDurationMs == 0,
            "a wider live preset cannot exceed the original view");
        next.firstPersonFov = 50;
        ApplyLiveZoomConfig(next);
        Check(g_zoom.transitionTargetValue == 50 && g_zoom.transitionDurationMs == 125,
            "a narrower live preset uses In independently of Out");
        next.zoomOutEnabled = true;
        for (const bool ease : {false, true})
        for (const float strength : {1.f, 5.f, 10.f})
        for (const float target : {100.f, 50.f})
        {
            next.firstPersonFov = target;
            next.easeOut = ease;
            next.easeOutStrength = strength;
            const auto start = fixture.Value();
            ApplyLiveZoomConfig(next);
            const float capped = (std::min)(target, 70.f);
            const double duration = capped == start ? 0 : capped > start ? 400 : 125;
            const auto time = g_zoom.transitionStartedAt;
            Check(g_zoom.transitionDurationMs == duration && g_zoom.transitionStartValue == start &&
                g_zoom.transitionTargetValue == capped, "live retargeting retains its direction, endpoints and duration");
            for (const double t : {.25, .5, .75})
            {
                const double progress = zoom::motion::KeyCurve(t).progress;
                AdvanceZoomTransition(time + t * duration);
                Check(fixture.Value() == zoom::motion::AngularFov(start, capped, progress), "held preset edits use fixed angular ease-out");
            }
            AdvanceZoomTransition(time + duration);
            Check(!g_zoom.transitionActive && fixture.Value() == capped, "live retargeting finishes on time");
        }
        const auto previousScale = ZoomCameraScale(g_zoom, g_zoomConfig);
        g_cameraTurnScale.store(previousScale);
        next.firstPersonFov = 25;
        ApplyLiveZoomConfig(next);
        const auto editedAt = g_zoom.transitionStartedAt;
        Check(ZoomCameraScale(g_zoom, g_zoomConfig) == previousScale,
            "a live preset edit retains the published scale at the retarget");
        AdvanceZoomTransition(editedAt + 25);
        const auto during = ZoomCameraScale(g_zoom, g_zoomConfig);
        g_cameraTurnScale.store(during);
        Check(during < previousScale && ScheduleZoomWheelTransition(g_zoom, 1, editedAt + 25) &&
            ZoomCameraScale(g_zoom, g_zoomConfig) == during, "wheel input can interrupt a live preset edit continuously");
        AdvanceZoomTransition(editedAt + 150);
        Check(fixture.Value() < 25 && ZoomCameraScale(g_zoom, g_zoomConfig) ==
            ConfiguredTurnScale(fixture.Value(), g_zoomConfig), "a live edit rejoins the new profile by the preset");
        g_cameraTurnScale.store(1);

        StartZoomPreset(25, 0);
        AdvanceZoomTransition(125);
        Check(fixture.Value() == 25 && !g_zoom.transitionActive, "settle at the old upper stop");
        for (const float wider : {45.f, 55.f})
        {
            next.firstPersonFov = wider;
            ApplyLiveZoomConfig(next);
            AdvanceZoomTransition(g_zoom.transitionStartedAt);
            QueueZoomWheel(-WHEEL_DELTA);
            Check(TakeZoomWheelInput().Schedule(g_zoom) && fixture.Value() == 25 &&
                g_zoom.transitionTargetValue > 25 && g_zoom.transitionTargetValue < wider,
                "a preset change leaves the wheel free to widen from the displayed value");
        }
        fixture.Value(60);
        AdvanceZoomTransition(g_zoom.transitionStartedAt + 10);
        Check(g_zoomRestorePending && g_zoom.displayedValue == 25 && fixture.Value() == 60,
            "a failed departure keeps the old owned sample and leaves the foreign value untouched");
        g_zoomRestorePending = false;
        fixture.Value(25);
        next.minimumFov = 12;
        next.firstPersonFov = 10;
        ApplyLiveZoomConfig(next);
        Check(g_zoom.presetValue == 12 && g_zoom.minimumValue == 12, "a live minimum clamps a lower preset");
        AdvanceZoomTransition(g_zoom.transitionStartedAt + 500);
        Check(fixture.Value() == 12 && !ScheduleZoomWheelTransition(g_zoom, 1, 0) &&
            ScheduleZoomWheelTransition(g_zoom, -100, 0) && g_zoom.transitionTargetValue == 70,
            "a custom minimum and the native maximum are independent of the preset");
        next.minimumFov = 5;
        fixture.Value(70);
        g_zoom.displayedValue = 70;
        ApplyLiveZoomConfig(next);
        StartZoomPreset(25, 0);
        for (const SHORT direction : {SHORT{-1}, SHORT{1}})
        {
            const auto stop = direction > 0 ? kZoomMinimumFov : 70.f;
            fixture.Value(stop);
            g_zoom.displayedValue = stop;
            next.firstPersonFov = direction > 0 ? 20.f : 55.f;
            ApplyLiveZoomConfig(next);
            QueueZoomWheel(direction * 150);
            Check(g_zoom.transitionTargetValue == next.firstPersonFov && !TakeZoomWheelInput().steps &&
                !g_zoomWheelRemainder, "live preset edits respect the displayed stop before the first write");
            BeginZoomRestoreTransition(0);
            ClearZoomWheelInput();
            StartZoomPreset(next.firstPersonFov, 0);
            QueueZoomWheel(direction * 150);
            Check(!g_zoom.restoring && !TakeZoomWheelInput().steps && !g_zoomWheelRemainder,
                "restart during restoration keeps the displayed stop blocked");
            fixture.Value(60);
            AdvanceZoomTransition(1);
            QueueZoomWheel(direction * 150);
            Check(g_zoomRestorePending && g_zoom.displayedValue == stop && fixture.Value() == 60 &&
                !TakeZoomWheelInput().steps && !g_zoomWheelRemainder, "a failed departure write keeps the stop blocked");
            g_zoomRestorePending = false;
            fixture.Value(stop);
            StartZoomPreset(next.firstPersonFov, 0);
            AdvanceZoomTransition(1);
            QueueZoomWheel(direction * WHEEL_DELTA);
            Check(g_zoom.displayedValue != stop && TakeZoomWheelInput().steps == direction,
                "a successful departure allows a notch back to the stop");
        }
        ClearZoomWheelInput();
        g_zoom = {};
        ApplyLiveZoomConfig(previous);
        nametag::imageBase = previousBase;
    }

    void TestDeepZoomTransitionTiming()
    {
        Fixture fixture;
        const auto originalDuration = g_zoomConfig.transitionDurationMs;
        g_zoom = {};
        g_zoom.target = fixture.target;
        g_zoom.active = true;
        g_zoom.originalValue = 70.0f;
        g_zoom.originalMinimumValue = 30.0f;
        g_zoomRestorePending = false;
        Check(CompareExchangeFloat(fixture.target.pattern, 30.0f, kZoomMinimumFov),
            "model the temporary FOV minimum");

        g_zoom.displayedValue = g_zoom.presetValue = 25.0f;
        g_zoomConfig.transitionDurationMs = 75;
        Check(ScheduleZoomWheelTransition(g_zoom, 1, 1000.0) && g_zoom.transitionDurationMs == 75,
            "a shallow wheel step receives the full configured time");

        fixture.Value(6.0f);
        g_zoom.displayedValue = 6.0f;
        g_zoomConfig.transitionDurationMs = 125;
        Check(ScheduleZoomWheelTransition(g_zoom, 100, 1000.0) && g_zoom.transitionDurationMs == 125,
            "scrolling inward uses regular timing even at deep zoom");
        AdvanceZoomTransition(1001.0 + g_zoom.transitionDurationMs);
        Check(fixture.Value() == kZoomMinimumFov && !g_zoom.transitionActive,
            "deep wheel easing reaches the lower endpoint");

        for (const float fov : {5.0f, 7.0f, 13.0f, 19.0f, 25.0f, 29.0f})
        {
            FovZoomState sample;
            sample.displayedValue = fov;
            sample.presetValue = 25;
            const double expected = static_cast<double>(g_zoomConfig.zoomOutDurationMs);
            Check(ScheduleZoomWheelTransition(sample, -1, 2000) && sample.transitionDurationMs == expected,
                "outward wheel timing follows Out above and below the preset");
            StartZoomTransition(sample, 70, 2000, ZoomTransition::Restore);
            Check(sample.transitionDurationMs == 125 + (expected - 125) * (std::max)(0., (25. - fov) / 20)
                && InterpolateZoomFov(sample, 1) > fov, "release uses visible depth and moves on the first update");
        }
        FovZoomState reversing;
        reversing.displayedValue = 13;
        reversing.presetValue = 25;
        StartZoomTransition(reversing, 5, 1900, ZoomTransition::Wheel);
        Check(ScheduleZoomWheelTransition(reversing, -1, 2000) && reversing.transitionTargetValue > 13 &&
            reversing.transitionStartValue == 13 && reversing.transitionDurationMs == g_zoomConfig.zoomOutDurationMs && !reversing.restoring,
            "an outward reversal immediately moves from the displayed FOV");
        StartZoomTransition(reversing, 25, 2000, ZoomTransition::Wheel);
        Check(ScheduleZoomWheelTransition(reversing, 1, 2001) && reversing.transitionTargetValue < 13 &&
            reversing.transitionStartValue == 13 && reversing.transitionDurationMs == 125 && !reversing.restoring,
            "an inward reversal immediately moves from the displayed FOV");
        BeginZoomRestoreTransition(ZoomTimeMs());
        const double restoreStartedAt = g_zoom.transitionStartedAt;
        const double restoreDuration = g_zoom.transitionDurationMs;
        Check(g_zoom.transitionStartValue == kZoomMinimumFov && restoreDuration == g_zoomConfig.zoomOutDurationMs,
            "releasing at maximum Zoom uses the configured Out duration");
        AdvanceZoomTransition(restoreStartedAt + 1.0);
        const float firstRestoreStep = fixture.Value();
        AdvanceZoomTransition(restoreStartedAt + restoreDuration / 2.0);
        Check(g_zoom.restoring && firstRestoreStep > kZoomMinimumFov &&
            fixture.Value() > firstRestoreStep && fixture.Value() < 70.0f,
            "restoration starts moving immediately and advances smoothly");
        AdvanceZoomTransition(restoreStartedAt + restoreDuration + 1.0);
        float restoredValues[5]{};
        Check(ReadFovPattern(fixture.target.pattern, restoredValues) && restoredValues[0] == 30.0f &&
            restoredValues[1] == fov::kNativeMaximumFov && restoredValues[2] == 70.0f && !g_zoom.active,
            "restoration returns the original FOV and both slider bounds");
        for (const float native : {108.f, 109.f, 110.f})
        {
            fixture.Value(native);
            fov::Target current;
            Check(ReadVerifiedTarget(fixture.target.options, current, restoredValues) &&
                fov::SameTarget(current, fixture.target) && restoredValues[2] == native &&
                CompareExchangeFloat(fixture.target.pattern, 30.f, kZoomMinimumFov),
                "discover and retain a native FOV wider than Zoom");
            g_zoom = {};
            g_zoom.active = true;
            g_zoom.target = fixture.target;
            g_zoom.originalValue = g_zoom.displayedValue = native;
            StartZoomPreset(25, 0);
            QueueZoomWheel(-WHEEL_DELTA);
            Check(!TakeZoomWheelInput().steps && !ScheduleZoomWheelTransition(g_zoom, -1, 0) &&
                ScheduleZoomWheelTransition(g_zoom, 1, 0) && g_zoom.transitionTargetValue <= kZoomMaximumFov,
                "a native view above the ceiling accepts only inward wheel motion");
            AdvanceZoomTransition(501);
            Check(fixture.Value() < native && RestoreZoom() == FovRestoreResult::Restored &&
                ReadFovPattern(fixture.target.pattern, restoredValues) && restoredValues[0] == 30 &&
                restoredValues[1] == fov::kNativeMaximumFov && restoredValues[2] == native,
                "high native FOV and unmodified maximum survive restoration");
        }
        FovZoomState wide;
        wide.displayedValue = 100;
        Check(ScheduleZoomWheelTransition(wide, -100, 0) && wide.transitionTargetValue == kZoomMaximumFov,
            "outward wheel movement reaches the responsive upper endpoint");
        for (const float endpoint : {kZoomMinimumFov, kZoomMaximumFov})
        {
            FovZoomState sample;
            sample.displayedValue = endpoint;
            const LONG blocked = endpoint == kZoomMinimumFov ? 1 : -1;
            Check(!ScheduleZoomWheelTransition(sample, blocked * 100, 0) && !sample.transitionActive,
                "wheel input into a reached limit does not schedule an animation");
            Check(ScheduleZoomWheelTransition(sample, -blocked, 1) &&
                std::abs(sample.transitionTargetValue - endpoint) < 11.f,
                "one notch away from either limit immediately schedules a bounded step");
        }
        g_zoomConfig.transitionDurationMs = originalDuration;
    }

    void TestZoomReleasePaths()
    {
        Fixture fixture;
        const auto previous = g_zoomConfig;
        const auto previousResult = std::exchange(g_fovScan.result, FovScanResult::Unique);
        const auto previousTarget = std::exchange(g_fovScan.foundTarget, fixture.target);
        g_zoomConfig.zoomInEnabled = g_zoomConfig.zoomOutEnabled = true;
        g_zoomConfig.transitionDurationMs = 200;
        g_zoomConfig.zoomOutDurationMs = 300;
        const auto begin = [&](float native, float preset)
        {
            fixture.Value(native);
            Check(CompareExchangeFloat(fixture.target.pattern, 30, kZoomMinimumFov), "lower the native minimum");
            g_zoom = {};
            g_zoom.active = true;
            g_zoom.target = fixture.target;
            g_zoom.originalValue = g_zoom.displayedValue = native;
            g_zoomRestorePending = false;
            StartZoomPreset(preset, 0);
            Check(ReadCurrentFov() == native && g_zoom.displayedValue == native,
                "scheduling alone preserves the exact native value for the first checked write");
        };
        const auto finish = [&](float expected)
        {
            AdvanceZoomTransition(g_zoom.transitionStartedAt + g_zoom.transitionDurationMs);
            float values[5]{};
            Check(!g_zoom.active && !g_zoomRestorePending && ReadCurrentFov() == expected &&
                ReadFovPattern(fixture.target.pattern, values) && values[0] == 30 && values[1] == fov::kNativeMaximumFov,
                "completion restores the exact native option and bounds without losing foreign changes");
        };

        // The same angular distance at 25 and 70 degrees moves the
        // image by different amounts. Verify actual checked writes in
        // logarithmic magnification on both legs at 1 ms resolution.
        g_zoomConfig.easeOut = true;
        for (const int duration : {200, 500})
        {
            g_zoomConfig.transitionDurationMs = duration;
            begin(70, 25);
            for (const bool release : {false, true})
            {
                if (release) BeginZoomRestoreTransition(duration);
                Check(g_zoom.transitionDurationMs == duration, "no-wheel Zoom has one deadline per direction");
                for (int ms = 0; ms <= duration; ++ms)
                {
                    AdvanceZoomTransition((release ? duration : 0) + ms);
                    const double displayed = (LogFovProjection(fixture.Value()) - LogFovProjection(70)) /
                        (LogFovProjection(25) - LogFovProjection(70));
                    const double expected = zoom::motion::KeyCurve(double(ms) / duration, g_zoomConfig.easeOutStrength).progress;
                    Check(std::abs((release ? 1 - displayed : displayed) - expected) < 1e-6 &&
                        (ms == duration || fixture.Value() != (release ? 70.f : 25.f)),
                        "no-wheel Zoom follows one eased image scale at every sample until its deadline");
                }
            }
            Check(!g_zoom.active && fixture.Value() == 70, "paired key test restores the native option");
        }
        g_zoomConfig.transitionDurationMs = 200;

        // Exercise the real transition writes, including the final checked
        // restoration. The percentage test is independent of frame cadence.
        g_zoomConfig.easeOut = true;
        g_zoomConfig.minimumFov = 5;
        for (const float normal : {30.f, 70.f, 107.4f, 110.f})
        for (int strength = 1; strength <= 10; ++strength)
        for (const int fps : {30, 60, 120, 144, 240})
        {
            g_zoomConfig.easeOutStrength = float(strength);
            begin(normal, 25);
            const auto leg = [&](float endpoint)
            {
                const double start = g_zoom.transitionStartedAt;
                const double duration = g_zoom.transitionDurationMs;
                const float from = fixture.Value();
                const bool projected = g_zoom.projectedKey;
                const auto position = [projected](float fov) { return projected ? LogFovProjection(fov) : double(fov); };
                const double range = position(endpoint) - position(from);
                Check(duration > 0 && g_zoom.transitionTargetValue == endpoint && range,
                    "full transition has the expected target and a positive duration");
                double priorTime = 0, priorInterval = 0;
                for (int percent = 1; percent <= 100; ++percent)
                {
                    const double goal = position(from) + range * percent / 100;
                    double lo = 0, hi = duration;
                    for (int j = 0; j < 40; ++j)
                    {
                        const double mid = (lo + hi) / 2;
                        if ((position(InterpolateZoomFov(g_zoom, mid)) - goal) * range < 0) lo = mid;
                        else hi = mid;
                    }
                    Check(hi - priorTime + .0001 >= priorInterval,
                        "the next percent of configured travel never takes less time");
                    priorInterval = hi - priorTime;
                    priorTime = hi;
                }
                double priorStep = std::abs(range);
                for (int frame = 1;; ++frame)
                {
                    const double elapsed = (std::min)(duration, frame * 1000. / fps);
                    const float prior = fixture.Value();
                    AdvanceZoomTransition(start + elapsed);
                    const float value = fixture.Value();
                    const double step = std::abs(position(value) - position(prior));
                    Check(value >= 5 && value <= normal && range * (value - prior) >= 0 &&
                        step <= priorStep + .00002, "actual FOV writes decelerate in the selected space within the allowed range");
                    priorStep = step;
                    if (elapsed == duration) break;
                }
                Check(fixture.Value() == endpoint, "the exact endpoint is written on time");
            };
            leg(25);
            Check(ScheduleZoomWheelTransition(g_zoom, 100, 200), "wheel to configured minimum");
            leg(5);
            Check(ScheduleZoomWheelTransition(g_zoom, -100, 400), "wheel back to original FOV");
            leg(normal);
            Check(ScheduleZoomWheelTransition(g_zoom, 100, 700), "return to minimum before release");
            leg(5);
            BeginZoomRestoreTransition(900);
            leg(normal);
            Check(!g_zoom.active, "the release fully restores the native option");
        }
        // Compare the same checked native writes under the two measured
        // response models. A read of the option cannot tell them apart.
        g_zoomConfig.easeOutStrength = zoom::motion::kDefaultStrength;
        begin(110, kZoomMaximumFov);
        int clampedFrames = 0;
        float onFoot = 110, inFlight = 107.5f;
        for (int tick = 1; tick <= 24; ++tick)
        {
            AdvanceZoomTransition(tick * 200. / 24);
            const auto option = fixture.Value();
            const auto flight = (std::min)(option, 107.5f);
            Check(option <= onFoot && flight <= inFlight && (tick != 1 || option < onFoot),
                "110 to 107.4 starts immediately on a responsive camera");
            if (flight == 107.5f) ++clampedFrames;
            onFoot = option;
            inFlight = flight;
        }
        Check(onFoot == kZoomMaximumFov && inFlight == onFoot && clampedFrames == 14,
            "the measured flight clamp hides the first 14 of 24 samples despite changing FOV writes");
        BeginZoomRestoreTransition(200);
        for (int tick = 1; tick < 24; ++tick)
        {
            AdvanceZoomTransition(200 + tick * 200. / 24);
            const auto option = fixture.Value();
            Check(option >= onFoot && option < 110 && (std::min)(option, 107.5f) == 107.5f,
                "a responsive return keeps widening after the flight model reaches its clamp");
            onFoot = option;
        }
        finish(110);
        // Sample actual option writes at 60 Hz and just before the deadline.
        for (const int strength : {0, 1, 5, 10})
        {
            g_zoomConfig.easeOut = strength != 0;
            g_zoomConfig.easeOutStrength = strength ? float(strength) : 10.f;
            begin(70, 25);
            for (int frame = 1; frame < 12; ++frame)
            {
                const float last = fixture.Value();
                const double elapsed = frame * 1000. / 60;
                AdvanceZoomTransition(elapsed);
                Check(g_zoom.transitionActive && last > fixture.Value() && fixture.Value() > 25,
                    "every press progresses immediately and keeps moving through frame eleven");
                if (!strength)
                    Check(fixture.Value() == zoom::motion::ProjectedFov(
                        LogFovProjection(70), LogFovProjection(25), elapsed / 200),
                        "disabled easing matches v1.5.17 at 60 Hz");
            }
            AdvanceZoomTransition(200);
            Check(!g_zoom.transitionActive && fixture.Value() == 25, "all presses finish on frame twelve");
            BeginZoomRestoreTransition(200);
            for (int frame = 1; frame < 12; ++frame)
            {
                const float last = fixture.Value();
                AdvanceZoomTransition(200 + frame * 1000. / 60);
                Check(g_zoom.transitionActive && last < fixture.Value() && fixture.Value() < 70,
                    "all releases move continuously through frame eleven");
            }
            AdvanceZoomTransition(399.9);
            Check(g_zoom.transitionActive && g_zoom.transitionDurationMs == 200 && fixture.Value() != 70,
                "rounding the final FOV cannot shorten the configured release");
            finish(70);
        }

        // Exercise the real high-resolution clock as well as deterministic
        // samples. Scheduler delays can postpone a write, never advance it.
        HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr,
            CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_MODIFY_STATE | SYNCHRONIZE);
        Check(timer != nullptr, "create Zoom timing fixture timer");
        const auto measure = [&](const char* phase, double duration) {
            const double start = g_zoom.transitionStartedAt;
            while (g_zoom.transitionActive)
            {
                AdvanceZoomTransition();
                if (g_zoom.transitionActive) WaitForWorkerInput(timer, 1);
            }
            const double elapsed = ZoomTimeMs() - start;
            Check(elapsed >= duration && g_zoom.transitionDurationMs == duration, "the real clock owns completion");
            std::printf("Zoom %s %.0f ms deadline, %.3f ms elapsed.\n", phase, duration, elapsed);
        };
        begin(70, 25);
        StartZoomPreset(25, ZoomTimeMs());
        measure("press", 200);
        BeginZoomRestoreTransition(ZoomTimeMs());
        measure("preset release", 200);
        begin(70, 25);
        AdvanceZoomTransition(200);
        Check(ScheduleZoomWheelTransition(g_zoom, 100, ZoomTimeMs()), "start timed wheel motion");
        measure("wheel", 200);
        BeginZoomRestoreTransition(ZoomTimeMs());
        measure("deep release", 300);
        g_zoomConfig.transitionDurationMs = 500;
        begin(70, 69.5f);
        StartZoomPreset(69.5f, ZoomTimeMs());
        measure("short press travel", 500);
        BeginZoomRestoreTransition(ZoomTimeMs());
        measure("short release travel", 500);
        g_zoomConfig.transitionDurationMs = 200;
        CancelWaitableTimer(timer);
        CloseHandle(timer);
        Check(!g_zoom.active && fixture.Value() == 70, "timed sequence restores the original FOV");

        // Escape while held cancels Zoom before the key edge processor.
        // A genuine release, including a queued release, uses the user's curve.
        const auto sampleRestore = [&](bool escape, bool ease, float strength)
        {
            g_zoomConfig.easeOut = ease;
            g_zoomConfig.easeOutStrength = strength;
            begin(70, 25);
            AdvanceZoomTransition(200);
            const auto game = reinterpret_cast<HWND>(1);
            ZoomPress edges;
            if (escape) CancelZoom(200);
            else edges.Observe(game, false, true, 200);
            ProcessZoomKeyEdges(game, edges, escape, true, !escape, escape, ApplyZoom);
            Check(g_zoom.restoring && g_zoom.transitionStartedAt == 200 && g_zoom.transitionDurationMs == (escape ? 300 : 200),
                "forced restores keep Out while preset releases use In");
            AdvanceZoomTransition(200 + g_zoom.transitionDurationMs / 2);
            const float halfway = fixture.Value();
            finish(70);
            return halfway;
        };
        const auto cancelled = sampleRestore(true, true, 1);
        Check(cancelled == sampleRestore(true, true, 10) && cancelled == sampleRestore(true, false, 10),
            "Esc while holding Zoom ignores Ease Out settings");
        Check(sampleRestore(false, true, 10) > sampleRestore(false, true, 1) &&
            sampleRestore(false, true, 1) > sampleRestore(false, false, 1),
            "a real Zoom release uses Ease Out strength and the disabled linear curve");
        g_zoomConfig.easeOutStrength = previous.easeOutStrength;

        for (const bool ease : {false, true})
        for (const float native : {108.f, 109.f, 110.f})
        {
            g_zoomConfig.easeOut = ease;
            begin(native, kZoomMaximumFov);
            AdvanceZoomTransition(0);
            Check(g_zoom.transitionActive && ReadCurrentFov() == native,
                "entry starts at the exact original option even above the maximum preset");
            AdvanceZoomTransition(200);
            BeginZoomRestoreTransition(200);
            Check(g_zoom.transitionDurationMs == 200, "return animates through the full native range");
            finish(native);

            begin(native, 25);
            AdvanceZoomTransition(0);
            Check(ReadCurrentFov() == native, "the first entry sample starts at the native FOV");
            for (int ms = 1; ms <= 200; ++ms)
            {
                AdvanceZoomTransition(ms);
                Check(ReadCurrentFov() == g_zoom.displayedValue && ReadCurrentFov() <= native,
                    "entry HUD samples stay inside the responsive range");
            }
            Check(ReadCurrentFov() == 25, "entry reaches the selected preset");
            BeginZoomRestoreTransition(200);
            Check(g_zoom.transitionDurationMs == 200 && g_zoom.transitionTargetValue == native,
                "the full return duration spans the original FOV");
            for (int ms = 201; ms < 400; ++ms)
            {
                AdvanceZoomTransition(ms);
                Check(ReadCurrentFov() == g_zoom.displayedValue && ReadCurrentFov() <= native,
                    "animated return HUD samples stay within the native maximum");
            }
            finish(native);
            begin(native, 25);
            AdvanceZoomTransition(40);
            const double partial = 200;
            BeginZoomRestoreTransition(40);
            Check(std::abs(g_zoom.transitionDurationMs - partial) < .001,
                "an early release uses In below the ceiling");
            AdvanceZoomTransition(40 + partial / 2);
            StartZoomPreset(25, 40 + partial / 2);
            Check(g_zoom.transitionStartValue == fixture.Value(), "reactivation uses the last successful sample");
            AdvanceZoomTransition(300);
            BeginZoomRestoreTransition(300);
            finish(native);
        }
        // Repeated releases and restarts must sample elapsed time, even
        // when input arrives in rapid succession between animation ticks.
        for (const bool ease : {false, true})
        {
            g_zoomConfig.easeOut = ease;
            g_zoomConfig.zoomOutDurationMs = 200;
            for (int i = 1; i <= 50; ++i)
            {
                begin(70, 25);
                AdvanceZoomTransition(i);
                const auto shown = fixture.Value();
                BeginZoomRestoreTransition(i);
                Check(g_zoom.transitionDurationMs == 200 && g_zoom.transitionStartValue == shown &&
                    !g_captureZoomWheel, "release uses the last visible sample and exact matching duration");
                AdvanceZoomTransition(i + g_zoom.transitionDurationMs / 2);
                StartZoomPreset(25, i + 100);
                Check(g_captureZoomWheel && g_zoom.transitionStartValue == fixture.Value(),
                    "a new press uses the current sample without waiting for restoration");
                AdvanceZoomTransition(i + 110);
                BeginZoomRestoreTransition(i + 110);
                finish(70);
            }
            g_zoomConfig.zoomOutDurationMs = 300;
        }
        begin(110, 25);
        AdvanceZoomTransition(200);
        BeginZoomRestoreTransition(200);
        fixture.Value(65);
        finish(65);

        g_zoomConfig.easeOut = false;
        for (const bool complete : {false, true})
        {
            begin(70, 100);
            AdvanceZoomTransition(200);
            Check(ReadCurrentFov() == 70 && !ScheduleZoomWheelTransition(g_zoom, -1, 200) &&
                ScheduleZoomWheelTransition(g_zoom, 3, 200), "wheel inward from a capped preset");
            const double release = complete ? 400 : 300;
            AdvanceZoomTransition(release);
            const auto shown = ReadCurrentFov();
            Check(shown < 70 && g_zoom.transitionActive != complete, "wheel never widens the native view");
            BeginZoomRestoreTransition(release);
            Check(g_zoom.transitionDurationMs == 200 + 100 * ((70. - shown) / 65),
                "release uses the effective preset and displayed depth");
            if (!complete)
            {
                AdvanceZoomTransition(release + 50);
                StartZoomPreset(100, release + 50);
                AdvanceZoomTransition(release + 75);
                BeginZoomRestoreTransition(release + 75);
                Check(g_zoom.transitionDurationMs == 200 + 100 * ((70. - ReadCurrentFov()) / 65),
                    "reactivation recomputes timing at the displayed depth");
            }
            finish(70);
        }
        // Drive the same batch consumer as the worker. Substitute only the
        // verified game context and perspective with the isolated fixture.
        const auto window = reinterpret_cast<HWND>(1);
        g_zoomConfig.transitionDurationMs = 500;
        g_zoomConfig.easeOut = false;
        for (const bool simultaneous : {false, true})
        for (const bool tapped : {false, true})
        {
            begin(70, 25);
            AdvanceZoomTransition(100);
            const auto displayed = fixture.Value();
            const double pressedAt = simultaneous ? 110 : 130;
            const double releasedAt = simultaneous ? 110 : 155;
            ZoomPress edges;
            edges.Observe(window, false, true, 110);
            edges.Observe(window, true, true, pressedAt);
            if (tapped) edges.Observe(window, false, true, releasedAt);
            int activations = 0;
            const auto activate = [&](HWND game, double started, std::optional<double> held)
            {
                Check(game == window && started == pressedAt && g_zoom.restoring &&
                    g_zoom.transitionStartedAt == 110 && fixture.Value() == displayed,
                    "the previous release is processed before a restart without inventing a frame");
                ++activations;
                StartZoomPreset(25, started);
                Check(g_zoom.transitionStartValue == displayed && g_zoom.transitionStartedAt == pressedAt &&
                    g_zoom.transitionDurationMs == 500, "restart from the displayed FOV at the new press time");
                FinishReleasedZoomPress(held);
            };
            const auto expected = zoom::motion::ProjectedFov(LogFovProjection(displayed),
                LogFovProjection(25), (releasedAt - pressedAt) / 500.);
            ProcessZoomKeyEdges(window, edges, !tapped, true, true, false, activate);
            Check(activations == 1 && g_zoom.restoring == tapped && fixture.Value() == (tapped ? expected : displayed),
                "a trailing up applies only the new tap and immediately restores");
            if (!tapped)
            {
                AdvanceZoomTransition(pressedAt + 25);
                ZoomPress release;
                release.Observe(window, false, true, pressedAt + 30);
                ProcessZoomKeyEdges(window, release, false, true, true, false, activate);
            }
            Check(activations == 1 && g_zoom.restoring &&
                g_zoom.transitionStartedAt == (tapped ? releasedAt : pressedAt + 30),
                "the last release owns the return clock");
            finish(70);
        }
        g_zoomConfig = previous;
        g_fovScan.result = previousResult;
        g_fovScan.foundTarget = previousTarget;
        ClearZoomWheelInput();
    }

    void TestZoomTransitionTiming()
    {
        Fixture fixture;
        const ULONGLONG originalDuration = g_zoomConfig.transitionDurationMs;
        g_zoomConfig.transitionDurationMs = 180;
        const auto previousResult = std::exchange(g_fovScan.result, FovScanResult::Unique);
        const auto previousTarget = std::exchange(g_fovScan.foundTarget, fixture.target);
        Check(ReadCurrentFov() == 70, "the current FOV is read from the verified native option");
        fixture.Value(60);
        Check(ReadCurrentFov() == 60, "the display follows a change outside the animation");
        g_fovScan.foundTarget.owner = 0;
        Check(!ReadCurrentFov(), "a stale target never produces a current FOV");
        g_fovScan.result = previousResult;
        g_fovScan.foundTarget = previousTarget;
        fixture.Value(70);
        g_zoom = {};
        g_zoom.target = fixture.target;
        g_zoom.active = true;
        g_zoom.displayedValue = 70.0f;
        g_zoomRestorePending = false;
        StartZoomTransition(g_zoom, 15.0f, 1000.0);
        AdvanceZoomTransition(1000.5);
        const float first = fixture.Value();
        AdvanceZoomTransition(1001.0);
        Check(first < 70.0f && fixture.Value() < first,
            "sub-millisecond samples advance instead of sharing a coarse clock tick");
        AdvanceZoomTransition(1090.0);
        const double half = zoom::motion::KeyCurve(.5).progress;
        Check(fixture.Value() == zoom::motion::ProjectedFov(LogFovProjection(70), LogFovProjection(15), half),
            "delayed worker updates preserve elapsed-time easing");
        AdvanceZoomTransition(1180.0);
        Check(fixture.Value() == 15.0f && !g_zoom.transitionActive,
            "transition finishes exactly at its configured duration after skipped updates");

        fixture.Value(15.0f);
        g_zoom.displayedValue = 15.0f;
        StartZoomTransition(g_zoom, 15.0005f, 2000.0);
        AdvanceZoomTransition(2001.0 + g_zoom.transitionDurationMs);
        Check(fixture.Value() == g_zoom.displayedValue && fixture.Value() == 15.0005f,
            "small final steps still commit the exact target used by future CAS writes");

        fixture.Value(65.0f);
        g_zoom.displayedValue = 15.0005f;
        StartZoomTransition(g_zoom, 20.0f, 2000.0);
        AdvanceZoomTransition(2090.0);
        Check(fixture.Value() == 65.0f && g_zoomRestorePending,
            "transition still preserves a setting changed by another writer");
        g_zoom = {};
        g_zoomRestorePending = false;
        g_zoomConfig.transitionDurationMs = originalDuration;
    }

    void TestQuickZoomPressBeforeWorkerIteration()
    {
        Fixture fixture;
        const auto window = reinterpret_cast<HWND>(1);
        ZoomPress press;
        press.Observe(window, true, false, 990.0);
        press.Observe(window, false, true, 995.0);
        Check(press.window == nullptr, "a press outside gameplay cannot become a Zoom tap on release");
        press.Observe(window, true, true, 1000.0);
        press.Observe(window, false, false, 1010.0);
        Check(press.window == nullptr, "leaving gameplay during a press cancels the queued tap");
        press.Observe(window, true, true, 1020.0);
        press.Observe(window, false, true, 1040.0);
        Check(press.window == window && press.releasedAfterMs == 20.0,
            "an eligible down and up received before the worker preserve the tap duration");

        const auto previousDuration = g_zoomConfig.transitionDurationMs;
        g_zoomConfig.transitionDurationMs = 80;
        g_zoom = {};
        g_zoom.target = fixture.target;
        g_zoom.originalValue = 70.0f;
        g_zoom.originalMinimumValue = 30.0f;
        g_zoom.active = true;
        g_zoom.displayedValue = 70.0f;
        g_zoomRestorePending = false;
        StartZoomTransition(g_zoom, 30.0f, 2000.0);
        const float expectedTapFov = InterpolateZoomFov(g_zoom, 20.0);
        FinishReleasedZoomPress(press.releasedAfterMs);
        Check(fixture.Value() == expectedTapFov && g_zoom.restoring &&
            g_zoom.transitionStartValue == expectedTapFov,
            "the queued tap applies its portion of Zoom easing and immediately starts restoration");
        AdvanceZoomTransition(g_zoom.transitionStartedAt + g_zoom.transitionDurationMs);
        Check(fixture.Value() == 70.0f && !g_zoom.active, "the queued tap returns to the original FOV");
        g_zoomConfig.transitionDurationMs = previousDuration;

        const auto previous = std::exchange(g_zoomConfig, ZoomConfig{});
        const float previousScale = g_cameraTurnScale.load();
        for (const bool restart : {false, true})
        {
            const float published = restart ? .45f : 1.f;
            g_cameraTurnScale.store(published);
            g_zoom = {};
            g_zoom.target = fixture.target;
            g_zoom.originalValue = g_zoom.displayedValue = 70;
            g_zoom.active = true;
            Check(CompareExchangeFloat(fixture.target.pattern, 30, kZoomMinimumFov), "lower the tap fixture minimum");
            ZoomPress queued;
            if (restart)
            {
                StartZoomPreset(25, 900);
                Check(ZoomCameraScale(g_zoom, g_zoomConfig) == 1, "fresh activation ignores a previous camera sample");
                AdvanceZoomTransition(960);
                queued.Observe(window, false, true, 970);
            }
            queued.Observe(window, true, true, 1000);
            queued.Observe(window, false, true, 1040);
            const float from = fixture.Value();
            const auto checkTurn = [&] {
                const double depth = (LogFovProjection(fixture.Value()) - LogFovProjection(70)) /
                    (LogFovProjection(25) - LogFovProjection(70));
                const double expected = 1 + (ConfiguredTurnScale(25, g_zoomConfig) - 1.) * depth;
                const auto turn = ScaleZoomTurn({8, -4}, g_zoom.active ? ZoomCameraScale(g_zoom, g_zoomConfig) : 1.f);
                Check(std::abs(turn.yaw - 8 * expected) < 1e-6 && std::abs(turn.pitch + 4 * expected) < 1e-6 &&
                    g_cameraTurnScale.load() == published, "queued key edges track both axes before camera publication");
            };
            ProcessZoomKeyEdges(window, queued, false, restart, true, false,
                [&](HWND, double started, std::optional<double> held) {
                    StartZoomPreset(25, started);
                    checkTurn();
                    FinishReleasedZoomPress(held);
                });
            Check(g_zoom.restoring && g_zoom.transitionStartedAt == 1040 && fixture.Value() ==
                zoom::motion::ProjectedFov(LogFovProjection(from), LogFovProjection(25),
                    zoom::motion::KeyCurve(.2, 7).progress), "a 40 ms tap turns around on its recorded release");
            checkTurn();
            AdvanceZoomTransition(1140);
            checkTurn();
            AdvanceZoomTransition(1240);
            Check(!g_zoom.active && fixture.Value() == 70, "queued tap and restart restore native FOV");
            checkTurn();
        }
        g_cameraTurnScale.store(previousScale);
        g_zoomConfig = previous;
    }

    void CompleteScan()
    {
        Check(StartFovScan(), "scan starts");
        const ULONGLONG deadline = GetTickCount64() + 10'000;
        while (g_fovScan.result == FovScanResult::Running || g_fovScan.result == FovScanResult::Verifying)
        {
            Check(GetTickCount64() < deadline, "scan should complete promptly");
            AdvanceFovScan();
            Sleep(1);
        }
    }
}

#include "ScreenInputTests.h"

int wmain(int argc, wchar_t** argv)
{
    try
    {
        g_gameModuleBase = 0x10000000; // Synthetic profile; no game addresses are accessed.
        g_supportedBuild = true;
        std::fputs("Running settings, input and worker tests\n", stderr);
        TestToolkitConfig();
        TestMenuIniEdit();
        TestMenuHookRecovery();
        TestSneak();
        TestTabListSource();
        TestTabListAlt();
        TestTabListDenials();
        TestTabListMenu();
        TestAutoReqIni();
        TestAutoReqMenu();
        TestAutoReqUpdate();
        TestMenuEditor();
        TestMenuShortcutBeforeRefresh();
        TestMenuKeyboardInput();
        TestLiveZoomRebindWhileHeld();
        TestCameraRotationSmoothing();
        TestCameraTurnFilterLifecycle();
        TestCameraHookRollback();
        TestDuplicateZoomSensitivityAtFov1();
        TestWorkerClosing();
        TestMenuStartup();
        TestNoticePresentation();
        TestClosingGateContention();
        TestInterruptedStartup();
        g_mouseReadingV0.entry.enabled = g_mouseReadingV0.entry.verified = true;
        g_keysV0.entry.enabled = g_keysV0.entry.verified = true;
        Check(GameInputReady(true) && !GameInputReady(false),
            "legacy GameInput readiness cannot suppress the next V2 probe");
        g_mouseReadingV2.entry.enabled = g_mouseReadingV2.entry.verified = true;
        Check(!GameInputReady(false), "a mixed runtime still needs the V2 keyboard");
        g_keysV2.entry.enabled = g_keysV2.entry.verified = true;
        Check(GameInputReady(false), "a later V2 reading completes startup");
        g_keysV0 = g_keysV2 = {};
        g_mouseReadingV0 = g_mouseReadingV2 = {};
        std::fputs("Running menu presentation tests\n", stderr);
        TestMenuBlur();
        TestPresentationClock();
        TestCommittedMenuBlur();
        TestMovingNotice();
        TestPresentedMenuInput();
        TestMenuFocusRecovery();
        TestOpeningHomeMotion();
        if (argc >= 3)
            Check(g_menuPainter.Start(argv[1], argv[2], argc >= 4 ? argv[3] : L""), "load suspended menu assets");
        TestResumedEntrance();
        TestIdleMenuOverlay();
        g_menuPainter.Stop();
        TestMenuCommitFocusLoss();
        std::fputs("Running menu tab and pack tests\n", stderr);
        TestNativePackBridges();
        TestPackOwner();
        TestDeferredPackChecks();
        TestMenuTabsAndPacks();
        std::fputs("Running menu navigation and overlay tests\n", stderr);
        TestGridMotion();
        TestGridPresentationClock();
        TestMovingGridInput();
        TestIconMenu();
        TestMenuReset();
        TestKeyPromptFade();
        TestHomeScroll();
        TestSuspendedMenuScroll();
        TestPresentedMenuOpening();
        TestPresentedMenuClose();
        TestMenuSliders();
        TestScrolledPageReversal();
        TestPresentedPageReversal();
        TestQueuedHomeDestinations();
        TestQueuedMenuNavigation();
        TestQueuedSwitchNavigation();
        TestFpsCounterConfig();
        TestFpsCounterPresentation();
        TestFpsCounterOverlayLifecycle();
        TestFpsHookSafety();
        TestMouseReadingLifetime();
        TestScreenInput();
        std::fputs("Running Zoom transition and wheel tests\n", stderr);
        TestZoomTransitionInterpolation();
        TestZoomMouseSensitivityInterpolation();
        TestAutoReqLogging();
        TestDeferredZoomDiagnostics();
        TestBlockedDiagnosticWriter();
        TestPendingRestoreDiagnostics();
        TestZoomTransitionTiming();
        TestQuickZoomPressBeforeWorkerIteration();
        TestMessageHookOwnership();
        TestWorkerWaitMessages();
        TestMenuWheel();
        TestMenuFrameSubmissions();
        TestZoomWheelTransitionRetargeting();
        TestSessionLimitsAndEasing();
        TestZoomWheelBursts();
        TestZoomWheelPartialReversals();
        TestZoomWheelLimits();
        TestAnimationSwitches();
        TestWideZoomPreset();
        TestDeepZoomTransitionTiming();
        TestZoomReleasePaths();
        {
            // Exercise the game's message path without installing any desktop
            // hook or injecting input into the user's applications.
            for (const UINT type : { WM_MOUSEWHEEL, WM_POINTERWHEEL })
            {
                ClearZoomWheelInput();
                MSG message{};
                message.message = type;
                message.wParam = MAKEWPARAM(7, static_cast<WORD>(-WHEEL_DELTA));
                message.lParam = MAKELPARAM(100, 200);
                Check(!FilterZoomWheelMessage(message, false, type) && message.message == type &&
                    message.lParam == MAKELPARAM(100, 200) && !g_pendingZoomWheel.steps && !g_zoomWheelRemainder,
                    "inactive Zoom/focus loss preserves wheel input");
                Check(FilterZoomWheelMessage(message, true, type) && message.message == WM_NULL &&
                    message.wParam == 0 && message.lParam == 0 && g_pendingZoomWheel.steps == -1,
                    "mouse and pointer wheel messages forward signed delta and suppress gameplay message");

                ClearZoomWheelInput();
                message.message = type;
                message.wParam = MAKEWPARAM(7, 30);
                Check(FilterZoomWheelMessage(message, true, type) && g_zoomWheelRemainder == 30,
                    "high resolution wheel retains partial ticks");
                RAWMOUSE raw{};
                raw.usButtonFlags = RI_MOUSE_WHEEL;
                raw.usButtonData = 30;
                ConsumeRawZoomWheel(raw, type);
                Check(g_zoomWheelRemainder == 30 && (raw.usButtonFlags & RI_MOUSE_WHEEL) == 0,
                    "the inactive raw representation is suppressed without adding a tick");

                ClearZoomWheelInput();
                RAWINPUTDEVICE registeredMouse{1, 2, RIDEV_NOLEGACY, nullptr};
                const bool mouseInPointer = type == WM_POINTERWHEEL;
                const UINT rawSource = ZoomWheelMessageType(&registeredMouse, 1, mouseInPointer);
                Check(rawSource == WM_INPUT, "no-legacy registration selects Raw Input");
                raw.usButtonFlags = RI_MOUSE_WHEEL;
                raw.usButtonData = WHEEL_DELTA;
                ConsumeRawZoomWheel(raw, rawSource);
                message.message = type;
                message.wParam = MAKEWPARAM(0, WHEEL_DELTA);
                Check(FilterZoomWheelMessage(message, true, rawSource) && g_pendingZoomWheel.steps == 1,
                    "only Raw Input adds a tick in no-legacy mode");

                registeredMouse.dwFlags = 0;
                const UINT messageSource = ZoomWheelMessageType(&registeredMouse, 1, mouseInPointer);
                const UINT alternate = mouseInPointer ? WM_MOUSEWHEEL : WM_POINTERWHEEL;
                message.message = alternate;
                message.wParam = MAKEWPARAM(0, WHEEL_DELTA);
                Check(FilterZoomWheelMessage(message, true, messageSource) && g_pendingZoomWheel.steps == 1,
                    "the alternate window-message family does not add a tick");
                message.message = type;
                message.wParam = MAKEWPARAM(0, WHEEL_DELTA);
                Check(FilterZoomWheelMessage(message, true, messageSource) && g_pendingZoomWheel.steps == 2,
                    "a separate equal tick survives an immediate raw-to-message handoff");

                ClearZoomWheelInput();
                message.message = type;
                message.wParam = MAKEWPARAM(7, 0);
                Check(!FilterZoomWheelMessage(message, true, type) && message.message == type && !g_pendingZoomWheel.steps && !g_zoomWheelRemainder,
                    "zero wheel delta is left untouched");
                message.message = WM_MOUSEMOVE;
                message.wParam = MAKEWPARAM(7, WHEEL_DELTA);
                Check(!FilterZoomWheelMessage(message, true, type) && message.message == WM_MOUSEMOVE && !g_pendingZoomWheel.steps && !g_zoomWheelRemainder,
                    "cursor motion is never captured by wheel filter");
            }
        }
        std::fputs("Running FOV discovery and restore tests\n", stderr);
        {
            std::array<unsigned char, 64> data{};
            const uintptr_t expected = 0x1122334455667788;
            std::memcpy(data.data(), &expected, 8);
            std::memcpy(data.data() + 56, &expected, 8);
            uintptr_t count = 0;
            Check(fov::FindOptions(data.data(), data.size(), 0x10000, expected,
                [&count](uintptr_t) { ++count; return true; }) && count == 2, "SIMD first and final slot");
            count = 0;
            const uintptr_t partial = 0xAABBCCDD55667788;
            std::memcpy(data.data(), &partial, 8);
            std::memcpy(data.data() + 56, &partial, 8);
            fov::FindOptions(data.data(), data.size(), 0x10000, expected,
                [&count](uintptr_t) { ++count; return true; });
            Check(count == 0, "both pointer halves must match");
            std::memcpy(data.data() + 5, &expected, 8);
            fov::FindOptions(data.data(), data.size(), 0x10003, expected,
                [&count](uintptr_t address) { Check(address == 0x10008, "absolute alignment"); ++count; return true; });
            Check(count == 1, "unaligned snapshot start");
        }
        {
            Fixture fixture;
            fov::Target verified;
            float values[5]{};
            Check(ReadVerifiedTarget(fixture.target.options, verified, values) &&
                fov::SameTarget(verified, fixture.target), "full object identity");
            CompleteScan();
            Check(g_fovScan.result == FovScanResult::Unique &&
                fov::SameTarget(g_fovScan.foundTarget, fixture.target), "unique full scan, including own scratch buffer");
            Check(fixture.Value() == 70, "discovery never writes FOV");
            Check(CompareExchangeFloat(fixture.target.pattern + 8, 70, 10.0f), "zoom to 10");
            g_zoom = {fixture.target, 70, true};
            g_zoom.displayedValue = 10.0f;
            Check(fixture.Value() == 10 && RestoreZoom() == FovRestoreResult::Restored && fixture.Value() == 70,
                "restore original FOV");
            fixture.Value(95);
            Check(!CompareExchangeFloat(fixture.target.pattern + 8, 70, 10) && fixture.Value() == 95, "concurrent setting change");
            g_zoom = {fixture.target, 70, true};
            g_zoom.displayedValue = 10.0f;
            Check(RestoreZoom() == FovRestoreResult::ValueChanged && fixture.Value() == 95, "external changes preserved");
            fixture.Value(10);
            g_zoom = {fixture.target, 70, true};
            g_zoom.displayedValue = 10.0f;
            fixture.memory[0x5000 + 512 + fov::kKeyOffset] = 'x';
            Check(!ReadVerifiedTarget(fixture.target.options, verified, values), "wrong semantic key refused");
            Check(RestoreZoom() == FovRestoreResult::ValueChanged && fixture.Value() == 10, "reused object not overwritten");
            fixture.memory[0x5000 + 512 + fov::kKeyOffset] = 'g';
            fixture.Value(70);
            float bad = .00105f;
            std::memcpy(fixture.memory + 1056, &bad, 4);
            Check(!ReadVerifiedTarget(fixture.target.options, verified, values), "step tolerance is strict");
            bad = .001f;
            std::memcpy(fixture.memory + 1056, &bad, 4);
            g_supportedBuild = false;
            g_zoomConfig.allowUnsupportedGameVersion = true;
            Check(!ReadVerifiedTarget(fixture.target.options, verified, values) && !StartFovScan(), "unverified build refused");
            Check(!nametag::ValidateProfile(g_gameModuleBase, g_supportedBuild),
                "version opt-in does not bypass the Nametag profile gate");
            g_zoomConfig.allowUnsupportedGameVersion = false;
            g_supportedBuild = true;
            DWORD previous = 0;
            VirtualProtect(fixture.memory, 4096, PAGE_NOACCESS, &previous);
            Check(!ReadVerifiedTarget(fixture.target.options, verified, values), "inaccessible object refused");
            g_zoom = {fixture.target, 70, true};
            g_zoom.displayedValue = 70;
            Check(RestoreZoom() == FovRestoreResult::Failed && g_zoom.active && g_zoomRestorePending,
                "an unreadable FOV keeps restoration pending");
            VirtualProtect(fixture.memory, 4096, previous, &previous);
            g_zoom = {};
            g_zoomRestorePending = false;
        }
        {
            Fixture first;
            Fixture second;
            CompleteScan();
            Check(g_fovScan.result == FovScanResult::Multiple && g_zoomReadiness == 3,
                "two valid FOV objects must refuse writes");
            Check(first.Value() == 70 && second.Value() == 70, "ambiguous scan never writes");
        }
        CompleteScan();
        Check(g_fovScan.result == FovScanResult::None, "missing target refused");
        g_fovScan.result = FovScanResult::Running;
        g_fovScan.startedAt = GetTickCount64() - kFovScanTimeoutMs - 1;
        AdvanceFovScan();
        Check(g_fovScan.result == FovScanResult::TimedOut && g_zoomReadiness == 3, "partial/timeout scan refused");
        Check(fov::MayActivate(true, true, false, false, false, false, true), "held key activates when ready");
        Check(!fov::MayActivate(true, false, false, false, false, false, true), "released key does not activate");
        Check(!fov::MayActivate(false, true, false, false, false, false, true), "focus loss blocks pending activation");
        Check(!fov::MayActivate(true, true, true, false, false, false, true), "Escape blocks pending activation");
        Check(!fov::MayActivate(true, true, false, true, false, false, true), "release required after refocus/Escape");
        Check(!fov::MayActivate(true, true, false, false, true, false, true), "restore pending blocks activation");
        Check(!fov::MayActivate(true, true, false, false, false, true, true), "stopping blocks pending activation");
        Check(!fov::MayActivate(true, true, false, false, false, false, false), "unverified result blocks activation");
        Check(fov::ShouldRestoreZoom(false, true, false),
            "active Zoom restores after key release even without a prior sampled key-down");
        Check(!fov::ShouldRestoreZoom(true, true, false), "held Zoom key does not restore");
        Check(!fov::ShouldRestoreZoom(false, false, false), "inactive Zoom does not restore");
        Check(!fov::ShouldRestoreZoom(false, true, true), "already restoring Zoom does not restart restoration");
        TestReadinessLossWhileZooming();
        TestWindowLossWithPendingZoom();
        // This unpackaged test executable fails native build validation before
        // any worker starts. Exercise the result without invoking the DLL export.
        Check(InitializeGameMod() == 4 && g_workerState == WorkerIdle && !g_workerActive &&
            InitializeGameMod() == 4 && g_workerState == WorkerIdle,
            "native build rejection reports a distinct result and permits a corrected retry");
        Check(RejectedFreshStart(4) && RejectedFreshStart(0) && !RejectedFreshStart(1) &&
            !RejectedFreshStart(2) && !RejectedFreshStart(3) && !RejectedFreshStart(99),
            "only a failed fresh initialization releases its own load");
        std::puts("FOV discovery tests passed: unique/multiple/missing/timeout, object identity, protected memory, CAS/restore, pending input and local wheel messages.");
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "FOV discovery test failed: %s\n", error.what());
        return 1;
    }
}
