// Executes the real discovery/verification/restore code in this test process.
// No Minecraft process is opened and StartGameMod is never called.
#include "../GameMod/GameMod.cpp"
#include "../GameMod/CameraRotationSmoothing.h"
#include <array>
#include <filesystem>
#include <fstream>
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
    }

    void TestMenuEditor()
    {
        TemporaryToolkitConfig config;
        KBDLLHOOKSTRUCT openKey{};
        openKey.vkCode = 'K';
        Check(!CaptureMenuKey(openKey, true, false) && g_menuKeysPending.empty(),
            "unavailable frame or input integration leaves the opening shortcut to the game");
        auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        auto previousConfig = g_menuConfig;
        g_menuConfig = ZoomConfig{};
        g_menuEditing = true;
        EditMenuValue(ActivationKey, g_menuConfig.exitKey);
        Check(g_menuEditing && g_menuConfig.zoomKey == 'T', "conflicting shortcut preserves old binding");
        EditMenuValue(ActivationKey, 'C');
        Check(!g_menuEditing && g_menuConfig.zoomKey == 'C', "supported shortcut saved");
        g_menuEditing = true;
        g_menuEditValue = L"12.5";
        EditMenuValue(MenuTransition, VK_RETURN);
        Check(g_menuEditing, "animation duration rejects fractional milliseconds");
        g_menuEditValue = L"120";
        EditMenuValue(MenuTransition, VK_RETURN);
        Check(!g_menuEditing && g_menuConfig.transitionDurationMs == 120, "whole animation duration saved");
        std::wstring saved;
        Check(ReadToolkitConfigValue(L"Shortcuts", L"Zoom", saved, config.Path()) && saved == L"C", "binding persists");
        Check(ReadToolkitConfigValue(L"Zoom", L"TransitionDurationMs", saved, config.Path()) && saved == L"120",
            "duration persists");
        g_menuConfig = previousConfig;
        g_toolkitConfigPath = previousPath;
        g_menuFeedback.clear();
        g_menuEditValue.clear();
    }

    void TestMenuKeyboardInput()
    {
        TemporaryToolkitConfig config;
        auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        auto previousConfig = g_menuConfig;
        auto previousZoomConfig = g_zoomConfig;
        const auto previousPress = g_pendingZoomPress;
        const LONG previousSession = g_cameraSession;
        const LONG previousReleasePass = g_zoomReleasePassPending;
        const LONG previousKeyDown = g_zoomKeyDown;
        g_menuConfig = ZoomConfig{};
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
        g_menuConfig.exitKey = VK_F11;
        ApplyMenuKey(VK_F10, false);
        std::wstring saved;
        Check(!g_menuEditing && g_menuConfig.zoomKey == VK_F10 &&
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
        g_menuConfig = previousConfig;
        g_zoomConfig = previousZoomConfig;
        g_toolkitConfigPath = previousPath;
    }

    void TestToolkitConfig()
    {
        BuildIdentity supportedIdentity{fov::kPackage, true, true, IMAGE_FILE_MACHINE_AMD64,
            IMAGE_NT_OPTIONAL_HDR64_MAGIC, fov::kImageTimestamp, fov::kImageSize};
        Check(EvaluateBuildStartup(supportedIdentity, false) == BuildStartupMode::Supported,
            "supported package and PE identity pass strict startup");

        BuildIdentity otherPackageVersion = supportedIdentity;
        otherPackageVersion.packageFullName =
            L"Microsoft.MinecraftUWP_1.26.5204.0_x64__8wekyb3d8bbwe";
        Check(EvaluateBuildStartup(otherPackageVersion, false) == BuildStartupMode::Rejected &&
            EvaluateBuildStartup(otherPackageVersion, true) == BuildStartupMode::Supported,
            "package version mismatch is strict by default and opt-in only when PE identity matches");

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
            g_zoomConfig.transitionDurationMs == 75 && g_zoomConfig.mouseSensitivity == 45.0f &&
            g_zoomConfig.sensitivityScalingStrength == 1.5f && g_zoomConfig.zoomKey == 'T', "requested Zoom defaults");
        Check(!g_zoomConfig.allowUnsupportedGameVersion, "unsupported game version is refused by default");
        Check(!g_zoomConfig.cameraSmoothingEnabled && g_zoomConfig.cameraSmoothingStrength == 5,
            "existing configurations keep camera rotation smoothing disabled");
        {
            TemporaryToolkitConfig utf8Config;
            std::ofstream file(utf8Config.Path(), std::ios::binary);
            file << "\xEF\xBB\xBF" "[Zoom]\r\nFirstPersonFov=15.5\r\nThirdPersonFov=28.5\r\n"
                "MouseSensitivity=12\r\nSensitivityScalingStrength=2\r\n[Shortcuts]\r\nZoom=C\r\n";
            file.close();
            Check(file.good() && LoadZoomConfigFromPath(utf8Config.Path()) &&
                g_zoomConfig.firstPersonFov == 15.5f && g_zoomConfig.thirdPersonFov == 28.5f &&
                g_zoomConfig.mouseSensitivity == 12.0f && g_zoomConfig.sensitivityScalingStrength == 2.0f &&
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
        config.Set(L"Zoom", L"MouseSensitivity", L"27.5");
        Check(LoadZoomConfigFromPath(config.Path()) && g_zoomConfig.sensitivityScalingStrength == 1.5f,
            "existing INI files use the stronger default curve");
        for (const auto invalid : {L"0.99", L"2.01", L"nan", L"inf", L"1.5x"})
        {
            config.Set(L"Zoom", L"SensitivityScalingStrength", invalid);
            Check(!LoadZoomConfigFromPath(config.Path()), "invalid sensitivity scaling strength rejected");
        }
        for (const auto endpoint : {L"1", L"2"})
        {
            config.Set(L"Zoom", L"SensitivityScalingStrength", endpoint);
            Check(LoadZoomConfigFromPath(config.Path()), "sensitivity scaling strength endpoint accepted");
        }
        config.Set(L"Zoom", L"SensitivityScalingStrength", L"1.75");
        config.Set(L"Shortcuts", L"Zoom", L"Z");
        config.Set(L"Shortcuts", L"Nametag", L"F1");
        config.Set(L"Shortcuts", L"AlwaysDay", L"F2");
        config.Set(L"Shortcuts", L"FullBright", L"F3");
        config.Set(L"Shortcuts", L"StatusIndicator", L"F4");
        config.Set(L"Shortcuts", L"SafeDetach", L"F5");
        Check(LoadZoomConfigFromPath(config.Path()), "load [Zoom] and [Shortcuts]");
        Check(g_zoomConfig.firstPersonFov == 33.5f && g_zoomConfig.thirdPersonFov == 33.5f &&
            g_zoomConfig.transitionDurationMs == 275 &&
            g_zoomConfig.mouseSensitivity == 27.5f && g_zoomConfig.sensitivityScalingStrength == 1.75f, "Zoom settings parsed");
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
        Check(LoadZoomConfigFromPath(config.Path()) && IsMenuShortcut('K') && !IsMenuShortcut(VK_F4),
            "legacy menu binding is ignored");
        config.Set(L"Shortcuts", L"SafeDetach", L"K");
        Check(!LoadZoomConfigFromPath(config.Path()), "K is reserved for Client Menu");
        config.Set(L"Shortcuts", L"SafeDetach", L"NotAKey");
        Check(!LoadZoomConfigFromPath(config.Path()), "unsupported shortcut rejected");
        config.Set(L"Shortcuts", L"SafeDetach", L"F3");
        Check(!LoadZoomConfigFromPath(config.Path()), "duplicate shortcuts rejected");
    }

    void TestDuplicateZoomSensitivityScalingStrength()
    {
        TemporaryToolkitConfig config;
        {
            std::ofstream ini{std::filesystem::path(config.Path())};
            ini << "[Zoom]\nSensitivityScalingStrength=1.5\nSensitivityScalingStrength=2\n";
            ini.close();
            Check(ini.good(), "write duplicate sensitivity scaling strength entries");
        }
        Check(LoadZoomConfigFromPath(config.Path()) && g_zoomConfig.sensitivityScalingStrength == 1.5f,
            "the first sensitivity scaling strength entry takes precedence");
    }

    void TestMenuBlur()
    {
        TemporaryToolkitConfig config;
        const auto previousPath = std::exchange(g_toolkitConfigPath, config.Path());
        Check(LoadMenuBlur(config.Path()) == kDefaultBlur, "missing blur uses the default");
        for (const wchar_t* invalid : {L"-1", L"9", L"2.5", L"4px"})
        {
            config.Set(L"ClientMenu", L"BackgroundBlurStrength", invalid);
            Check(LoadMenuBlur(config.Path()) == kDefaultBlur, "invalid blur uses the default");
        }
        g_menuNavigation.Show(Page::General);
        g_menuSize = {640, 360};
        const auto track = Layout::BlurTrack(Layout(640, 360, g_menuNavigation).items.back().rect);
        UseMenuMouseEvent({MenuMouseEvent::Left, int(track.X), int(track.Y)});
        Check(g_menuBlurDragging && g_menuBlur == 0, "blur previews on pointer down");
        UseMenuMouseEvent({MenuMouseEvent::LeftUp, int(track.GetRight()), int(track.Y)});
        Check(!g_menuBlurDragging && LoadMenuBlur(config.Path()) == kMaxBlur,
            "a drag completed between worker frames saves the release position");
        for (const auto interrupt : {CloseMenu, SuspendMenu})
        {
            config.Set(L"ClientMenu", L"BackgroundBlurStrength", L"3");
            g_menuOpen.store(true);
            menupresent::drawing.store(true);
            UseMenuMouseEvent({MenuMouseEvent::Left, int(track.X), int(track.Y)});
            QueueMenuMouse({MenuMouseEvent::LeftUp, int(track.GetRight()), int(track.Y)});
            // A later click belongs to another gesture and must not supersede this release.
            QueueMenuMouse({MenuMouseEvent::Left, int(track.X), int(track.Y)});
            QueueMenuMouse({MenuMouseEvent::LeftUp, int(track.X), int(track.Y)});
            interrupt();
            Check(!g_menuBlurDragging && g_menuMouseCount == 0 && LoadMenuBlur(config.Path()) == kMaxBlur,
                "closing or suspending before the next frame saves the active drag's queued release");
            CloseMenu();
        }
        g_toolkitConfigPath = previousPath;
        g_menuNavigation.Show(Page::Home);
    }

    void TestFpsCounterConfig()
    {
        TemporaryToolkitConfig config;
        Check(fpscounter::LoadSettings(config.Path()).enabled, "FPS counter is enabled by default");
        Check(fpscounter::LoadSettings(config.Path()).fontSize == fpscounter::kDefaultFontSize,
            "FPS font size has a readable default");
        config.Set(L"FPS_COUNTER", L"ENABLED", L" false ");
        Check(!fpscounter::LoadSettings(config.Path()).enabled, "FPS counter accepts case and surrounding whitespace");
        config.Set(L"fps_counter", L"enabled", L"true");
        config.Set(L"fps_counter", L"font_size", L"36");
        config.Set(L"Zoom", L"FirstPersonFov", L"invalid");
        const ZoomConfig original = g_zoomConfig;
        Check(fpscounter::LoadSettings(config.Path()).enabled && fpscounter::LoadSettings(config.Path()).fontSize == 36 &&
            g_zoomConfig.firstPersonFov == original.firstPersonFov &&
            g_zoomConfig.zoomKey == original.zoomKey,
            "live FPS settings are independent of restart-only Zoom and shortcut settings");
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
        Check(fpscounter::LoadSettings(config.Path()).enabled, "removed FPS counter setting uses the enabled default");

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
        const uint32_t pixel = fpscounter::Pixel(128);
        Check((pixel >> 24) >= (pixel & 0xFF), "text edge pixels use premultiplied alpha");
    }

    void TestFpsCounterShutdown()
    {
        TemporaryToolkitConfig config;
        HWND gameWindow = CreateWindowExW(0, L"STATIC", L"FPS counter test game", WS_OVERLAPPED,
            0, 0, 640, 480, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(gameWindow != nullptr, "counter test creates a target window for its DPI context");
        HWND foregroundWindow = CreateWindowExW(0, L"STATIC", L"FPS counter test foreground",
            WS_OVERLAPPED, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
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
            fpscounter::Counter counter;
            ~CounterScope()
            {
                counter.BeginShutdown();
                while (!counter.FinishShutdown()) Sleep(1);
            }
        } scope;
        auto& counter = scope.counter;
        static std::atomic<unsigned int> sampleReports{0};
        sampleReports.store(0);
        Check(counter.Start(GetModuleHandleW(nullptr), config.Path(), [](const char* event)
        {
            if (std::strcmp(event, "fps-sample-ready") == 0) sampleReports.fetch_add(1);
        }), "counter thread starts");
        counter.Publish(gameWindow, true, false);
        const ULONGLONG deadline = GetTickCount64() + 10'000;
        while (counter.Window() == nullptr)
        {
            Check(GetTickCount64() < deadline, "counter creates its independent overlay");
            Sleep(1);
        }
        while (!counter.Enabled())
        {
            Check(GetTickCount64() < deadline, "counter thread loads its enabled-by-default setting");
            Sleep(1);
        }
        const ULONGLONG noSourceDeadline = GetTickCount64() + 1'100;
        while (GetTickCount64() < noSourceDeadline) Sleep(16);
        Check(!IsWindowVisible(counter.Window()) && counter.Enabled() && sampleReports.load() == 0,
            "active gameplay without a verified frame source stays hidden and never reports an FPS sample");
        config.Set(L"fps_counter", L"enabled", L"false");
        while (counter.Enabled())
        {
            Check(GetTickCount64() < deadline, "counter thread reloads disabled without restarting");
            Sleep(1);
        }
        config.Set(L"fps_counter", L"enabled", L"true");
        while (!counter.Enabled())
        {
            Check(GetTickCount64() < deadline, "counter thread reloads enabled without restarting");
            Sleep(1);
        }
        counter.Publish(gameWindow, true, true);
        while (sampleReports.load() == 0)
        {
            Check(GetTickCount64() < deadline, "verified frame source produces a sample");
            Sleep(16);
        }
        counter.BeginShutdown();
        while (!counter.FinishShutdown())
        {
            Check(GetTickCount64() < deadline, "counter drains before module unload");
            Sleep(1);
        }
        Check(counter.Window() == nullptr, "counter destroys its window before shutdown completes");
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
        zoom.transitionReferenceDistance = ZoomTransitionReferenceDistance(70.0f, 25.0f);
        g_zoomConfig.transitionDurationMs = 75;
        StartZoomTransition(zoom, 25.0f, 0);
        Check(zoom.transitionDurationMs == 75 && InterpolateZoomFov(zoom, 0) == 70.0f &&
            InterpolateZoomFov(zoom, 75) == 25.0f, "regular Zoom takes the configured time");

        for (const auto& [timeFraction, eased] : {std::pair{0.25, 0.15625}, {0.5, 0.5}, {0.75, 0.84375}})
        {
            const double start = LogFovProjection(70.0f);
            const double target = LogFovProjection(25.0f);
            const double sample = LogFovProjection(InterpolateZoomFov(zoom, timeFraction * 75.0));
            Check(std::abs((sample - start) / (target - start) - eased) < 0.000001,
                "smoothstep eases the relative change in magnification");
        }

        const float quarter = InterpolateZoomFov(zoom, 18.75);
        g_zoomConfig.transitionDurationMs = 125;
        StartZoomTransition(zoom, 25.0f, 0);
        Check(zoom.transitionDurationMs == 125 && InterpolateZoomFov(zoom, 31.25) == quarter,
            "Zoom follows the same path at the longer configured duration");

        zoom.displayedValue = 25.0f;
        zoom.transitionReferenceDistance = ZoomTransitionReferenceDistance(25.0f, 25.0f);
        StartZoomTransition(zoom, 25.0f, 0);
        Check(zoom.transitionDurationMs == 0 && InterpolateZoomFov(zoom, 0) == 25.0f,
            "identical FOV endpoints complete immediately");
        zoom.currentZoomValue = 25.0f;
        Check(ScheduleZoomWheelTransition(zoom, 1, 0) && zoom.transitionDurationMs == 125,
            "a matching preset still allows a wheel transition at the configured duration");
        g_zoomConfig.transitionDurationMs = originalDuration;
    }

    void TestZoomMouseSensitivityInterpolation()
    {
        Check(GetZoomMouseSensitivityValue(0.24f, 45.0f, 1.0f, 70.0f, 70.0f) == 0.24f,
            "normal FOV keeps the Minecraft sensitivity option unchanged");

        constexpr double degreesToRadians = 0.017453292519943295769;
        const float normalValue = GetZoomMouseSensitivityValue(0.24f, 100.0f, 1.0f, 70.0f, 70.0f);
        const float intermediateValue = GetZoomMouseSensitivityValue(0.24f, 100.0f, 1.0f, 70.0f, 35.5f);
        const double normalProjection = std::tan(70.0 * degreesToRadians * 0.5);
        const double intermediateProjection = std::tan(35.5 * degreesToRadians * 0.5);
        Check(std::fabs(static_cast<double>(intermediateValue) / intermediateProjection -
            static_cast<double>(normalValue) / normalProjection) < 0.0001,
            "intermediate FOV preserves screen-space mouse movement with full zoom sensitivity");

        const float minimumValue = GetZoomMouseSensitivityValue(0.24f, 100.0f, 1.0f, 70.0f, 1.0f);
        Check(std::fabs(minimumValue - static_cast<float>(0.24 *
            std::tan(0.5 * degreesToRadians) / normalProjection)) < 0.00001f,
            "minimum FOV compensates for the camera projection's optical magnification");
        const float reducedValue = GetZoomMouseSensitivityValue(0.24f, 45.0f, 1.0f, 70.0f, 1.0f);
        Check(reducedValue < minimumValue && std::fabs(reducedValue - minimumValue * 0.45f) < 0.00001f,
            "configured zoom sensitivity scales the optical compensation at maximum zoom");
        const float defaultStrength = ZoomConfig{}.sensitivityScalingStrength;
        const float deepZoom = GetZoomMouseSensitivityValue(0.24f, 45.0f, defaultStrength, 70.0f, 1.0f);
        Check(deepZoom > reducedValue * 0.10f && deepZoom < reducedValue * 0.12f,
            "default strength gives about nine times finer sensitivity at 1 degree from 70 degrees");
        for (const float strength : {1.0f, defaultStrength, 2.0f})
        {
            float previousValue = GetZoomMouseSensitivityValue(0.24f, 45.0f, strength, 70.0f, 1.0f);
            for (int step = 1; step <= 690; ++step)
            {
                const float fov = 1.0f + static_cast<float>(step) * 0.1f;
                const float value = GetZoomMouseSensitivityValue(0.24f, 45.0f, strength, 70.0f, fov);
                Check(value > previousValue && value - previousValue < 0.0015f,
                    "sensitivity increases smoothly as the view widens");
                previousValue = value;
            }
            Check(previousValue == 0.24f, "zooming out fully returns the exact native sensitivity");
        }
        Check(GetZoomMouseSensitivityValue(0.24f, 0.0f, 1.0f, 70.0f, 1.0f) == 0.0f,
            "zero configured zoom sensitivity stops camera movement at minimum FOV");
        Check(GetZoomMouseSensitivityValue(0.24f, 100.0f, 1.0f, 70.0f, 0.0f) == minimumValue &&
            GetZoomMouseSensitivityValue(0.24f, 12.0f, 1.0f, 70.0f, 120.0f) == 0.24f,
            "sensitivity calculation clamps FOV to its valid endpoints");
        Check(GetZoomMouseSensitivityValue(0.0f, 45.0f, 1.0f, 70.0f, 1.0f) == 0.0f,
            "zero native sensitivity remains zero while zoomed");
    }

    void TestZoomSensitivityRestoration()
    {
        float liveSensitivity = 0.50f;
        Check(CompareExchangeFloat(reinterpret_cast<uintptr_t>(&liveSensitivity), 0.50f, 0.12f) &&
            std::fabs(liveSensitivity - 0.12f) < kFovMatchTolerance,
            "verified sensitivity writes use an atomic compare-and-swap");
        Check(!CompareExchangeFloat(reinterpret_cast<uintptr_t>(&liveSensitivity), 0.50f, 0.08f) &&
            std::fabs(liveSensitivity - 0.12f) < kFovMatchTolerance,
            "sensitivity write refuses a value changed after verification");

        Check(RestoreZoomSensitivityValue(reinterpret_cast<uintptr_t>(&liveSensitivity), 0.50f, 0.12f) ==
            SensitivityRestoreResult::Restored &&
            std::fabs(liveSensitivity - 0.50f) < kFovMatchTolerance,
            "Zoom restores its temporary sensitivity value");

        liveSensitivity = 0.37f;
        Check(RestoreZoomSensitivityValue(reinterpret_cast<uintptr_t>(&liveSensitivity), 0.50f, 0.12f) ==
            SensitivityRestoreResult::ValueChanged &&
            std::fabs(liveSensitivity - 0.37f) < kFovMatchTolerance,
            "Zoom preserves a sensitivity value changed by another actor");

        liveSensitivity = 0.12005f;
        Check(RestoreZoomSensitivityValue(reinterpret_cast<uintptr_t>(&liveSensitivity), 0.50f, 0.12f) ==
            SensitivityRestoreResult::ValueChanged && liveSensitivity == 0.12005f,
            "Zoom preserves an external sensitivity change smaller than the tolerance");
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
        std::puts("Client Menu interleaved D3D12 submission tests passed.");
    }

    void TestMenuWheel()
    {
        g_menuNavigation.Show(Page::Zoom);
        g_menuSize = {500, 260};
        g_menuScroll = 0;
        const Layout layout(g_menuSize.cx, g_menuSize.cy, g_menuNavigation, g_menuScroll);
        const auto row = layout.items[1].rect;
        UseMenuMouseEvent({MenuMouseEvent::Wheel, 0, 0, -WHEEL_DELTA});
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
                FilterMenuWheelMessage(message, pointer);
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
        UseMenuMouseEvent({MenuMouseEvent::Wheel, cursor.x, cursor.y, -WHEEL_DELTA / 2});
        Check(g_menuScroll == WHEEL_DELTA / 2, "a partial notch immediately moves half a row");
        UseMenuMouseEvent({MenuMouseEvent::Wheel, cursor.x, cursor.y, -WHEEL_DELTA / 2});
        Check(g_menuScroll == WHEEL_DELTA, "one notch scrolls one row");
        g_menuEditing = true;
        UseMenuMouseEvent({MenuMouseEvent::Left, cursor.x, cursor.y});
        UseMenuMouseEvent({MenuMouseEvent::Wheel, cursor.x, cursor.y, -WHEEL_DELTA});
        Check(g_menuEditing && g_menuNavigation.Selected() == ActivationKey && g_menuScroll == WHEEL_DELTA,
            "mouse input keeps an unfinished edit on its current setting");
        g_menuEditing = false;
        g_menuNavigation.Show(Page::Home);
        g_menuScroll = 0;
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

    void TestDeferredZoomDiagnostics()
    {
        TemporaryToolkitConfig log;
        DiagnosticWriterScope writer;
        const std::wstring originalPath = g_statusLogPath;
        g_statusLogPath = log.Path();
        g_zoomLogEventCount = 0;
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
        LogZoomStatus("pending-restore-test");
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
        uintptr_t sensitivityOwnerAddress = 0;
        uintptr_t sensitivityValueAddress = 0;
        uintptr_t sensitivityOptionsSlotAddress = 0;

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
        void SetSensitivityOwner(size_t ownerOffset)
        {
            const uintptr_t start = reinterpret_cast<uintptr_t>(memory);
            constexpr size_t wrapperOffset = 0x2000;
            sensitivityOwnerAddress = start + ownerOffset;
            Pointer(wrapperOffset + 8, sensitivityOwnerAddress);
            String(ownerOffset + fov::kKeyOffset, "ctrl_sensitivity2");
            String(ownerOffset + fov::kDisplayNameOffset, "sensitivity");
            String(ownerOffset + fov::kCaptionOffset, "options.sensitivity");
        }
        void SetSensitivityEntry(size_t wrapperOffset, float value)
        {
            const uintptr_t start = reinterpret_cast<uintptr_t>(memory);
            const size_t sentinel = wrapperOffset + 0x80;
            const size_t node = wrapperOffset + 0xa0;
            Pointer(wrapperOffset + 0x20, start + sentinel);
            Pointer(wrapperOffset + 0x28, 1);
            Pointer(sentinel, start + node);
            Pointer(sentinel + 8, start + node);
            Pointer(node, start + sentinel);
            Pointer(node + 8, start + sentinel);
            const uint32_t mode = 1;
            std::memcpy(memory + node + 0x10, &mode, sizeof(mode));
            std::memcpy(memory + node + 0x14, &value, sizeof(value));
        }

        uintptr_t SensitivityWrapper() const { return reinterpret_cast<uintptr_t>(memory) + 0x2000; }

        void AddSensitivity()
        {
            const uintptr_t start = reinterpret_cast<uintptr_t>(memory);
            constexpr size_t wrapperOffset = 0x2000;
            Pointer(0x190, SensitivityWrapper());
            sensitivityOptionsSlotAddress = start + 0x190;
            Pointer(wrapperOffset, g_gameModuleBase + fov::kMouseSensitivityVtableRva);
            SetSensitivityOwner(0x2400);
            SetSensitivityEntry(wrapperOffset, 0.50f);
            sensitivityValueAddress = start + wrapperOffset + 0xb4;
        }
        void ReplaceSensitivityOptionBinding()
        {
            const uintptr_t start = reinterpret_cast<uintptr_t>(memory);
            constexpr size_t replacementWrapperOffset = 0x3000;
            Pointer(replacementWrapperOffset, g_gameModuleBase + fov::kMouseSensitivityVtableRva);
            Pointer(replacementWrapperOffset + 8, sensitivityOwnerAddress);
            SetSensitivityEntry(replacementWrapperOffset, 0.8f);
            Pointer(0x190, start + replacementWrapperOffset);
        }
        ~Fixture() { VirtualFree(memory, 0, MEM_RELEASE); }
        Fixture(const Fixture&) = delete;
        Fixture& operator=(const Fixture&) = delete;
        float Value() const { float value; std::memcpy(&value, memory + 1048, 4); return value; }
        void Value(float value) { std::memcpy(memory + 1048, &value, 4); }
    };

    void TestSensitivityScanBatchBoundaries()
    {
        Fixture fixture;
        fixture.AddSensitivity();
        uintptr_t owner = 0, address = 0, slot = 0;
        float value = 0.0f;
        Check(ReadVerifiedMouseSensitivity(fixture.target.options, owner, address, slot, value) &&
            slot == fixture.sensitivityOptionsSlotAddress && value == 0.50f,
            "batched sensitivity scan finds a unique named option");
        fixture.Pointer(0x20a8, fixture.SensitivityWrapper());
        Check(!ReadVerifiedMouseSensitivity(fixture.target.options, owner, address, slot, value),
            "sensitivity scan rejects a malformed entry list");
        fixture.SetSensitivityEntry(0x2000, 0.50f);
        fixture.Pointer(0x400, fixture.SensitivityWrapper());
        Check(!ReadVerifiedMouseSensitivity(fixture.target.options, owner, address, slot, value),
            "batched sensitivity scan rejects duplicate bindings in different batches");
    }

    void TestPreparedZoomSensitivityBinding()
    {
        Fixture fixture;
        fixture.AddSensitivity();
        PrepareZoomSensitivity(fixture.target);

        const float changedValue = 0.65f;
        std::memcpy(reinterpret_cast<void*>(fixture.sensitivityValueAddress), &changedValue, sizeof(changedValue));
        Check(BindPreparedZoomSensitivity(fixture.target) &&
            g_zoomSensitivity.originalValue == changedValue && g_zoomSensitivity.zoomValue == changedValue,
            "Zoom starts from the live sensitivity value after discovery");

        fixture.ReplaceSensitivityOptionBinding();
        Check(!BindPreparedZoomSensitivity(fixture.target) && !g_zoomSensitivity.active &&
            g_preparedZoomSensitivity.target.options == 0,
            "Zoom rejects a rebound prepared sensitivity and requests fresh discovery");
    }

    void TestPreparedZoomSensitivityRetry()
    {
        Fixture fixture;
        constexpr ULONGLONG startedAt = 1000;
        PrepareZoomSensitivity(fixture.target, startedAt);
        Check(!g_preparedZoomSensitivity.active, "initial sensitivity discovery can fail on a valid FOV target");

        fixture.AddSensitivity();
        RetryZoomSensitivityWhileIdle(fixture.target, startedAt + kFovRetryDelayMs - 1);
        Check(!g_preparedZoomSensitivity.active, "discovery does not retry before its deadline");
        g_zoom.active = true;
        RetryZoomSensitivityWhileIdle(fixture.target, startedAt + kFovRetryDelayMs);
        Check(!g_preparedZoomSensitivity.active, "discovery does not retry during Zoom");
        g_zoom.active = false;
        RetryZoomSensitivityWhileIdle(fixture.target, startedAt + kFovRetryDelayMs);
        Check(BindPreparedZoomSensitivity(fixture.target) && g_zoomSensitivity.originalValue == 0.50f,
            "idle retry discovers a sensitivity binding on the same FOV target");
        g_zoomSensitivity = {};
        g_preparedZoomSensitivity = {};
    }

    void TestZoomSensitivityRestorationAfterFovReplacement()
    {
        Fixture fixture;
        fixture.AddSensitivity();
        g_zoomSensitivity = {fixture.target, fixture.sensitivityOwnerAddress, fixture.sensitivityValueAddress,
            0.50f, 0.12f, true};
        g_zoomSensitivity.optionsSlotAddress = fixture.sensitivityOptionsSlotAddress;        g_zoomSensitivity.wrapper = fixture.SensitivityWrapper();
        float zoomValue = 0.12f;
        std::memcpy(reinterpret_cast<void*>(fixture.sensitivityValueAddress), &zoomValue, sizeof(zoomValue));
        fixture.Pointer(1032, 0);

        fov::Target verifiedTarget;
        float fovValues[5]{};
        Check(!ReadVerifiedTarget(fixture.target.options, verifiedTarget, fovValues),
            "replacement FOV target fails its original identity check");
        Check(RestoreZoomSensitivity() == SensitivityRestoreResult::Restored &&
            !g_zoomSensitivity.active,
            "active sensitivity restores independently of a replaced FOV target");
        float restoredValue = 0.0f;
        std::memcpy(&restoredValue, reinterpret_cast<void*>(fixture.sensitivityValueAddress), sizeof(restoredValue));
        Check(restoredValue == 0.50f, "independent restoration returns the original sensitivity");
        g_zoomSensitivity = {};
    }

    void TestZoomSensitivityOwnerReplacementPreserved()
    {
        Fixture fixture;
        fixture.AddSensitivity();
        g_zoomSensitivity = {fixture.target, fixture.sensitivityOwnerAddress, fixture.sensitivityValueAddress,
            0.50f, 0.12f, true};
        g_zoomSensitivity.optionsSlotAddress = fixture.sensitivityOptionsSlotAddress;        g_zoomSensitivity.wrapper = fixture.SensitivityWrapper();
        const float zoomValue = 0.12f;
        std::memcpy(reinterpret_cast<void*>(fixture.sensitivityValueAddress), &zoomValue, sizeof(zoomValue));

        fixture.SetSensitivityOwner(0x2800);
        uintptr_t currentOwner = 0;
        uintptr_t currentAddress = 0;
        uintptr_t currentSlotAddress = 0;
        float currentValue = 0.0f;
        Check(ReadVerifiedMouseSensitivity(fixture.target.options, currentOwner, currentAddress,
            currentSlotAddress, currentValue) &&
            currentOwner == fixture.sensitivityOwnerAddress && currentAddress == g_zoomSensitivity.valueAddress &&
            currentSlotAddress == fixture.sensitivityOptionsSlotAddress &&
            currentValue == zoomValue,
            "replacement sensitivity owner remains valid at the same wrapper and value address");
        Check(RestoreZoomSensitivity() == SensitivityRestoreResult::ValueChanged && !g_zoomSensitivity.active,
            "owner replacement is treated as a changed target");
        float preservedValue = 0.0f;
        std::memcpy(&preservedValue, reinterpret_cast<void*>(fixture.sensitivityValueAddress), sizeof(preservedValue));
        Check(preservedValue == zoomValue, "owner replacement never restores the previous owner's value");
        g_zoomSensitivity = {};
    }

    void TestZoomSensitivityOptionsBindingReplacementStopsUpdates()
    {
        Fixture fixture;
        fixture.AddSensitivity();
        g_zoomSensitivity = {fixture.target, fixture.sensitivityOwnerAddress, fixture.sensitivityValueAddress,
            0.50f, 0.12f, true};
        g_zoomSensitivity.optionsSlotAddress = fixture.sensitivityOptionsSlotAddress;        g_zoomSensitivity.wrapper = fixture.SensitivityWrapper();
        std::memcpy(reinterpret_cast<void*>(fixture.sensitivityValueAddress), &g_zoomSensitivity.zoomValue,
            sizeof(g_zoomSensitivity.zoomValue));
        g_zoom.originalValue = 70.0f;
        g_zoomConfig.mouseSensitivity = 45.0f;

        fixture.ReplaceSensitivityOptionBinding();
        UpdateZoomMouseSensitivityForFov(1.0f);

        float detachedValue = 0.0f;
        std::memcpy(&detachedValue, reinterpret_cast<void*>(fixture.sensitivityValueAddress), sizeof(detachedValue));
        Check(g_zoomSensitivity.bindingLost && g_zoomSensitivity.active && detachedValue == 0.12f,
            "replacement Options binding stops writes to the readable detached wrapper");

        Check(RestoreZoomSensitivity() == SensitivityRestoreResult::Restored && !g_zoomSensitivity.active,
            "detached wrapper is restored after the Options binding changes");
        float restoredDetachedValue = 0.0f;
        std::memcpy(&restoredDetachedValue, reinterpret_cast<void*>(fixture.sensitivityValueAddress),
            sizeof(restoredDetachedValue));
        Check(restoredDetachedValue == 0.50f, "detached wrapper returns to its original sensitivity");

        uintptr_t owner = 0;
        uintptr_t address = 0;
        uintptr_t slotAddress = 0;
        float replacementValue = 0.0f;
        Check(ReadVerifiedMouseSensitivity(fixture.target.options, owner, address, slotAddress, replacementValue) &&
            address != fixture.sensitivityValueAddress && replacementValue == 0.8f,
            "replacement Options wrapper remains unchanged after detached restoration");
        g_zoomSensitivity = {};
    }

    void TestZoomSensitivityInvalidatedDetachedTargetRetiresRestore()
    {
        {
            Fixture fixture;
            fixture.AddSensitivity();
            g_zoomSensitivity = {fixture.target, fixture.sensitivityOwnerAddress, fixture.sensitivityValueAddress,
                0.50f, 0.12f, true};
            g_zoomSensitivity.optionsSlotAddress = fixture.sensitivityOptionsSlotAddress;            g_zoomSensitivity.wrapper = fixture.SensitivityWrapper();
            std::memcpy(reinterpret_cast<void*>(fixture.sensitivityValueAddress), &g_zoomSensitivity.zoomValue,
                sizeof(g_zoomSensitivity.zoomValue));
            fixture.ReplaceSensitivityOptionBinding();
            UpdateZoomMouseSensitivityForFov(1.0f);
            fixture.SetSensitivityOwner(0x2800);

            g_zoom.active = true;
            g_zoomRestorePending = true;
            Check(CompleteZoomRestore(FovRestoreResult::Restored) == FovRestoreResult::ValueChanged &&
                !g_zoom.active && !g_zoomRestorePending && !g_zoomSensitivity.active,
                "changed owner retires an invalidated detached target and completes Zoom restoration");
            g_zoom = {};
            g_zoomRestorePending = false;
        }

        {
            Fixture fixture;
            fixture.AddSensitivity();
            g_zoomSensitivity = {fixture.target, fixture.sensitivityOwnerAddress, fixture.sensitivityValueAddress,
                0.50f, 0.12f, true};
            g_zoomSensitivity.optionsSlotAddress = fixture.sensitivityOptionsSlotAddress;            g_zoomSensitivity.wrapper = fixture.SensitivityWrapper();
            std::memcpy(reinterpret_cast<void*>(fixture.sensitivityValueAddress), &g_zoomSensitivity.zoomValue,
                sizeof(g_zoomSensitivity.zoomValue));
            fixture.ReplaceSensitivityOptionBinding();
            UpdateZoomMouseSensitivityForFov(1.0f);
            Check(VirtualFree(fixture.memory + 0x2000, 0x1000, MEM_DECOMMIT) != FALSE,
                "decommit the detached sensitivity wrapper");

            g_zoom.active = true;
            g_zoomRestorePending = true;
            Check(CompleteZoomRestore(FovRestoreResult::Restored) == FovRestoreResult::ValueChanged &&
                !g_zoom.active && !g_zoomRestorePending && !g_zoomSensitivity.active,
                "freed detached wrapper retires tracking instead of blocking Zoom restoration");
            g_zoom = {};
            g_zoomRestorePending = false;
        }

        {
            Fixture fixture;
            fixture.AddSensitivity();
            g_zoomSensitivity = {fixture.target, fixture.sensitivityOwnerAddress, fixture.sensitivityValueAddress,
                0.50f, 0.12f, true};
            g_zoomSensitivity.optionsSlotAddress = fixture.sensitivityOptionsSlotAddress;            g_zoomSensitivity.wrapper = fixture.SensitivityWrapper();
            std::memcpy(reinterpret_cast<void*>(fixture.sensitivityValueAddress), &g_zoomSensitivity.zoomValue,
                sizeof(g_zoomSensitivity.zoomValue));
            fixture.ReplaceSensitivityOptionBinding();
            UpdateZoomMouseSensitivityForFov(1.0f);

            DWORD previousProtection = 0;
            Check(VirtualProtect(fixture.memory + 0x2000, 0x1000, PAGE_NOACCESS, &previousProtection) != FALSE,
                "temporarily block access to the detached wrapper");
            g_zoom.active = true;
            g_zoomRestorePending = true;
            Check(CompleteZoomRestore(FovRestoreResult::Restored) == FovRestoreResult::Failed &&
                g_zoom.active && g_zoomRestorePending && g_zoomSensitivity.active,
                "temporary access failure keeps detached sensitivity restoration retryable");

            DWORD ignoredProtection = 0;
            Check(VirtualProtect(fixture.memory + 0x2000, 0x1000, previousProtection, &ignoredProtection) != FALSE,
                "restore access to the detached wrapper");
            Check(CompleteZoomRestore(FovRestoreResult::Restored) == FovRestoreResult::Restored &&
                !g_zoom.active && !g_zoomRestorePending && !g_zoomSensitivity.active,
                "restoration retries successfully after temporary access returns");
            g_zoom = {};
            g_zoomRestorePending = false;
        }
    }

    void TestZoomSensitivityRestorationWhenFovIsUnreadable()
    {
        Fixture fixture;
        fixture.AddSensitivity();

        const uintptr_t start = reinterpret_cast<uintptr_t>(fixture.memory);
        const uintptr_t inaccessibleFovPattern = start + 0x8000;
        DWORD previousProtection = 0;
        Check(VirtualProtect(reinterpret_cast<void*>(inaccessibleFovPattern), 0x1000,
            PAGE_NOACCESS, &previousProtection) != FALSE, "make FOV wrapper unreadable");

        g_zoom = {};
        g_zoom.target = fixture.target;
        g_zoom.target.pattern = inaccessibleFovPattern;
        g_zoom.active = true;
        g_zoom.originalValue = 70.0f;
        g_zoom.displayedValue = 10.0f;
        g_zoom.originalMinimumValue = 30.0f;
        g_zoomRestorePending = false;

        g_zoomSensitivity = {fixture.target, fixture.sensitivityOwnerAddress, fixture.sensitivityValueAddress,
            0.50f, 0.12f, true};
        g_zoomSensitivity.optionsSlotAddress = fixture.sensitivityOptionsSlotAddress;        g_zoomSensitivity.wrapper = fixture.SensitivityWrapper();
        const float zoomSensitivity = 0.12f;
        std::memcpy(reinterpret_cast<void*>(fixture.sensitivityValueAddress), &zoomSensitivity,
            sizeof(zoomSensitivity));

        Check(RestoreZoom() == FovRestoreResult::Failed && g_zoom.active && g_zoomRestorePending,
            "unreadable FOV keeps zoom restoration pending");
        float restoredSensitivity = 0.0f;
        std::memcpy(&restoredSensitivity, reinterpret_cast<void*>(fixture.sensitivityValueAddress),
            sizeof(restoredSensitivity));
        Check(restoredSensitivity == 0.50f && !g_zoomSensitivity.active,
            "unreadable FOV still restores temporary mouse sensitivity");

        DWORD ignoredProtection = 0;
        VirtualProtect(reinterpret_cast<void*>(inaccessibleFovPattern), 0x1000,
            previousProtection, &ignoredProtection);
        g_zoom = {};
        g_zoomSensitivity = {};
        g_zoomRestorePending = false;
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
        g_zoom.currentZoomValue = 45.0f;
        g_zoom.displayedValue = 50.0f;
        g_zoom.transitionReferenceDistance = ZoomTransitionReferenceDistance(70.0f, 45.0f);
        g_zoomConfig.transitionDurationMs = 100;
        g_zoomRestorePending = false;
        StartZoomTransition(g_zoom, 45.0f, 1000.0);

        Check(ScheduleZoomWheelTransition(g_zoom, 1, 1025.0),
            "wheel step schedules a new transition");
        Check(g_zoom.displayedValue == 50.0f && fixture.Value() == 50.0f,
            "wheel step leaves the displayed FOV unchanged immediately");
        Check(g_zoom.transitionTargetValue == 40.0f && g_zoom.transitionActive &&
            g_zoom.transitionStartValue == 50.0f,
            "wheel step retargets the active transition from the displayed FOV");

        AdvanceZoomTransition(1075.0);
        Check(fixture.Value() > 40.0f && fixture.Value() < 50.0f,
            "retargeted transition advances toward its new target");

        AdvanceZoomTransition(1125.0);
        Check(fixture.Value() == 40.0f && g_zoom.currentZoomValue == 40.0f &&
            !g_zoom.transitionActive,
            "retargeted transition reaches and records its new target");
        g_zoom = {};
        g_zoomConfig.transitionDurationMs = originalDuration;
        g_zoomRestorePending = false;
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
        g_zoom.transitionReferenceDistance = ZoomTransitionReferenceDistance(70.0f, 25.0f);
        g_zoomRestorePending = false;
        Check(CompareExchangeFloat(fixture.target.pattern, 30.0f, kZoomMinimumFov),
            "model the temporary FOV floor for deep Zoom");

        g_zoom.displayedValue = 25.0f;
        g_zoom.currentZoomValue = 25.0f;
        g_zoomConfig.transitionDurationMs = 75;
        Check(ScheduleZoomWheelTransition(g_zoom, 1, 1000.0) && g_zoom.transitionDurationMs == 75,
            "a shallow wheel step receives the full configured time");

        fixture.Value(6.0f);
        g_zoom.displayedValue = 6.0f;
        g_zoom.currentZoomValue = 6.0f;
        Check(ScheduleZoomWheelTransition(g_zoom, 1, 1000.0) && g_zoom.transitionDurationMs > 75,
            "the same five-degree step at deep Zoom takes more time");
        const double shortWheelDuration = g_zoom.transitionDurationMs;
        g_zoomConfig.transitionDurationMs = 125;
        ScheduleZoomWheelTransition(g_zoom, -1, 1000.0);
        Check(ScheduleZoomWheelTransition(g_zoom, 1, 1000.0) &&
            std::abs(g_zoom.transitionDurationMs / shortWheelDuration - 125.0 / 75.0) < 1e-12,
            "deep wheel timing scales with the configured duration");
        AdvanceZoomTransition(1125.0);
        Check(g_zoom.transitionActive && fixture.Value() > 1.0f && fixture.Value() < 6.0f,
            "deep wheel easing continues past the regular Zoom duration");
        AdvanceZoomTransition(1001.0 + g_zoom.transitionDurationMs);
        Check(fixture.Value() == 1.0f && !g_zoom.transitionActive, "deep wheel easing reaches the requested FOV");

        BeginZoomRestoreTransition();
        const double restoreStartedAt = g_zoom.transitionStartedAt;
        const double restoreDuration = g_zoom.transitionDurationMs;
        const double expectedRestoreDuration = 125.0 * (std::max)(1.0,
            0.65 * std::abs(LogFovProjection(70.0f) - LogFovProjection(1.0f)) /
                g_zoom.transitionReferenceDistance);
        Check(g_zoom.transitionStartValue == 1.0f && restoreDuration > 125.0 &&
            std::abs(restoreDuration - expectedRestoreDuration) < 1e-12,
            "releasing deep Zoom starts a shorter scaled restoration from the displayed FOV");
        AdvanceZoomTransition(restoreStartedAt + 1.0);
        const float firstRestoreStep = fixture.Value();
        AdvanceZoomTransition(restoreStartedAt + restoreDuration / 2.0);
        Check(g_zoom.restoring && firstRestoreStep > 1.0f && fixture.Value() > firstRestoreStep && fixture.Value() < 70.0f,
            "restoration starts moving immediately and advances smoothly");
        AdvanceZoomTransition(restoreStartedAt + restoreDuration + 1.0);
        float restoredValues[5]{};
        Check(ReadFovPattern(fixture.target.pattern, restoredValues) && restoredValues[0] == 30.0f &&
            restoredValues[2] == 70.0f && !g_zoom.active, "restoration returns the original FOV and slider floor");
        g_zoomConfig.transitionDurationMs = originalDuration;
    }

    void TestZoomTransitionTiming()
    {
        Fixture fixture;
        const ULONGLONG originalDuration = g_zoomConfig.transitionDurationMs;
        g_zoomConfig.transitionDurationMs = 180;
        g_zoom = {};
        g_zoom.target = fixture.target;
        g_zoom.active = true;
        g_zoom.displayedValue = 70.0f;
        g_zoom.transitionReferenceDistance = ZoomTransitionReferenceDistance(70.0f, 15.0f);
        g_zoomRestorePending = false;
        StartZoomTransition(g_zoom, 15.0f, 1000.0);
        AdvanceZoomTransition(1000.5);
        const float first = fixture.Value();
        AdvanceZoomTransition(1001.0);
        Check(first < 70.0f && fixture.Value() < first,
            "sub-millisecond samples advance instead of sharing a coarse clock tick");
        AdvanceZoomTransition(1090.0);
        Check(std::abs(LogFovProjection(fixture.Value()) -
            (LogFovProjection(70.0f) + LogFovProjection(15.0f)) * 0.5) < 0.000001,
            "delayed worker updates preserve elapsed-time easing");
        AdvanceZoomTransition(1180.0);
        Check(fixture.Value() == 15.0f && !g_zoom.transitionActive,
            "transition finishes exactly at its configured duration after skipped updates");

        fixture.Value(15.0f);
        g_zoom.displayedValue = 15.0f;
        StartZoomTransition(g_zoom, 15.0005f, 2000.0);
        AdvanceZoomTransition(2180.0);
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
        g_zoom.transitionReferenceDistance = ZoomTransitionReferenceDistance(70.0f, 30.0f);
        g_zoomRestorePending = false;
        StartZoomTransition(g_zoom, 30.0f, 2000.0);
        const float expectedTapFov = InterpolateZoomFov(g_zoom, 20.0);
        FinishReleasedZoomPress(press.releasedAfterMs);
        Check(fixture.Value() == expectedTapFov && g_zoom.restoring &&
            g_zoom.transitionStartValue == expectedTapFov,
            "the queued tap applies its portion of Zoom easing and immediately starts restoration");
        AdvanceZoomTransition(g_zoom.transitionStartedAt + 80.0);
        Check(fixture.Value() == 70.0f && !g_zoom.active, "the queued tap returns to the original FOV");
        g_zoomConfig.transitionDurationMs = previousDuration;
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

int main()
{
    try
    {
        g_gameModuleBase = 0x10000000; // Synthetic profile; no game addresses are accessed.
        g_supportedBuild = true;
        TestToolkitConfig();
        TestMenuIniEdit();
        TestMenuEditor();
        TestMenuKeyboardInput();
        TestCameraRotationSmoothing();
        TestCameraTurnFilterLifecycle();
        TestCameraHookRollback();
        TestDuplicateZoomSensitivityScalingStrength();
        TestMenuBlur();
        TestFpsCounterConfig();
        TestFpsCounterPresentation();
        TestFpsCounterShutdown();
        TestFpsHookSafety();
        TestScreenInput();
        TestZoomTransitionInterpolation();
        TestZoomMouseSensitivityInterpolation();
        TestZoomSensitivityRestoration();
        TestSensitivityScanBatchBoundaries();
        TestPreparedZoomSensitivityBinding();
        TestPreparedZoomSensitivityRetry();
        TestZoomSensitivityRestorationAfterFovReplacement();
        TestZoomSensitivityOwnerReplacementPreserved();
        TestZoomSensitivityOptionsBindingReplacementStopsUpdates();
        TestZoomSensitivityInvalidatedDetachedTargetRetiresRestore();
        TestZoomSensitivityRestorationWhenFovIsUnreadable();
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
        TestDeepZoomTransitionTiming();
        {
            // Exercise the game's message path without installing any desktop
            // hook or injecting input into the user's applications.
            for (const UINT type : { WM_MOUSEWHEEL, WM_POINTERWHEEL })
            {
                InterlockedExchange(&g_rawWheelInputActive, 0);
                ClearZoomWheelInput();
                MSG message{};
                message.message = type;
                message.wParam = MAKEWPARAM(7, static_cast<WORD>(-WHEEL_DELTA));
                message.lParam = MAKELPARAM(100, 200);
                Check(!FilterZoomWheelMessage(message, false) && message.message == type &&
                    message.lParam == MAKELPARAM(100, 200) && g_pendingZoomWheel == 0,
                    "inactive Zoom/focus loss preserves wheel input");
                Check(FilterZoomWheelMessage(message, true) && message.message == WM_NULL &&
                    message.wParam == 0 && message.lParam == 0 && g_pendingZoomWheel == -WHEEL_DELTA,
                    "mouse and pointer wheel messages forward signed delta and suppress gameplay message");

                ClearZoomWheelInput();
                message.message = type;
                message.wParam = MAKEWPARAM(7, 30);
                Check(FilterZoomWheelMessage(message, true) && g_pendingZoomWheel == 30,
                    "high resolution wheel retains partial ticks");
                CaptureRawWheel(30);
                Check(g_pendingZoomWheel == 30, "message then Raw Input counts the first tick once");
                message.message = type;
                message.wParam = MAKEWPARAM(7, 30);
                Check(FilterZoomWheelMessage(message, true) && g_pendingZoomWheel == 30,
                    "Raw Input remains authoritative for subsequent messages");
                CaptureRawWheel(-30);
                Check(g_pendingZoomWheel == 0, "subsequent raw delta retains its sign");

                InterlockedExchange(&g_rawWheelInputActive, 0);
                ClearZoomWheelInput();
                message.message = type;
                message.wParam = MAKEWPARAM(7, 0);
                Check(!FilterZoomWheelMessage(message, true) && message.message == type && g_pendingZoomWheel == 0,
                    "zero wheel delta is left untouched");
                message.message = WM_MOUSEMOVE;
                message.wParam = MAKEWPARAM(7, WHEEL_DELTA);
                Check(!FilterZoomWheelMessage(message, true) && message.message == WM_MOUSEMOVE && g_pendingZoomWheel == 0,
                    "cursor motion is never captured by wheel filter");
            }
        }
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
        std::puts("FOV discovery tests passed: unique/multiple/missing/timeout, object identity, protected memory, CAS/restore, pending input and local wheel messages.");
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "FOV discovery test failed: %s\n", error.what());
        return 1;
    }
}
