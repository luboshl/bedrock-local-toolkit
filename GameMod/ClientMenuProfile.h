#pragma once

#include "Nametag.h"

namespace clientmenu::profile
{
    constexpr uintptr_t kPresent = 0xE81308F;
    constexpr uintptr_t kSubmit = 0xE833BA5;
    constexpr uintptr_t kWheel = 0x8C74B;
    constexpr uintptr_t kWheelEvent = 0x8C784;
    constexpr uintptr_t kMove = 0x8C47D;
    constexpr uintptr_t kMoveAlternate = 0x9930F;
    constexpr uintptr_t kButton = 0x8C148;
    constexpr uintptr_t kLeftPress = 0x8BBAC;
    constexpr uintptr_t kWindowButton = 0x98BB9;
    constexpr uintptr_t kButtonDispatch = 0x3315D0;
    constexpr uintptr_t kGameInputButtonDispatch = 0x8C0EF;
    constexpr uintptr_t kWindowButtonDispatch = 0x98B8C;
    constexpr unsigned char kButtonEntry[]{0x55,0x41,0x56,0x56,0x57,0x53,0x48,0x83,0xec,0x50,
        0x48,0x8d,0x6c,0x24,0x50,0x48};

    template<size_t Size>
    inline bool Matches(uintptr_t base, uintptr_t rva, const unsigned char (&bytes)[Size])
    {
        MEMORY_BASIC_INFORMATION memory{};
        return VirtualQuery(reinterpret_cast<const void*>(base + rva), &memory, sizeof(memory)) &&
            memory.Type == MEM_IMAGE && reinterpret_cast<uintptr_t>(memory.AllocationBase) == base &&
            (memory.Protect & 0xff) == PAGE_EXECUTE_READ && nametag::Matches(base + rva, bytes, Size);
    }

    inline bool Verify(uintptr_t base)
    {
        constexpr unsigned char present[]{0x48,0x8b,0x8e,0xd8,0x02,0,0,0x48,0x8b,0x01,
            0x48,0x8b,0x40,0x40,0x44,0x89,0xfa,0x41,0x89,0xe8,0xff,0x15,0x81,0xdf,0x18,0x01};
        constexpr unsigned char submit[]{0x48,0x8b,0x8f,0x68,0x92,0xcc,0,0x48,0x8b,0x01,
            0x48,0x8b,0x40,0x50,0x4c,0x8d,0x85,0xe0,0x07,0,0,0xff,0x15,0x6b,0xd4,0x16,0x01};
        constexpr unsigned char move[]{0x31,0xd2,0x45,0x31,0xc0,0xe8,0xb3,0xb0,0x39,0};
        constexpr unsigned char moveAlternate[]{0x31,0xd2,0x45,0x31,0xc0,0x45,0x31,0xc9,0xe8,0x21,0xe2,0x38,0};
        constexpr unsigned char button[]{0x48,0x8b,0x95,0x98,0x01,0,0,0x44,0x0f,0xb6,0x85,0x60,0x01,0,0,
            0xe8,0xe8,0xb3,0x39,0};
        constexpr unsigned char leftPress[]{0xb2,0x01,0x41,0xb0,0x01,0xe8,0x84,0xb9,0x39,0};
        constexpr unsigned char windowButton[]{0x44,0x89,0xf2,0x41,0x89,0xd8,0x41,0x89,0xf9,0xe8,0x77,0xe9,0x38,0};
        constexpr unsigned char gameInputDispatch[]{0x8d,0x48,0xff,0xe8,0xe1,0x54,0x2a,0};
        constexpr unsigned char windowDispatch[]{0x89,0xda,0xe8,0x44,0x8a,0x29,0};
        return Matches(base, kPresent - sizeof(present), present) &&
            Matches(base, kSubmit - sizeof(submit), submit) &&
            Matches(base, kMove - sizeof(move), move) &&
            Matches(base, kMoveAlternate - sizeof(moveAlternate), moveAlternate) &&
            Matches(base, kButton - sizeof(button), button) &&
            Matches(base, kLeftPress - sizeof(leftPress), leftPress) &&
            Matches(base, kWindowButton - sizeof(windowButton), windowButton) &&
            Matches(base, kButtonDispatch, kButtonEntry) &&
            Matches(base, kGameInputButtonDispatch - sizeof(gameInputDispatch), gameInputDispatch) &&
            Matches(base, kWindowButtonDispatch - sizeof(windowDispatch), windowDispatch);
    }
}
