#pragma once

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

    inline std::wstring Resolve(const std::wstring& directory, const std::wstring& id)
    {
        using namespace packs;
        const auto manifest = ReadFileBytes(directory + L"\\manifest.json");
        if (!manifest) return {};
        const auto pack = json::JsonObject::Parse(Decode(*manifest));
        const auto header = pack.GetNamedObject(L"header");
        if (Identity(Text(header.GetNamedString(L"uuid"))) != Identity(id.substr(0,36))) return {};
        const auto modules = pack.GetNamedArray(L"modules");
        if (modules.Size() != 1 || modules.GetObjectAt(0).GetNamedString(L"type") != L"skin_pack") return {};
        const auto data = ReadFileBytes(directory + L"\\skins.json");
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
            result = directory + L"\\" + file;
        }
        return result;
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

    inline Texture Load(const std::wstring& roaming, const std::wstring& vanilla)
    {
        using namespace packs;
        Apartment apartment;
        const auto base = roaming + L"\\Minecraft Bedrock";
        const auto users = base + L"\\Users";
        if (!Directory(base) || !Directory(users)) return {};
        const auto profile = ProfileFile(users);
        if (profile.empty()) return {};
        ProfileScope scope(profile);
        const auto path = scope.file.substr(0, scope.file.find_last_of(L'\\') + 1);
        const auto options = ReadFileBytes(path + L"options.txt");
        if (!options) return {};
        const auto id = Selection(*options);
        if (id.empty()) return {};
        auto file = Resolve(vanilla, id);
        if (file.empty())
        {
            const auto shared = users + L"\\Shared";
            const auto games = shared + L"\\games";
            const auto root = games + L"\\com.mojang";
            if (!Directory(shared) || !Directory(games) || !Directory(root)) return {};
            int remaining = 128;
            for (const auto& folder : {root + L"\\skin_packs", root + L"\\development_skin_packs",
                path.substr(0, path.size() - std::wstring_view(L"minecraftpe\\").size()) + L"custom_skins"})
            {
                if (!Directory(folder)) continue;
                WIN32_FIND_DATAW entry{};
                auto search = FindFirstFileW((folder + L"\\*").c_str(), &entry);
                if (search == INVALID_HANDLE_VALUE) continue;
                struct Search { HANDLE value; ~Search() { FindClose(value); } } guard{search};
                do
                {
                    if (--remaining < 0) return {};
                    if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                        (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || entry.cFileName[0] == L'.') continue;
                    const auto candidate = Resolve(folder + L"\\" + entry.cFileName, id);
                    if (candidate.empty()) continue;
                    if (!file.empty()) return {};
                    file = candidate;
                } while (FindNextFileW(search, &entry));
                if (GetLastError() != ERROR_NO_MORE_FILES) return {};
            }
        }
        if (file.empty()) return {};
        return DecodeTexture(ReadFileBytes(file, 512 * 1024).value_or(""));
    }
}
