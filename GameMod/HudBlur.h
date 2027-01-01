#pragma once

#include <windows.h>
#include <mutex>

namespace fpscounter
{
    // The counter thread owns the popup. Pass only its last visible
    // client-relative rectangle to the verified game presentation.
    struct Background
    {
        HWND game{};
        LONG width{}, height{};
        RECT rect{};
        BYTE alpha{};

        bool Fits(UINT w, UINT h) const
        {
            return alpha && width == LONG(w) && height == LONG(h) && rect.left >= 0 &&
                rect.top >= 0 && rect.right <= width && rect.bottom <= height && !IsRectEmpty(&rect);
        }
    };

    class BackgroundState
    {
        std::mutex mutex_;
        Background area_{};
    public:
        void Set(Background area)
        {
            std::lock_guard lock(mutex_);
            area_ = area;
        }

        Background Read(HWND game)
        {
            std::lock_guard lock(mutex_);
            return area_.game == game ? area_ : Background{};
        }
    };

    inline BackgroundState background;
}
