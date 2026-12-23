#pragma once

#include "ScreenInput.h"

namespace autoreq::profile
{
    // 1.26.7101.0 ClientInstance connection lifecycle. These fields can veto
    // eligibility. They cannot authenticate a server or identify a match.
    constexpr uintptr_t kStateOffset = 0xBB0;
    constexpr uintptr_t kSuccessMethodRva = 0x799B880;
    constexpr uintptr_t kCancelMethodRva = 0x796EBF0;
    constexpr uintptr_t kSuccessRva = 0x799B97A;
    constexpr unsigned char kSuccessBytes[] = {
        0xE8, 0x31, 0x30, 0xFD, 0xFF, 0x80, 0xBE, 0xB4, 0x0B, 0x00, 0x00, 0x01, 0x75, 0x0C,
        0xC6, 0x86, 0xB4, 0x0B, 0x00, 0x00, 0x00, 0xE9, 0xD4, 0x00, 0x00, 0x00, 0x4C, 0x8D,
        0xB6, 0xB0, 0x0B, 0x00, 0x00, 0x41, 0x83, 0x3E, 0x03
    };
    constexpr uintptr_t kConnectingRva = 0x799B9A5;
    constexpr unsigned char kConnectingBytes[] = {
        0x48, 0x8D, 0x0D, 0x15, 0x38, 0xF3, 0x08, 0x48, 0x89, 0x4D, 0xE0, 0x48, 0xC7, 0x45,
        0xE8, 0x0A, 0x00, 0x00, 0x00, 0x48, 0x8D, 0x0D, 0xAE, 0x13, 0xEB, 0x08
    };
    constexpr uintptr_t kExpectedRva = 0x799B9CB;
    constexpr unsigned char kExpectedBytes[] = {
        0xC7, 0x45, 0x10, 0x02, 0x00, 0x00, 0x00
    };
    constexpr uintptr_t kConnectedRva = 0x799B9EF;
    constexpr unsigned char kConnectedBytes[] = {
        0xE8, 0x2C, 0x1F, 0x77, 0xFA, 0x41, 0xC7, 0x06, 0x03, 0x00, 0x00, 0x00
    };
    constexpr uintptr_t kCancelRva = 0x796ED7E;
    constexpr unsigned char kCancelBytes[] = {
        0x48, 0x81, 0xC6, 0xB0, 0x0B, 0x00, 0x00, 0x48, 0x8D, 0x05, 0x35, 0x04, 0xF6, 0x08
    };
    constexpr uintptr_t kCanceledRva = 0x796EDFC;
    constexpr unsigned char kCanceledBytes[] = {
        0xE8, 0x1F, 0xEB, 0x79, 0xFA, 0x90, 0xC7, 0x06, 0x00, 0x00, 0x00, 0x00
    };
    constexpr uintptr_t kDisconnectRva = 0x797AA9B;
    constexpr unsigned char kDisconnectBytes[] = {
        0x48, 0x81, 0xC7, 0xB0, 0x0B, 0x00, 0x00, 0x48, 0x89, 0x4C, 0x24, 0x30, 0x4C, 0x89,
        0x74, 0x24, 0x28, 0x48, 0x89, 0x5C, 0x24, 0x20, 0x48, 0x89, 0xF9, 0x89, 0xC2, 0x45,
        0x31, 0xC0, 0x41, 0x89, 0xF1, 0xE8, 0xDF, 0x36, 0x79, 0xFA
    };
    constexpr uintptr_t kResetRva = 0x210E25B;
    constexpr unsigned char kResetBytes[] = {
        0xE8, 0xC0, 0xF6, 0xFF, 0xFF, 0x8B, 0x07, 0xC7, 0x07, 0x00, 0x00, 0x00, 0x00, 0x83,
        0xF8, 0x03, 0x0F, 0x84, 0x6F, 0x01, 0x00, 0x00, 0x83, 0xF8, 0x02, 0x0F, 0x85, 0x9A,
        0x02, 0x00, 0x00
    };
    constexpr uintptr_t kCancelNameRva = 0x796ED9E;
    constexpr unsigned char kCancelNameBytes[] = {
        0x48, 0x8D, 0x05, 0x29, 0x7D, 0xFB, 0x08
    };
    constexpr uintptr_t kDisconnectNameRva = 0x210E1F9;
    constexpr unsigned char kDisconnectNameBytes[] = {
        0x48, 0x8D, 0x05, 0x45, 0x16, 0x81, 0x0E
    };

    inline bool Matches(uintptr_t base)
    {
        return base && base == screens::moduleBase && screens::profileValid &&
            screens::Slot(base, screens::kClientVtableRva, 0xAB0, kSuccessMethodRva) &&
            screens::Slot(base, screens::kClientVtableRva, 0x20, kCancelMethodRva) &&
            screens::Code(base, kSuccessRva, kSuccessBytes) &&
            screens::Code(base, kConnectingRva, kConnectingBytes) &&
            screens::Code(base, kExpectedRva, kExpectedBytes) &&
            screens::Code(base, kConnectedRva, kConnectedBytes) &&
            screens::Code(base, kCancelRva, kCancelBytes) &&
            screens::Code(base, kCanceledRva, kCanceledBytes) &&
            screens::Code(base, kDisconnectRva, kDisconnectBytes) &&
            screens::Code(base, kResetRva, kResetBytes) &&
            screens::Code(base, kCancelNameRva, kCancelNameBytes) &&
            screens::Code(base, kDisconnectNameRva, kDisconnectNameBytes) &&
            screens::ImageBytes(base, 0x1084CD6D, "onConnectingResultSuccess", PAGE_READONLY) &&
            screens::ImageBytes(base, 0x10926ACE, "onConnectingResultCanceled", PAGE_READONLY) &&
            screens::ImageBytes(base, 0x1091F845, "onDisconnected", PAGE_READONLY);
    }

    inline bool Connected(uintptr_t client, uintptr_t game)
    {
        // Normal success changes Connecting (2) to 3. Cancellation and
        // disconnect clear it. A nonzero adjacent bypass flag is ambiguous.
        uintptr_t owner = 0;
        uint32_t state = 0;
        uint8_t bypass = 1;
        return client && client <= UINTPTR_MAX - kStateOffset - 5 && game &&
            screens::client.load() == client && screens::Type(client, screens::kClientVtableRva) &&
            screens::Read(client + screens::kClientGameOffset, owner) && owner == game &&
            screens::Type(game, screens::kGameVtableRva) &&
            screens::Read(client + kStateOffset, state) && state == 3 &&
            screens::Read(client + kStateOffset + 4, bypass) && !bypass;
    }
}
