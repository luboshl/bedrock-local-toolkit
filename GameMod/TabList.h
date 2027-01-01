#pragma once

#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace tablist
{
    struct Settings
    {
        bool enabled = false, avatars = true, title = true, count = true;
        int key = 'Y';
        int scale = 100, x = 50, y = 4, opacity = 70, blur = 3, text = 24, avatar = 27, rows = 8;
    };

    inline bool Same(const Settings& a, const Settings& b)
    {
        return a.enabled == b.enabled && a.key == b.key && a.scale == b.scale && a.x == b.x && a.y == b.y &&
            a.blur == b.blur && a.opacity == b.opacity && a.text == b.text && a.avatar == b.avatar && a.rows == b.rows &&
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
        int blur = 0;
        std::vector<BYTE> pixels;
    };

    // The input worker starts/ends a hold. Presentation can reject only the
    // hold it observed, even if the worker has since replaced its bitmap.
    class Display
    {
        std::mutex mutex_;
        uint64_t serial_ = 0, hold_ = 0;
        bool denied_ = false;
        std::shared_ptr<const Frame> pixels_;

    public:
        uint64_t Begin()
        {
            std::lock_guard lock(mutex_);
            if (!hold_) hold_ = ++serial_;
            return denied_ ? 0 : hold_;
        }

        void Release()
        {
            std::lock_guard lock(mutex_);
            hold_ = 0;
            denied_ = false;
            pixels_.reset();
        }

        uint64_t Current()
        {
            std::lock_guard lock(mutex_);
            return denied_ ? 0 : hold_;
        }

        bool Check(uint64_t hold, bool eligible)
        {
            std::lock_guard lock(mutex_);
            if (!hold || hold != hold_ || denied_) return false;
            if (!eligible)
            {
                denied_ = true;
                pixels_.reset();
            }
            return eligible;
        }

        void BlockUntilRelease()
        {
            Check(Current(), false);
        }

        bool Publish(uint64_t hold, const std::shared_ptr<const Frame>& pixels)
        {
            std::lock_guard lock(mutex_);
            if (!hold || hold != hold_ || denied_) return false;
            pixels_ = pixels;
            return true;
        }

        std::shared_ptr<const Frame> Read(uint64_t hold)
        {
            std::lock_guard lock(mutex_);
            return hold == hold_ ? pixels_ : nullptr;
        }
    };
}
