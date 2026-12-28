#pragma once

#include <memory>
#include <sstream>
#include "PackSelection.h"

namespace clientmenu::skin
{
    struct Texture
    {
        UINT width{}, height{};
        std::vector<BYTE> pixels;
    };

    // Resolve only the saved selection. Never use a recently modified skin,
    // a different profile or a resource pack as a proxy for the local player.
    inline std::wstring Selection(const std::string& options)
    {
        std::istringstream input(options);
        std::string line, id;
        constexpr std::string_view prefix = "game_skintypefull:";
        while (std::getline(input, line))
        {
            if (line.compare(0, prefix.size(), prefix) != 0) continue;
            if (!id.empty() || line.size() > 200) return {};
            id = line.substr(prefix.size());
            if (!id.empty() && id.back() == '\r') id.pop_back();
            if (id.size() <= 37 || id[36] != '_') return {};
        }
        return std::wstring(packs::Decode(id));
    }

    // Copies retain the whole verified branch while the scan visits siblings.
    class Folder
    {
        std::wstring path;
        std::vector<std::shared_ptr<winrt::handle>> held;

        std::wstring ChildPath(const std::wstring& name) const
        {
            if (name.empty() || name.back() == L'.' || name.back() == L' ' ||
                name.find_first_of(L"/\\:") != std::wstring::npos || name.find(L'\0') != std::wstring::npos)
                throw std::runtime_error("Invalid skin path");
            return path + L"\\" + name;
        }

    public:
        explicit Folder(const std::wstring& root) : path(packs::LocalVolume(root))
        {
            held.push_back(std::make_shared<winrt::handle>(packs::HoldDirectory(path)));
            path.pop_back(); // LocalVolume ends in a backslash.
            size_t start = 3;
            for (;;)
            {
                const auto end = root.find(L'\\', start);
                Enter(root.substr(start, end - start));
                if (end == std::wstring::npos) break;
                start = end + 1;
            }
        }

        bool Enter(const std::wstring& name, bool optional = false)
        {
            auto next = ChildPath(name);
            auto directory = packs::HoldDirectory(next, optional);
            if (!directory) return false;
            held.push_back(std::make_shared<winrt::handle>(std::move(directory)));
            path = std::move(next);
            return true;
        }

        template<class Visit>
        void Enumerate(int& remaining, Visit visit) const
        {
            WIN32_FIND_DATAW entry{};
            const auto search = FindFirstFileW((path + L"\\*").c_str(), &entry);
            if (search == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot list skin folders");
            struct Search { HANDLE value; ~Search() { FindClose(value); } } guard{search};
            do
            {
                if (--remaining < 0) throw std::runtime_error("Too many skin folders");
                if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && entry.cFileName[0] != L'.')
                    visit(entry.cFileName);
            } while (FindNextFileW(search, &entry));
            if (GetLastError() != ERROR_NO_MORE_FILES) throw std::runtime_error("Incomplete skin folder scan");
        }

        std::optional<std::string> Read(const std::wstring& name, DWORD limit = 256 * 1024) const
        {
            packs::FileIdentity identity;
            return packs::ReadFileBytes(ChildPath(name), limit, &identity);
        }
    };

    inline std::optional<std::string> Resolve(const Folder& directory, const std::wstring& id)
    {
        using namespace packs;
        const auto manifest = directory.Read(L"manifest.json");
        if (!manifest) return {};
        const auto pack = json::JsonObject::Parse(Decode(*manifest));
        const auto header = pack.GetNamedObject(L"header");
        if (Identity(Text(header.GetNamedString(L"uuid"))) != Identity(id.substr(0,36))) return {};
        const auto modules = pack.GetNamedArray(L"modules");
        if (modules.Size() != 1 || modules.GetObjectAt(0).GetNamedString(L"type") != L"skin_pack") return {};
        const auto data = directory.Read(L"skins.json");
        if (!data) return {};
        const auto skins = json::JsonObject::Parse(Decode(*data)).GetNamedArray(L"skins");
        if (skins.Size() > 256) return {};
        Text result;
        for (const auto& entry : skins)
        {
            const auto item = entry.GetObject();
            if (Text(item.GetNamedString(L"localization_name")) != id.substr(37)) continue;
            const auto geometry = item.GetNamedString(L"geometry");
            if (geometry != L"geometry.humanoid.custom" && geometry != L"geometry.humanoid.customSlim") return {};
            const Text file(item.GetNamedString(L"texture"));
            // Restrict input to a simple PNG name in this exact folder.
            if (!result.empty() || file.size() < 5 || file.size() > 100 || file == L"dummy.png" ||
                file.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 _-.") != Text::npos ||
                file.find(L'.') != file.size()-4 || _wcsicmp(file.c_str()+file.size()-4, L".png")) return {};
            result = file;
        }
        if (result.empty()) return {};
        return directory.Read(result, 512 * 1024);
    }

