#pragma once

#include "ClientMenuPainter.h"
#include "ClientMenuDxgi.h"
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
        const auto& Artwork() const { return artwork_; }
        void Invalidate() { size_ = {}; }
        bool Ready() const { return size_.cx > 0 && size_.cy > 0; }

        void Park()
        {
            if (window_) ShowWindow(window_, SW_HIDE);
        }

        void Hide()
        {
            artwork_.reset();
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
            bool revealSelection, Eligible eligible, int blur,
            bool prepare = false, const std::shared_ptr<const MenuPixels>& source = {})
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
            if (source && (source->width != UINT(size.cx) || source->height != UINT(size.cy) ||
                source->bgra.size() != size_t(size.cx) * size.cy * 4 || !source->background.empty())) return false;
            if (!prepare && !ClipToCoveredArea(game, origin, size)) return false;
            const bool repaint = (source && source != artwork_) || !artwork_ || artwork_->blur != blur ||
                size.cx != size_.cx || size.cy != size_.cy ||
                current.right - current.left != size.cx || current.bottom - current.top != size.cy;
            if (repaint)
            {
                // Recreate the current page at rest, including any unfinished
                // edit. Moving the window only changes the clipping region.
                if (!Upload(origin, size, painter, snapshot, scroll, revealSelection, eligible, blur, source)) return false;
                size_ = size;
            }
            if (prepare) return true;
            if (repaint || current.left != origin.x || current.top != origin.y || !IsWindowVisible(window_) ||
                !(GetWindowLongPtrW(window_, GWL_EXSTYLE) & WS_EX_TOPMOST))
                return SetWindowPos(window_, HWND_TOPMOST, origin.x, origin.y, 0, 0,
                    SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE;
            return true;
        }

        // Combine only visible frame bounds and honor a shaped window's
        // holes. A fully transparent layer never covers any game pixels.
        static bool AddCoverage(HWND other, const RECT& client, HRGN covered, HRGN part)
        {
            if (!IsWindowVisible(other) || IsIconic(other)) return true;
            const auto style = GetWindowLongPtrW(other, GWL_EXSTYLE);
            if (style & WS_EX_TRANSPARENT) return true;
            if (style & WS_EX_LAYERED)
            {
                BYTE alpha = 0;
                DWORD flags = 0;
                if (GetLayeredWindowAttributes(other, nullptr, &alpha, &flags) &&
                    (flags & LWA_ALPHA) && !alpha) return true;
            }
            DWORD cloaked = 0;
            RECT bounds{}, overlap{}, outer{};
            if (!GetWindowRect(other, &outer) ||
                FAILED(DwmGetWindowAttribute(other, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || cloaked)
                return true;
            if (FAILED(DwmGetWindowAttribute(other, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) ||
                IsRectEmpty(&bounds)) bounds = outer;
            if (!IntersectRect(&overlap, &client, &bounds)) return true;
            if (!SetRectRgn(part, overlap.left, overlap.top, overlap.right, overlap.bottom)) return false;
            const auto shape = CreateRectRgn(0, 0, 0, 0);
            if (!shape) return false;
            const bool ok = GetWindowRgn(other, shape) == ERROR ||
                (OffsetRgn(shape, outer.left, outer.top) != ERROR && CombineRgn(part, part, shape, RGN_AND) != ERROR);
            DeleteObject(shape);
            return ok && CombineRgn(covered, covered, part, RGN_OR) != ERROR;
        }

    private:
        HWND window_ = nullptr;
        SIZE size_{};
        std::shared_ptr<const MenuPixels> artwork_;

        // The game always draws the same artwork on its own surface. Only
        // cover the parts of the client obscured by higher ordinary windows.
        // Query window geometry only, never their pixels or input queues.
        bool ClipToCoveredArea(HWND game, POINT origin, SIZE size)
        {
            const RECT client{origin.x, origin.y, origin.x + size.cx, origin.y + size.cy};
            const auto covered = CreateRectRgn(0, 0, 0, 0);
            const auto part = CreateRectRgn(0, 0, 0, 0);
            bool ok = covered && part;
            // Bound traversal even if another thread keeps reordering windows.
            HWND other = game;
            for (int i = 0; ok && i < 256; ++i)
            {
                other = GetWindow(other, GW_HWNDPREV);
                if (!other) break;
                DWORD process = 0;
                if (other != window_ && GetWindowThreadProcessId(other, &process) && process != GetCurrentProcessId())
                    ok = AddCoverage(other, client, covered, part);
            }
            if (ok) ok = OffsetRgn(covered, -origin.x, -origin.y) != ERROR;
            if (ok && (GetWindowRgn(window_, part) == ERROR || !EqualRgn(part, covered)))
            {
                // SetWindowRgn takes ownership on success.
                ok = SetWindowRgn(window_, covered, TRUE) != 0;
                if (ok) { DeleteObject(part); return true; }
            }
            if (part) DeleteObject(part);
            if (covered) DeleteObject(covered);
            return ok;
        }

        template<typename Snapshot, typename Eligible>
        bool Upload(POINT origin, SIZE size, const Painter& painter, Snapshot snapshot,
            float scroll, bool revealSelection, Eligible eligible, int blur, std::shared_ptr<const MenuPixels> image)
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
                    if (old && image) std::memcpy(buffer, image->bgra.data(), image->bgra.size());
                    else if (old && Paint(static_cast<BYTE*>(buffer), size.cx, size.cy, painter,
                        snapshot(), scroll, revealSelection))
                    {
                        auto raster = std::make_shared<MenuPixels>();
                        raster->width = size.cx;
                        raster->height = size.cy;
                        raster->blur = float(blur);
                        const auto data = static_cast<BYTE*>(buffer);
                        raster->bgra.assign(data, data + size_t(size.cx) * size.cy * 4);
                        image = std::move(raster);
                    }
                    if (old && image)
                    {
                        POINT source{};
                        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
                        shown = eligible() && UpdateLayeredWindow(window_, nullptr, &origin, &size, dc, &source,
                            0, &blend, ULW_ALPHA) != FALSE;
                        if (shown) artwork_ = std::move(image);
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
