#pragma once

#include "PackInventory.h"
#include "SneakBinding.h"
#include <roapi.h>
#include <wincodec.h>
#pragma comment(lib, "windowscodecs.lib")
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <cstring>
#include <optional>
#include <set>
#pragma comment(lib, "windowsapp.lib")

namespace packs
{
    namespace json = winrt::Windows::Data::Json;
    using Text = std::wstring;

    struct FileIdentity
    {
        FILE_ID_INFO info{};

        static FileIdentity Read(HANDLE file)
        {
            FileIdentity result;
            if (!GetFileInformationByHandleEx(file, FileIdInfo, &result.info, sizeof(result.info)))
                throw std::runtime_error("File identity unavailable");
            return result;
        }

        bool operator==(const FileIdentity& other) const
        {
            return info.VolumeSerialNumber == other.info.VolumeSerialNumber &&
                !std::memcmp(&info.FileId, &other.info.FileId, sizeof(info.FileId));
        }
    };

    inline Text LocalVolume(const Text& path)
    {
        if (path.size() < 4 || path[1] != L':' || path[2] != L'\\' ||
            path.find_first_of(L"/:", 3) != Text::npos || path.find(L'\0') != Text::npos)
            throw std::runtime_error("Unsupported profile path");
        wchar_t volume[MAX_PATH]{};
        const auto root = path.substr(0, 3);
        if (GetDriveTypeW(root.c_str()) != DRIVE_FIXED ||
            !GetVolumeNameForVolumeMountPointW(root.c_str(), volume, MAX_PATH))
            throw std::runtime_error("Profile volume unavailable");
        return volume;
    }

    inline winrt::handle HoldDirectory(const Text& path, bool optional = false)
    {
        const auto h = CreateFileW(path.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE)
        {
            if (optional && GetLastError() == ERROR_FILE_NOT_FOUND) return {};
            throw std::runtime_error("Profile unavailable");
        }
        winrt::handle directory(h);
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(h, &info) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("Invalid profile directory");
        return directory;
    }

    // Keep the verified local profile stable for the lifetime of a file operation.
    struct ProfileScope
    {
        std::vector<winrt::handle> directories;
        std::vector<FileIdentity> identities;
        Text file;

        explicit ProfileScope(const Text& path) : file(LocalVolume(path))
        {
            size_t start = 3;
            for (;;)
            {
                auto directory = HoldDirectory(file);
                identities.push_back(FileIdentity::Read(directory.get()));
                directories.push_back(std::move(directory));
                const auto end = path.find(L'\\', start);
                const auto component = path.substr(start, end - start);
                if (component.empty() || component.back() == L'.' || component.back() == L' ')
                    throw std::runtime_error("Invalid profile path");
                if (file.back() != L'\\') file += L'\\';
                file += component;
                if (end == Text::npos)
                {
                    if (component != L"global_resource_packs.json") throw std::runtime_error("Invalid selection path");
                    break;
                }
                start = end + 1;
            }
        }
    };

    struct Entry
    {
        Text id, name, version, path;
        std::string source;
        bool supported = false;
    };

    struct Selection
    {
        Text file;
        std::vector<FileIdentity> profile;
        FileIdentity source;
        std::optional<std::string> original;
        std::vector<Entry> entries;
        std::vector<Text> saved, order;
        Text status;
        bool ready = false;

        bool Toggle(size_t index)
        {
            if (!ready || index >= entries.size() || !entries[index].supported) return false;
            const auto& id = entries[index].id;
            const auto at = std::find(order.begin(), order.end(), id);
            if (at == order.end()) order.insert(order.begin(), id);
            else order.erase(at);
            return true;
        }

        bool Move(size_t index, int delta)
        {
            if (!ready || index >= entries.size() || !entries[index].supported || (delta != -1 && delta != 1)) return false;
            const auto at = std::find(order.begin(), order.end(), entries[index].id);
            if (at == order.end() || (delta < 0 ? at == order.begin() : at + 1 == order.end())) return false;
            std::iter_swap(at, at + delta);
            return true;
        }

        bool CanApply() const { return ready && order != saved; }

