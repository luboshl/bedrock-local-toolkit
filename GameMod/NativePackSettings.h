#pragma once

#include "PackSwitcherProfile.h"
#include "PackSelection.h"
#include "ScreenInput.h"
#include "SneakBinding.h"

namespace packs::native
{
    // Only row checks can change the native decision. Observe Move and
    // Exit without enabling the main-menu writer or changing mode flags.
    enum class Gate : unsigned { Capture, Available, Selected, Move, Exit };
    struct Site { uintptr_t address, skipped; size_t length; };
    inline constexpr Site gates[] = {
        {0x692DA14, 0, 7}, {0x6897629, 0x6897755, 8}, {0x6934A57, 0x6934AD7, 11},
        {0x692E106, 0, 7}, {0x66491B0, 0x66491C5, 9}
    };
    static_assert(std::size(gates) == profile::settingsPatches.size());

    struct State
    {
        volatile LONG active;
        void* volatile accept;
    };
    inline unsigned char* bridge{};
    inline State* state{};

    inline void Emit(nametag::Code& code, Gate gate, uintptr_t base, State* data)
    {
        const auto site = gates[size_t(gate)];
        const auto resume = base + site.address + site.length;
        if (gate == Gate::Capture)
        {
            // The unowned and available actions share this thunk. Preserve
            // the actual callback in its unused local slot above shadow space.
            code.Emit({0x48,0x89,0x4C,0x24,0x20, 0x48,0x8B,0x49,0x08, 0x48,0x8B,0x12});
            code.Rip({0xE9}, resume);
            return;
        }
        size_t normal = 0;
        if (gate == Gate::Move)
            code.Emit({0x48,0x8B,0x71,0x08, 0x48,0x8B,0x3A}); // original owner and argument
        else
        {
            if (gate == Gate::Exit) code.Emit({0x80,0xBE,0x8A,0x10,0,0,1});
            else code.Emit({0x84,0xC0});
            normal = code.Branch(gate == Gate::Exit ? 0x84 : 0x85);
        }
        // All sites are in aligned function bodies after the prologue.
        const auto active = reinterpret_cast<uintptr_t>(&data->active);
        code.Save(false);
        code.Rip({0xF0,0xFF,0x05}, active);
        code.Rip({0x48,0x8B,0x05}, reinterpret_cast<uintptr_t>(&data->accept));
        code.Emit({0x48,0x85,0xC0});
        const auto disabled = code.Branch(0x84);
        code.Emit({0x49,0x89,0xC9}); // R9 = original callback for Move
        code.Emit({0x48,0x89,static_cast<unsigned char>(gate == Gate::Selected ? 0xF9 : 0xF1)});
        code.Emit({0xBA}); code.Dword(int(gate));
        // Save pushes 0xC0 bytes above the native 0x48-byte frame.
        if (gate == Gate::Available)
        {
            code.Emit({0x4C,0x8B,0x84,0x24}); code.Dword(0x108);
            code.Emit({0x4C,0x8B,0x8C,0x24}); code.Dword(0x130);
        }
        code.Emit({0xFF,0xD0});
        if (gate == Gate::Exit) code.Emit({0x31,0xC0}); // Ignore the observer result.
        else code.Emit({0x84,0xC0});
        // Even a successful snapshot must take the gameplay branch. Only
        // the worker may commit the selection after checking the inventory.
        const auto refused = code.Branch(0x84);

        const auto restore = [&] {
            code.Rip({0xF0,0xFF,0x0D}, active);
            code.Restore();
        };
        restore();
        if (normal) code.Bind(normal);
        if (gate == Gate::Selected) code.Emit({0x48,0x8B,0x97,0x78,0x0D,0,0});
        code.Rip({0xE9}, resume);
        code.Bind(disabled);
        code.Bind(refused);
        restore();
        code.Rip({0xE9}, site.skipped ? base + site.skipped : resume);
    }

    inline bool Shutdown()
    {
        if (!bridge) return true;
        InterlockedExchangePointer(&state->accept, nullptr);
        auto& sites = profile::settingsPatches;
        const auto busy = [] { return InterlockedCompareExchange(&state->active, 0, 0) != 0; };
        if (busy()) return false;
        if (std::any_of(sites.begin(), sites.end(), [](const auto& p) {
                return p.installed || p.protectionPending || p.cachePending;
            }) && !nametag::ChangePatchSet(sites, false, [&] { return !busy(); })) return false;
        nametag::FrozenThreads frozen;
        if (!frozen.Freeze() || busy() || !frozen.Outside(reinterpret_cast<uintptr_t>(bridge), nametag::kAllocationSize) ||
            !VirtualFree(bridge, 0, MEM_RELEASE)) return false;
        bridge = nullptr;
        state = nullptr;
        sites = {};
        return true;
    }