    inline Texture DecodeTexture(std::string bytes)
    {
        if (bytes.empty()) return {};
        winrt::com_ptr<IWICImagingFactory> factory;
        winrt::check_hresult(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(factory.put())));
        winrt::com_ptr<IWICStream> stream;
        winrt::check_hresult(factory->CreateStream(stream.put()));
        winrt::check_hresult(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(bytes.data()), DWORD(bytes.size())));
        winrt::com_ptr<IWICBitmapDecoder> decoder;
        winrt::check_hresult(CoCreateInstance(CLSID_WICPngDecoder, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(decoder.put())));
        winrt::check_hresult(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
        winrt::com_ptr<IWICBitmapFrameDecode> frame;
        winrt::check_hresult(decoder->GetFrame(0, frame.put()));
        Texture result;
        winrt::check_hresult(frame->GetSize(&result.width, &result.height));
        if ((result.width != 64 && result.width != 128) ||
            (result.height != result.width && result.height * 2 != result.width)) return {};
        winrt::com_ptr<IWICBitmapSource> source;
        winrt::check_hresult(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, frame.get(), source.put()));
        result.pixels.resize(result.width * result.height * 4);
        winrt::check_hresult(source->CopyPixels(nullptr, result.width * 4, UINT(result.pixels.size()), result.pixels.data()));
        return result;
    }

    inline std::wstring InstalledPack()
    {
        // Use the physical process image location, independent of package aliases.
        wchar_t image[MAX_PATH]{};
        DWORD length = MAX_PATH;
        if (!QueryFullProcessImageNameW(GetCurrentProcess(), 0, image, &length)) return {};
        const std::wstring path(image, length);
        const auto slash = path.find_last_of(L'\\');
        if (slash == std::wstring::npos) return {};
        return path.substr(0, slash) + L"\\data\\skin_packs\\vanilla";
    }

    inline Texture Load(const std::wstring& roaming, const std::wstring& vanilla) noexcept
    try
    {
        using namespace packs;
        Apartment apartment;
        Folder users(roaming + L"\\Minecraft Bedrock\\Users");
        std::optional<Folder> profile, settings;
        int profiles = 128;
        users.Enumerate(profiles, [&](const wchar_t* name) {
            if (!_wcsicmp(name, L"Shared")) return;
            auto candidate = users;
            candidate.Enter(name);
            if (!candidate.Enter(L"games", true) || !candidate.Enter(L"com.mojang", true)) return;
            auto config = candidate;
            if (!config.Enter(L"minecraftpe", true)) return;
            if (profile) throw std::runtime_error("Ambiguous skin profile");
            profile = std::move(candidate);
            settings = std::move(config);
        });
        if (!settings) return {};
        const auto options = settings->Read(L"options.txt");
        if (!options) return {};
        const auto id = Selection(*options);
        if (id.empty()) return {};
        auto bytes = Resolve(Folder(vanilla), id);
        if (!bytes)
        {
            int remaining = 128;
            const auto scan = [&](Folder folder, const wchar_t* name)
            {
                if (!folder.Enter(name, true)) return;
                folder.Enumerate(remaining, [&](const wchar_t* entry) {
                    auto pack = folder;
                    pack.Enter(entry);
                    auto candidate = Resolve(pack, id);
                    if (!candidate) return;
                    if (bytes) throw std::runtime_error("Ambiguous skin pack");
                    bytes = std::move(candidate);
                });
            };
            auto shared = users;
            if (shared.Enter(L"Shared", true) && shared.Enter(L"games", true) && shared.Enter(L"com.mojang", true))
            {
                scan(shared, L"skin_packs");
                scan(shared, L"development_skin_packs");
            }
            scan(*profile, L"custom_skins");
        }
        return bytes ? DecodeTexture(std::move(*bytes)) : Texture{};
    }
    catch (...) { return {}; } // An unresolved portrait clears any previous skin.
}
