#pragma once

#include "ClientMenuPainter.h"
#include <dwmapi.h>
#include <utility>

#pragma comment(lib, "dwmapi.lib")

namespace clientmenu
{
    // One passive, worker-owned window. Its pixels contain only toolkit
    // artwork. No screen capture, input hooks or foreign window ownership.
    class MenuOverlay
    {
    public:
        HWND Window() const { return window_; }
        void Invalidate() { size_ = {}; }

        void Hide()
        {
            if (window_) DestroyWindow(std::exchange(window_, nullptr));
            size_ = {};
        }

        static bool Paint(BYTE* pixels, int width, int height, const Painter& painter,
            const View& view, float scroll, bool revealSelection)
        {
            Gdiplus::Bitmap target(width, height, width * 4, PixelFormat32bppPARGB, pixels);
            if (target.GetLastStatus() != Gdiplus::Ok) return false;
            Layout layout(width, height, view.navigation, scroll);
            if (revealSelection)
                layout = Layout(width, height, view.navigation, layout.ScrollToIndex(view.navigation.index));
            return painter.Draw(target, layout, view);
        }

        template<typename Snapshot, typename Eligible>
        bool Show(HWND game, const Painter& painter, Snapshot snapshot, float scroll,
            bool revealSelection, Eligible eligible)
        {
            const auto context = GetWindowDpiAwarenessContext(game);
            if (!context) return false;
            const auto previous = SetThreadDpiAwarenessContext(context);
            if (!previous) return false;
            struct RestoreDpi
            {
                DPI_AWARENESS_CONTEXT previous;
                ~RestoreDpi() { SetThreadDpiAwarenessContext(previous); }
            } restore{previous};
            RECT client{};
            POINT origin{};
            DWORD cloaked = 0;
            if (!GetClientRect(game, &client) || !ClientToScreen(game, &origin) ||
                client.right < 120 || client.bottom < 120 || client.right > 8192 || client.bottom > 8192 ||
                FAILED(DwmGetWindowAttribute(game, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || cloaked)
                return false;
            if (!window_)
            {
                // Use a system window procedure so no callback can survive DLL unload.
                window_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
                    WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"STATIC", nullptr, WS_POPUP,
                    origin.x, origin.y, 0, 0, nullptr, nullptr, nullptr, nullptr);
                if (!window_) return false;
            }
            const SIZE size{client.right, client.bottom};
            RECT current{};
            if (!GetWindowRect(window_, &current)) return false;
            const bool repaint = size.cx != size_.cx || size.cy != size_.cy ||
                current.right - current.left != size.cx || current.bottom - current.top != size.cy;
            if (repaint)
            {
                // Recreate the current page at rest, including any unfinished
                // edit. Only a client resize requires another rasterization.
                if (!Upload(origin, size, painter, snapshot, scroll, revealSelection, eligible)) return false;
                size_ = size;
            }
            if (repaint || current.left != origin.x || current.top != origin.y || !IsWindowVisible(window_) ||
                !(GetWindowLongPtrW(window_, GWL_EXSTYLE) & WS_EX_TOPMOST))
                return SetWindowPos(window_, HWND_TOPMOST, origin.x, origin.y, 0, 0,
                    SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE;
            return true;
        }

    private:
        HWND window_ = nullptr;
        SIZE size_{};

        template<typename Snapshot, typename Eligible>
        bool Upload(POINT origin, SIZE size, const Painter& painter, Snapshot snapshot,
            float scroll, bool revealSelection, Eligible eligible)
        {
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = size.cx;
            info.bmiHeader.biHeight = -size.cy;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            void* buffer = nullptr;
            const auto bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &buffer, nullptr, 0);
            if (!bitmap) return false;
            bool shown = false;
            const auto dc = CreateCompatibleDC(nullptr);
            if (dc)
            {
                const auto old = SelectObject(dc, bitmap);
                try
                {
                    if (old && Paint(static_cast<BYTE*>(buffer), size.cx, size.cy, painter,
                        snapshot(), scroll, revealSelection) && eligible())
                    {
                        POINT source{};
                        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
                        shown = UpdateLayeredWindow(window_, nullptr, &origin, &size, dc, &source,
                            0, &blend, ULW_ALPHA) != FALSE;
                    }
                }
                catch (const std::bad_alloc&) {}
                if (old) SelectObject(dc, old);
                DeleteDC(dc);
            }
            DeleteObject(bitmap);
            return shown;
        }
    };
}
