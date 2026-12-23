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

    // The local launcher supplies a connection record through the client
    // subobject at +0x98. Both connect paths use the same record writer.
    constexpr uintptr_t kLocalTableRva = 0x105DC060;
    constexpr uintptr_t kLocalMethodRva = 0x796EAC0;
    constexpr uintptr_t kConnectMethodRva = 0x796E1E0;
    constexpr uintptr_t kLocalOffset = 0xBBA;
    constexpr uintptr_t kPresentOffset = 0xDA0;
    constexpr uintptr_t kLocalOwnerRva = 0x796491D;
    constexpr unsigned char kLocalOwnerBytes[] = {
        0x48, 0x8D, 0x05, 0x3C, 0x77, 0xC7, 0x08, 0x49, 0x89, 0x85, 0x98, 0x00, 0x00, 0x00
    };
    constexpr uintptr_t kLocalCallRva = 0x796EB9A;
    constexpr unsigned char kLocalCallBytes[] = {
        0x48, 0x81, 0xC1, 0x18, 0x0B, 0x00, 0x00, 0x48, 0x8D, 0x54, 0x24, 0x20, 0xE8, 0x35,
        0xF1, 0x79, 0xFA
    };
    constexpr uintptr_t kLocalStartNameRva = 0x210DD28;
    constexpr unsigned char kLocalStartNameBytes[] = {
        0x48, 0x8D, 0x05, 0x4B, 0x3F, 0x76, 0x0E
    };
    constexpr uintptr_t kLocalStartRva = 0x210DD82;
    constexpr unsigned char kLocalStartBytes[] = {
        0xC7, 0x06, 0x01, 0x00, 0x00, 0x00, 0x8B, 0x86, 0xF8, 0x01, 0x00, 0x00, 0x89, 0xC1,
        0xFF, 0xC0, 0x66, 0x89, 0x86, 0xF8, 0x01, 0x00, 0x00, 0x66, 0x89, 0x4D, 0xA8, 0xC6,
        0x45, 0xAA, 0x01
    };
    constexpr uintptr_t kLocalStoreRva = 0x210DFFD;
    constexpr unsigned char kLocalStoreBytes[] = {
        0x48, 0x8D, 0x55, 0xA8, 0x48, 0x89, 0xF1, 0x45, 0x31, 0xC0, 0xE8, 0x04, 0xD1, 0xFF,
        0xFF
    };
    constexpr uintptr_t kRecordWriteRva = 0x210B13F;
    constexpr unsigned char kRecordWriteBytes[] = {
        0x48, 0x89, 0xCE, 0xC6, 0x41, 0x04, 0x00, 0x0F, 0xB6, 0x81, 0xF0, 0x01, 0x00, 0x00,
        0x48, 0x8B, 0x0A, 0x48, 0x89, 0x4E, 0x08
    };
    constexpr uintptr_t kRecordPresentRva = 0x210B3F8;
    constexpr unsigned char kRecordPresentBytes[] = {
        0xC6, 0x86, 0xF0, 0x01, 0x00, 0x00, 0x01
    };
    constexpr uintptr_t kConnectOwnerRva = 0x796E2B2;
    constexpr unsigned char kConnectOwnerBytes[] = {
        0x4C, 0x8D, 0xBE, 0xB0, 0x0B, 0x00, 0x00, 0x80, 0xBE, 0xA0, 0x0D, 0x00, 0x00, 0x01
    };
    constexpr uintptr_t kConnectCallRva = 0x796E313;
    constexpr unsigned char kConnectCallBytes[] = {
        0x4C, 0x89, 0xF9, 0x89, 0xDA, 0x41, 0x89, 0xC0, 0x49, 0x89, 0xF9, 0xE8, 0xED, 0xE8,
        0x79, 0xFA
    };
    constexpr uintptr_t kConnectFlagRva = 0x210CC57;
    constexpr unsigned char kConnectFlagBytes[] = {
        0x88, 0x95, 0xDE, 0x03, 0x00, 0x00, 0x88, 0x95, 0xF2, 0x01, 0x00, 0x00
    };
    constexpr uintptr_t kLocalBranchRva = 0x210D095;
    constexpr unsigned char kLocalBranchBytes[] = {
        0x80, 0xBD, 0xDE, 0x03, 0x00, 0x00, 0x00, 0x0F, 0x84, 0xDE, 0x01, 0x00, 0x00, 0x80,
        0xBE, 0xF0, 0x01, 0x00, 0x00, 0x01, 0x0F, 0x85, 0xD1, 0x01, 0x00, 0x00, 0x80, 0x7E,
        0x0A, 0x00, 0x0F, 0x84, 0xC7, 0x01, 0x00, 0x00, 0x48, 0x8D, 0x05, 0xCD, 0x4B, 0x76,
        0x0E, 0x48, 0x89, 0x85, 0x90, 0x01, 0x00, 0x00, 0x48, 0xC7, 0x85, 0x98, 0x01, 0x00,
        0x00, 0x13, 0x00, 0x00, 0x00, 0x48, 0x8D, 0x05, 0xC8, 0x4B, 0x76, 0x0E
    };
    constexpr uintptr_t kConnectCopyRva = 0x210D2F6;
    constexpr unsigned char kConnectCopyBytes[] = {
        0x48, 0x8B, 0x85, 0xF0, 0x01, 0x00, 0x00, 0x48, 0x89, 0x45, 0xA8
    };
    constexpr uintptr_t kConnectStoreRva = 0x210D644;
    constexpr unsigned char kConnectStoreBytes[] = {
        0x48, 0x8D, 0x55, 0xA8, 0x48, 0x89, 0xF1, 0x44, 0x0F, 0xB6, 0x85, 0xDF, 0x03, 0x00,
        0x00, 0xE8, 0xB8, 0xDA, 0xFF, 0xFF, 0x90, 0x66, 0xFF, 0x86, 0xF8, 0x01, 0x00, 0x00,
        0xC7, 0x06, 0x02, 0x00, 0x00, 0x00
    };

    inline bool Matches(uintptr_t base)
    {
        return base && base == screens::moduleBase && screens::profileValid &&
            screens::Slot(base, screens::kClientVtableRva, 0xAB0, kSuccessMethodRva) &&
            screens::Slot(base, screens::kClientVtableRva, 0x20, kCancelMethodRva) &&
            screens::Slot(base, screens::kClientVtableRva, 0x18, kConnectMethodRva) &&
            screens::Slot(base, kLocalTableRva, 0x8, kLocalMethodRva) &&
            screens::Code(base, kLocalOwnerRva, kLocalOwnerBytes) &&
            screens::Code(base, kLocalCallRva, kLocalCallBytes) &&
            screens::Code(base, kLocalStartNameRva, kLocalStartNameBytes) &&
            screens::Code(base, kLocalStartRva, kLocalStartBytes) &&
            screens::Code(base, kLocalStoreRva, kLocalStoreBytes) &&
            screens::Code(base, kRecordWriteRva, kRecordWriteBytes) &&
            screens::Code(base, kRecordPresentRva, kRecordPresentBytes) &&
            screens::Code(base, kConnectOwnerRva, kConnectOwnerBytes) &&
            screens::Code(base, kConnectCallRva, kConnectCallBytes) &&
            screens::Code(base, kConnectFlagRva, kConnectFlagBytes) &&
            screens::Code(base, kLocalBranchRva, kLocalBranchBytes) &&
            screens::Code(base, kConnectCopyRva, kConnectCopyBytes) &&
            screens::Code(base, kConnectStoreRva, kConnectStoreBytes) &&
            screens::ImageBytes(base, 0x10871C7A, "onStartLocalServer", PAGE_READONLY) &&
            screens::ImageBytes(base, 0x10871C8D, "StartingLocalServer", PAGE_READONLY) &&
            screens::ImageBytes(base, 0x10871CA1, "onConnectingLocalServer", PAGE_READONLY) &&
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

    struct Connection
    {
        uint16_t attempt = 0;
        uint8_t local = 0;
    };

    inline bool Connected(uintptr_t client, uintptr_t game, Connection& record)
    {
        // Normal success changes Connecting (2) to 3. Cancellation and
        // disconnect clear it. A nonzero adjacent bypass flag is ambiguous.
        uintptr_t owner = 0;
        uint32_t state = 0;
        uint8_t bypass = 1, present = 0;
        return client && client <= UINTPTR_MAX - kPresentOffset - 1 && game &&
            screens::client.load() == client && screens::Type(client, screens::kClientVtableRva) &&
            screens::Type(client + 0x98, kLocalTableRva) &&
            screens::Read(client + screens::kClientGameOffset, owner) && owner == game &&
            screens::Type(game, screens::kGameVtableRva) &&
            screens::Read(client + kStateOffset, state) && state == 3 &&
            screens::Read(client + kStateOffset + 4, bypass) && !bypass &&
            screens::Read(client + kPresentOffset, present) && present == 1 &&
            screens::Read(client + kStateOffset + 8, record.attempt) &&
            screens::Read(client + kLocalOffset, record.local) && record.local <= 1;
    }
}
