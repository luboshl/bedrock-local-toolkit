#pragma once

#include <windows.h>
#include <cwchar>
#include <initializer_list>
#include <string>

namespace toolkitfont
{
    inline HFONT Create(HDC dc, int fontSize)
    {
        for (const wchar_t* face : {L"Minecraftia", L"Mojangles"})
        {
            HFONT font = CreateFontW(-fontSize, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY,
                DEFAULT_PITCH, face);
            if (font == nullptr) continue;
            HGDIOBJ old = SelectObject(dc, font);
            wchar_t actual[LF_FACESIZE]{};
            GetTextFaceW(dc, LF_FACESIZE, actual);
            SelectObject(dc, old);
            if (_wcsicmp(actual, face) == 0) return font;
            DeleteObject(font);
        }
        return nullptr;
    }

    inline std::wstring GameAssetPath(const wchar_t* relative)
    {
        wchar_t path[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
        if (length == 0 || length >= MAX_PATH) return {};
        const std::wstring gamePath(path, length);
        const size_t separator = gamePath.find_last_of(L"\\/");
        if (separator == std::wstring::npos) return {};
        return gamePath.substr(0, separator + 1) + relative;
    }

    inline void LoadGameFont(std::wstring& registeredPath)
    {
        const auto fontPath = GameAssetPath(L"data\\fonts\\Mojangles.ttf");
        if (!fontPath.empty() && AddFontResourceExW(fontPath.c_str(), FR_PRIVATE, nullptr) != 0)
            registeredPath = fontPath;
    }
}
