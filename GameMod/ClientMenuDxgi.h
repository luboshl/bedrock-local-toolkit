#pragma once

#include "ClientMenuPainter.h"
#include "TabListPainter.h"
#include "HudBlur.h"
#include <array>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <d3d11on12.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")

namespace clientmenu
{
    // Normalized linear progress. Use Alpha and Scale for the displayed pose.
    inline std::atomic<float> menuOpacity{1.f};

    struct MenuGeometry;
    struct MenuState;
    struct MenuPixels
    {
        float blur = 0, panel = 0, rows = 0;
        std::shared_ptr<const tablist::Frame> preview;
        bool HasBlur() const { return blur > 0 || panel > 0 || rows > 0 || (preview && preview->blur); }
        UINT width;
        UINT height;
        std::vector<BYTE> bgra;
        // A transition uploads the fixed panel and both page layers together.
        // Each Present only moves and fades the content inside this mask.
        std::vector<BYTE> background, outgoing;
        static constexpr float kOutgoingEnd = .55f;
        D2D1_ROUNDED_RECT clip{}, bar{};
        struct PageBoxes
        {
            // At most one extra row straddles the scroll viewport.
            static constexpr size_t capacity = (Layout::kVisibleSettingsRows + 1) * Navigation::kHomeColumns;
            std::array<D2D1_ROUNDED_RECT, capacity> shapes{};
            UINT count = 0;
            D2D1_RECT_F viewport{};

            void Set(const Layout& layout, const View& view)
            {
                const bool grid = Grid(view.navigation.page);
                viewport = Bounds(grid && !layout.maxScroll ? layout.panel : layout.viewport);
                count = 0;
                for (const auto& item : layout.items)
                {
                    if (item.control == Avatar || count == shapes.size()) continue;
                    const auto r = grid ? item.Scaled(view.scale[item.control]) : item.rect;
                    shapes[count++] = D2D1::RoundedRect(Bounds(r), r.Height * .33f, r.Height * .33f);
                }
            }
        };
        PageBoxes incomingBoxes, outgoingBoxes;

        static D2D1_RECT_F Bounds(const Gdiplus::RectF& r)
        {
            return D2D1::RectF(r.X, r.Y, r.GetRight(), r.GetBottom());
        }

        void SetBlurMasks(const Layout& layout, const View& view)
        {
            const float radius = layout.panel.Height * .06f;
            clip = D2D1::RoundedRect(Bounds(layout.panel), radius, radius);
            bar = D2D1::RoundedRect(Bounds(layout.bar), layout.BarRadius(), layout.BarRadius());
            incomingBoxes.Set(layout, view);
        }

        // Use the identical displacement and coverage for sharp artwork
        // and for the scene under each page, even on a frozen slide.
        struct PagePose
        {
            float shift, alpha;
        };
        PagePose PageAt(float offset, bool departing) const
        {
            const float travel = departing ? offset - std::copysign(1.f, offset) : offset;
            const float alpha = departing ? Fade(1 - std::abs(offset), 1 - kOutgoingEnd) : 1 - std::abs(offset);
            return {(clip.rect.right - clip.rect.left) * PageTravel(travel), alpha};
        }

        Motion slide{};
        float Scale(float progress) const { return MenuScale(progress); }
        float Alpha(float progress) const { return OpeningAlpha(progress); }
        std::shared_ptr<const MenuGeometry> geometry;
        std::shared_ptr<const MenuState> state;
    };

    struct NoticePixels
    {
        static constexpr UINT width = kNoticeText + kNoticeTextLimit + 12, height = 264;
        NoticeWidths widths;
        unsigned mainColor = kDefaultMainColor;
        BYTE bgra[width * height * 4];
        Notification animation;

