#pragma once

#include <windows.h>
#include <tlhelp32.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>
#include "FovDiscovery.h"
#include "NametagHudProfile.h"
#include "NametagProfile.h"

namespace nametag
{
    constexpr uintptr_t kOwnSkipRva = 0x5D53530;
    constexpr uintptr_t kPerspectiveOffset = 0x38;
    constexpr uintptr_t kEnumVtableRva = 0x10379580;
    constexpr size_t kAllocationSize = 8192;
    constexpr size_t kDataOffset = 4096;
    constexpr unsigned char kOwnOriginal[] = {0x48, 0x3B, 0x9D, 0xB8, 0, 0, 0, 0x74, 0xDA};
    // Native BaseActorRenderer::prepareText argument 11: use depth-tested
    // materials for BOTH the text and the background. No actor flag is changed.
    constexpr unsigned char kDepthOriginal[] = {0xC6, 0x44, 0x24, 0x50, 0x00};

    struct alignas(8) BridgeData
    {
        volatile LONG active = 0;
        LONG padding = 0;
        void* volatile ownCallback = nullptr;
        void* volatile depthCallback = nullptr;
        uintptr_t ownContinue = 0;
        uintptr_t ownSkip = 0;
        uintptr_t depthContinue = 0;
        void* volatile hudCallback = nullptr;
        void* volatile loopExitCallback = nullptr;
        uintptr_t hudContinue = 0;
        uintptr_t loopContinue = 0;
        uintptr_t otherLabels = 0;
        uintptr_t hudCleanup = 0;
        void* volatile namesMaskCallback = nullptr;
        uintptr_t namesMaskContinue = 0;
        void* volatile refreshNameCallback = nullptr;
        uintptr_t refreshCompare = 0, refreshSkip = 0, refreshCleanup = 0;
    };

    struct Patch
    {
        uintptr_t address = 0;
        size_t size = 0;
        std::array<unsigned char, 16> original{};
        std::array<unsigned char, 16> replacement{};
        bool installed = false;
        DWORD originalProtection = 0;
        bool protectionPending = false;
        bool cachePending = false;
    };

    inline uintptr_t imageBase = 0;
    inline unsigned char* bridge = nullptr;
    inline BridgeData* data = nullptr;
    inline std::array<Patch, 6> patches{};
    inline volatile LONG enabled = 0;
    inline volatile LONG readiness = 0; // 0 starting, 1 waiting, 2 ready, 3 refused
    inline volatile LONG enableByDefaultPending = 0;
    inline volatile LONG64 optionsAddress = 0;
    inline volatile LONG64 ownChecks = 0;
    inline volatile LONG64 shownRear = 0;
    inline volatile LONG64 shownFront = 0;
    inline volatile LONG64 depthSelections = 0;
    inline volatile LONG showWhenHudHidden = 1;
    inline volatile LONG64 hudOverrides = 0;
    inline volatile LONG64 namesMaskOverrides = 0;
    inline volatile LONG64 nameRefreshes = 0;
    inline thread_local uintptr_t frameLocalPlayer = 0;
    inline thread_local bool frameHudHidden = false;
    inline const char* status = "starting"; // Written/read only by the worker.
    inline bool stopping = false;

