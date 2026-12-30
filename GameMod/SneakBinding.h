#pragma once

#include <windows.h>
#include <shlobj.h>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")

#include <algorithm>
#include <charconv>
#include <string>
#include <string_view>

namespace sneak
{
    enum class Problem { None, Missing, Unreadable, Invalid, ToggleCrouch, Profiles, NoMatch };

    struct Binding
    {
        int key = 0;
        Problem problem = Problem::Missing;
    };

    // Bedrock saves separate layouts for normal and full keyboard gameplay.
    // These are Windows virtual keys. A mouse button, an unbound key or
    // ambiguous settings cannot safely identify one keyboard hold.
    inline Binding KeyboardBinding(std::string_view options)
    {
        struct Field
        {
            std::string_view value;
            bool seen = false;
            bool duplicate = false;
        };
        Field mode, toggle, keys[2];
        while (!options.empty())
        {
            const auto end = options.find('\n');
            auto line = options.substr(0, end);
            options.remove_prefix(end == options.npos ? options.size() : end + 1);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            const auto colon = line.find(':');
            if (colon == line.npos) continue;
            const auto name = line.substr(0, colon);
            auto* field = name == "ctrl_fullkeyboardgameplay" ? &mode :
                name == "ctrl_togglecrouch_mouse" ? &toggle :
                name == "keyboard_type_0_key.sneak" ? &keys[0] :
                name == "keyboard_type_1_key.sneak" ? &keys[1] : nullptr;
            if (!field) continue;
            field->duplicate = field->seen;
            field->seen = true;
            field->value = line.substr(colon + 1);
        }
        constexpr Binding invalid{0, Problem::Invalid};
        if (mode.duplicate || (mode.value != "0" && mode.value != "1") || toggle.duplicate) return invalid;
        // A simulated hold cannot release a toggle owned by the game.
        if (toggle.value == "1") return {0, Problem::ToggleCrouch};
        if (toggle.value != "0") return invalid;
        const auto& active = keys[mode.value == "1"];
        const auto key = active.value;
        if (active.duplicate || key.empty()) return invalid;
        int vk = 0;
        const auto end = key.data() + key.size();
        const auto result = std::from_chars(key.data(), end, vk);
        if (result.ec != std::errc{} || result.ptr != end || vk < VK_BACK || vk > 0xfe ||
            vk == VK_ESCAPE || vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
            vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS) return invalid;
        if (vk == VK_LSHIFT || vk == VK_RSHIFT) vk = VK_SHIFT;
        if (vk == VK_LCONTROL || vk == VK_RCONTROL) vk = VK_CONTROL;
        return MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX) ? Binding{vk, Problem::None} : invalid;
    }

    inline Binding ReadBinding(const std::wstring& path)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            const auto error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return {};
            return {0, Problem::Unreadable};
        }
        LARGE_INTEGER size{};
        DWORD bytes = 0;
        std::string data;
        if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= 1024 * 1024)
        {
            data.resize(size_t(size.QuadPart));
            if (!ReadFile(file, data.data(), DWORD(data.size()), &bytes, nullptr)) bytes = 0;
        }
        CloseHandle(file);
        return bytes && bytes == data.size() ? KeyboardBinding(data) : Binding{0, Problem::Unreadable};
    }

    // Only compare the game's string with paths constructed from enumerated
    // profile directories. Never open a path supplied by a native object.
    inline bool SameOptionsPath(std::wstring live, const std::wstring& candidate)
    {
        std::replace(live.begin(), live.end(), L'/', L'\\');
        return live.size() == candidate.size() &&
            CompareStringOrdinal(live.data(), int(live.size()), candidate.data(), int(candidate.size()), TRUE) == CSTR_EQUAL;
    }

    template<typename Read>
    std::wstring ReadNativePath(uintptr_t address, Read read)
    {
        // MSVC string consumed by the Options load and save methods on v26.71.
        struct Path { uintptr_t data, padding, size, capacity; };
        Path path{};
        if (!address || address > UINTPTR_MAX - sizeof(path) || !read(address, &path, sizeof(path)) ||
            path.size < 16 || path.size > 4096 || path.capacity < path.size || path.capacity > 8192) return {};
        std::string bytes(path.size + 1, '\0');
        if (!read(path.data, bytes.data(), bytes.size()) || bytes.find('\0') != path.size) return {};
        std::wstring live(path.size, L'\0');
        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), int(path.size),
            live.data(), int(live.size()));
        if (!length) return {};
        live.resize(length);
        return live;
    }

    template<typename Read>
    std::wstring ReadOptionsPath(uintptr_t options, Read read)
    {
        if (!options || options > UINTPTR_MAX - 0x1A90) return {};
        return ReadNativePath(options + 0x1A70, read);
    }

    // Only the background settings reader performs file IO. Never choose an
    // account by directory order or recency, or report its path in diagnostics.
    inline Binding LoadBinding(const std::wstring& users, const std::wstring& live = {})
    {
        WIN32_FIND_DATAW entry{};
        HANDLE search = FindFirstFileW((users + L"\\*").c_str(), &entry);
        if (search == INVALID_HANDLE_VALUE) return {};
        Binding binding;
        do
        {
            if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                entry.cFileName[0] == L'.' || !_wcsicmp(entry.cFileName, L"Shared")) continue;
            const auto path = users + L"\\" + entry.cFileName + L"\\games\\com.mojang\\minecraftpe\\options.txt";
            if (!live.empty() && !SameOptionsPath(live, path)) continue;
            const auto candidate = ReadBinding(path);
            if (candidate.problem == Problem::Missing) continue;
            if (!candidate.key || (binding.key && binding.key != candidate.key))
            {
                FindClose(search);
                return candidate.key ? Binding{0, Problem::Profiles} : candidate;
            }
            binding = candidate;
        } while (FindNextFileW(search, &entry));
        const auto error = GetLastError();
        FindClose(search);
        if (error != ERROR_NO_MORE_FILES) return {0, Problem::Unreadable};
        if (!live.empty() && !binding.key) return {0, Problem::NoMatch};
        return binding;
    }

    inline Binding LoadCurrentBinding(const std::wstring& live)
    {
        // Resolve the user's actual roaming folder from the packaged game,
        // independently of the launcher's inherited environment.
        PWSTR roaming = nullptr;
        const auto hr = SHGetKnownFolderPath(FOLDERID_RoamingAppData,
            KF_FLAG_NO_PACKAGE_REDIRECTION, nullptr, &roaming);
        const std::wstring root = SUCCEEDED(hr) && roaming ? roaming : L"";
        CoTaskMemFree(roaming);
        return root.empty() ? Binding{} : LoadBinding(root + L"\\Minecraft Bedrock\\Users", live);
    }
}
