#pragma once

#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tablist
{
    struct Settings
    {
        bool enabled = false, avatars = true, title = true, count = true;
        int key = VK_TAB;
        int scale = 100, x = 50, y = 4, opacity = 70, text = 24, avatar = 27, rows = 8;
    };

    inline bool Same(const Settings& a, const Settings& b)
    {
        return a.enabled == b.enabled && a.key == b.key && a.scale == b.scale && a.x == b.x && a.y == b.y &&
            a.opacity == b.opacity && a.text == b.text && a.avatar == b.avatar && a.rows == b.rows &&
            a.avatars == b.avatars && a.title == b.title && a.count == b.count;
    }

    // The automatic layout can increase the requested row count to fit eight columns.
    struct Grid
    {
        int rows, columns;
        Grid(int count, int preference)
        {
            count = std::clamp(count, 1, 64);
            rows = std::clamp(preference, (count + 7) / 8, (std::min)(count, 8));
            columns = (count + rows - 1) / rows;
        }
    };

    using Face = std::array<uint32_t, 64>;
    struct Player
    {
        bool local = false;
        std::wstring name;
        Face face{};
        bool operator==(const Player& other) const
        {
            return local == other.local && name == other.name && face == other.face;
        }
    };

    struct List
    {
        std::wstring title;
        size_t count = 0;
        std::vector<Player> players;
        bool operator==(const List& other) const
        {
            return title == other.title && count == other.count && players == other.players;
        }
    };

    struct Frame
    {
        UINT width, height, screenWidth, screenHeight;
        int x, y, key;
        std::vector<BYTE> pixels;
    };
}
