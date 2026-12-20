#pragma once

#include <windows.h>
#include <charconv>
#include <string>
#include <string_view>

namespace sneak
{
    // Bedrock saves separate layouts for normal and full keyboard gameplay.
    // These are Windows virtual keys. A mouse button, an unbound key or
    // ambiguous settings cannot safely identify one keyboard hold.
    inline int KeyboardBinding(std::string_view options)
    {
        std::string_view mode, keys[2];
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
                name == "keyboard_type_0_key.sneak" ? &keys[0] :
                name == "keyboard_type_1_key.sneak" ? &keys[1] : nullptr;
            if (!field) continue;
            if (!field->empty() || colon + 1 == line.size()) return 0;
            *field = line.substr(colon + 1);
        }
        if (mode != "0" && mode != "1") return 0;
        const auto key = keys[mode == "1"];
        if (key.empty()) return 0;
        int vk = 0;
        const auto end = key.data() + key.size();
        const auto result = std::from_chars(key.data(), end, vk);
        if (result.ec != std::errc{} || result.ptr != end || vk < VK_BACK || vk > 0xfe ||
            vk == VK_ESCAPE || vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
            vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS) return 0;
        if (vk == VK_LSHIFT || vk == VK_RSHIFT) vk = VK_SHIFT;
        if (vk == VK_LCONTROL || vk == VK_RCONTROL) vk = VK_CONTROL;
        return MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX) ? vk : 0;
    }

    inline int ReadBinding(const std::wstring& path)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE) return 0;
        LARGE_INTEGER size{};
        DWORD bytes = 0;
        std::string data;
        if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= 1024 * 1024)
        {
            data.resize(size_t(size.QuadPart));
            if (!ReadFile(file, data.data(), DWORD(data.size()), &bytes, nullptr)) bytes = 0;
        }
        CloseHandle(file);
        return bytes && bytes == data.size() ? KeyboardBinding(data) : 0;
    }

    // Only the background settings reader performs file IO. Never choose an
    // account by directory order or recency, or report its path in diagnostics.
    inline int LoadBinding(const std::wstring& users)
    {
        WIN32_FIND_DATAW entry{};
        HANDLE search = FindFirstFileW((users + L"\\*").c_str(), &entry);
        if (search == INVALID_HANDLE_VALUE) return 0;
        int binding = 0;
        do
        {
            if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                entry.cFileName[0] == L'.' || !_wcsicmp(entry.cFileName, L"Shared")) continue;
            const auto path = users + L"\\" + entry.cFileName + L"\\games\\com.mojang\\minecraftpe\\options.txt";
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES &&
                (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND)) continue;
            const int key = ReadBinding(path);
            if (!key || (binding && binding != key))
            {
                FindClose(search);
                return 0;
            }
            binding = key;
        } while (FindNextFileW(search, &entry));
        const auto error = GetLastError();
        FindClose(search);
        return error == ERROR_NO_MORE_FILES ? binding : 0;
    }

    inline int LoadBinding()
    {
        wchar_t appData[MAX_PATH]{};
        const auto count = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
        return count && count < MAX_PATH ? LoadBinding(std::wstring(appData) + L"\\Minecraft Bedrock\\Users") : 0;
    }
}