        std::vector<Text> Rows() const
        {
            std::vector<Text> result{CanApply() ? L"Apply changes   /   Saves global selection" : status};
            for (const auto& pack : entries)
            {
                const auto at = std::find(order.begin(), order.end(), pack.id);
                Text label = !pack.supported ? L"Unavailable" : at == order.end() ? L"Off" :
                    L"On  #" + std::to_wstring(1 + at - order.begin());
                result.push_back(label + L"   /   " + pack.name);
            }
            if (ready && entries.empty()) result.emplace_back(L"No unpacked resource packs found");
            return result;
        }
    };

    // The settings poller is the only WinRT caller in this module. Release
    // cached JSON factories while the apartment that loaded them still exists.
    struct Apartment
    {
        Apartment() { winrt::check_hresult(RoInitialize(RO_INIT_MULTITHREADED)); }
        Apartment(const Apartment&) = delete;
        Apartment& operator=(const Apartment&) = delete;
        ~Apartment()
        {
            winrt::clear_factory_cache();
            RoUninitialize();
        }
    };

    inline std::string ReadHandleBytes(HANDLE h, DWORD limit, bool singleLink = false)
    {
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(h, &info) || info.nFileSizeHigh || info.nFileSizeLow > limit ||
            (singleLink && info.nNumberOfLinks != 1) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            throw std::runtime_error("Invalid file");
        std::string bytes(info.nFileSizeLow, '\0');
        DWORD read = 0;
        if (!ReadFile(h, bytes.data(), info.nFileSizeLow, &read, nullptr) || read != info.nFileSizeLow)
            throw std::runtime_error("Incomplete read");
        return bytes;
    }

