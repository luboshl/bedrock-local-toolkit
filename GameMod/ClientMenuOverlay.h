#pragma once

#include "ClientMenuPainter.h"
#include "ClientMenuDxgi.h"
#include <dcomp.h>
#include <dwmapi.h>
#include <utility>

#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "dwmapi.lib")

namespace clientmenu
{
    // One worker-owned composition target, retained across focus changes.
    // The game buffer supplies the scene and blur for both menu and startup.
    class MenuOverlay
    {
        template<typename T> using Ptr = Microsoft::WRL::ComPtr<T>;
        HWND window_ = nullptr;
        Ptr<IDCompositionDevice> device_;
        Ptr<IDCompositionTarget> target_;
        Ptr<IDCompositionVisual> visual_;
        Ptr<IDCompositionSurface> surface_;
        Ptr<ID2D1DeviceContext> canvas_;
        MenuArtwork artwork_;
        std::shared_ptr<const MenuPixels> shown_;
        float opacity_ = 0, offset_ = 0;
        NoticeSample notice_;
        SIZE painted_{};
        bool dirty_ = false;
        bool standalone_ = false;

        HRESULT Initialize(HWND game, decltype(&DCompositionCreateDevice) createDevice)
        {
            // Use a system window procedure. No DLL callback may outlive detach.
            window_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
                WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, L"STATIC", nullptr, WS_POPUP,
                0, 0, 0, 0, game, nullptr, nullptr, nullptr);
            if (!window_ || !SetLayeredWindowAttributes(window_, 0, 255, LWA_ALPHA)) return E_FAIL;
            Ptr<ID3D11Device> graphics;
            for (auto driver : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
                if (SUCCEEDED(D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                    nullptr, 0, D3D11_SDK_VERSION, graphics.ReleaseAndGetAddressOf(), nullptr, nullptr))) break;
            Ptr<IDXGIDevice> dxgi;
            Ptr<ID2D1Factory1> factory;
            Ptr<ID2D1Device> drawing;
            HRESULT hr = E_NOINTERFACE;
            if (!graphics || FAILED(hr = graphics.As(&dxgi)) ||
                FAILED(hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())) ||
                FAILED(hr = factory->CreateDevice(dxgi.Get(), &drawing)) ||
                FAILED(hr = drawing->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &canvas_)) ||
                FAILED(hr = createDevice(dxgi.Get(), IID_PPV_ARGS(&device_))) ||
                FAILED(hr = device_->CreateTargetForHwnd(window_, TRUE, &target_)) ||
                FAILED(hr = device_->CreateVisual(&visual_))) return hr;
            return target_->SetRoot(visual_.Get());
        }

        HRESULT PaintSurface(IDCompositionSurface* surface, SIZE size,
            const std::shared_ptr<const MenuPixels>& image, float opacity, float offset,
            const NoticeSample& notice)
        {
            HRESULT hr = artwork_.Prepare(canvas_.Get(), image, notice);
            if (FAILED(hr)) return hr;
            Ptr<IDXGISurface> buffer;
            POINT origin{};
            hr = surface->BeginDraw(nullptr, IID_PPV_ARGS(&buffer), &origin);
            if (FAILED(hr)) return hr;
            Ptr<ID2D1Bitmap1> target;
            const auto properties = D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            hr = canvas_->CreateBitmapFromDxgiSurface(buffer.Get(), &properties, &target);
            if (SUCCEEDED(hr))
            {
                canvas_->SetTarget(target.Get());
                canvas_->BeginDraw();
                canvas_->SetTransform(D2D1::Matrix3x2F::Translation(float(origin.x), float(origin.y)));
                canvas_->PushAxisAlignedClip(D2D1::RectF(0, 0, float(size.cx), float(size.cy)),
                    D2D1_ANTIALIAS_MODE_ALIASED);
                canvas_->Clear(D2D1::ColorF(0, 0.f));
                artwork_.Draw(canvas_.Get(), D2D1::SizeU(size.cx, size.cy), image.get(), opacity, offset);
                canvas_->PopAxisAlignedClip();
                hr = canvas_->EndDraw();
                canvas_->SetTarget(nullptr);
            }
            const auto ended = surface->EndDraw();
            return FAILED(hr) ? hr : ended;
        }

        struct DpiScope
        {
            DPI_AWARENESS_CONTEXT previous;
            explicit DpiScope(HWND game) : previous(SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(game))) {}
            ~DpiScope() { if (previous) SetThreadDpiAwarenessContext(previous); }
        };

    public:
        HWND Window() const { return window_; }
        const auto& Artwork() const { return shown_; }
        bool VisibleMenu() const { return shown_ && !standalone_ && IsWindowVisible(window_); }
        bool HasSurface() const { return surface_ != nullptr; }
        bool HasNotice() const { return notice_.pixels != nullptr; }
        float Opacity() const { return opacity_; }
        void Invalidate() { dirty_ = true; }

        void Park()
        {
            if (window_ && IsWindowVisible(window_)) ShowWindow(window_, SW_HIDE);
        }

        void Hide()
        {
            shown_.reset();
            standalone_ = false;
            notice_ = {};
            painted_ = {};
            dirty_ = false;
            surface_.Reset();
            visual_.Reset();
            target_.Reset();
            device_.Reset();
            artwork_ = {};
            canvas_.Reset();
            if (window_) DestroyWindow(std::exchange(window_, nullptr));
        }

        bool Prepared(HWND game) const
        {
            return game && window_ && device_ && GetWindow(window_, GW_OWNER) == game;
        }

        HRESULT Prepare(HWND game, decltype(&DCompositionCreateDevice) createDevice = DCompositionCreateDevice)
        {
            if (Prepared(game)) return S_OK;
            Hide();
            DWORD process = 0;
            if (!game || !GetWindowThreadProcessId(game, &process) || process != GetCurrentProcessId())
                return S_FALSE;
            DpiScope dpi(game);
            // Exercise the real worker-owned target and surface without showing
            // a popup, sampling the desktop or waiting for focus or gameplay.
            Ptr<IDCompositionSurface> probe;
            HRESULT hr = E_NOINTERFACE;
            if (dpi.previous && SUCCEEDED(hr = Initialize(game, createDevice)) &&
                SUCCEEDED(hr = device_->CreateSurface(1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                    DXGI_ALPHA_MODE_PREMULTIPLIED, &probe)) &&
                SUCCEEDED(hr = PaintSurface(probe.Get(), {1, 1}, {}, 0, 0, {})) &&
                SUCCEEDED(hr = visual_->SetContent(probe.Get())) &&
                SUCCEEDED(hr = device_->Commit()) && Prepared(game))
                return S_OK;
            Hide();
            return FAILED(hr) ? hr : S_FALSE;
        }

        void Clear()
        {
            if (!shown_ && !notice_.pixels) return;
            Park();
            // Release full-size content while idle. Keep the hidden target
            // that passed the startup check for the next notice or menu.
            if (FAILED(visual_->SetContent(nullptr)) || FAILED(device_->Commit()))
            {
                Hide();
                return;
            }
            shown_.reset();
            standalone_ = false;
            notice_ = {};
            painted_ = {};
            dirty_ = false;
            surface_.Reset();
            artwork_ = {};
        }

        static bool Bounds(HWND game, POINT& origin, SIZE& size)
        {
            RECT rect{};
            DWORD cloaked = 0;
            origin = {};
            if (!IsWindowVisible(game) || IsIconic(game) || !GetClientRect(game, &rect) ||
                !ClientToScreen(game, &origin) || rect.right < 120 || rect.bottom < 120 ||
                rect.right > 8192 || rect.bottom > 8192 ||
                FAILED(DwmGetWindowAttribute(game, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || cloaked)
                return false;
            size = {rect.right, rect.bottom};
            return true;
        }

        static bool Paint(BYTE* pixels, int width, int height, const Painter& painter,
            const View& view, float scroll, bool revealSelection, MenuPixels* masks = nullptr)
        {
            Gdiplus::Bitmap target(width, height, width * 4, PixelFormat32bppPARGB, pixels);
            if (target.GetLastStatus() != Gdiplus::Ok) return false;
            Layout layout(width, height, view.navigation, scroll);
            if (revealSelection)
                layout = Layout(width, height, view.navigation, layout.ScrollToIndex(view.navigation.index));
            if (masks) masks->SetBlurMasks(layout, view);
            return painter.Draw(target, layout, view);
        }

        template<typename Eligible>
        HRESULT Present(HWND game, const std::shared_ptr<const MenuPixels>& image,
            float opacity, float offset, Eligible eligible, const NoticeSample& notice = {}, bool parkMenu = false)
        {
            const auto result = TryPresent(game, image, opacity, offset, eligible, notice, parkMenu);
            if (FAILED(result)) Hide();
            return result;
        }

    private:
        template<typename Eligible>
        HRESULT TryPresent(HWND game, const std::shared_ptr<const MenuPixels>& image,
            float opacity, float offset, Eligible eligible, const NoticeSample& notice, bool parkMenu)
        {
            DpiScope dpi(game);
            POINT origin{};
            SIZE size{};
            if (!dpi.previous || (!image && !notice.pixels) || !Bounds(game, origin, size) || !eligible()) return S_FALSE;
            const HRESULT prepared = Prepare(game);
            if (prepared != S_OK) return prepared;
            const bool resize = !surface_ || size.cx != painted_.cx || size.cy != painted_.cy;
            const bool change = image ? standalone_ || image != shown_ || opacity != opacity_ || offset != offset_
                                      : !standalone_;
            if (resize || change || notice != notice_)
            {
                auto next = surface_;
                if (resize)
                {
                    const auto hr = device_->CreateSurface(size.cx, size.cy, DXGI_FORMAT_B8G8R8A8_UNORM,
                        DXGI_ALPHA_MODE_PREMULTIPLIED, next.ReleaseAndGetAddressOf());
                    if (FAILED(hr)) return hr;
                }
                HRESULT hr = PaintSurface(next.Get(), size, image, opacity, offset, notice);
                if (FAILED(hr)) return hr;
                POINT current{};
                SIZE actual{};
                if (!Bounds(game, current, actual) || actual.cx != size.cx || actual.cy != size.cy ||
                    !eligible()) return S_FALSE;
                origin = current;
                if (resize && FAILED(hr = visual_->SetContent(next.Get()))) return hr;
                if (FAILED(hr = device_->Commit())) return hr;
                surface_ = std::move(next);
                painted_ = size;
                standalone_ = !image;
                notice_ = notice;
                if (parkMenu) dirty_ |= resize;
                else dirty_ = false;
            }
            // Native screens can still show a foreground notice. Keep the
            // parked menu and its pose ready for a gameplay presentation.
            if (!parkMenu)
            {
                shown_ = image;
                opacity_ = opacity;
                offset_ = offset;
            }
            // The owned popup belongs immediately above the game, including
            // when a covered client moves or repaints. Never raise its owner.
            const HWND above = GetWindow(game, GW_HWNDPREV);
            RECT old{};
            if (!GetWindowRect(window_, &old) || old.left != origin.x || old.top != origin.y ||
                old.right - old.left != size.cx || old.bottom - old.top != size.cy ||
                !IsWindowVisible(window_) || above != window_)
            {
                const bool aligned = above == window_;
                const HWND after = above && !(GetWindowLongPtrW(above, GWL_EXSTYLE) & WS_EX_TOPMOST) ?
                    above : HWND_TOP;
                if (!SetWindowPos(window_, after, origin.x, origin.y, size.cx, size.cy,
                    SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW | (aligned ? SWP_NOZORDER : 0)))
                    return E_FAIL;
            }
            notice.Committed(S_OK, game == GetForegroundWindow(), GetTickCount64());
            return S_OK;
        }

    public:
        template<typename Eligible>
        HRESULT SyncVisible(HWND game, const NoticeSample& notice, Eligible eligible)
        {
            if (!VisibleMenu()) return S_OK;
            // Keep the popup aligned even when the game stops presenting.
            // Present skips painting when only the client origin changed.
            // Updating a banner must not cancel a pending slide or settings redraw.
            const bool pending = dirty_;
            const HRESULT result = Present(game, shown_, opacity_, offset_, eligible, notice);
            dirty_ = pending;
            return result;
        }

        // A covered game can stop presenting. Refresh settings and client
        // geometry without granting input or advancing the foreground clocks.
        template<typename Snapshot, typename Eligible>
        bool Refresh(HWND game, const Painter& painter, Snapshot snapshot, float scroll,
            bool revealSelection, Eligible eligible, int blur, const NoticeSample& notice = {}, SIZE layoutSize = {}, int panel = 0, int rows = 0)
        {
            DpiScope dpi(game);
            POINT origin{};
            SIZE size{};
            if (!dpi.previous || !shown_ || !Bounds(game, origin, size) || !eligible()) return false;
            if (!dirty_ && size.cx == painted_.cx && size.cy == painted_.cy && shown_->blur == blur &&
                shown_->panel == panel && shown_->rows == rows)
                return Present(game, shown_, opacity_, offset_, eligible, notice) == S_OK;
            try
            {
                auto raster = std::make_shared<MenuPixels>();
                raster->width = size.cx;
                raster->height = size.cy;
                raster->blur = float(blur);
                raster->panel = float(panel);
                raster->rows = float(rows);
                raster->pose = shown_->pose;
                raster->bgra.resize(size_t(size.cx) * size.cy * 4);
                // Match PublishClientMenu: reveal keyboard selection on a
                // real layout change only. A wheel can scroll it offscreen.
                // Compare with the foreground layout across repeated repaints.
                const bool resized = layoutSize.cx != size.cx || layoutSize.cy != size.cy;
                if (!Paint(raster->bgra.data(), size.cx, size.cy, painter, snapshot(), scroll, resized && revealSelection, raster.get()))
                    return false;
                return Present(game, raster, opacity_, 0, eligible, notice) == S_OK;
            }
            catch (const std::bad_alloc&) { return false; }
        }
    };
}