        static constexpr UINT maskWidth = kNoticeSpan;
        static const std::vector<BYTE>& StartupMask()
        {
            // Same full capsule and 32-pixel surround as the sharp
            // raster. Cache one normalized opacity mask for every viewport.
            static const auto mask = []
            {
                std::vector<BYTE> alpha(maskWidth * height);
                for (UINT y = 0; y < height; ++y)
                    for (UINT x = 0; x < maskWidth; ++x)
                    {
                        const float dx = (std::max)(0.f, std::abs(x + .5f - maskWidth / 2.f) - (maskWidth - 264) / 2.f);
                        const float dy = y + .5f - 132.f;
                        const float distance = std::sqrt(dx * dx + dy * dy) - 100.f;
                        alpha[y * maskWidth + x] = BYTE(255 * GlowProfile(distance, 31.5f) + .5f);
                    }
                return alpha;
            }();
            return mask;
        }
        // Standalone composition samples the supplied timeline. A live
        // startup notice uses the first confirmed presentation as its origin.
        bool presentationTimed = false;
        std::shared_ptr<const NoticePixels> outgoing;
        mutable std::atomic<ULONGLONG> firstPresented{0}, firstFull{0};
        mutable std::atomic<bool> failed{false};
        mutable std::mutex presentationMutex;
        mutable uint64_t lastAttempt = 0, lastShown = 0;
        mutable float shownProgress = 0;

        float Progress(double now) const
        {
            if (!presentationTimed || animation.kind != Notice::Started) return animation.Progress(now);
            // Until the first successful frame, offer the same partially
            // visible leading edge. Preparation time cannot spend the hold.
            const auto first = firstPresented.load();
            // A foreground stall or focus loss can leave only the leading
            // edge committed. Hold a complete frame before spending the hold.
            const auto full = firstFull.load();
            const auto elapsed = first ? (std::max)(16., now - first) : 16.;
            const auto visible = full ? (std::min)(elapsed, Notification::kSlideMs + now - full) :
                (std::min)(elapsed, Notification::kSlideMs);
            return animation.Progress(animation.start + visible);
        }

        float Displayed() const
        {
            std::lock_guard lock(presentationMutex);
            return shownProgress;
        }

        void Presented(float progress, HRESULT draw, HRESULT present, bool foreground, ULONGLONG now,
            uint64_t serial = 0) const
        {
            std::lock_guard lock(presentationMutex);
            if (!serial) serial = now;
            if (serial > lastAttempt)
            {
                lastAttempt = serial;
                failed.store(draw != S_OK || present != S_OK);
            }
            if (!foreground || draw != S_OK || present != S_OK || serial <= lastShown) return;
            lastShown = serial;
            shownProgress = progress;
            // A successful submission can still be fully above the top edge.
            ULONGLONG expected = 0;
            if (Notification::Arrival(progress) >= .15f) firstPresented.compare_exchange_strong(expected, now);
            expected = 0;
            if (progress >= 1.f) firstFull.compare_exchange_strong(expected, now);
        }
    };

    struct NoticeSample
    {
        std::shared_ptr<const NoticePixels> pixels;
        float progress = 0;
        D2D1_SIZE_U size{};
        bool retained = false;
        uint64_t serial = 0;

        void Committed(HRESULT result, bool foreground, ULONGLONG now) const
        {
            if (pixels && retained)
                pixels->Presented(progress, result, S_OK, foreground, now, serial);
        }

        bool operator==(const NoticeSample& other) const
        {
            return pixels == other.pixels && progress == other.progress && retained == other.retained &&
                size.width == other.size.width && size.height == other.size.height;
        }
        bool operator!=(const NoticeSample& other) const { return !(*this == other); }

        static D2D1_RECT_F Panel(D2D1_RECT_F screen, float progress, NoticeWidths widths = {})
        {
            const float h = StartupHeight(screen.right, screen.bottom, widths.widest);
            const float w = h * (1 + (widths.label + 48) / 200 * Notification::Expansion(progress));
            const float x = (screen.right - w) / 2;
            const float y = h * (-1.16f + 1.40f * Notification::Arrival(progress));
            return D2D1::RectF(x, y, x + w, y + h);
        }

