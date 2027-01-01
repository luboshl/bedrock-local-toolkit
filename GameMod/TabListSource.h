#pragma once

#include "TabList.h"
#include "TabListProfile.h"

namespace tablist
{
    // Copy from the native client. Do not retain, lock or call into game objects.
    using Id = std::array<uint64_t, 2>;
    template<class T> bool Read(uintptr_t object, size_t offset, T& result)
    {
        return object >= 65536 && offset <= UINTPTR_MAX - object &&
            screens::Read(object + offset, result);
    }

    inline bool Live(uintptr_t owner, size_t offset, uintptr_t& guard)
    {
        BYTE alive = 0;
        return Read(owner, offset, guard) && Read(guard, 0, alive) && alive == 1;
    }

    inline bool Text(uintptr_t object, size_t offset, std::wstring& result, bool allowEmpty = false)
    {
        struct String { union { uintptr_t data; char embedded[16]; }; size_t size, capacity; } s{};
        char text[257]{};
        if (!Read(object, offset, s) || s.size > 256 || s.capacity < s.size ||
            s.capacity < 15 || s.capacity > 65535) return false;
        if (s.capacity == 15) std::memcpy(text, s.embedded, s.size + 1);
        else if (!screens::Read(s.data, text, s.size + 1)) return false;
        if (text[s.size] || std::memchr(text, 0, s.size)) return false;
        result.clear();
        if (!s.size) return allowEmpty;
        wchar_t utf16[256]{};
        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, int(s.size), utf16, 256);
        if (!length) return false;
        for (int i = 0; i < length; ++i)
        {
            if (utf16[i] == L'\xA7' && i + 1 < length) ++i; // Bedrock formatting code
            else if (utf16[i] >= 32) result.push_back(utf16[i]);
        }
        return allowEmpty || !result.empty();
    }

    // Mirror the game's paged sparse lookup, checking the generation before
    // using a dense index. The component table also has a bounded collision chain.
    inline bool Sparse(uintptr_t owner, size_t offset, uint32_t entity, uint32_t& dense)
    {
        uintptr_t pages[2]{}, page = 0;
        const unsigned index = entity & 0x3FFFF;
        const unsigned slot = index >> 11;
        if (index == 0x3FFFF || !Read(owner, offset, pages) || pages[1] < pages[0] ||
            (pages[1] - pages[0]) / 8 <= slot || !Read(pages[0], slot * 8, page) ||
            !Read(page, (index & 2047) * 4, dense) || ((entity & 0xFFFC0000u) ^ dense) >= 0x3FFFF)
            return false;
        dense &= 0x3FFFF;
        return true;
    }

    inline bool LocalId(uintptr_t client, Id& id)
    {
        struct Entity { uintptr_t registry, control; uint32_t entity; } local{};
        int references = 0;
        uint32_t dense = 0;
        size_t count = 0;
        uintptr_t buckets[2]{}, entries[2]{}, index = 0;
        constexpr uint32_t type = 0xB845379;
        if (!Read(client, 0x278, local) || !Read(local.control, 8, references) || references <= 0 ||
            !Sparse(local.registry, 0x110, local.entity, dense) || !Read(local.registry, 0x150, count) ||
            dense >= count || !Read(local.registry, 0x78, buckets) || !Read(local.registry, 0x98, entries) ||
            buckets[1] <= buckets[0] || entries[1] <= entries[0]) return false;
        const size_t slots = (buckets[1] - buckets[0]) / 8;
        if (!slots || slots > 65536 || (slots & (slots - 1)) ||
            !Read(buckets[0], (type & (slots - 1)) * 8, index)) return false;
        for (int hops = 0; hops < 64; ++hops)
        {
            struct Entry { size_t next; uint32_t type; uintptr_t storage; } entry{};
            if (index >= (entries[1] - entries[0]) / 32 || !Read(entries[0], index * 32, entry)) return false;
            if (entry.type != type) { index = entry.next; continue; }
            uintptr_t pages = 0, page = 0;
            return Sparse(entry.storage, 8, local.entity, dense) && Read(entry.storage, 0x50, pages) &&
                Read(pages, (dense >> 7) * 8, page) && Read(page, (dense & 127) * 0x250 + 0xB8, id) && id != Id{};
        }
        return false;
    }

    // SerializedSkin's first image is an RGBA atlas. Read only the rows
    // containing the front of the head and hat, including scaled HD skins.
    inline bool Avatar(uintptr_t entry, Face& face)
    {
        uintptr_t skin[2]{}, pixels = 0;
        uint32_t image[3]{};
        int references = 0;
        size_t length = 0;
        if (!Read(entry, 0xA0, skin) || !Read(skin[1], 8, references) || references <= 0 ||
            !Read(skin[0], 0x80, image) || image[0] != 4 ||
            (image[1] != 64 && image[1] != 128) || (image[2] != image[1] && image[2] * 2ull != image[1]) ||
            !Read(skin[0], 0xA0, pixels) || !Read(skin[0], 0xA8, length) ||
            length != 4ull * image[1] * image[2]) return false;
        const unsigned scale = image[1] / 64;
        BYTE rows[16 * 128 * 4];
        const size_t bytes = 8 * scale * image[1] * 4;
        if (pixels < 65536 || pixels > UINTPTR_MAX - length || !screens::Read(pixels + bytes, rows, bytes)) return false;
        for (unsigned y = 0; y < 8; ++y)
            for (unsigned x = 0; x < 8; ++x)
            {
                const auto base = rows + ((y * image[1] + x + 8) * scale * 4);
                const auto hat = base + 32 * scale * 4;
                uint32_t color = 0xFF;
                for (int c = 0; c < 3; ++c)
                    color = color * 256 + (base[c] * (255 - hat[3]) + hat[c] * hat[3] + 127) / 255;
                face[y * 8 + x] = color;
            }
        return true;
    }

    struct Source
    {
        uintptr_t level = 0, levelGuard = 0, map = 0, mapGuard = 0, head = 0;
        size_t count = 0;
        Id local{};

        bool Open(uintptr_t client)
        {
            uintptr_t instance = 0, owner = 0, holder = 0, guard = 0;
            return screens::Type(client, screens::kClientVtableRva) && Read(client, 0x1E0, instance) &&
                Read(instance, 0xE0, owner) && Live(owner, 0x30, guard) && Read(owner, 0x40, level) &&
                screens::Type(level, profile::kLevelTable) && Live(level, 8, levelGuard) && guard == levelGuard &&
                Read(level, 0x4D8, holder) && Live(holder, 8, mapGuard) &&
                Read(level, 0x4E0, map) && Read(map, 8, head) && Read(map, 0x10, count) &&
                count > 0 && count <= 4096 && LocalId(client, local);
        }

        bool SameOwner(const Source& other) const
        {
            return level == other.level && levelGuard == other.levelGuard && map == other.map &&
                mapGuard == other.mapGuard && head == other.head && local == other.local;
        }

        bool Copy(const Settings& settings, List& list) const
        {
            list = {};
            list.count = count;
            if (settings.title)
            {
                uintptr_t data = 0;
                uintptr_t guard = 0;
                if (!Live(level, 0x80, guard) || !Read(level, 0x90, data) ||
                    !Text(data, 0x2B0, list.title, true)) return false;
            }
            uintptr_t node = 0, previous = head;
            if (!Read(head, 0, node)) return false;
            // Reserve the first slot for the local UUID even when the map
            // puts it beyond the visible prefix. Skip non-visible names and skins.
            std::array<Id, 64> seen{};
            list.players.reserve((std::min)(count, seen.size()));
            list.players.emplace_back();
            size_t visited = 0;
            while (visited < count)
            {
                struct Node { uintptr_t next, prev; Id key; uint64_t actor; Id uuid; } row{};
                if (node == head || !Read(node, 0, row) || row.prev != previous || row.key == Id{} ||
                    row.key != row.uuid) return false;
                if (visited < seen.size())
                {
                    const auto end = seen.begin() + visited;
                    if (std::find(seen.begin(), end, row.key) != end) return false;
                    seen[visited] = row.key;
                }
                ++visited;
                const bool self = row.key == local;
                if (self || list.players.size() < seen.size())
                {
                    auto& player = self ? list.players.front() : list.players.emplace_back();
                    player.local = self;
                    if (!Text(node, 0x38, player.name)) return false;
                    if (settings.avatars && node <= UINTPTR_MAX - 0x20)
                        Avatar(node + 0x20, player.face); // Leave unsupported or missing skins blank.
                }
                previous = node;
                node = row.next;
                if (list.players.size() == seen.size() && list.players.front().local) break;
            }
            uintptr_t last = 0;
            if (!list.players.front().local) return false;
            if (visited < count) return node != head && Read(node, 8, last) && last == previous;
            return node == head && Read(head, 8, last) && last == previous;
        }
    };

    // A join or leave can race either traversal. Retry once within this refresh,
    // but never carry a sample across changes of world, player or screen.
    template<class Copy, class Current, class VerifiedHive>
    bool StableSnapshot(uintptr_t client, List& output, Copy copy, Current current, VerifiedHive verifiedHive)
    {
        Source before;
        if (!before.Open(client)) return false;
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            List sample, check;
            Source middle, after;
            const bool copied = copy(before, sample);
            if (!middle.Open(client) || !before.SameOwner(middle) || !current()) return false;
            if (!copied || before.count != middle.count)
            {
                before = middle;
                continue;
            }

            // The first 64 rows can be identical even when the tail changed.
            const bool checked = copy(middle, check);
            if (!after.Open(client) || !middle.SameOwner(after) || !current()) return false;
            if (checked && middle.count == after.count && sample == check)
            {
                // Compare native titles first, even on a verified server.
                if (verifiedHive(after.level, after.levelGuard)) sample.title = L"The Hive";
                output = std::move(sample);
                return true;
            }
            before = after;
        }
        return false;
    }

    template<class Eligible, class VerifiedHive>
    bool Snapshot(uintptr_t client, const Settings& settings, List& output, Eligible eligible, VerifiedHive verifiedHive)
    {
        return StableSnapshot(client, output,
            [&](const Source& source, List& list) { return source.Copy(settings, list); },
            [&] { return eligible() && client == screens::client.load(); },
            [&](uintptr_t level, uintptr_t guard) { return settings.title && verifiedHive(level, guard); });
    }
}