    inline bool Install(uintptr_t base, void* accept)
    {
        if (!base || !accept || bridge || !profile::Matches(base)) return false;
        bridge = nametag::AllocateNear(base + gates[0].address);
        if (!bridge) return false;
        state = reinterpret_cast<State*>(bridge + nametag::kDataOffset);
        try
        {
            for (size_t i = 0; i < std::size(gates); ++i)
            {
                const auto& gate = gates[i];
                auto target = reinterpret_cast<uintptr_t>(bridge + 512 * i);
                nametag::Code code(target);
                Emit(code, Gate(i), base, state);
                const auto* original = std::find_if(std::begin(profile::sites), std::end(profile::sites),
                    [&](const auto& site) { return gate.address >= site.rva &&
                        gate.address + gate.length <= site.rva + site.length; });
                if (code.Size() > 512 || original == std::end(profile::sites) ||
                    !nametag::Jump(profile::settingsPatches[i], base + gate.address,
                        original->bytes + (gate.address - original->rva), gate.length, target))
                    throw std::runtime_error("native pack gate");
                code.Finish(bridge + 512 * i);
            }
            DWORD old{};
            if (VirtualProtect(bridge, nametag::kDataOffset, PAGE_EXECUTE_READ, &old) &&
                FlushInstructionCache(GetCurrentProcess(), bridge, nametag::kDataOffset) &&
                nametag::ChangePatchSet(profile::settingsPatches, true, [base] { return profile::Matches(base); }) &&
                profile::Matches(base))
            {
                InterlockedExchangePointer(&state->accept, accept);
                return true;
            }
        }
        catch (...) {}
        Shutdown();
        return false;
    }

    template<typename T>
    bool Field(uintptr_t object, size_t offset, T& value)
    {
        return object && object <= UINTPTR_MAX - offset && screens::Read(object + offset, value);
    }

    inline bool Owned(uintptr_t controller, uintptr_t client)
    {
        uintptr_t model{}, guard{}, current{};
        unsigned char alive{};
        return Field(controller, 0xD48, model) && Field(model, 0x48, guard) &&
            Field(guard, 0, alive) && alive == 1 && Field(model, 0x58, current) && current == client;
    }

    inline bool Global(uintptr_t controller, uintptr_t manager)
    {
        uintptr_t kind{}, owner{}, predicate{};
        unsigned char suffix{};
        return screens::Type(controller, 0x1056FC70) && Field(controller, 0xD60, owner) && owner == manager &&
            Field(controller, 0xDA0, suffix) && suffix == 1 && Field(controller, 0xDC8, kind) && kind == 3 &&
            Field(controller, 0xEE8, predicate) && !predicate;
    }

    struct Session
    {
        uintptr_t client{}, game{}, manager{}, level{}, guard{};

        bool Read(uintptr_t instance)
        {
            client = screens::client.load();
            game = instance;
            uintptr_t owner{}, record{}, current{};
            uint8_t present{}, alive{};
            return screens::Type(client, screens::kClientVtableRva) && screens::Type(game, screens::kGameVtableRva) &&
                Field(client, 0x1D0, current) && current == game && Field(game, 0x15C8, manager) &&
                screens::Type(manager, 0x1036EDD0) && Field(client, 0x1E0, owner) && Field(owner, 0xE0, record) &&
                Field(record, 0x28, present) && present == 1 && Field(record, 0x30, guard) &&
                Field(guard, 0, alive) && alive == 1 && Field(record, 0x40, level) && level;
        }

        bool Current() const
        {
            Session now;
            return now.Read(game) && now.client == client && now.level == level && now.guard == guard &&
                now.manager == manager;
        }
    };

    // Copy only values consumed by the global selection serializer. No game
    // pointers or borrowed strings escape the synchronous window callback.
    struct PackKey
    {
        uint64_t high{}, low{};
        uint16_t version[3]{};
    };
    struct Previous
    {
        PackKey id;
        std::string subpack;
    };
    struct Choice
    {
        PackKey id;
        uint64_t priority{};
        std::string subpack;
        bool offersVariants{};
    };
    struct Snapshot
    {
        std::vector<Previous> previous;
        std::vector<Choice> active;
    };