    inline bool Read(uintptr_t address, void* output, size_t size)
    {
        SIZE_T count = 0;
        return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address),
            output, size, &count) && count == size;
    }

    inline bool Matches(uintptr_t address, const unsigned char* expected, size_t size)
    {
        std::array<unsigned char, 64> actual{};
        return size <= actual.size() && Read(address, actual.data(), size) &&
            std::memcmp(actual.data(), expected, size) == 0;
    }

    inline bool IsImageCode(uintptr_t address, size_t size)
    {
        MEMORY_BASIC_INFORMATION info{};
        return VirtualQuery(reinterpret_cast<void*>(address), &info, sizeof(info)) == sizeof(info) &&
            info.State == MEM_COMMIT && info.Type == MEM_IMAGE && info.Protect == PAGE_EXECUTE_READ &&
            reinterpret_cast<uintptr_t>(info.AllocationBase) == imageBase &&
            address + size <= reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    }

    template<size_t N>
    inline bool MatchesCode(uintptr_t address, const unsigned char (&expected)[N])
    {
        if (!IsImageCode(address, N)) return false;
        for (size_t offset = 0; offset < N; offset += 64)
            if (!Matches(address + offset, expected + offset, (std::min)(N - offset, size_t{64}))) return false;
        return true;
    }

    inline bool ValidateHudProfile(uintptr_t base)
    {
        using namespace hudprofile;
        uintptr_t getter = 0, namesGetter = 0, splitNamesGetter = 0;
        return Read(base + kGetterSlotRva, &getter, sizeof(getter)) && getter == base + kGetterRva &&
            Read(base + kNamesGetterSlotRva, &namesGetter, sizeof(namesGetter)) && namesGetter == base + kNamesGetterRva &&
            Read(base + kSplitNamesGetterSlotRva, &splitNamesGetter, sizeof(splitNamesGetter)) && splitNamesGetter == base + kSplitNamesGetterRva &&
            MatchesCode(base + kProducerFrameRva, kProducerFrame) &&
            MatchesCode(base + kLocalPlayerRva, kLocalPlayer) &&
            MatchesCode(base + kGateContextRva, kGateContext) &&
            MatchesCode(base + kLoopExitContextRva, kLoopExitContext) &&
            MatchesCode(base + kOtherLabelsContextRva, kOtherLabels) &&
            MatchesCode(base + kCleanupContextRva, kCleanupContext) &&
            MatchesCode(base + kGetterContextRva, kGetterContext) &&
            MatchesCode(base + kMetadataFrameRva, kMetadataFrame) &&
            MatchesCode(base + kNamesMaskContextRva, kNamesMaskContext) &&
            MatchesCode(base + kNamesSourceRva, kNamesSource) &&
            MatchesCode(base + kNamesGetterRva, kNamesGetter) &&
            MatchesCode(base + kSplitNamesGetterRva, kSplitNamesGetter);
    }

    inline bool ValidateProfile(uintptr_t base, bool supported)
    {
        if (!supported || !base) return false;
        IMAGE_DOS_HEADER dos{};
        IMAGE_NT_HEADERS64 nt{};
        if (!Read(base, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
            dos.e_lfanew < 0 || dos.e_lfanew > 4096 ||
            !Read(base + dos.e_lfanew, &nt, sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE ||
            nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
            nt.FileHeader.TimeDateStamp != fov::kImageTimestamp ||
            nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
            nt.OptionalHeader.SizeOfImage != fov::kImageSize) return false;
        imageBase = base;
        return MatchesCode(base + kOwnContextRva, kOwnContext) &&
            MatchesCode(base + kDepthContextRva, kDepthContext) &&
            MatchesCode(base + kDepthActorSourceRva, kDepthActorSource) &&
            MatchesCode(base + kDepthCallContextRva, kDepthCallContext) &&
            MatchesCode(base + kMaterialSelectorRva, kMaterialSelector) &&
            MatchesCode(base + kRefreshGateRva, kRefreshGate) &&
            MatchesCode(base + kRefreshSourceRva, kRefreshSource) &&
            MatchesCode(base + kRefreshCacheRva, kRefreshCache) &&
            MatchesCode(base + kRefreshSkipRva, kRefreshSkip) &&
            MatchesCode(base + kRefreshCleanupRva, kRefreshCleanup) &&
            MatchesCode(base + kRefreshFilterRva, kRefreshFilter) &&
            ValidateHudProfile(base);
    }

    inline int Perspective(uintptr_t options)
    {
        uintptr_t vtable = 0, option = 0;
        uintptr_t header[2]{};
        int values[4]{}; // max, min, current, default
        unsigned char key[32]{};
        if (!options || (options & 7) || !Read(options, &vtable, 8) ||
            vtable != imageBase + fov::kOptionsVtableRva ||
            !Read(options + kPerspectiveOffset, &option, 8) || !option || (option & 7) ||
            !Read(option, header, sizeof(header)) || header[0] != imageBase + kEnumVtableRva ||
            !header[1] || (header[1] & 7) ||
            !Read(header[1] + fov::kKeyOffset, key, sizeof(key)) ||
            !Read(option + 0x10, values, sizeof(values))) return -1;
        uintptr_t length = 0, capacity = 0;
        std::memcpy(&length, key + 16, 8);
        std::memcpy(&capacity, key + 24, 8);
        uintptr_t text = 0;
        std::memcpy(&text, key, 8);
        char name[17]{};
        if (length != sizeof(name) - 1 || capacity < length || capacity > 4096 ||
            !Read(text, name, sizeof(name)) || std::memcmp(name, "game_thirdperson", sizeof(name)) != 0 ||
            values[0] != 2 || values[1] != 0 || values[2] < 0 || values[2] > 2 ||
            values[3] < 0 || values[3] > 2) return -1;
        return values[2];
    }

    inline bool __fastcall ShouldInclude(uintptr_t actor, uintptr_t localPlayer)
    {
        // The pointers come from the native actor loop in the current frame.
        frameLocalPlayer = localPlayer;
        // The HUD override admits only the local name, never other actors.
        if (actor != localPlayer) return !frameHudHidden;
        InterlockedIncrement64(&ownChecks);
        if (!actor || !InterlockedCompareExchange(&enabled, 0, 0)) return false;
        const int perspective = Perspective(static_cast<uintptr_t>(InterlockedCompareExchange64(&optionsAddress, 0, 0)));
        if (perspective == 1) InterlockedIncrement64(&shownRear);
        if (perspective == 2) InterlockedIncrement64(&shownFront);
        return perspective == 1 || perspective == 2;
    }

    inline unsigned char __fastcall HudSuppression(uintptr_t localPlayer, unsigned char nativeHidden)
    {
        // This is temporary render context, refreshed at the native gate on
        // each producer invocation. Never write the native HUD option/actor.
        frameLocalPlayer = localPlayer;
        frameHudHidden = nativeHidden != 0;
        if (nativeHidden == 1 && localPlayer && InterlockedCompareExchange(&enabled, 0, 0) &&
            InterlockedCompareExchange(&showWhenHudHidden, 0, 0))
        {
            const int perspective = Perspective(static_cast<uintptr_t>(InterlockedCompareExchange64(&optionsAddress, 0, 0)));
            if (perspective == 1 || perspective == 2)
            {
                InterlockedIncrement64(&hudOverrides);
                return 0;
            }
        }
        return static_cast<unsigned char>((localPlayer ? 0 : 1) | nativeHidden);
    }

    inline unsigned char __fastcall NamesHudMask(unsigned char nativeHidden)
    {
        // Only the transient in-game player-name mask is changed. The native
        // names preference and all other metadata restrictions still apply.
        if (nativeHidden == 1 && InterlockedCompareExchange(&enabled, 0, 0) &&
            InterlockedCompareExchange(&showWhenHudHidden, 0, 0))
        {
            const int perspective = Perspective(static_cast<uintptr_t>(InterlockedCompareExchange64(&optionsAddress, 0, 0)));
            if (perspective == 1 || perspective == 2)
            {
                InterlockedIncrement64(&namesMaskOverrides);
                return 1;
            }
        }
        return nativeHidden ^ 1;
    }

    inline bool __fastcall SkipOtherHudLabels()
    {
        // The code following the actor loop also emits hovered-object text.
        // It must retain the native suppression even when our name is shown.
        return frameHudHidden;
    }

    inline bool __fastcall UseDepth(uintptr_t actor)
    {
        // Keep occlusion even if F7 turns off between inclusion and preparation.
        const bool own = actor && actor == frameLocalPlayer;
        if (own) InterlockedIncrement64(&depthSelections);
        return own;
    }

    struct NameText
    {
        std::array<char, 1024> bytes{};
        size_t length = 0;

        bool operator==(const NameText& other) const
        {
            return length == other.length && std::memcmp(bytes.data(), other.bytes.data(), length) == 0;
        }
    };

    inline bool ReadName(uintptr_t address, NameText& text)
    {
        struct NativeString { char storage[16]; size_t length, capacity; };
        NativeString value{};
        if (!Read(address, &value, sizeof(value)) || value.length >= text.bytes.size() ||
            value.capacity < value.length || value.capacity < 15) return false;
        text.length = value.length;
        if (value.capacity == 15)
            std::memcpy(text.bytes.data(), value.storage, text.length + 1);
        else
        {
            uintptr_t buffer = 0;
            std::memcpy(&buffer, value.storage, sizeof(buffer));
            if (!Read(buffer, text.bytes.data(), text.length + 1)) return false;
        }
        return text.bytes[text.length] == '\0' && !std::memchr(text.bytes.data(), '\0', text.length);
    }

    inline bool __fastcall ShouldRefreshLocalName(uintptr_t actor, uintptr_t liveString, unsigned char hasFilteredName)
    {
        constexpr uintptr_t cacheOffset = 0x310;
        if (!actor || actor != frameLocalPlayer || !InterlockedCompareExchange(&enabled, 0, 0) ||
            actor > UINTPTR_MAX - cacheOffset) return false;

        struct LastRefresh { uintptr_t actor = 0; NameText source, cached; };
        static thread_local LastRefresh last;
        if (hasFilteredName == 1)
        {
            // The native comparison can replace the cache independently of
            // the primary name. Reevaluate when the filtered variant goes away.
            last.actor = 0;
            return false;
        }

        NameText current, cached;
        if (!ReadName(liveString, current) || !current.length || !ReadName(actor + cacheOffset, cached)) return false;
        if (current == cached)
        {
            last.actor = 0;
            return false;
        }
        // A text filter may deliberately return different text. Request one
        // rebuild for each new source/cache pair and keep its native result.
        if (last.actor == actor && last.source == current && last.cached == cached) return false;
        last = {actor, current, cached};
        InterlockedIncrement64(&nameRefreshes);
        return true;
    }

    // Code is RX; callback pointers,
    // counters and destinations are in a separate RW page. No game instruction
    // with RIP-relative data is copied, and no third-party hook engine is used.
    class Code
    {
        uintptr_t address;
        std::vector<unsigned char> bytes;
    public:
        explicit Code(uintptr_t start) : address(start) { bytes.reserve(512); }
        void Emit(std::initializer_list<unsigned char> value) { bytes.insert(bytes.end(), value); }
        void Dword(int32_t value)
        {
            const auto* first = reinterpret_cast<const unsigned char*>(&value);
            bytes.insert(bytes.end(), first, first + 4);
        }
        void Rip(std::initializer_list<unsigned char> op, uintptr_t target)
        {
            Emit(op);
            const int64_t delta = static_cast<int64_t>(target) - static_cast<int64_t>(address + bytes.size() + 4);
            if (delta < INT32_MIN || delta > INT32_MAX) throw std::runtime_error("bridge displacement");
            Dword(static_cast<int32_t>(delta));
        }
        size_t Branch(unsigned char condition)
        {
            Emit({0x0F, condition});
            const size_t position = bytes.size(); Dword(0); return position;
        }
        size_t Jump()
        {
            Emit({0xE9});
            const size_t position = bytes.size(); Dword(0); return position;
        }
        void Bind(size_t position)
        {
            const int32_t delta = static_cast<int32_t>(bytes.size() - position - 4);
            std::memcpy(bytes.data() + position, &delta, 4);
        }
        void Save(bool comparison)
        {
            if (comparison) Emit({0x48, 0x3B, 0x9D, 0xB8, 0, 0, 0}); // native local-player comparison
            Emit({0x9C, 0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53});
            Emit({0x48, 0x81, 0xEC, 0x80, 0, 0, 0}); // 32-byte shadow space + XMM0..5
            for (unsigned char reg = 0; reg < 6; ++reg)
                Emit({0xF3, 0x0F, 0x7F, static_cast<unsigned char>(0x44 + reg * 8), 0x24,
                    static_cast<unsigned char>(0x20 + reg * 16)});
        }
        void Restore()
        {
            for (unsigned char reg = 0; reg < 6; ++reg)
                Emit({0xF3, 0x0F, 0x6F, static_cast<unsigned char>(0x44 + reg * 8), 0x24,
                    static_cast<unsigned char>(0x20 + reg * 16)});
            Emit({0x48, 0x81, 0xC4, 0x80, 0, 0, 0, 0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59,
                0x41, 0x58, 0x5A, 0x59, 0x58, 0x9D});
        }
        void Finish(void* output) const { std::memcpy(output, bytes.data(), bytes.size()); }
        size_t Size() const { return bytes.size(); }
    };

    inline void BuildBridges(unsigned char* memory, BridgeData* state)
    {
        const uintptr_t activeAddress = reinterpret_cast<uintptr_t>(&state->active);
        Code own(reinterpret_cast<uintptr_t>(memory));
        own.Save(true);
        own.Rip({0xF0, 0xFF, 0x05}, activeAddress); // count before loading callback
        own.Rip({0x48, 0x8B, 0x05}, reinterpret_cast<uintptr_t>(&state->ownCallback));
        own.Emit({0x48, 0x85, 0xC0});
        const size_t fallback = own.Branch(0x84);
        own.Emit({0x48, 0x89, 0xD9, 0x48, 0x8B, 0x95, 0xB8, 0, 0, 0, 0xFF, 0xD0, 0x84, 0xC0});
        const size_t skipCallback = own.Branch(0x84);
        const size_t allowedCallback = own.Branch(0x85);
        own.Bind(fallback);
        own.Emit({0x48, 0x3B, 0x9D, 0xB8, 0, 0, 0});
        const size_t skipNative = own.Branch(0x84);
        own.Bind(allowedCallback);
        own.Rip({0xF0, 0xFF, 0x0D}, activeAddress);
        own.Restore();
        own.Rip({0xFF, 0x25}, reinterpret_cast<uintptr_t>(&state->ownContinue));
        own.Bind(skipCallback); own.Bind(skipNative);
        own.Rip({0xF0, 0xFF, 0x0D}, activeAddress);
        own.Restore();
        own.Rip({0xFF, 0x25}, reinterpret_cast<uintptr_t>(&state->ownSkip));
        own.Finish(memory);

        Code depth(reinterpret_cast<uintptr_t>(memory + 512));
        depth.Save(false);
        depth.Rip({0xF0, 0xFF, 0x05}, activeAddress);
        depth.Rip({0x48, 0x8B, 0x05}, reinterpret_cast<uintptr_t>(&state->depthCallback));
        depth.Emit({0x48, 0x85, 0xC0});
        const size_t noCallback = depth.Branch(0x84);
        depth.Emit({0x49, 0x8D, 0x4E, 0xF8, 0xFF, 0xD0}); // r14 = Actor + 8
        const size_t haveResult = depth.Jump();
        depth.Bind(noCallback);
        depth.Emit({0x31, 0xC0});
        depth.Bind(haveResult);
        depth.Emit({0x88, 0x84, 0x24, 0x10, 0x01, 0, 0}); // original rsp+50h
        depth.Rip({0xF0, 0xFF, 0x0D}, activeAddress);
        depth.Restore();
        depth.Rip({0xFF, 0x25}, reinterpret_cast<uintptr_t>(&state->depthContinue));
        depth.Finish(memory + 512);

        Code hud(reinterpret_cast<uintptr_t>(memory + 1024));
        hud.Save(false);
        hud.Rip({0xF0, 0xFF, 0x05}, activeAddress);
        hud.Rip({0x48, 0x8B, 0x05}, reinterpret_cast<uintptr_t>(&state->hudCallback));
        hud.Emit({0x48, 0x85, 0xC0});
        const size_t nativeHud = hud.Branch(0x84);
        // Original AL is at saved RAX (+0xB0); the local player is at RBP+0xB8.
        hud.Emit({0x48, 0x8B, 0x8D, 0xB8, 0, 0, 0, 0x0F, 0xB6, 0x94, 0x24, 0xB0, 0, 0, 0, 0xFF, 0xD0});
        hud.Emit({0x88, 0x84, 0x24, 0xB0, 0, 0, 0}); // replace saved AL only
        hud.Rip({0xF0, 0xFF, 0x0D}, activeAddress);
        hud.Restore();
        // Preserve the native preference in R14B and replay its AND with HUD visibility.
        for (unsigned char byte : hudprofile::kGateOriginal) hud.Emit({byte});
        hud.Rip({0xFF, 0x25}, reinterpret_cast<uintptr_t>(&state->hudContinue));
        hud.Bind(nativeHud);
        hud.Rip({0xF0, 0xFF, 0x0D}, activeAddress);
        hud.Restore();
        for (unsigned char byte : hudprofile::kGateOriginal) hud.Emit({byte});
        hud.Rip({0xFF, 0x25}, reinterpret_cast<uintptr_t>(&state->hudContinue));
        hud.Finish(memory + 1024);

        Code loop(reinterpret_cast<uintptr_t>(memory + 1536));
        loop.Save(false);
        loop.Rip({0xF0, 0xFF, 0x05}, activeAddress);
        // Only the taken native JE exits the loop; preserve its saved ZF.
        loop.Emit({0xF6, 0x84, 0x24, 0xB8, 0, 0, 0, 0x40});
        const size_t continueLoop = loop.Branch(0x84);
        loop.Rip({0x48, 0x8B, 0x05}, reinterpret_cast<uintptr_t>(&state->loopExitCallback));
        loop.Emit({0x48, 0x85, 0xC0});
        const size_t otherLabels = loop.Branch(0x84);
        loop.Emit({0xFF, 0xD0, 0x84, 0xC0});
        const size_t nativeLabels = loop.Branch(0x84);
        loop.Rip({0xF0, 0xFF, 0x0D}, activeAddress);
        loop.Restore();
        loop.Rip({0xFF, 0x25}, reinterpret_cast<uintptr_t>(&state->hudCleanup));
        loop.Bind(otherLabels);
        loop.Bind(nativeLabels);
        loop.Rip({0xF0, 0xFF, 0x0D}, activeAddress);
        loop.Restore();
        loop.Rip({0xFF, 0x25}, reinterpret_cast<uintptr_t>(&state->otherLabels));
        loop.Bind(continueLoop);
        loop.Rip({0xF0, 0xFF, 0x0D}, activeAddress);
        loop.Restore();
        loop.Rip({0xFF, 0x25}, reinterpret_cast<uintptr_t>(&state->loopContinue));
        loop.Finish(memory + 1536);

        Code mask(reinterpret_cast<uintptr_t>(memory + 2048));
        mask.Save(false);
        mask.Rip({0xF0, 0xFF, 0x05}, activeAddress);
        mask.Rip({0x48, 0x8B, 0x05}, reinterpret_cast<uintptr_t>(&state->namesMaskCallback));
        mask.Emit({0x48, 0x85, 0xC0});
        const size_t nativeMask = mask.Branch(0x84);
        mask.Emit({0x0F, 0xB6, 0x8C, 0x24, 0xB0, 0, 0, 0, 0xFF, 0xD0});
        mask.Emit({0x88, 0x84, 0x24, 0xB0, 0, 0, 0}); // replace saved AL only
        mask.Rip({0xF0, 0xFF, 0x0D}, activeAddress);
        mask.Restore();
        mask.Emit({0x84, 0xC0}); // defined flags of native XOR AL,1
        const size_t loadNames = mask.Jump();
        mask.Bind(nativeMask);
        mask.Rip({0xF0, 0xFF, 0x0D}, activeAddress);
        mask.Restore();
        mask.Emit({0x34, 0x01});
        mask.Bind(loadNames);
        mask.Emit({0x88, 0x85, 0xE1, 0x2D, 0, 0}); // write the native temporary visibility flag
        mask.Rip({0xFF, 0x25}, reinterpret_cast<uintptr_t>(&state->namesMaskContinue));
        mask.Finish(memory + 2048);

        Code refresh(reinterpret_cast<uintptr_t>(memory + 2560));
        refresh.Emit({0x80, 0xBD, 0x80, 0x01, 0x00, 0x00, 0x01}); // displaced optional filtered-name comparison
        refresh.Save(false);
        refresh.Rip({0xF0, 0xFF, 0x05}, activeAddress);
        refresh.Rip({0x48, 0x8B, 0x05}, reinterpret_cast<uintptr_t>(&state->refreshNameCallback));
        refresh.Emit({0x48, 0x85, 0xC0});
        const size_t noRefreshCallback = refresh.Branch(0x84);
        refresh.Emit({0x48, 0x89, 0xD9, 0x4C, 0x89, 0xEA}); // actor and primary name
        refresh.Emit({0x44, 0x0F, 0xB6, 0x85, 0x80, 0x01, 0x00, 0x00}); // optional filtered-name flag
        refresh.Emit({0xFF, 0xD0});
        refresh.Bind(noRefreshCallback);
        refresh.Emit({0xF6, 0x84, 0x24, 0xB8, 0, 0, 0, 0x40}); // original ZF
        const size_t compareFiltered = refresh.Branch(0x85);
        refresh.Emit({0x84, 0xC0});
        const size_t skipUnchanged = refresh.Branch(0x84);
        const auto leaveRefresh = [&](const uintptr_t& destination)
        {
            refresh.Rip({0xF0, 0xFF, 0x0D}, activeAddress);
            refresh.Restore();
            refresh.Rip({0xFF, 0x25}, reinterpret_cast<uintptr_t>(&destination));
        };
        leaveRefresh(state->refreshCleanup);
        refresh.Bind(compareFiltered);
        leaveRefresh(state->refreshCompare);
        refresh.Bind(skipUnchanged);
        leaveRefresh(state->refreshSkip);
        refresh.Finish(memory + 2560);
        if (own.Size() > 512 || depth.Size() > 512 || hud.Size() > 512 || loop.Size() > 512 ||
            mask.Size() > 512 || refresh.Size() > 512)
            throw std::runtime_error("nametag bridge size");
    }

    // All storage and handles are prepared before suspending any game thread.
    // While frozen, use only kernel APIs and fixed buffers (no CRT allocation,
    // logging, loader operations, or calls into game code).
    class FrozenThreads
    {
        struct Entry { DWORD id = 0; HANDLE handle = nullptr; bool suspended = false; };
        std::array<Entry, 2048> threads{};
        size_t count = 0;
    public:
        ~FrozenThreads()
        {
            for (size_t i = 0; i < count; ++i)
                if (threads[i].suspended) ResumeThread(threads[i].handle);
            for (size_t i = 0; i < count; ++i) CloseHandle(threads[i].handle);
        }
        bool Freeze()
        {
            const DWORD process = GetCurrentProcessId(), self = GetCurrentThreadId();
            HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            if (snapshot == INVALID_HANDLE_VALUE) return false;
            THREADENTRY32 entry{};
            entry.dwSize = sizeof(entry);
            bool success = Thread32First(snapshot, &entry) != FALSE;
            while (success)
            {
                if (entry.th32OwnerProcessID == process && entry.th32ThreadID != self)
                {
                    if (count == threads.size()) { success = false; break; }
                    HANDLE handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                        FALSE, entry.th32ThreadID);
                    if (!handle) { success = false; break; }
                    threads[count++] = {entry.th32ThreadID, handle, false};
                }
                if (!Thread32Next(snapshot, &entry))
                { success = GetLastError() == ERROR_NO_MORE_FILES; break; }
            }
            CloseHandle(snapshot);
            if (!success) return false;
            for (size_t i = 0; i < count; ++i)
            {
                if (SuspendThread(threads[i].handle) != static_cast<DWORD>(-1)) threads[i].suspended = true;
                else
                {
                    DWORD exit = STILL_ACTIVE;
                    if (!GetExitCodeThread(threads[i].handle, &exit) || exit == STILL_ACTIVE) return false;
                }
            }
            // Refuse if a thread was created since the first snapshot. All
            // existing threads are stopped, so none can now create another.
            snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            if (snapshot == INVALID_HANDLE_VALUE) return false;
            success = Thread32First(snapshot, &entry) != FALSE;
            while (success)
            {
                if (entry.th32OwnerProcessID == process && entry.th32ThreadID != self)
                {
                    bool found = false;
                    for (size_t i = 0; i < count; ++i) if (threads[i].id == entry.th32ThreadID) found = true;
                    if (!found) { success = false; break; }
                }
                if (!Thread32Next(snapshot, &entry))
                { success = GetLastError() == ERROR_NO_MORE_FILES; break; }
            }
            CloseHandle(snapshot);
            return success;
        }
        bool Outside(uintptr_t start, size_t size) const
        {
            for (size_t i = 0; i < count; ++i)
            {
                if (!threads[i].suspended) continue;
                CONTEXT context{};
                context.ContextFlags = CONTEXT_CONTROL;
                if (!GetThreadContext(threads[i].handle, &context)) return false;
                if (context.Rip >= start && context.Rip < start + size) return false;
            }
            return true;
        }
    };

    inline bool WritePatch(Patch& patch, bool install)
    {
        const auto& expected = install ? patch.original : patch.replacement;
        const auto& desired = install ? patch.replacement : patch.original;
        if (!Matches(patch.address, expected.data(), patch.size)) return false;
        DWORD oldProtection = 0;
        void* target = reinterpret_cast<void*>(patch.address);
        if (!VirtualProtect(target, patch.size, PAGE_EXECUTE_READWRITE, &oldProtection)) return false;
        if (!patch.originalProtection) patch.originalProtection = oldProtection;
        patch.protectionPending = true;
        SIZE_T count = 0;
        const bool written = WriteProcessMemory(GetCurrentProcess(), target, desired.data(), patch.size, &count) && count == patch.size;
        if (written) patch.installed = install;
        else
        {
            // Roll back a partial write before allowing any thread to resume.
            const bool rolledBack = WriteProcessMemory(GetCurrentProcess(), target, expected.data(), patch.size, &count) &&
                count == patch.size && Matches(patch.address, expected.data(), patch.size);
            // If rollback fails, conservatively retain the bridge and refuse
            // unload; never treat a partial jump as restored code.
            if (!rolledBack) patch.installed = true;
        }
        const bool flushed = FlushInstructionCache(GetCurrentProcess(), target, patch.size) != FALSE;
        patch.cachePending = !flushed;
        DWORD ignored = 0;
        const bool protectedAgain = VirtualProtect(target, patch.size, patch.originalProtection, &ignored) != FALSE;
        patch.protectionPending = !protectedAgain;
        return written && flushed && protectedAgain && Matches(patch.address, desired.data(), patch.size);
    }

    inline bool Jump(Patch& patch, uintptr_t address, const unsigned char* original, size_t size, uintptr_t destination)
    {
        const int64_t delta = static_cast<int64_t>(destination) - static_cast<int64_t>(address + 5);
        if (delta < INT32_MIN || delta > INT32_MAX || size < 5 || size > patch.original.size()) return false;
        patch.address = address; patch.size = size;
        std::memcpy(patch.original.data(), original, size);
        patch.replacement.fill(0x90); patch.replacement[0] = 0xE9;
        const int32_t relative = static_cast<int32_t>(delta);
        std::memcpy(patch.replacement.data() + 1, &relative, 4);
        return true;
    }

    inline unsigned char* AllocateNear(uintptr_t target)
    {
        SYSTEM_INFO info{}; GetSystemInfo(&info);
        const uintptr_t granularity = info.dwAllocationGranularity;
        const uintptr_t aligned = target & ~(granularity - 1);
        // All code sites lie within 46 MiB; a nearby allocation can
        // serve them together. Fixed RVAs never imply a fixed allocation address.
        for (uintptr_t distance = granularity; distance < 0x40000000; distance += granularity)
        {
            for (uintptr_t candidate : {aligned + distance, aligned > distance ? aligned - distance : 0})
            {
                if (!candidate) continue;
                MEMORY_BASIC_INFORMATION region{};
                if (!VirtualQuery(reinterpret_cast<void*>(candidate), &region, sizeof(region)) || region.State != MEM_FREE) continue;
                auto* memory = static_cast<unsigned char*>(VirtualAlloc(reinterpret_cast<void*>(candidate), kAllocationSize,
                    MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
                if (memory) return memory;
            }
        }
        return nullptr;
    }

    template<size_t N, typename Verify>
    inline bool ChangePatchSet(std::array<Patch, N>& sites, bool install, Verify verify)
    {
        FrozenThreads frozen;
        if (!frozen.Freeze() || !verify()) return false;
        for (const auto& patch : sites)
            if (!frozen.Outside(patch.address, patch.size)) return false;
        // Check all sites, including ones already in the desired state.
        for (const auto& patch : sites)
            if (!patch.size || !Matches(patch.address,
                patch.installed ? patch.replacement.data() : patch.original.data(), patch.size)) return false;
        for (auto& patch : sites)
        {
            if (patch.installed != install && !WritePatch(patch, install)) return false;
            if (patch.protectionPending)
            {
                DWORD ignored = 0;
                if (!VirtualProtect(reinterpret_cast<void*>(patch.address), patch.size, patch.originalProtection, &ignored)) return false;
                patch.protectionPending = false;
            }
            if (patch.cachePending)
            {
                if (!FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(patch.address), patch.size)) return false;
                patch.cachePending = false;
            }
        }
        return true;
    }

    inline bool ChangePatches(bool install)
    {
        return ChangePatchSet(patches, install, [] { return true; });
    }

    inline bool Shutdown()
    {
        stopping = true;
        InterlockedExchange(&enabled, 0);
        InterlockedExchange(&enableByDefaultPending, 0);
        InterlockedExchange(&readiness, 3);
        InterlockedExchange64(&optionsAddress, 0);
        if (!bridge) return true;
        bool pending = false;
        for (const auto& patch : patches)
            pending |= patch.installed || patch.protectionPending || patch.cachePending;
        if (pending && !ChangePatches(false))
        { status = "restore-pending"; return false; }
        InterlockedExchangePointer(&data->ownCallback, nullptr);
        InterlockedExchangePointer(&data->depthCallback, nullptr);
        InterlockedExchangePointer(&data->hudCallback, nullptr);
        InterlockedExchangePointer(&data->loopExitCallback, nullptr);
        InterlockedExchangePointer(&data->namesMaskCallback, nullptr);
        InterlockedExchangePointer(&data->refreshNameCallback, nullptr);
        if (InterlockedCompareExchange(&data->active, 0, 0))
        { status = "callbacks-draining"; return false; }
        // Counters begin before callback loads. After clearing the pointers and
        // draining, no thread can call or return into this DLL. Also exclude
        // threads between a patched jump and the first counter instruction.
        {
            FrozenThreads frozen;
            if (!frozen.Freeze() || !frozen.Outside(reinterpret_cast<uintptr_t>(bridge), kAllocationSize) ||
                InterlockedCompareExchange(&data->active, 0, 0))
            { status = "bridge-draining"; return false; }
            if (!VirtualFree(bridge, 0, MEM_RELEASE)) { status = "bridge-release-pending"; return false; }
            bridge = nullptr; data = nullptr;
        }
        status = "restored";
        return true;
    }

    inline bool Initialize(uintptr_t base, bool supported, bool showHidden = true)
    {
        InterlockedExchange(&enabled, 0);
        InterlockedExchange(&enableByDefaultPending, 0);
        InterlockedExchange64(&optionsAddress, 0);
        InterlockedExchange(&showWhenHudHidden, showHidden ? 1 : 0);
        stopping = false;
        if (!ValidateProfile(base, supported))
        { status = "profile-refused"; InterlockedExchange(&readiness, 3); return false; }
        bridge = AllocateNear(base + kOwnGateRva);
        if (!bridge) { status = "allocation-refused"; InterlockedExchange(&readiness, 3); return false; }
        data = reinterpret_cast<BridgeData*>(bridge + kDataOffset);
        data->ownCallback = reinterpret_cast<void*>(&ShouldInclude);
        data->depthCallback = reinterpret_cast<void*>(&UseDepth);
        data->hudCallback = reinterpret_cast<void*>(&HudSuppression);
        data->loopExitCallback = reinterpret_cast<void*>(&SkipOtherHudLabels);
        data->namesMaskCallback = reinterpret_cast<void*>(&NamesHudMask);
        data->refreshNameCallback = reinterpret_cast<void*>(&ShouldRefreshLocalName);
        data->ownContinue = base + kOwnGateRva + sizeof(kOwnOriginal);
        data->ownSkip = base + kOwnSkipRva;
        data->depthContinue = base + kDepthGateRva + sizeof(kDepthOriginal);
        data->hudContinue = base + hudprofile::kGateRva + sizeof(hudprofile::kGateOriginal);
        data->loopContinue = base + hudprofile::kLoopExitRva + sizeof(hudprofile::kLoopExitOriginal);
        data->otherLabels = base + hudprofile::kOtherLabelsRva;
        data->hudCleanup = base + hudprofile::kCleanupRva;
        data->namesMaskContinue = base + hudprofile::kNamesMaskRva + sizeof(hudprofile::kNamesMaskOriginal);
        data->refreshCompare = base + kRefreshGateRva + sizeof(kRefreshGate);
        data->refreshSkip = base + kRefreshSkipRva;
        data->refreshCleanup = base + kRefreshCleanupRva;
        try { BuildBridges(bridge, data); }
        catch (...)
        {
            Shutdown(); status = "bridge-build-refused";
            InterlockedExchange(&readiness, 3); return false;
        }
        DWORD previous = 0;
        const bool prepared = Jump(patches[0], base + kOwnGateRva, kOwnOriginal, sizeof(kOwnOriginal), reinterpret_cast<uintptr_t>(bridge)) &&
            Jump(patches[1], base + kDepthGateRva, kDepthOriginal, sizeof(kDepthOriginal), reinterpret_cast<uintptr_t>(bridge + 512)) &&
            Jump(patches[2], base + hudprofile::kGateRva, hudprofile::kGateOriginal, sizeof(hudprofile::kGateOriginal), reinterpret_cast<uintptr_t>(bridge + 1024)) &&
            Jump(patches[3], base + hudprofile::kLoopExitRva, hudprofile::kLoopExitOriginal, sizeof(hudprofile::kLoopExitOriginal), reinterpret_cast<uintptr_t>(bridge + 1536)) &&
            Jump(patches[4], base + hudprofile::kNamesMaskRva, hudprofile::kNamesMaskOriginal, sizeof(hudprofile::kNamesMaskOriginal), reinterpret_cast<uintptr_t>(bridge + 2048)) &&
            Jump(patches[5], base + kRefreshGateRva, kRefreshGate, sizeof(kRefreshGate), reinterpret_cast<uintptr_t>(bridge + 2560)) &&
            VirtualProtect(bridge, kDataOffset, PAGE_EXECUTE_READ, &previous) &&
            FlushInstructionCache(GetCurrentProcess(), bridge, kDataOffset);
        bool installed = false;
        if (prepared)
        {
            for (int attempt = 0; attempt < 3 && !installed; ++attempt)
            {
                installed = ChangePatches(true);
                if (!installed) Sleep(16);
            }
        }
        if (!installed)
        {
            status = "install-refused";
            // A partial installation still owns its bridge until restoration.
            Shutdown();
            status = bridge ? "restore-pending" : "install-refused";
            InterlockedExchange(&readiness, 3);
            return false;
        }
        status = "waiting-options";
        InterlockedExchange(&readiness, 1);
        InterlockedExchange(&enableByDefaultPending, 1);
        return true;
    }

    inline bool EnableByDefault()
    {
        if (stopping || !data || InterlockedCompareExchange(&readiness, 0, 0) != 2) return false;
        InterlockedExchange(&enabled, 1);
        return true;
    }

    inline void BindOptions(uintptr_t options)
    {
        if (!bridge || stopping) return;
        for (const auto& patch : patches) if (!patch.installed) return;
        const bool valid = Perspective(options) >= 0;
        InterlockedExchange64(&optionsAddress, valid ? static_cast<LONG64>(options) : 0);
        InterlockedExchange(&readiness, valid ? 2 : 1);
        status = valid ? "ready" : "waiting-options";
        if (valid && InterlockedCompareExchange(&enableByDefaultPending, 0, 0) && EnableByDefault())
            InterlockedExchange(&enableByDefaultPending, 0);
    }

    inline bool Toggle()
    {
        if (stopping || InterlockedCompareExchange(&readiness, 0, 0) != 2) return false;
        InterlockedExchange(&enabled, InterlockedCompareExchange(&enabled, 0, 0) ? 0 : 1);
        return true;
    }
}
