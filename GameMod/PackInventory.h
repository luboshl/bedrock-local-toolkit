#pragma once

#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <string>
#include <vector>

namespace packs
{
    // Only shared unpacked packs are in scope. Never enumerate player profiles,
    // open worlds, parse untrusted archives or change Minecraft's selection.
    inline bool Directory(const std::wstring& path)
    {
        const auto attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
            !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
    }

    inline std::vector<std::wstring> Discover(std::wstring root)
    {
        std::vector<std::wstring> rows{L"Live switching unavailable"};
        for (auto component : {L"Minecraft Bedrock", L"Users", L"Shared", L"games", L"com.mojang"})
        {
            root += L"\\";
            root += component;
            if (!Directory(root)) return {rows.front(), L"Shared pack folders unavailable"};
        }
        // Bound filesystem work per opening even if the directory contains junk.
        int remaining = 256;
        for (auto category : {L"resource_packs", L"development_resource_packs"})
        {
            const auto directory = root + L"\\" + category;
            if (!Directory(directory)) continue;
            WIN32_FIND_DATAW entry{};
            HANDLE search = FindFirstFileW((directory + L"\\*").c_str(), &entry);
            if (search == INVALID_HANDLE_VALUE) continue;
            do
            {
                if (--remaining <= 0) break;
                if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                    (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || entry.cFileName[0] == L'.') continue;
                WIN32_FILE_ATTRIBUTE_DATA manifest{};
                const auto path = directory + L"\\" + entry.cFileName + L"\\manifest.json";
                if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &manifest) &&
                    !(manifest.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
                    (manifest.nFileSizeHigh || manifest.nFileSizeLow))
                    rows.emplace_back(std::wstring(category[0] == L'd' ? L"Development folder / " : L"Resource folder / ") + entry.cFileName);
            } while (FindNextFileW(search, &entry));
            FindClose(search);
            if (remaining <= 0) break;
        }
        std::sort(rows.begin() + 1, rows.end());
        if (remaining <= 0) rows.emplace_back(L"Scan limit reached");
        else if (rows.size() == 1) rows.emplace_back(L"No unpacked resource packs found");
        return rows;
    }

    inline std::vector<std::wstring> Discover()
    {
        PWSTR roaming = nullptr;
        const auto hr = SHGetKnownFolderPath(FOLDERID_RoamingAppData,
            KF_FLAG_NO_PACKAGE_REDIRECTION, nullptr, &roaming);
        const std::wstring root = SUCCEEDED(hr) && roaming ? roaming : L"";
        CoTaskMemFree(roaming);
        if (root.empty()) return {L"Live switching unavailable", L"Shared pack folders unavailable"};
        return Discover(root);
    }
}