    inline std::optional<std::string> ReadFileBytes(const Text& path, DWORD limit = 256 * 1024,
        FileIdentity* identity = nullptr)
    {
        const auto h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE)
        {
            if (GetLastError() == ERROR_FILE_NOT_FOUND) return std::nullopt;
            throw std::runtime_error("Cannot open file");
        }
        winrt::handle file(h);
        if (identity) *identity = FileIdentity::Read(h);
        return ReadHandleBytes(h, limit, identity != nullptr);
    }

    inline void ReadSelection(Selection& result)
    {
        ProfileScope scope(result.file);
        result.profile = scope.identities;
        result.source = {};
        result.original = ReadFileBytes(scope.file, 256 * 1024, &result.source);
    }

    inline Text ProfileFile(const Text& users, const Text& options = {})
    {
        WIN32_FIND_DATAW entry{};
        const HANDLE search = FindFirstFileW((users + L"\\*").c_str(), &entry);
        if (search == INVALID_HANDLE_VALUE) return {};
        Text result;
        int budget = 128;
        do
        {
            if (!--budget) { result.clear(); break; }
            if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || entry.cFileName[0] == L'.' ||
                !_wcsicmp(entry.cFileName, L"Shared")) continue;
            if (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) { result.clear(); break; }
            const auto games = users + L"\\" + entry.cFileName + L"\\games";
            const auto root = games + L"\\com.mojang";
            const auto settings = root + L"\\minecraftpe";
            if (!options.empty() && !sneak::SameOptionsPath(options, settings + L"\\options.txt")) continue;
            if (!Directory(games) || !Directory(root) || !Directory(settings)) continue;
            if (!result.empty()) { result.clear(); break; }
            result = settings + L"\\global_resource_packs.json";
        } while (FindNextFileW(search, &entry));
        const auto error = GetLastError();
        FindClose(search);
        return error == ERROR_NO_MORE_FILES ? result : Text{};
    }

    inline Text Identity(Text id)
    {
        if (id.size() != 36 || id.find(L'\0') != Text::npos) throw std::runtime_error("Invalid UUID");
        GUID guid{};
        if (FAILED(CLSIDFromString((L"{" + id + L"}").c_str(), &guid)) || guid == GUID_NULL)
            throw std::runtime_error("Invalid UUID");
        std::transform(id.begin(), id.end(), id.begin(), towlower);
        return id;
    }

    inline Text Version(const json::JsonObject& object)
    {
        const auto array = object.GetNamedArray(L"version");
        if (array.Size() != 3) throw std::runtime_error("Invalid version");
        for (const auto& item : array)
        {
            const double n = item.GetNumber();
            if (!(n >= 0 && n <= 65535 && n == std::floor(n))) throw std::runtime_error("Invalid version");
        }
        return Text(array.Stringify());
    }

    inline winrt::hstring Decode(const std::string& data)
    {
        const auto offset = data.compare(0, 3, "\xef\xbb\xbf") == 0 ? 3 : 0;
        auto text = winrt::to_hstring(std::string_view(data).substr(offset));
        if (winrt::to_string(text) != data.substr(offset)) throw std::runtime_error("Invalid UTF-8");
        return text;
    }

    inline Selection ScanInApartment(const Text& roaming, const Text& options = {})
    {
        Selection result;
        result.status = L"Pack folders unavailable";
        if (roaming.empty() || !Directory(roaming + L"\\Minecraft Bedrock") ||
            !Directory(roaming + L"\\Minecraft Bedrock\\Users")) return result;
        const auto inventory = Discover(roaming);
        if (!inventory.complete)
        {
            result.status = inventory.rows.back();
            return result;
        }
        for (const auto& path : inventory.manifests)
        {
            Entry item;
            item.path = path;
            const auto folder = path.substr(0, path.find_last_of(L'\\'));
            item.name = folder.substr(folder.find_last_of(L'\\') + 1);
            // Unreadable candidates can hide a duplicate UUID. Only classify a
            // malformed or unsupported manifest after reading all of its bytes.
            try { item.source = ReadFileBytes(path).value(); }
            catch (...)
            {
                result.entries.clear();
                result.status = L"Cannot read pack manifest   /   Reopen to retry";
                return result;
            }
            try
            {
                const auto doc = json::JsonObject::Parse(Decode(item.source));
                const auto header = doc.GetNamedObject(L"header");
                item.id = Identity(Text(header.GetNamedString(L"uuid")));
                item.version = Version(header);
                const auto modules = doc.GetNamedArray(L"modules");
                const Text name(header.GetNamedString(L"name"));
                if (!name.empty() && name != L"pack.name" && name.find_first_of(L"\r\n") == Text::npos)
                    item.name = name.substr(0, 64);
                item.supported = doc.GetNamedNumber(L"format_version") == 2 && modules.Size() == 1 &&
                    modules.GetObjectAt(0).GetNamedString(L"type") == L"resources" &&
                    Identity(Text(modules.GetObjectAt(0).GetNamedString(L"uuid"))) != item.id &&
                    !doc.HasKey(L"subpacks") && (!doc.HasKey(L"dependencies") || !doc.GetNamedArray(L"dependencies").Size()) &&
                    header.GetNamedString(L"pack_scope", L"any") != L"world";
            }
            catch (...) { item.supported = false; }
            result.entries.push_back(std::move(item));
        }
        std::sort(result.entries.begin(), result.entries.end(), [](const Entry& a, const Entry& b) {
            return a.name != b.name ? a.name < b.name : a.path < b.path;
        });
        result.file = ProfileFile(roaming + L"\\Minecraft Bedrock\\Users", options);
        if (result.file.empty()) { result.status = L"Need one local Minecraft profile"; return result; }
        try
        {
            ReadSelection(result);
            const auto saved = result.original ? json::JsonArray::Parse(Decode(*result.original)) : json::JsonArray();
            std::set<Text> seen;
            std::vector<Text> ids;
            for (const auto& value : saved)
            {
                const auto row = value.GetObject();
                const auto id = Identity(Text(row.GetNamedString(L"pack_id")));
                if (!seen.insert(id).second) throw std::runtime_error("Duplicate selection");
                const auto version = Version(row);
                ids.push_back(id);
                for (auto& item : result.entries)
                    if (item.id == id && item.version != version) item.supported = false;
            }
            for (auto& item : result.entries)
                if (std::count_if(result.entries.begin(), result.entries.end(),
                    [&](auto& other) { return item.id == other.id; }) != 1) item.supported = false;
            result.order = ids;
            result.saved = std::move(ids);
            result.ready = true;
            result.status = L"Select packs, then Apply   /   Right-click raises priority";
        }
        catch (...) { result.status = L"Cannot read saved pack selection"; }
        return result;
    }

    inline Selection Scan(const Text& roaming, const Text& options = {})
    {
        Apartment apartment;
        return ScanInApartment(roaming, options);
    }

    // Keep write and delete sharing denied from the final comparison through
    // the mutation. A second path lookup could target a concurrent replacement.
    struct SelectionFile
    {
        winrt::handle file;
        std::optional<std::string> previous;
        static constexpr DWORD limit = 256 * 1024;

        SelectionFile(const ProfileScope& scope, const std::optional<std::string>& expected, bool backup = false)
            : previous(expected)
        {
            const auto path = backup ? scope.file + L".blt.bak" : scope.file;
            const auto h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr,
                expected ? OPEN_EXISTING : CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot lock selection");
            file.attach(h);
            if (expected && ReadHandleBytes(h, limit, true) != *expected)
                throw std::runtime_error("Stale selection");
        }

        bool Remove() const
        {
            FILE_DISPOSITION_INFO disposition{TRUE};
            return SetFileInformationByHandle(file.get(), FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
        }

        bool Write(const std::string& bytes) const
        {
            DWORD written{};
            return bytes.size() <= limit && SetFilePointerEx(file.get(), {}, nullptr, FILE_BEGIN) &&
                WriteFile(file.get(), bytes.data(), DWORD(bytes.size()), &written, nullptr) &&
                written == bytes.size() && SetEndOfFile(file.get()) && FlushFileBuffers(file.get());
        }

        bool Change(const std::string& bytes) const
        {
            if (Write(bytes)) return true;
            if (previous) Write(*previous);
            else Remove();
            return false;
        }
    };

    struct SavedSelection
    {
        std::string bytes;
        FileIdentity identity;
        std::optional<ProfileScope> scope;
        winrt::handle reader;

        void Release()
        {
            reader.close();
            scope.reset();
        }

        // Only the settings worker opens the guard. Publish Written only after
        // the loader can read exactly the selection that the worker committed.
        void Guard(ProfileScope&& profile)
        {
            const auto h = CreateFileW(profile.file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("Selection busy");
            winrt::handle guard(h);
            if (!(FileIdentity::Read(h) == identity) || ReadHandleBytes(h, SelectionFile::limit, true) != bytes)
                throw std::runtime_error("Selection changed before dispatch");
            scope.emplace(std::move(profile));
            reader = std::move(guard);
        }
    };

    inline bool Restore(const Selection& before, SavedSelection& written)
    {
        written.Release();
        if (written.bytes.empty()) return false;
        try
        {
            ProfileScope scope(before.file);
            if (scope.identities != before.profile) return false;
            SelectionFile target(scope, written.bytes);
            if (!(FileIdentity::Read(target.file.get()) == written.identity)) return false;
            return before.original ? target.Change(*before.original) : target.Remove();
        }
        catch (...) { return false; }
    }

    inline SavedSelection ReplaceSelection(const Selection& before, std::string bytes)
    {
        if (bytes.empty() || bytes.size() > SelectionFile::limit) throw std::runtime_error("Invalid selection size");
        ProfileScope scope(before.file);
        if (scope.identities != before.profile) throw std::runtime_error("Profile changed");
        SavedSelection saved;
        saved.bytes = std::move(bytes);
        {
            SelectionFile target(scope, before.original);
            std::optional<SelectionFile> copy;
            try { saved.identity = FileIdentity::Read(target.file.get()); }
            catch (...) { if (!before.original) target.Remove(); throw; }
            if (before.original)
            {
                if (!(saved.identity == before.source)) throw std::runtime_error("Stale selection");
                FileIdentity backupId;
                const auto prior = ReadFileBytes(scope.file + L".blt.bak", SelectionFile::limit, &backupId);
                copy.emplace(scope, prior, true);
                if ((prior && !(FileIdentity::Read(copy->file.get()) == backupId)) || !copy->Change(*before.original))
                    throw std::runtime_error("Selection backup failed");
            }
            if (!target.Change(saved.bytes)) throw std::runtime_error("Selection write failed");
        }
        try { saved.Guard(std::move(scope)); }
        catch (...) { Restore(before, saved); throw; }
        return saved;
    }

    struct TextureError {};

    // Use only the Windows PNG decoder. Work on one bounded file at a time
    // and force pixel reads, since a valid header does not imply a valid image.
    struct TextureCheck
    {
        winrt::com_ptr<IWICImagingFactory> factory;
        std::vector<BYTE> pixels;
        uint64_t remainingPixels = 512ull * 1024 * 1024;
        int remainingEntries = 32768;
        bool (*cancelled)() = nullptr;

        void DecodePng(const Text& path)
        {
            auto bytes = ReadFileBytes(path, 64 * 1024 * 1024);
            if (!bytes || bytes->empty()) throw TextureError{};
            if (!factory)
            {
                winrt::check_hresult(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                    IID_PPV_ARGS(factory.put())));
                pixels.resize(1024 * 1024);
            }
            winrt::com_ptr<IWICStream> stream;
            winrt::check_hresult(factory->CreateStream(stream.put()));
            winrt::check_hresult(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(bytes->data()), DWORD(bytes->size())));
            winrt::com_ptr<IWICBitmapDecoder> decoder;
            winrt::check_hresult(CoCreateInstance(CLSID_WICPngDecoder, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(decoder.put())));
            winrt::check_hresult(decoder->Initialize(stream.get(), WICDecodeMetadataCacheOnDemand));
            winrt::com_ptr<IWICBitmapFrameDecode> frame;
            winrt::check_hresult(decoder->GetFrame(0, frame.put()));
            UINT width{}, height{};
            winrt::check_hresult(frame->GetSize(&width, &height));
            const uint64_t area = uint64_t(width) * height;
            if (!area || width > 16384 || height > 16384 || area > remainingPixels) throw TextureError{};
            remainingPixels -= area;
            const UINT stride = width * 8; // At most 16 bits per RGBA channel.
            for (UINT y = 0; y < height;)
            {
                if (cancelled && cancelled()) throw TextureError{};
                const auto rows = (std::min)(height - y, UINT(pixels.size()) / stride);
                WICRect rect{0, int(y), int(width), int(rows)};
                winrt::check_hresult(frame->CopyPixels(&rect, stride, UINT(pixels.size()), pixels.data()));
                y += rows;
            }
        }

        void Visit(const Text& directory, unsigned depth = 0)
        {
            const DWORD attributes = GetFileAttributesW(directory.c_str());
            if (!depth && attributes == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND) return;
            if (depth > 32 || !Directory(directory)) throw TextureError{};
            WIN32_FIND_DATAW entry{};
            struct Search
            {
                HANDLE handle;
                ~Search() { if (handle != INVALID_HANDLE_VALUE) FindClose(handle); }
            } search{FindFirstFileW((directory + L"\\*").c_str(), &entry)};
            if (search.handle == INVALID_HANDLE_VALUE) throw TextureError{};
            do
            {
                if (!wcscmp(entry.cFileName, L".") || !wcscmp(entry.cFileName, L"..")) continue;
                if (--remainingEntries < 0 || (cancelled && cancelled()) ||
                    (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) throw TextureError{};
                const auto path = directory + L"\\" + entry.cFileName;
                if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) Visit(path, depth + 1);
                else if (path.size() >= 4 && !_wcsicmp(path.c_str() + path.size() - 4, L".png")) DecodePng(path);
            } while (FindNextFileW(search.handle, &entry));
            if (GetLastError() != ERROR_NO_MORE_FILES) throw TextureError{};
        }
    };

    struct ScanError {};

    inline void CheckScan(const Selection& request, const Selection& current)
    {
        if (!current.ready || current.entries.size() != request.entries.size()) throw ScanError{};
        if (current.file != request.file || current.profile != request.profile ||
            current.original != request.original || !(current.source == request.source))
            throw std::runtime_error("Stale selection");
        for (size_t i = 0; i < current.entries.size(); ++i)
        {
            const auto& a = current.entries[i];
            const auto& b = request.entries[i];
            if (a.path != b.path || a.source != b.source || a.supported != b.supported) throw ScanError{};
        }
    }

    inline SavedSelection PrepareNativeSave(const Selection& before)
    {
        if (!before.ready) throw ScanError{};
        ProfileScope scope(before.file);
        if (scope.identities != before.profile) throw ScanError{};
        SavedSelection pending;
        if (before.original)
        {
            pending.bytes = *before.original;
            pending.identity = before.source;
            pending.Guard(std::move(scope));
            FileIdentity id{};
            const auto prior = ReadFileBytes(before.file + L".blt.bak", SelectionFile::limit, &id);
            SelectionFile copy(*pending.scope, prior, true);
            if ((prior && !(FileIdentity::Read(copy.file.get()) == id)) || !copy.Change(pending.bytes))
                throw ScanError{};
        }
        else
        {
            if (ReadFileBytes(scope.file)) throw ScanError{};
            pending.scope.emplace(std::move(scope));
        }
        return pending;
    }

    // The global settings controller owns persistence. Reopen what Minecraft
    // actually saved and keep that exact file stable while the loader reads it.
    inline SavedSelection GuardNativeChange(const Text& roaming, const Selection& before, bool (*cancelled)(),
        const Text& options = {})
    {
        Apartment apartment;
        const auto current = ScanInApartment(roaming, options);
        if (!before.ready || !current.ready || before.file != current.file || before.profile != current.profile ||
            !current.original || current.saved == before.saved || cancelled()) throw ScanError{};
        TextureCheck textures;
        textures.cancelled = cancelled;
        for (const auto& id : current.saved)
        {
            if (std::find(before.saved.begin(), before.saved.end(), id) != before.saved.end()) continue;
            const auto entry = std::find_if(current.entries.begin(), current.entries.end(),
                [&](const auto& pack) { return pack.id == id && pack.supported; });
            if (entry == current.entries.end()) throw ScanError{};
            textures.Visit(entry->path.substr(0, entry->path.find_last_of(L'\\')) + L"\\textures");
        }
        CheckScan(current, ScanInApartment(roaming, options));
        ProfileScope scope(current.file);
        if (scope.identities != current.profile || cancelled()) throw ScanError{};
        SavedSelection saved;
        saved.bytes = *current.original;
        saved.identity = current.source;
        saved.Guard(std::move(scope));
        return saved;
    }

    template<class ScanPacks>
    inline SavedSelection SaveChecked(const Selection& request, ScanPacks scan, bool (*cancelled)() = nullptr)
    {
        if (!request.ready || request.order == request.saved) throw std::runtime_error("No selection change");
        const auto current = scan();
        CheckScan(request, current);
        TextureCheck textures;
        textures.cancelled = cancelled;
        for (const auto& pack : current.entries)
        {
            if (!pack.supported || std::find(request.order.begin(), request.order.end(), pack.id) == request.order.end() ||
                std::find(current.saved.begin(), current.saved.end(), pack.id) != current.saved.end()) continue;
            try { textures.Visit(pack.path.substr(0, pack.path.find_last_of(L'\\')) + L"\\textures"); }
            catch (...) { throw TextureError{}; }
        }
        const auto fresh = scan();
        CheckScan(request, fresh);
        auto previous = fresh.original ? json::JsonArray::Parse(Decode(*fresh.original)) : json::JsonArray();
        json::JsonArray next;
        for (const auto& id : request.order)
        {
            auto existing = std::find(fresh.saved.begin(), fresh.saved.end(), id);
            if (existing != fresh.saved.end()) next.Append(previous.GetAt(uint32_t(existing - fresh.saved.begin())));
            else
            {
                auto item = std::find_if(fresh.entries.begin(), fresh.entries.end(),
                    [&](auto& entry) { return entry.id == id && entry.supported; });
                if (item == fresh.entries.end()) throw std::runtime_error("Unknown pack");
                json::JsonObject row;
                row.SetNamedValue(L"pack_id", json::JsonValue::CreateStringValue(id));
                row.SetNamedValue(L"version", json::JsonArray::Parse(item->version));
                next.Append(row);
            }
        }
        auto bytes = winrt::to_string(next.Stringify());
        if (cancelled && cancelled()) throw std::runtime_error("Cancelled");
        return ReplaceSelection(request, std::move(bytes));
    }

    inline SavedSelection Save(const Text& roaming, const Selection& request, bool (*cancelled)() = nullptr)
    {
        Apartment apartment;
        return SaveChecked(request, [&] { return ScanInApartment(roaming); }, cancelled);
    }
}
