#pragma once

#include "PackSwitcherProfile.h"
#include "ScreenInput.h"
#include "SneakBinding.h"

namespace packs::native
{
    // Only the two row decisions and the Save branch of button.menu_exit
    // are eligible. Never change ClientInstance::isPreGame or either
    // settings controller's mode flags. In particular D61 stays false.
    enum class Gate : unsigned { Capture, Available, Selected, Move, Exit, Save };
    struct Site { uintptr_t address, skipped; size_t length; };
    inline constexpr Site gates[] = {
        {0x692DA14, 0, 7}, {0x6897629, 0x6897755, 8}, {0x6934A57, 0x6934AD7, 11},
        {0x692E106, 0, 7}, {0x66491B0, 0x66491C5, 9}, {0x6779CD1, 0x6779D64, 8}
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
        // Save pushes 0xC0 bytes. The two native bodies use 0x48 and 0x78.
        if (gate == Gate::Available || gate == Gate::Save)
        {
            code.Emit({0x4C,0x8B,0x84,0x24}); code.Dword(gate == Gate::Available ? 0x108 : 0x138);
            if (gate == Gate::Available)
            {
                code.Emit({0x4C,0x8B,0x8C,0x24}); code.Dword(0x130);
            }
        }
        code.Emit({0xFF,0xD0,0x84,0xC0});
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

    inline bool Selection(uintptr_t general, uintptr_t manager, const std::wstring& file)
    {
        uintptr_t current{}, serializer{}, first{}, end{};
        uint16_t flags{};
        uint32_t type{};
        if (!screens::Type(general, 0x105671A0) || !Field(general, 0xD60, flags) || flags ||
            !Field(general, 0xDC8, current) || current != manager || !Field(general, 0xDD0, serializer) ||
            !screens::Type(serializer, 0x103EE300) || !Field(serializer, 0x20, type) || type != 1 ||
            !Field(serializer, 0x38, first) || !Field(serializer, 0x40, end) || !first || first >= end ||
            (end - first) % 0x80 || end - first > 16 * 0x80) return false;
        bool found = false;
        for (auto row = first; row < end; row += 0x80)
        {
            size_t length{};
            if (!Field(row, 0x10, length)) return false;
            if (!length) continue;
            const auto path = sneak::ReadNativePath(row, [](uintptr_t p, void* out, size_t n) {
                return screens::Read(p, out, n);
            });
            if (found || path.empty() || !sneak::SameOptionsPath(path, file)) return false;
            found = true;
        }
        return found;
    }
}