    // The serializer reads an MSVC UTF-8 string, including inline names.
    // Copy its header once, then only the selected bytes and terminator.
    inline bool SubpackName(uintptr_t address, std::string& value)
    {
        struct Header { char data[16]; size_t size, capacity; } name{};
        constexpr size_t limit = 1024;
        if (!screens::Read(address, name) || name.capacity < 15 || name.size > name.capacity ||
            name.size > limit || name.capacity > PTRDIFF_MAX) return false;
        if (name.capacity == 15)
            value.assign(name.data, name.size + 1);
        else
        {
            uintptr_t text{};
            std::memcpy(&text, name.data, sizeof(text));
            value.resize(name.size + 1);
            if (!screens::Read(text, value.data(), value.size())) return false;
        }
        if (value.find('\0') != name.size) return false;
        value.pop_back();
        return value.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            value.data(), int(value.size()), nullptr, 0) > 0;
    }

    inline bool Capture(uintptr_t row, Snapshot& result)
    {
        constexpr size_t limit = 512;
        uintptr_t first{}, end{};
        const auto range = [&](size_t offset, size_t stride) {
            return Field(row, offset, first) && Field(row, offset + 8, end) && first <= end &&
                (first || !end) && (end - first) % stride == 0 && end - first <= limit * stride;
        };
        // At +60 the game retains the last serialized 0x50-byte list.
        if (!range(0x60, 0x50)) return false;
        for (auto item = first; item < end; item += 0x50)
        {
            Previous previous{};
            if (!Field(item, 0, previous.id) || !(previous.id.high || previous.id.low) ||
                !SubpackName(item + 0x30, previous.subpack)) return false;
            result.previous.push_back(std::move(previous));
        }
        // The native writer filters shared entries by the enabled flag, then
        // sorts by unsigned priority. Never infer priority from vector order.
        if (!range(0x30, 0x10)) return false;
        for (auto item = first; item < end; item += 0x10)
        {
            uintptr_t pack{}, entryState{}, metadata{}, variants{}, variantsEnd{};
            uint32_t enabled{};
            if (!Field(item, 0, pack) || !Field(pack, 0x378, entryState) || !Field(entryState, 0, enabled)) return false;
            if (enabled != 1) continue;
            Choice choice{};
            int32_t index{};
            if (!Field(entryState, 8, choice.priority) || !Field(pack, 0x90, metadata) ||
                !Field(metadata, 0x150, choice.id) || !(choice.id.high || choice.id.low) ||
                !Field(pack, 0x310, variants) || !Field(pack, 0x318, variantsEnd) ||
                !Field(entryState, 4, index) || variants > variantsEnd || (!variants && variantsEnd) ||
                (variantsEnd - variants) % 0x48 || variantsEnd - variants > limit * 0x48) return false;
            const size_t count = (variantsEnd - variants) / 0x48;
            choice.offersVariants = count != 0;
            // A negative index with variants omits this row entirely. For
            // nonnegative indices past the list the writer uses an empty name.
            if (index < 0 && count) return false;
            if (index >= 0 && size_t(index) < count &&
                !SubpackName(variants + size_t(index) * 0x48, choice.subpack)) return false;
            result.active.push_back(std::move(choice));
        }
        return true;
    }

    inline bool Selection(uintptr_t general, uintptr_t manager, const std::wstring& file, Snapshot& snapshot)
    {
        uintptr_t current{}, serializer{}, first{}, end{};
        uint16_t flags{};
        uint32_t type{};
        if (!screens::Type(general, 0x105671A0) || !Field(general, 0xD60, flags) || flags ||
            !Field(general, 0xDC8, current) || current != manager || !Field(general, 0xDD0, serializer) ||
            !screens::Type(serializer, 0x103EE300) || !Field(serializer, 0x20, type) || type != 1 ||
            !Field(serializer, 0x38, first) || !Field(serializer, 0x40, end) || !first || first >= end ||
            (end - first) % 0x80 || end - first > 16 * 0x80) return false;
        uintptr_t found{};
        for (auto row = first; row < end; row += 0x80)
        {
            size_t length{};
            if (!Field(row, 0x10, length)) return false;
            if (!length) continue;
            const auto path = sneak::ReadNativePath(row, [](uintptr_t p, void* out, size_t n) {
                return screens::Read(p, out, n);
            });
            if (found || path.empty() || !sneak::SameOptionsPath(path, file)) return false;
            found = row;
        }
        Snapshot captured;
        if (!found || !Capture(found, captured)) return false;
        snapshot = std::move(captured);
        return true;
    }

    // Match Minecraft's UUID formatter and version array, independently
    // of Windows GUID byte order. Conversion runs on the settings worker.
    inline Text Identifier(const PackKey& key)
    {
        wchar_t value[37]{};
        if (swprintf_s(value, L"%08x-%04x-%04x-%04x-%08x%04x",
            unsigned(key.high >> 32), unsigned(key.high >> 16) & 0xFFFF, unsigned(key.high) & 0xFFFF,
            unsigned(key.low >> 48), unsigned(key.low >> 16), unsigned(key.low) & 0xFFFF) != 36)
            throw ScanError{};
        return Identity(value);
    }

    inline Text VersionOf(const PackKey& key)
    {
        return L"[" + std::to_wstring(key.version[0]) + L"," + std::to_wstring(key.version[1]) +
            L"," + std::to_wstring(key.version[2]) + L"]";
    }

    // Opening Global Resources can reformat the existing file before the
    // user makes a move. Ignore only JSON whitespace outside string literals.
    // Keep every token (including escapes, key order and unknown metadata).
    inline std::string SelectionTokens(const std::string& bytes)
    {
        std::string tokens;
        tokens.reserve(bytes.size());
        bool quoted = false, escaped = false;
        for (char c : bytes)
        {
            if (!quoted && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) continue;
            tokens.push_back(c);
            if (escaped) escaped = false;
            else if (quoted && c == '\\') escaped = true;
            else if (c == '"') quoted = !quoted;
        }
        return tokens;
    }

    inline void RefreshFormatting(packs::Selection& selection)
    {
        if (!selection.original) return; // A missing file still requires CREATE_NEW.
        packs::Selection current;
        current.file = selection.file;
        ReadSelection(current);
        if (selection.profile != current.profile || !(current.source == selection.source) || !current.original ||
            (selection.original != current.original &&
                SelectionTokens(*selection.original) != SelectionTokens(*current.original)))
            throw ScanError{};
        // SaveSnapshot parses the updated bytes again. Both inventory scans
        // and the final locked comparison still require this exact generation.
        selection.original = std::move(current.original);
    }

    inline SavedSelection SaveSnapshot(const Text& roaming, const Text& options, const packs::Selection& baseline,
        Snapshot snapshot, bool (*cancelled)())
    {
        if (options.empty() || !baseline.ready || cancelled() ||
            snapshot.previous.size() != baseline.saved.size()) throw ScanError{};
        Apartment apartment;
        const auto old = baseline.original ? json::JsonArray::Parse(Decode(*baseline.original)) : json::JsonArray();
        if (old.Size() != snapshot.previous.size()) throw ScanError{};
        const auto supported = [&](const Text& id, const Text& version) {
            return std::any_of(baseline.entries.begin(), baseline.entries.end(), [&](const Entry& entry) {
                return entry.supported && entry.id == id && entry.version == version;
            });
        };
        // Require the old native model, baseline and on-disk generation to
        // agree. Preserve the relative order and metadata of unrelated rows.
        std::set<Text> locked;
        for (const auto& choice : snapshot.active)
            if (choice.offersVariants || !choice.subpack.empty()) locked.insert(Identifier(choice.id));
        std::vector<size_t> retained;
        for (size_t i = 0; i < snapshot.previous.size(); ++i)
        {
            const auto& id = baseline.saved[i];
            const auto& previous = snapshot.previous[i];
            const auto row = old.GetObjectAt(uint32_t(i));
            const auto version = Version(row);
            const bool named = row.HasKey(L"subpack");
            const auto subpack = named ? winrt::to_string(row.GetNamedString(L"subpack")) : std::string{};
            if (id != Identifier(previous.id) || version != VersionOf(previous.id) ||
                previous.subpack != subpack) throw ScanError{};
            if (named || !supported(id, version)) locked.insert(id);
            if (locked.count(id)) retained.push_back(i);
        }
        std::sort(snapshot.active.begin(), snapshot.active.end(), [](const Choice& a, const Choice& b) {
            return a.priority < b.priority;
        });
        auto request = baseline;
        request.order.clear();
        std::set<Text> seen;
        size_t kept = 0;
        std::optional<uint64_t> last;
        for (const auto& choice : snapshot.active)
        {
            const auto id = Identifier(choice.id);
            if (last == choice.priority || !seen.insert(id).second) throw ScanError{};
            last = choice.priority;
            if (locked.count(id) || !supported(id, VersionOf(choice.id)))
            {
                if (kept == retained.size()) throw ScanError{};
                const auto index = retained[kept++];
                const auto& previous = snapshot.previous[index];
                if (baseline.saved[index] != id || VersionOf(previous.id) != VersionOf(choice.id) ||
                    previous.subpack != choice.subpack) throw ScanError{};
            }
            request.order.push_back(id);
        }
        if (kept != retained.size()) throw ScanError{};
        return SaveChecked(request, [&] { return ScanInApartment(roaming, options); }, cancelled);
    }
}