        static void Draw(ID2D1DeviceContext* canvas, ID2D1Bitmap1* bitmap, D2D1_RECT_F screen,
            float progress, NoticeWidths widths)
        {
            const auto panel = Panel(screen, progress, widths);
            const float unit = (panel.bottom - panel.top) / 200;
            const float top = panel.top - 32 * unit;
            const float left = panel.left - 32 * unit;
            const float right = panel.right + 32 * unit;
            const float center = screen.right / 2;
            const float arrival = Notification::Arrival(progress);
            const float expansion = Notification::Expansion(progress);
            const auto part = [&](float x, float end, float source, float opacity)
            {
                const auto bounds = D2D1::RectF(x, top, end, top + 264 * unit);
                const auto crop = D2D1::RectF(source, 0, source + (end - x) / unit, 264);
                canvas->DrawBitmap(bitmap, &bounds, opacity, D2D1_INTERPOLATION_MODE_LINEAR, &crop);
            };
            part(left, center, 0, arrival);
            part(center, right, kNoticeSpan - (right - center) / unit, arrival);
            part(left + 48 * unit, left + 216 * unit, kNoticeAvatar - 4, arrival);
            const float width = (std::min)(widths.label + 4, expansion * (widths.label + 48) - 40);
            // Only clip the reveal at a whole pixel. Fractional source edges
            // can otherwise sample a neighbor outside a partially shown glyph.
            if (width > 0) part(left + 216 * unit, std::round(left + (220 + width) * unit), kNoticeText - 4, expansion);
        }
    };

    struct FrameBlur
    {
        float scene = 0, panel = 0, rows = 0;
        bool Active() const { return scene > 0 || panel > 0 || rows > 0; }
        float notice;

        FrameBlur(const MenuPixels* menu, float progress, bool showNotice)
            : notice(showNotice ? float(kNoticeBlur) : 0.f)
        {
            if (!menu) return;
            const float alpha = menu->Alpha(progress);
            scene = menu->blur * alpha;
            // All effects read the same opaque snapshot. At full coverage the
            // innermost active mask replaces the underlying result exactly.
            panel = menu->panel * alpha;
            rows = menu->rows * alpha;
        }
    };

    // Shared by the retained desktop surface and the offline DXGI reference.
    // Upload a page once, then sample the same scale, clip and slide on each frame.
    class MenuArtwork
    {
        template<typename T> using Ptr = Microsoft::WRL::ComPtr<T>;
        Ptr<ID2D1Bitmap1> interface_, background_, outgoing_;
        Ptr<ID2D1RoundedRectangleGeometry> pageMask_;
        std::shared_ptr<const MenuPixels> uploaded_;
        Ptr<ID2D1Bitmap1> banner_;
        std::shared_ptr<const NoticePixels> bannerPixels_;
        NoticeSample recorded_;

        HRESULT PrepareNotice(ID2D1DeviceContext* canvas, const NoticeSample& sample)
        {
            if (sample == recorded_) return S_OK;
            recorded_ = {};
            if (!sample.pixels)
            {
                banner_.Reset();
                bannerPixels_.reset();
                return S_OK;
            }
            const auto& pixels = sample.pixels;
            if (pixels != bannerPixels_)
            {
                const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                bannerPixels_.reset();
                const auto hr = canvas->CreateBitmap(D2D1::SizeU(pixels->width, pixels->height),
                    pixels->bgra, pixels->width * 4, &properties, banner_.ReleaseAndGetAddressOf());
                if (FAILED(hr)) return hr;
                bannerPixels_ = pixels;
            }
            recorded_ = sample;
            return S_OK;
        }

    public:
        HRESULT Prepare(ID2D1DeviceContext* canvas, const std::shared_ptr<const MenuPixels>& menu,
            const NoticeSample& notice = {})
        {
            const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            if (!menu && uploaded_)
            {
                interface_.Reset();
                background_.Reset();
                outgoing_.Reset();
                pageMask_.Reset();
                uploaded_.reset();
            }
            if (menu && menu != uploaded_)
            {
                uploaded_.reset();
                const HRESULT result = canvas->CreateBitmap(D2D1::SizeU(menu->width, menu->height),
                    menu->bgra.data(), menu->width * 4, &properties, interface_.ReleaseAndGetAddressOf());
                if (FAILED(result)) return result;
                background_.Reset();
                outgoing_.Reset();
                pageMask_.Reset();
                if (!menu->background.empty())
                {
                    HRESULT hr = canvas->CreateBitmap(D2D1::SizeU(menu->width, menu->height),
                        menu->background.data(), menu->width * 4, &properties, background_.GetAddressOf());
                    if (FAILED(hr)) return hr;
                    if (!menu->outgoing.empty())
                    {
                        hr = canvas->CreateBitmap(D2D1::SizeU(menu->width, menu->height),
                            menu->outgoing.data(), menu->width * 4, &properties, outgoing_.GetAddressOf());
                        if (FAILED(hr)) return hr;
                    }
                    Ptr<ID2D1Factory> factory;
                    canvas->GetFactory(&factory);
                    hr = factory->CreateRoundedRectangleGeometry(menu->clip, pageMask_.GetAddressOf());
                    if (FAILED(hr)) return hr;
                }
                uploaded_ = menu;
            }
            return PrepareNotice(canvas, notice);
        }

