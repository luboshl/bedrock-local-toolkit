#pragma once

#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <string>
#include <vector>

namespace packs
{
    // The discovery pass only enumerates shared unpacked packs.
    inline bool Directory(const std::wstring& path)
    {
        const auto attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
            !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
    }

    struct Inventory
    {
        std::vector<std::wstring> rows{L"Shared pack folders"};
        std::vector<std::wstring> manifests;
        bool complete = false;
    };

    inline Inventory Discover(std::wstring root, decltype(&FindNextFileW) findNext = FindNextFileW)
    {
        Inventory result;
        auto& rows = result.rows;
        const auto incomplete = [&](const wchar_t* reason = L"Pack scan incomplete   /   Reopen to retry") {
            rows.emplace_back(reason);
            return std::move(result);
        };
        for (auto component : {L"Minecraft Bedrock", L"Users", L"Shared", L"games", L"com.mojang"})
        {
            root += L"\\";
            root += component;
            if (!Directory(root)) return incomplete(L"Shared pack folders unavailable");
        }
        // Bound filesystem work per opening even if the directory contains junk.
        int remaining = 256;
        for (auto category : {L"resource_packs", L"development_resource_packs"})
        {
            const auto directory = root + L"\\" + category;
            const auto attributes = GetFileAttributesW(directory.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES)
            {
                if (GetLastError() == ERROR_FILE_NOT_FOUND) continue;
                return incomplete();
            }
            if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            WIN32_FIND_DATAW entry{};
            HANDLE search = FindFirstFileW((directory + L"\\*").c_str(), &entry);
            if (search == INVALID_HANDLE_VALUE)
            {
                if (GetLastError() == ERROR_FILE_NOT_FOUND) continue;
                return incomplete();
            }
            do
            {
                if (--remaining <= 0) break;
                if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                    (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || entry.cFileName[0] == L'.') continue;
                WIN32_FILE_ATTRIBUTE_DATA manifest{};
                const auto path = directory + L"\\" + entry.cFileName + L"\\manifest.json";
                if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &manifest))
                {
                    if (GetLastError() == ERROR_FILE_NOT_FOUND) continue;
                    FindClose(search);
                    return incomplete();
                }
                if (!(manifest.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
                    (manifest.nFileSizeHigh || manifest.nFileSizeLow))
                {
                    result.manifests.push_back(path);
                    rows.emplace_back(std::wstring(category[0] == L'd' ? L"Development folder / " : L"Resource folder / ") + entry.cFileName);
                }
            } while (findNext(search, &entry));
            const auto error = GetLastError();
            FindClose(search);
            if (remaining <= 0) return incomplete(L"Scan limit reached");
            if (error != ERROR_NO_MORE_FILES) return incomplete();
        }
        std::sort(rows.begin() + 1, rows.end());
        if (rows.size() == 1) rows.emplace_back(L"No unpacked resource packs found");
        result.complete = true;
        return result;
    }

    inline std::wstring Roaming()
    {
        PWSTR roaming = nullptr;
        const auto hr = SHGetKnownFolderPath(FOLDERID_RoamingAppData,
            KF_FLAG_NO_PACKAGE_REDIRECTION, nullptr, &roaming);
        const std::wstring root = SUCCEEDED(hr) && roaming ? roaming : L"";
        CoTaskMemFree(roaming);
        return root;
    }
}
