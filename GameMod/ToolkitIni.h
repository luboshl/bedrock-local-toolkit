#pragma once

#include <windows.h>
#include <climits>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

namespace toolkitini
{
    inline std::wstring TrimWhitespace(const std::wstring& text)
    {
        const size_t first = text.find_first_not_of(L" \t\r\n");
        if (first == std::wstring::npos)
        {
            return {};
        }

        const size_t last = text.find_last_not_of(L" \t\r\n");
        return text.substr(first, last - first + 1);
    }

    inline bool ReadUtf8BomConfig(const std::wstring& path, std::wstring& config)
    {
        std::ifstream file(path, std::ios::binary);
        char bom[3]{};
        if (!file.read(bom, sizeof(bom)) || std::memcmp(bom, "\xEF\xBB\xBF", sizeof(bom)) != 0)
            return true;

        const std::string bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        if (bytes.empty()) return true;
        if (bytes.size() > INT_MAX) return false;
        const int size = static_cast<int>(bytes.size());
        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), size, nullptr, 0);
        if (length == 0) return false;
        config.resize(length);
        return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), size, config.data(), length) == length;
    }

    inline bool ReadDecodedConfigValue(const std::wstring& config, const wchar_t* section, const wchar_t* key,
        std::wstring& value)
    {
        std::wistringstream stream(config);
        bool inSection = false;
        for (std::wstring line; std::getline(stream, line);)
        {
            line = TrimWhitespace(line);
            if (line.empty() || line.front() == L';' || line.front() == L'#') continue;
            if (line.front() == L'[' && line.back() == L']')
            {
                inSection = _wcsicmp(TrimWhitespace(line.substr(1, line.size() - 2)).c_str(), section) == 0;
                continue;
            }
            const size_t separator = line.find(L'=');
            if (inSection && separator != std::wstring::npos &&
                _wcsicmp(TrimWhitespace(line.substr(0, separator)).c_str(), key) == 0)
            {
                value = TrimWhitespace(line.substr(separator + 1));
                return true;
            }
        }
        return false;
    }

    // The Windows profile writer handles ANSI and UTF-16. UTF-8 BOM files need
    // a byte-preserving edit so unrelated Unicode text and line endings survive.
    inline bool EditUtf8Value(std::string& bytes, const wchar_t* section, const wchar_t* key,
        const wchar_t* value)
    {
        auto toAscii = [](const wchar_t* text)
        {
            std::string result;
            for (; *text; ++text)
            {
                if (*text < 32 || *text > 126) return std::string{};
                result.push_back(static_cast<char>(*text));
            }
            return result;
        };
        const auto sectionName = toAscii(section), keyName = toAscii(key), newValue = toAscii(value);
        if (sectionName.empty() || keyName.empty() || (*value && newValue.empty())) return false;
        auto trim = [](const std::string& text)
        {
            auto first = text.find_first_not_of(" \t");
            return first == std::string::npos ? std::string{} : text.substr(first, text.find_last_not_of(" \t") - first + 1);
        };
        bool inside = false, found = false;
        size_t insertion = std::string::npos;
        const std::string newline = bytes.find("\r\n") == std::string::npos ? "\n" : "\r\n";
        for (size_t start = 3; start < bytes.size();)
        {
            const auto eol = bytes.find_first_of("\r\n", start);
            const auto end = eol == std::string::npos ? bytes.size() : eol;
            const auto line = trim(bytes.substr(start, end - start));
            if (line.size() >= 2 && line.front() == '[' && line.back() == ']')
            {
                if (inside && insertion == std::string::npos) insertion = start;
                inside = !_stricmp(trim(line.substr(1, line.size()-2)).c_str(), sectionName.c_str());
            }
            else if (inside)
            {
                const auto eq = bytes.find('=', start);
                if (eq < end && !_stricmp(trim(bytes.substr(start, eq-start)).c_str(), keyName.c_str()))
                {
                    auto lo = eq + 1, hi = end;
                    while (lo < hi && (bytes[lo] == ' ' || bytes[lo] == '\t')) ++lo;
                    while (hi > lo && (bytes[hi-1] == ' ' || bytes[hi-1] == '\t')) --hi;
                    bytes.replace(lo, hi-lo, newValue);
                    found = true;
                    break;
                }
            }
            start = end;
            while (start < bytes.size() && (bytes[start] == '\r' || bytes[start] == '\n')) ++start;
        }
        if (!found)
        {
            if (insertion == std::string::npos)
            {
                if (bytes.size() > 3 && bytes.back() != '\n' && bytes.back() != '\r') bytes += newline;
                if (!inside) bytes += "[" + sectionName + "]" + newline;
                insertion = bytes.size();
            }
            bytes.insert(insertion, keyName + "=" + newValue + newline);
        }
        return true;
    }

    struct Edit
    {
        const wchar_t* section;
        const wchar_t* key;
        std::wstring value;
    };

    // Apply the entire reset or migration to one candidate. A failed
    // validation or simultaneous edit must leave the original intact.
    inline bool SaveValues(const std::wstring& path, const std::vector<Edit>& edits,
        const std::function<bool(const std::wstring&)>& validate = {})
    {
        if (path.empty()) return false;
        const bool missing = GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES &&
            GetLastError() == ERROR_FILE_NOT_FOUND;
        std::ifstream original(path, std::ios::binary);
        if (!original && !missing) return false;
        const std::string previous{std::istreambuf_iterator<char>(original), std::istreambuf_iterator<char>()};
        if (original.bad()) return false;
        original.close();
        const bool utf8 = previous.compare(0, 3, "\xEF\xBB\xBF") == 0;
        if (edits.empty()) return false;
        if (!utf8 && !validate && edits.size() == 1)
        {
            const auto& edit = edits.front();
            return WritePrivateProfileStringW(edit.section, edit.key, edit.value.c_str(), path.c_str()) != FALSE;
        }

        // Validate the actual edited file before committing it. A background
        // refresh may still be waiting to deliver other changes to the worker.
        auto bytes = previous;
        if (utf8)
            for (const auto& edit : edits)
                if (!EditUtf8Value(bytes, edit.section, edit.key, edit.value.c_str())) return false;
        const auto slash = path.find_last_of(L"\\/");
        if (slash == std::wstring::npos) return false;
        wchar_t temporary[MAX_PATH]{};
        if (!GetTempFileNameW(path.substr(0, slash + 1).c_str(), L"blt", 0, temporary)) return false;
        bool saved = false;
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            output.write(bytes.data(), bytes.size());
            output.close();
            bool ready = bool(output);
            if (!utf8)
                for (const auto& edit : edits)
                    ready = ready && WritePrivateProfileStringW(edit.section, edit.key, edit.value.c_str(), temporary);
            if (ready && (!validate || validate(temporary)))
            {
                if (missing) saved = MoveFileW(temporary, path.c_str()) != FALSE;
                else
                {
                    std::ifstream current(path, std::ios::binary);
                    const std::string latest{std::istreambuf_iterator<char>(current), std::istreambuf_iterator<char>()};
                    const bool matches = current.is_open() && !current.bad() && latest == previous;
                    current.close();
                    if (matches) saved = ReplaceFileW(path.c_str(), temporary, nullptr, 0, nullptr, nullptr) != FALSE;
                }
            }
        }
        if (!saved) DeleteFileW(temporary);
        return saved;
    }

    inline bool SaveValue(const std::wstring& path, const wchar_t* section, const wchar_t* key,
        const wchar_t* value, const std::function<bool(const std::wstring&)>& validate = {})
    {
        return SaveValues(path, {{section, key, value}}, validate);
    }

}