        void DrawMenu(ID2D1DeviceContext* canvas, D2D1_SIZE_U size, const MenuPixels* menu,
            float opacity, float offset) const
        {
            const float scale = menu->Scale(opacity);
            opacity = menu->Alpha(opacity);
            const float margin = (1.f - scale) * .5f;
            const auto panel = D2D1::RectF(size.width * margin, size.height * margin,
                size.width * (1 - margin), size.height * (1 - margin));
            if (menu->background.empty())
                canvas->DrawBitmap(interface_.Get(), &panel, opacity, D2D1_INTERPOLATION_MODE_LINEAR);
            else
            {
                canvas->DrawBitmap(background_.Get(), &panel, opacity, D2D1_INTERPOLATION_MODE_LINEAR);
                const float sx = scale * size.width / menu->width;
                const float sy = scale * size.height / menu->height;
                const auto transform = D2D1::Matrix3x2F::Scale(sx, sy) *
                    D2D1::Matrix3x2F::Translation(panel.left, panel.top);
                const auto layer = D2D1::LayerParameters1(panel, pageMask_.Get(),
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, transform, 1.f);
                canvas->PushLayer(layer, nullptr);
                const auto drawPage = [&](ID2D1Bitmap1* image, MenuPixels::PagePose pose)
                {
                    if (!image || pose.alpha <= 0) return;
                    const float shift = pose.shift * sx;
                    const auto page = D2D1::RectF(panel.left + shift, panel.top, panel.right + shift, panel.bottom);
                    canvas->DrawBitmap(image, &page, opacity * pose.alpha, D2D1_INTERPOLATION_MODE_LINEAR);
                };
                drawPage(outgoing_.Get(), menu->PageAt(offset, true));
                drawPage(interface_.Get(), menu->PageAt(offset, false));
                canvas->PopLayer();
            }
        }

        void Draw(ID2D1DeviceContext* canvas, D2D1_SIZE_U size, const MenuPixels* menu,
            float opacity, float offset) const
        {
            if (menu) DrawMenu(canvas, size, menu, opacity, offset);
            if (recorded_.pixels)
            {
                // Keep the verified pose, but lay out the capsule in current
                // client pixels. Scaling the old viewport distorts the avatar.
                NoticeSample::Draw(canvas, banner_.Get(), D2D1::RectF(0, 0,
                    float(size.width), float(size.height)), recorded_.progress, recorded_.pixels->widths);
            }
        }
    };

    class DxgiPainter
    {
        using Device = Microsoft::WRL::ComPtr<ID3D11Device>;
        template<typename T> using Ptr = Microsoft::WRL::ComPtr<T>;

    public:
        HRESULT Draw(IDXGISwapChain3* chain, ID3D12CommandQueue* queue,
            const std::shared_ptr<const MenuPixels>& menu, const std::shared_ptr<const NoticePixels>& notice,
            float* drawnProgress = nullptr, float opacity = menuOpacity.load(), float offset = 0,
            bool includeArtwork = true, NoticeSample* sampledNotice = nullptr, bool retainNotice = false,
            double now = double(GetTickCount64()), const std::shared_ptr<const tablist::Frame>& held = {},
            fpscounter::Background fps = {})
        {
            if (queue_.Get() != queue && !Initialize(queue)) return E_NOINTERFACE;
            Ptr<ID3D12Resource> buffer;
            HRESULT result = chain->GetBuffer(chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer));
            if (FAILED(result)) return result;
            const auto desc = buffer->GetDesc();
            if (desc.SampleDesc.Count != 1 || desc.Width > 16384 || desc.Height > 16384 ||
                !canvas_->IsDxgiFormatSupported(desc.Format)) return D2DERR_UNSUPPORTED_PIXEL_FORMAT;

            Ptr<ID3D11Resource> wrapped;
            D3D11_RESOURCE_FLAGS flags{D3D11_BIND_RENDER_TARGET, 0, 0, 0};
            result = interop_->CreateWrappedResource(buffer.Get(), &flags, D3D12_RESOURCE_STATE_PRESENT,
                D3D12_RESOURCE_STATE_PRESENT, IID_PPV_ARGS(&wrapped));
            if (FAILED(result)) return result;
            Ptr<IDXGISurface> surface;
            result = wrapped.As(&surface);
            if (FAILED(result)) return result;
            Ptr<ID2D1Bitmap1> target;
            const auto size = D2D1::SizeU(static_cast<UINT>(desc.Width), desc.Height);
            const auto pixelFormat = D2D1::PixelFormat(desc.Format, D2D1_ALPHA_MODE_IGNORE);
            const auto targetProperties = D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, pixelFormat);
            result = canvas_->CreateBitmapFromDxgiSurface(surface.Get(), &targetProperties, &target);
            if (FAILED(result)) return result;
            if (!menu) opacity = 0;
            const FrameBlur blur(menu.get(), opacity, notice != nullptr);
            const auto bitmap = notice && notice->outgoing && now < notice->animation.start ? notice->outgoing : notice;
            const auto tab = menu ? menu->preview : held;
            const float tabAlpha = menu ? menu->Alpha(opacity) : 1.f;
            const bool showTab = tab && tab->screenWidth == size.width && tab->screenHeight == size.height && tabAlpha > 0;
            const bool showFps = fps.Fits(size.width, size.height);
            if (showTab && tab != uploadedTab_.lock())
            {
                const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                uploadedTab_.reset();
                result = canvas_->CreateBitmap(D2D1::SizeU(tab->width, tab->height), tab->pixels.data(),
                    tab->width * 4, &properties, tabBitmap_.ReleaseAndGetAddressOf());
                if (FAILED(result)) return result;
                uploadedTab_ = tab;
            }
            const bool copyScene = blur.Active() || notice || (showTab && tab->blur) || showFps;
            constexpr auto deviation = D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION;
            if ((showTab && tab->blur && FAILED(tabBlur_->SetValue(deviation, tabAlpha * tab->blur))) ||
                (showFps && FAILED(fpsBlur_->SetValue(deviation, kDefaultPanelBlur * fps.alpha / 255.f))))
                return E_FAIL;
            if (copyScene || includeArtwork)
                result = PrepareBitmaps(size, pixelFormat, includeArtwork ? menu : nullptr, blur, bitmap);
            if (FAILED(result)) return result;

            ID3D11Resource* resources[]{wrapped.Get()};
            interop_->AcquireWrappedResources(resources, 1);
            if (copyScene) result = scene_->CopyFromBitmap(nullptr, target.Get(), nullptr);
            if (SUCCEEDED(result))
            {
                const auto destination = D2D1::RectF(0, 0, static_cast<float>(size.width), static_cast<float>(size.height));
                canvas_->SetTarget(target.Get());
                canvas_->BeginDraw();
                // DrawImage selects its blend operation through its composite mode.
                if (blur.Active())
                {
                    if (blur.scene > 0) canvas_->DrawImage(blur_.Get(), nullptr, &destination, D2D1_INTERPOLATION_MODE_LINEAR,
                        D2D1_COMPOSITE_MODE_SOURCE_COPY);
                    if (menu->clip.radiusX > 0 && (menu->panel || menu->rows))
                    {
                        const float scale = menu->Scale(opacity);
                        const auto sx = scale * size.width / menu->width;
                        const auto sy = scale * size.height / menu->height;
                        const auto transform = D2D1::Matrix3x2F::Scale(sx, sy) *
                            D2D1::Matrix3x2F::Translation((1-scale)*size.width/2, (1-scale)*size.height/2);
                        Ptr<ID2D1Factory> factory;
                        canvas_->GetFactory(&factory);
                        Ptr<ID2D1RoundedRectangleGeometry> mask;
                        if (menu->rows && menu->bar.radiusX > 0 &&
                            SUCCEEDED(factory->CreateRoundedRectangleGeometry(menu->bar, mask.GetAddressOf())))
                        {
                            canvas_->PushLayer(D2D1::LayerParameters1(destination, mask.Get(),
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, transform, 1.f), nullptr);
                            canvas_->DrawImage(rowBlur_.Get(), nullptr, &destination);
                            canvas_->PopLayer();
                            mask.Reset();
                        }
                        if (SUCCEEDED(factory->CreateRoundedRectangleGeometry(menu->clip, mask.GetAddressOf())))
                        {
                            const auto layer = D2D1::LayerParameters1(destination, mask.Get(),
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, transform, 1.f);
                            canvas_->PushLayer(layer, nullptr);
                            if (menu->panel) canvas_->DrawImage(panelBlur_.Get(), nullptr, &destination);
                            if (menu->rows)
                            {
                                BlurBoxes(factory.Get(), menu->outgoingBoxes, menu->PageAt(offset, true), transform, destination);
                                BlurBoxes(factory.Get(), menu->incomingBoxes, menu->PageAt(offset, false), transform, destination);
                            }
                            canvas_->PopLayer();
                        }
                    }
                }
                // Both HUD masks read the original game frame. All text,
                // faces and the separate layered FPS popup stay sharp.
                const auto panelBlur = [&](ID2D1Effect* effect, D2D1_RECT_F bounds)
                {
                    canvas_->PushAxisAlignedClip(bounds, D2D1_ANTIALIAS_MODE_ALIASED);
                    canvas_->DrawImage(effect, nullptr, &destination);
                    canvas_->PopAxisAlignedClip();
                };
                if (showFps) panelBlur(fpsBlur_.Get(), D2D1::RectF(float(fps.rect.left), float(fps.rect.top),
                    float(fps.rect.right), float(fps.rect.bottom)));
                D2D1_RECT_F tabArea{};
                if (showTab)
                {
                    tabArea = D2D1::RectF(float(tab->x), float(tab->y),
                        float(tab->x) + tab->width, float(tab->y) + tab->height);
                    if (tab->blur) panelBlur(tabBlur_.Get(), tabArea);
                }
                const float progress = notice ? notice->Progress(now) : 0.f;
                if (drawnProgress) *drawnProgress = progress;
                // Sample the original scene through the rounded mask before
                // compositing either sharp foreground, even at zero menu blur.
                if (progress > 0) BlurNotice(destination, progress, bitmap->widths);
                canvas_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
                if (showTab)
                    canvas_->DrawBitmap(tabBitmap_.Get(), &tabArea, tabAlpha, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
                if (menu && includeArtwork)
                    artwork_.Draw(canvas_.Get(), size, menu.get(), opacity, offset);
                if (progress > 0)
                {
                    if (!retainNotice)
                        NoticeSample::Draw(canvas_.Get(), noticeBitmap_.Get(), destination, progress, bitmap->widths);
                    if (sampledNotice) *sampledNotice = {bitmap, progress, size, retainNotice};
                }
                result = canvas_->EndDraw();
                canvas_->SetTarget(nullptr);
            }
            interop_->ReleaseWrappedResources(resources, 1);
            // Release every backbuffer reference before Present or a resize.
            target.Reset();
            surface.Reset();
            wrapped.Reset();
            context_->Flush();
            if (FAILED(result)) Reset();
            return result;
        }

        void Reset()
        {
            artwork_ = {};
            uploadedTab_.reset();
            tabBitmap_.Reset();
            noticePixels_.reset();
            noticeBitmap_.Reset();
            startupOpacity_.Reset();
            scene_.Reset();
            blur_.Reset();
            panelBlur_.Reset();
            rowBlur_.Reset();
            tabBlur_.Reset();
            fpsBlur_.Reset();
            noticeBlur_.Reset();
            canvas_.Reset();
            interop_.Reset();
            context_.Reset();
            queue_.Reset();
        }

    private:
        // Clip the stronger pass to one union of the visible boxes. The group
        // moves with the sharp page, inside the stationary rounded panel mask.
        void BlurBoxes(ID2D1Factory* factory, const MenuPixels::PageBoxes& boxes, MenuPixels::PagePose pose,
            D2D1::Matrix3x2F transform, D2D1_RECT_F screen)
        {
            if (!boxes.count || pose.alpha <= 0) return;
            std::array<Ptr<ID2D1RoundedRectangleGeometry>, MenuPixels::PageBoxes::capacity> shapes;
            std::array<ID2D1Geometry*, MenuPixels::PageBoxes::capacity> members{};
            for (UINT i = 0; i < boxes.count; ++i)
            {
                if (FAILED(factory->CreateRoundedRectangleGeometry(boxes.shapes[i], shapes[i].GetAddressOf()))) return;
                members[i] = shapes[i].Get();
            }
            Ptr<ID2D1GeometryGroup> group;
            if (FAILED(factory->CreateGeometryGroup(D2D1_FILL_MODE_WINDING, members.data(), boxes.count,
                group.GetAddressOf()))) return;
            transform._31 += pose.shift * transform._11;
            const auto& v = boxes.viewport;
            const auto a = transform.TransformPoint({v.left,v.top});
            const auto b = transform.TransformPoint({v.right,v.bottom});
            const auto layer = D2D1::LayerParameters1(screen, group.Get(),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, transform, pose.alpha);
            canvas_->PushAxisAlignedClip(D2D1::RectF(a.x,a.y,b.x,b.y), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            canvas_->PushLayer(layer, nullptr);
            canvas_->DrawImage(rowBlur_.Get(), nullptr, &screen);
            canvas_->PopLayer();
            canvas_->PopAxisAlignedClip();
        }

        void BlurNotice(D2D1_RECT_F screen, float progress, NoticeWidths widths)
        {
            const auto panel = NoticeSample::Panel(screen, progress, widths);
            const float unit = (panel.bottom - panel.top) / 200;
            const float pad = 32 * unit;
            const auto bounds = D2D1::RectF(panel.left - pad, panel.top - pad, panel.right + pad, panel.bottom + pad);
            // Restrict both the blur output and the mask to the capsule. The
            // two rounded ends translate while their radii stay constant.
            const auto draw = [&](float left, float right, float origin)
            {
                auto layer = D2D1::LayerParameters1(bounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                    D2D1::Matrix3x2F::Identity(), Notification::Arrival(progress));
                startupOpacity_->SetTransform(D2D1::Matrix3x2F::Scale(unit, unit) *
                    D2D1::Matrix3x2F::Translation(origin, bounds.top));
                layer.opacityBrush = startupOpacity_.Get();
                canvas_->PushAxisAlignedClip(D2D1::RectF(left, bounds.top, right, bounds.bottom), D2D1_ANTIALIAS_MODE_ALIASED);
                canvas_->PushLayer(layer, nullptr);
                canvas_->DrawImage(noticeBlur_.Get(), nullptr, &screen);
                canvas_->PopLayer();
                canvas_->PopAxisAlignedClip();
            };
            draw(bounds.left, screen.right / 2, bounds.left);
            draw(screen.right / 2, bounds.right, bounds.right - kNoticeSpan * unit);
        }

        bool Initialize(ID3D12CommandQueue* queue)
        {
            Reset();
            Ptr<ID3D12Device> device12;
            if (FAILED(queue->GetDevice(IID_PPV_ARGS(&device12)))) return false;
            IUnknown* queues[]{queue};
            Device device;
            if (FAILED(D3D11On12CreateDevice(device12.Get(), D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                nullptr, 0, queues, 1, 0, &device, &context_, nullptr))) return false;
            Ptr<IDXGIDevice> dxgi;
            Ptr<ID2D1Factory1> factory;
            Ptr<ID2D1Device> device2d;
            if (FAILED(device.As(&dxgi)) || FAILED(device.As(&interop_)) ||
                FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())) ||
                FAILED(factory->CreateDevice(dxgi.Get(), &device2d)) ||
                FAILED(device2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &canvas_)) ||
                !CreateBlur(blur_) || !CreateBlur(panelBlur_) || !CreateBlur(rowBlur_) ||
                !CreateBlur(tabBlur_) || !CreateBlur(fpsBlur_) || !CreateBlur(noticeBlur_) ||
                FAILED(noticeBlur_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, .5f * kNoticeBlur)))
            {
                Reset();
                return false;
            }
            queue_ = queue;
            return true;
        }

        bool CreateBlur(Ptr<ID2D1Effect>& effect)
        {
            return SUCCEEDED(canvas_->CreateEffect(CLSID_D2D1GaussianBlur, &effect)) &&
                SUCCEEDED(effect->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED)) &&
                SUCCEEDED(effect->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD));
        }

        HRESULT PrepareBitmaps(D2D1_SIZE_U size, D2D1_PIXEL_FORMAT format,
            const std::shared_ptr<const MenuPixels>& menu, FrameBlur blur,
            const std::shared_ptr<const NoticePixels>& notice)
        {
            if (!scene_ || scene_->GetPixelSize().width != size.width ||
                scene_->GetPixelSize().height != size.height || scene_->GetPixelFormat().format != format.format)
            {
                const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, format);
                const HRESULT result = canvas_->CreateBitmap(size, nullptr, 0, &properties,
                    scene_.ReleaseAndGetAddressOf());
                if (FAILED(result)) return result;
                blur_->SetInput(0, scene_.Get());
                panelBlur_->SetInput(0, scene_.Get());
                rowBlur_->SetInput(0, scene_.Get());
                tabBlur_->SetInput(0, scene_.Get());
                fpsBlur_->SetInput(0, scene_.Get());
                noticeBlur_->SetInput(0, scene_.Get());
            }
            const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            const HRESULT prepared = artwork_.Prepare(canvas_.Get(), menu);
            if (FAILED(prepared)) return prepared;
            if (notice && notice != noticePixels_)
            {
                if (!startupOpacity_)
                {
                    Ptr<ID2D1Bitmap1> mask;
                    const auto alpha = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                        D2D1::PixelFormat(DXGI_FORMAT_A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                    const HRESULT result = canvas_->CreateBitmap(D2D1::SizeU(notice->maskWidth, notice->height),
                        notice->StartupMask().data(), notice->maskWidth, &alpha, &mask);
                    if (FAILED(result)) return result;
                    const HRESULT brush = canvas_->CreateBitmapBrush(mask.Get(), startupOpacity_.ReleaseAndGetAddressOf());
                    if (FAILED(brush)) return brush;
                }
                noticePixels_.reset();
                const HRESULT result = canvas_->CreateBitmap(D2D1::SizeU(notice->width, notice->height),
                    notice->bgra, notice->width * 4, &properties, noticeBitmap_.ReleaseAndGetAddressOf());
                if (FAILED(result)) return result;
                noticePixels_ = notice;
            }
            if (blur.Active())
            {
                const auto deviation = D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION;
                if (FAILED(blur_->SetValue(deviation, blur.scene)) ||
                    FAILED(panelBlur_->SetValue(deviation, blur.panel)) ||
                    FAILED(rowBlur_->SetValue(deviation, blur.rows))) return E_FAIL;
            }
            return S_OK;
        }

        std::weak_ptr<const tablist::Frame> uploadedTab_;
        Ptr<ID2D1Bitmap1> tabBitmap_;
        Ptr<ID3D12CommandQueue> queue_;
        Ptr<ID3D11DeviceContext> context_;
        Ptr<ID3D11On12Device> interop_;
        Ptr<ID2D1DeviceContext> canvas_;
        Ptr<ID2D1Effect> blur_, panelBlur_, rowBlur_;
        Ptr<ID2D1Effect> noticeBlur_, tabBlur_, fpsBlur_;
        Ptr<ID2D1Bitmap1> scene_;
        MenuArtwork artwork_;
        Ptr<ID2D1BitmapBrush> startupOpacity_;
        Ptr<ID2D1Bitmap1> noticeBitmap_;
        std::shared_ptr<const NoticePixels> noticePixels_;
    };
}
