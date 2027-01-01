#include <windows.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#ifdef VISUAL_ICON_MENU
#include <sstream>
#ifndef VISUAL_ORIGINAL_AVATAR
#include "ClientMenuSkin.h"
#endif
#endif
#include "ClientMenuPainter.h"
#include "WarpSurface.h"
#ifdef VISUAL_BACKGROUND_MENU
#include "ClientMenuOverlay.h"
#endif
#ifdef VISUAL_FOV
#include "FpsCounter.h"
#include "ZoomMotion.h"
#endif

namespace fs = std::filesystem;
using namespace clientmenu;
using Pixels = std::vector<BYTE>;

namespace
{
    void Require(bool ok, const char* message)
    {
        if (!ok) throw std::runtime_error(message);
    }

    struct Canvas
    {
        int width, height;

        Pixels Empty() const { return Pixels(size_t(width) * height * 4); }

        Pixels Load(const fs::path& path, bool resize = false) const
        {
            auto pixels = Empty();
            Gdiplus::Bitmap image(path.c_str());
            Require(image.GetLastStatus() == Gdiplus::Ok, "Cannot decode input image");
            Require(resize || (image.GetWidth() == UINT(width) && image.GetHeight() == UINT(height)),
                "Reference image has different dimensions");
            Gdiplus::Bitmap target(width, height, width * 4, PixelFormat32bppRGB, pixels.data());
            Gdiplus::Graphics graphics(&target);
            Require(graphics.DrawImage(&image, 0, 0, width, height) == Gdiplus::Ok, "Image copy failed");
            graphics.Flush(Gdiplus::FlushIntentionSync);
            return pixels;
        }

        Pixels Background(const fs::path& path) const
        {
            if (!path.empty()) return Load(path, true);
            auto pixels = Empty();
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x)
                {
                    auto* pixel = pixels.data() + (size_t(y) * width + x) * 4;
                    const int grid = ((x / 8 + y / 8) % 2) * 35;
                    pixel[0] = BYTE(85 + grid + x * 55 / width);
                    pixel[1] = BYTE(45 + grid + y * 60 / height);
                    pixel[2] = BYTE(20 + grid);
                    pixel[3] = 255;
                }
            return pixels;
        }

        void Save(const fs::path& path, Pixels& pixels) const
        {
            // DXGI ignores the alpha channel in this swap chain. Export opaque RGB.
            Gdiplus::Bitmap bitmap(width, height, width * 4, PixelFormat32bppRGB, pixels.data());
            const CLSID png{0x557cf406, 0x1a04, 0x11d3, {0x9a,0x73,0x00,0x00,0xf8,0x1e,0xf3,0x2e}};
            Require(bitmap.Save(path.c_str(), &png) == Gdiplus::Ok, "PNG write failed");
        }
    };

    size_t Differences(const Pixels& actual, const Pixels& expected, int tolerance, Pixels* mask = nullptr)
    {
        Require(actual.size() == expected.size(), "Pixel buffer size mismatch");
        size_t count = 0;
        for (size_t i = 0; i < actual.size(); i += 4)
        {
            bool changed = false;
            for (size_t c = i; c < i + 3; ++c)
                changed |= std::abs(int(actual[c]) - expected[c]) > tolerance;
            if (!changed) continue;
            ++count;
            if (mask) (*mask)[i + 2] = 255;
        }
        return count;
    }

    View SampleView(Page page, int blur)
    {
        View view;
        view.navigation.Show(page);
        for (auto control : {MenuZoom, MenuDay, MenuBright, MenuNametag, MenuFps, MenuInEnabled, MenuOutEnabled})
            view.enabled[control] = true;
#ifdef VISUAL_ORIGINAL_AVATAR
        view.enabled[MenuNametag] = view.enabled[MenuFps] = view.enabled[MenuInEnabled] = false;
#endif
        view.values[ActivationKey] = L"T";
#ifdef VISUAL_ZOOM_SETTINGS
        view.enabled[MenuEaseOut] = true;
#elif defined(VISUAL_FOV)
        view.values[CurrentFov] = L"70";
#endif
#ifdef VISUAL_PAGE_LAYERS
#ifdef VISUAL_HUD_BLUR
        view.values[OpenKey] = L"2";
#else
        view.values[OpenKey] = L"6";
#endif
#ifdef VISUAL_ICON_MENU
        view.enabled[BlurEnabled] = true;
#else
        view.values[CloseKeys] = L"Esc / 6";
#endif
#else
        view.values[OpenKey] = L"K";
        view.values[CloseKeys] = L"Esc / K";
#endif
        auto number = [&](Control key, int value, float minimum, float maximum) {
            view.values[key] = std::to_wstring(value);
            view.progress[key] = (value - minimum) / (maximum - minimum);
        };
#ifdef VISUAL_ZOOM_SETTINGS
        number(MenuFirstFov, 25, 5, 107.4f);
        number(MenuThirdFov, 29, 5, 107.4f);
#ifdef VISUAL_ANGULAR_FOV
        number(MenuMinimumFov, 5, 5, 107.4f);
#endif
        number(MenuTransition, 200, 10, 500);
        number(MenuZoomOutDuration, 300, 10, 500);
        view.values[MenuTransition] = DurationLabel(200);
        view.values[MenuZoomOutDuration] = DurationLabel(300);
#else
        number(MenuFirstFov, 25, .5f, 140);
        number(MenuThirdFov, 29, .5f, 140);
        number(MenuTransition, 200, 0, 500);
        number(MenuZoomOutDuration, 300, 0, 500);
#endif
#ifndef VISUAL_ZOOM_DEPTH
        number(MenuSensitivity100, 30, -50, 50);
#endif
        number(MenuSensitivity30, -10, -50, 50);
        number(MenuSensitivity1, -45, -50, 50);
        number(MenuSmoothingStrength, 10, 1, 10);
        number(MenuFpsSize, 32, 12, 48);
#ifdef VISUAL_PAGE_LAYERS
#ifdef VISUAL_ZOOM_DEPTH
        number(MenuEaseStrength, zoom::motion::kDefaultStrength, 1, 10);
#else
        number(MenuEaseStrength, 5, 1, 10);
#endif
        number(MenuFpsX, 0, 0, 100);
        number(MenuFpsY, 0, 0, 100);
#endif
        number(BlurStrength, blur, 0, kMaxBlur);
#ifdef VISUAL_LAYERED_BLUR
        view.navigation.SetFavorites((1u<<MenuZoom) | (1u<<MenuNametag) | (1u<<MenuDay) | (1u<<MenuBright));
        view.enabled[PanelEnabled] = view.enabled[BoxEnabled] = true;
        number(PanelStrength, blur, 0, kMaxBlur);
        number(BoxStrength, blur, 0, kMaxBlur);
#endif
#ifdef VISUAL_MAIN_COLOR
        view.values[MainColor] = ColorLabel(view.mainColor);
#endif
        return view;
    }

#ifdef VISUAL_FOV
    bool IsZoomMotion(const std::wstring& scene)
    {
        return scene == L"zoom-in" || scene == L"zoom-out" || scene == L"zoom-partial" ||
            scene == L"zoom-wheel" || scene == L"zoom-deep" || scene == L"zoom-linear" || scene == L"zoom-gentle" || scene == L"zoom-strong";
    }

    // Reuse the production DIB raster and blend factor without creating a popup.
    void CompositeHud(Pixels& image, Canvas size, bool showFps, float fov, int fontSize, UINT dpi = 96
#ifdef VISUAL_PAGE_LAYERS
        , fpscounter::Position position = {}, bool preview = false, bool closing = false
#ifdef VISUAL_HUD_BLUR
        , WarpSurface* surface = nullptr, const std::shared_ptr<const MenuPixels>& menu = {}
#endif
#endif
        )
    {
        const auto alpha = fpscounter::HudAlpha(
#ifdef VISUAL_PAGE_LAYERS
            preview ? .35f :
#endif
#ifdef VISUAL_LAYERED_BLUR
#ifdef VISUAL_GRID_MOTION
            OpeningAlpha(menuOpacity.load()));
        (void)closing;
#else
            closing ? menuOpacity.load() : OpeningAlpha(menuOpacity.load()));
#endif
#else
            menuOpacity.load());
#endif
        if (!alpha) return;
        const auto dc = CreateCompatibleDC(nullptr);
#ifdef VISUAL_ZOOM_SETTINGS
        const int height = fpscounter::RasterHeight(fontSize, dpi);
#else
        const int height = fontSize;
        (void)dpi;
#endif
        const auto font = dc ? toolkitfont::Create(dc, height) : nullptr;
#ifdef VISUAL_NATIVE_FPS
        const auto fpsFont = dc ? toolkitfont::Create(dc, fpscounter::Dip(fontSize, dpi)) : nullptr;
        const bool drawn = font && fpsFont && fpscounter::PaintHud(dc, font, fpsFont, {0, 0, size.width, size.height},
#else
        const bool drawn = font && fpscounter::PaintHud(dc, font, {0, 0, size.width, size.height},
#endif
            fpscounter::HudLabel(showFps, fontSize == 48 ? 1000 : 60, fov), [&](RECT panel, SIZE bounds, const uint32_t* pixels, LONG pitch,
#ifdef VISUAL_HUD_BLUR
                bool isFov)
#else
                auto...)
#endif
            {
#ifdef VISUAL_HUD_BLUR
                if (!isFov && surface)
                {
                    const fpscounter::Background region{nullptr, size.width, size.height, panel, alpha};
                    Require(region.Fits(size.width, size.height), "FPS blur must fit the current client");
                    const auto blurred = surface->Render(menu, {}, 0, true, nullptr, 0, false, {}, region);
                    for (int y = panel.top; y < panel.bottom; ++y)
                    {
                        const auto offset = (y * size.width + panel.left) * 4;
                        std::copy_n(blurred.begin() + offset, bounds.cx * 4, image.begin() + offset);
                    }
                }
#endif
                for (int y = 0; y < bounds.cy; ++y)
                    for (int x = 0; x < bounds.cx; ++x)
                    {
                        const auto source = pixels[y * pitch + x];
                        auto dest = image.data() + ((panel.top + y) * size.width + panel.left + x) * 4;
                        const int opacity = alpha * (source >> 24) / 255;
                        for (int c = 0; c < 3; ++c)
                            dest[c] = BYTE((((source >> (c * 8)) & 255) * alpha + dest[c] * (255 - opacity)) / 255);
                    }
                return true;
            }
#ifdef VISUAL_ZOOM_SETTINGS
            , dpi
#ifdef VISUAL_PAGE_LAYERS
            , position
#ifdef VISUAL_HUD_BLUR
            , preview ? 0xff8800 : kDefaultMainColor
#endif
#endif
#endif
            );
#ifdef VISUAL_NATIVE_FPS
        if (fpsFont) DeleteObject(fpsFont);
#endif
        if (font) DeleteObject(font);
        if (dc) DeleteDC(dc);
        Require(drawn, "Cannot render the FPS/FOV panel");
    }

    Pixels ZoomFrame(Canvas size, Pixels& background, const std::wstring& scene, float t)
    {
        using namespace zoom::motion;
        constexpr float normal = 70, preset = 25;
        const auto projection = [&](float from, float to, double progress)
        {
            double fraction = scene == L"zoom-linear" ? progress : KeyCurve(progress).progress;
#ifdef VISUAL_ZOOM_DEPTH
            if (scene == L"zoom-wheel") fraction = WheelCurve(progress, kDefaultStrength, 0).progress;
#endif
#ifdef VISUAL_EASE_STRENGTH
            if (scene == L"zoom-gentle" || scene == L"zoom-strong")
                fraction = KeyCurve(progress, scene == L"zoom-gentle" ? 1 : 10).progress;
#endif
#ifdef VISUAL_ANGULAR_FOV
#ifdef VISUAL_GRID_MOTION
            if (scene == L"zoom-wheel" || scene == L"zoom-deep") return AngularFov(from, to, fraction);
#else
            if (scene != L"zoom-linear") return AngularFov(from, to, fraction);
#endif
#endif
            return ProjectedFov(LogFovProjection(from), LogFovProjection(to), fraction);
        };
        // Each gallery sequence spans the same 300 ms.
        const double elapsed = t * kDefaultOutMs;
        const bool entering = scene == L"zoom-in" || scene == L"zoom-linear" ||
            scene == L"zoom-gentle" || scene == L"zoom-strong";
        const float start = entering ? normal : scene == L"zoom-deep" ? 5.f : scene == L"zoom-partial" ? projection(normal, preset, .2) : preset;
#ifdef VISUAL_ZOOM_DEPTH
        const bool wheel = scene == L"zoom-wheel";
        const double duration = entering || wheel ? kDefaultInMs : ReleaseDuration(start, preset, 5, kDefaultInMs, kDefaultOutMs);
#elif defined(VISUAL_MAIN_COLOR)
        const double duration = entering ? kDefaultInMs : kDefaultOutMs;
#elif defined(VISUAL_ZOOM_SETTINGS)
        const double duration = entering ? kDefaultInMs : ReleaseDuration(normal, start, preset, 5, kDefaultInMs, kDefaultOutMs);
#else
        const double duration = entering ? kDefaultInMs : kDefaultOutMs * ReleaseFraction(normal, start, preset);
#endif
        float end = entering ? preset : normal;
#ifdef VISUAL_ZOOM_DEPTH
        if (wheel) end = WheelTarget(preset, 5, 1);
#endif
        const float fov = projection(start, end, (std::min)(1., elapsed / duration));
        const float crop = float(std::exp(LogFovProjection(fov) - LogFovProjection(normal)));
        auto image = size.Empty();
        Gdiplus::Bitmap source(size.width, size.height, size.width * 4, PixelFormat32bppRGB,
            background.data());
        Gdiplus::Bitmap dest(size.width, size.height, size.width * 4, PixelFormat32bppRGB, image.data());
        Gdiplus::Graphics graphics(&dest);
        const Gdiplus::RectF area(0, 0, float(size.width), float(size.height));
        Require(graphics.DrawImage(&source, area, size.width * (1 - crop) / 2, size.height * (1 - crop) / 2,
            size.width * crop, size.height * crop, Gdiplus::UnitPixel) == Gdiplus::Ok, "Zoom projection failed");
        graphics.Flush(Gdiplus::FlushIntentionSync);
        menuOpacity.store(0);
        CompositeHud(image, size, true, fov, fpscounter::kDefaultFontSize);
        return image;
    }
#endif

    // Exercise production layout, hit testing, navigation and animation with
    // fixed data. No input is sent and no settings are loaded or saved.
#ifdef VISUAL_NOTICE_SAMPLE
    void CheckNoticeResize(Canvas from, Canvas to, Painter& painter, const View& home,
        const std::shared_ptr<const NoticePixels>& notice)
    {
        WarpSurface previous(from.width, from.height, from.Background({}));
        WarpSurface reference(to.width, to.height, to.Background({}));
        auto menu = std::make_shared<MenuPixels>();
        menu->width = to.width;
        menu->height = to.height;
        menu->blur = 3;
        menu->bgra = to.Empty();
        Require(MenuOverlay::Paint(menu->bgra.data(), to.width, to.height, painter, home, 0, false),
            "Cannot paint resized Home");
        for (const double elapsed : {80., 300., 600., notice->animation.Duration() - Notification::kSlideMs / 2})
        {
            const double time = notice->animation.start + elapsed;
            NoticeSample held;
            previous.Render({}, notice, 0, false, &held, time, true);
            Require(held.retained && held.progress == notice->Progress(time), "Missing pre-resize sample");
            // Only the independent reference sees a new game frame. Repaint
            // the old sharp sample over the same scene at the new client size.
            for (const bool overlap : {false, true})
            {
                const auto page = overlap ? menu : nullptr;
                auto actual = reference.Render(page, notice, 0, false, nullptr, time, true);
                const auto expected = reference.Render(page, notice, 0, true, nullptr, time);
                WarpSurface::Composite(actual, page, held, D2D1::SizeU(to.width, to.height));
                Require(Differences(actual, expected, 3) == 0,
                    "Retained startup layout differs from a fresh current-size render");
            }
        }
        std::printf("Standalone and Home startup resize matched from %dx%d to %dx%d during entry, hold and exit\n",
            from.width, from.height, to.width, to.height);
    }
#endif

#ifdef VISUAL_PAGE_BOXES
    void CheckSlideBlur(Canvas size, WarpSurface& surface, const std::shared_ptr<MenuPixels>& menu,
        const View& source, const Layout& previous, bool back)
    {
        // Isolate Box Blur from the two other masks. The very first frame
        // must be pixel-identical to the departing page, including its gaps.
        const float direction = back ? -1.f : 1.f;
        auto layers = std::make_shared<MenuPixels>();
        layers->width = size.width;
        layers->height = size.height;
        layers->clip = menu->clip;
        layers->bar = menu->bar;
        layers->incomingBoxes = menu->incomingBoxes;
        layers->outgoingBoxes = menu->outgoingBoxes;
        layers->rows = 6;
        auto old = std::make_shared<MenuPixels>();
        old->width = size.width;
        old->height = size.height;
        old->rows = layers->rows;
        old->SetBlurMasks(previous, source);
        const auto first = surface.Render(layers, {}, direction, false);
        Require(!Differences(first, surface.Render(old, {}, 0, false), 0),
            "First slide sample lost departing Box Blur");

        // A partial slide, including a frozen close, must track the old
        // viewport, rounded edges and translation independently of the new one.
        constexpr float distance = .2f;
        const float offset = direction * (1 - distance);
        const float weight = Fade(distance, 1 - MenuPixels::kOutgoingEnd);
        const float shift = previous.panel.Width * PageTravel(-direction * distance);
        auto reference = std::make_shared<MenuPixels>(*old);
        auto& mask = reference->incomingBoxes;
        mask.viewport.left += shift;
        mask.viewport.right += shift;
        for (UINT i = 0; i < mask.count; ++i)
        {
            mask.shapes[i].rect.left += shift;
            mask.shapes[i].rect.right += shift;
        }
        auto incoming = std::make_shared<MenuPixels>(*layers);
        incoming->outgoingBoxes = {};
        for (const float progress : {1.f, .65f})
        {
            menuOpacity.store(progress);
            const auto combined = surface.Render(layers, {}, offset, false);
            const auto onlyIncoming = surface.Render(incoming, {}, offset, false);
            const auto onlyOutgoing = surface.Render(reference, {}, 0, false);
            const auto sharp = surface.Render({}, {}, 0, false);
            unsigned changed = 0;
            for (size_t i = 0; i < sharp.size(); i += 4)
            {
                // In the gaps between arriving boxes, only the fading
                // outgoing mask contributes to the visible scene.
                if (onlyIncoming[i] != sharp[i] || onlyIncoming[i+1] != sharp[i+1] || onlyIncoming[i+2] != sharp[i+2])
                    continue;
                for (int c = 0; c < 3; ++c)
                {
                    const float expected = sharp[i+c] + weight * (onlyOutgoing[i+c] - sharp[i+c]);
                    Require(std::abs(combined[i+c] - expected) <= 2.f, "Departing Box Blur edge or fade mismatch");
                    changed += std::abs(onlyOutgoing[i+c] - sharp[i+c]) > 4;
                }
            }
            Require(changed > 0, "No exposed departing box pixels");
        }
        menuOpacity.store(1);
        Require(!Differences(surface.Render(layers, {}, 0, false), surface.Render(incoming, {}, 0, false), 0),
            "Departing Box Blur remains at the destination");
    }
#endif

    Pixels DrawFrame(Canvas size, Painter& painter, WarpSurface& surface,
        const std::wstring& scene, float t, int blur, [[maybe_unused]] bool checkSlide)
    {
        const auto [width, height] = size;
#ifdef VISUAL_GRID_MOTION
#ifdef VISUAL_HUD_BLUR
        constexpr int openingMs = kDefaultMenuOpenMs;
        constexpr int closingMs = kDefaultMenuCloseMs;
#else
        constexpr int openingMs = kDefaultMenuDurationMs;
        constexpr int closingMs = openingMs;
#endif
        const bool defaults = blur < 0 && scene != L"boxes-only" && scene != L"menu-only" && scene != L"background-only";
#elif defined(VISUAL_ICON_MENU)
        constexpr int openingMs = 340;
#else
        constexpr int openingMs = 150;
#endif
        if (blur < 0) blur = 4;
        auto home = SampleView(Page::Home, blur);
#ifdef VISUAL_TAB_LIST
        home.enabled[MenuTabList] = true;
        if (scene == L"tab-list" || scene == L"tab-custom")
        {
            tablist::Settings settings;
            tablist::List list;
            list.title = L"The Hive";
            list.count = t < .25f ? 8 : t > .75f ? 64 : 13;
            if (scene == L"tab-custom")
            {
                settings.avatars = settings.title = settings.count = false;
                settings.x = 95;
                settings.y = 90;
                settings.rows = 5;
                settings.opacity = 45;
                settings.scale = 125;
                settings.text = 29;
            }
            constexpr const wchar_t* names[] = {L"Skyline", L"Pine_Kite", L"Orchid", L"Cloud", L"Rook",
                L"Frostbyte", L"Oak", L"Starling", L"Maple", L"RedFox", L"Moss", L"Skyward", L"Bee"};
            constexpr uint32_t hair[] = {0xFF633B20,0xFF30252E,0xFF241D20,0xFFCF8461,0xFFE0BC88};
            for (size_t i = 0; i < list.count; ++i)
            {
                auto& user = list.players.emplace_back();
                user.name = names[i % std::size(names)];
                if (i >= std::size(names)) user.name += std::to_wstring(i);
                user.local = i == 0;
                user.face.fill(0xFFFFCFAB - uint32_t(i % 4) * 0x00151512);
                std::fill_n(user.face.begin(), 16, hair[i % 5]);
                for (int n : {16,17,23,24,31}) user.face[n] = hair[i % 5];
                for (int n : {33,38}) user.face[n] = 0xFFFFFFFF;
                for (int n : {34,37}) user.face[n] = hair[(i+2) % 5];
                user.face[51] = user.face[52] = 0xFFAE6556;
            }
#ifdef VISUAL_HUD_BLUR
            settings.blur = defaults ? settings.blur : blur;
            auto panel = tablist::Paint(list, settings, painter.PixelFont(), width, height, 0xff8800);
#else
            auto panel = tablist::Paint(list, settings, painter.PixelFont(), width, height);
#endif
            Require(panel && panel->width <= UINT(width) && panel->height <= UINT(height), "Tab List bounds");
            return surface.Render({}, {}, 0, false, nullptr, 0, false, panel);
        }
#endif
#if defined(VISUAL_ANGULAR_FOV) && !defined(VISUAL_HUD_BLUR)
        home.values[MenuAutoReq] = L"Exact queue unavailable";
#endif
#ifdef VISUAL_SNEAK
        auto overflow = Controls(Page::Home);
#ifdef VISUAL_TABS
#ifndef VISUAL_ICON_MENU
        home.values[MenuAutoReq] = L"The Hive";
        home.values[MenuPacks] = L"Global resources";
#endif
#elif defined(VISUAL_AUTO_REQ)
        if (scene == L"auto-req")
        {
            overflow.push_back(MenuAutoReq);
            home.navigation.home = overflow;
        }
#endif
        if (scene == L"home-scroll")
        {
#ifdef VISUAL_TABS
            overflow.push_back(MenuDay);
            overflow.push_back(MenuBright);
#endif
            overflow.push_back(Settings); // Stand-in for the next module, only in this fixture.
            home.navigation.home = overflow;
            home.enabled[MenuSneak] = true;
        }
#endif
        const bool hud = scene == L"hud-open" || scene == L"hud-close" || scene == L"fov-only" || scene == L"fps-only" || scene == L"hud-large" || scene == L"hud-dpi";
        const Layout start(width, height, home.navigation);
        auto hit = [](const Layout& layout, Control control) {
            const auto* item = layout.Find(control);
            Require(item != nullptr, "Control is missing");
            const auto& rect = item->rect;
            const int index = layout.Hit(rect.X + rect.Width / 2, rect.Y + rect.Height / 2);
            Require(index == item->index, "Hit test missed the displayed control");
            return index;
        };
        Page page = Page::Home;
        if (scene == L"open-press")
        {
            HomeMotion motion;
            hit(start, MenuZoom);
            const int tile = MenuZoom;
            for (int ms = 16; ms <= int(openingMs * t); ms += 16)
            {
                if (ms == 48) motion.Press(MenuZoom, ms);
                motion.Advance(tile, ms);
            }
            std::copy_n(motion.scale, MenuBright + 1, home.scale);
        }
        else if (scene == L"gear" || scene == L"hover" || scene == L"press")
        {
            HomeMotion motion;
            hit(start, MenuZoom);
            const int tile = MenuZoom;
            for (int ms = 16; ms <= 160; ms += 16) motion.Advance(tile, ms);
            if (scene == L"press") motion.Press(MenuZoom, 160);
            else motion = {};
            const int end = int(160 * t);
            for (int ms = 16; ms <= end; ms += 16)
                motion.Advance(tile, ms + (scene == L"press" ? 160 : 0));
            std::copy_n(motion.scale, MenuBright + 1, home.scale);
        }
        else if (!hud && scene != L"packs" && scene != L"packs-invalid" && scene != L"home" && scene != L"tab-favorites" && scene != L"player" && scene != L"home-scroll" && scene != L"open" && scene != L"close")
        {
#ifdef VISUAL_FOV
            const auto general = Avatar;
#else
            const auto general = Settings;
#endif
            const auto tile =
#ifdef VISUAL_TAB_LIST
                scene == L"tab-settings" ? MenuTabList :
#endif
#ifdef VISUAL_SNEAK
                scene == L"sneak" ? MenuSneak :
#endif
#ifdef VISUAL_AUTO_REQ
                scene == L"auto-req" ? MenuAutoReq :
#endif
                scene == L"general" || scene == L"main-color" || scene == L"confirm" ||
                scene == L"boxes-only" || scene == L"menu-only" || scene == L"background-only" ? general : scene == L"fps" || scene == L"fps-position" ? MenuFps :
                scene == L"nametag" || scene == L"switch" ? MenuNametag : MenuZoom;
            auto nav = home.navigation;
#ifdef VISUAL_ICON_MENU
            if (tile == general) nav.Show(Page::General);
            else
#endif
            {
                nav.index = scene == L"auto-req" ?
                    hit(Layout(width, height, nav, float(start.maxScroll)), tile) : hit(start, tile);
                Require(nav.OpenSettings(), "Cannot navigate to settings");
            }
            page = nav.page;
        }

        auto view = page == Page::Home ? home : SampleView(page, blur);
#ifdef VISUAL_TABS
        if (scene == L"navigation" || scene == L"navigation-back" || scene == L"module-toggle" || scene == L"binding")
        {
            if (scene != L"binding") view = home;
#ifdef VISUAL_GRID_MOTION
            if (scene == L"navigation-back") view.navigation.Show(Page::Favorites);
#endif
            SwitchMotion motion;
            motion.Sample(view, 0);
#ifdef VISUAL_ICON_MENU
#ifndef VISUAL_LAYERED_BLUR
            view.navigation.SetFavorites((1u << MenuZoom) | (1u << MenuFps) | (1u << MenuBright));
#endif
            if (scene == L"binding")
            {
                view.toast = L"Press a key";
                view.toastOpacity = Motion{1,0,.5,.5}.At(t);
            }
#endif
            if (scene == L"navigation") view.navigation.Show(Page::Favorites);
            else if (scene == L"navigation-back") view.navigation.Show(Page::Home);
            else if (scene == L"binding") view.values[ActivationKey] = L"J";
            else view.enabled[MenuZoom] = false;
            motion.Sample(view, 0);
#ifdef VISUAL_GRID_COMMIT
            motion.grid.Confirm(0);
#endif
            motion.Sample(view, t * 155);
        }
#ifdef VISUAL_LAYERED_BLUR
        if (scene == L"gear")
        {
            HomeMotion motion;
            for (int ms = 16; ms <= int(t * 240); ms += 16) motion.Advance(MenuZoom, ms, true);
            view.gear[MenuZoom] = motion.gear[MenuZoom];
        }
        if (scene == L"favorite")
        {
            SwitchMotion motion;
            view.navigation.SetFavorites(0);
            motion.Sample(view, 0);
            view.navigation.SetFavorites(1u << MenuZoom);
            motion.Sample(view, 0);
            motion.Sample(view, t * 120);
            view.toast = L"Added to FAVORITES";
            view.toastOpacity = Motion{0,1,0,110}.At(t * 240);
        }
        if (scene == L"confirm")
        {
            view.confirmReset = true;
            view.toast = L"Confirm reset or press Esc";
            view.toastOpacity = 1;
        }
        if (scene == L"boxes-only" || scene == L"menu-only" || scene == L"background-only")
        {
            view.enabled[PanelEnabled] = scene == L"menu-only";
            view.enabled[BoxEnabled] = scene == L"boxes-only";
            view.enabled[BlurEnabled] = scene == L"background-only";
        }
#endif
        if (scene == L"packs")
        {
            SwitchMotion motion;
            motion.Sample(view, 0);
            view.enabled[MenuPacks] = true;
#ifndef VISUAL_HUD_BLUR
            view.values[MenuPacks] = L"Use Global Resources";
#endif
            motion.Sample(view, 0);
            motion.Sample(view, t * 120);
        }
        if (scene == L"packs-invalid")
        {
#ifdef VISUAL_HUD_BLUR
            view.enabled[MenuAutoReq] = true;
            view.toast = L"Auto RQ saved. Exact Hive queue unavailable on this build";
            view.toastOpacity = 1;
#else
            view.values[MenuPacks] = L"Save unconfirmed";
#endif
        }
#endif
#ifdef VISUAL_MAIN_COLOR
        if (scene == L"main-color")
        {
#ifdef VISUAL_ICON_MENU
            view.enabled[BlurEnabled] = false;
#ifdef VISUAL_LAYERED_BLUR
            view.enabled[PanelEnabled] = view.enabled[BoxEnabled] = false;
#endif
#endif
            view.mainColor = 0xff8800;
            view.values[MainColor] = ColorLabel(view.mainColor);
        }
#endif
        float scroll = 0;
#ifdef VISUAL_TAB_LIST
        if (scene == L"tab-favorites")
        {
            view.navigation.SetFavorites(view.navigation.favorites | (1u << MenuTabList));
            view.navigation.Show(Page::Favorites);
            view.enabled[MenuTabList] = true;
            hit(Layout(width, height, view.navigation), MenuTabList);
        }
        if (scene == L"tab-settings")
        {
            const Layout layout(width, height, view.navigation);
            scroll = t * layout.maxScroll;
            hit(layout, TabKey);
            const Layout bottom(width, height, view.navigation, float(layout.maxScroll));
            hit(bottom, TabCount);
#ifdef VISUAL_LAYERED_BLUR
            hit(bottom, ResetSettings);
#endif
#ifdef VISUAL_HUD_BLUR
            view.values[TabKey] = L"Y";
            view.values[TabBlur] = std::to_wstring(std::lround(8 * t));
            view.progress[TabBlur] = t;
            view.mainColor = 0xff8800;
#else
            view.values[TabKey] = L"TAB";
#endif
            view.values[TabScale] = L"100";
            view.values[TabX] = L"50";
            view.values[TabY] = L"4";
            view.values[TabOpacity] = L"70";
            view.values[TabText] = L"24";
            view.values[TabAvatar] = L"27";
            view.values[TabRows] = L"8";
            view.progress[TabScale] = view.progress[TabText] = 1.f / 3;
            view.progress[TabX] = .5f;
            view.progress[TabY] = .04f;
            view.progress[TabOpacity] = .7f;
            view.progress[TabAvatar] = 15.f / 52;
            view.progress[TabRows] = 1.f;
            view.enabled[TabAvatars] = view.enabled[TabTitle] = view.enabled[TabCount] = true;
        }
#endif
#ifdef VISUAL_AUTO_REQ
        if (scene == L"auto-req")
        {
            const Layout layout(width, height, view.navigation);
            hit(layout, AutoReqEnabled);
            hit(layout, RequeueDelay);
            SwitchMotion motion;
            motion.Sample(view, 0);
            view.enabled[AutoReqEnabled] = t > 0;
            motion.Sample(view, 0);
            motion.Sample(view, t * 120);
            view.values[RequeueDelay] = std::to_wstring(std::lround(30 * t));
            view.progress[RequeueDelay] = t;
#ifdef VISUAL_TABS
            view.dragging = RequeueDelay;
            motion.Sample(view, t * 120);
#endif
        }
#endif
#ifdef VISUAL_SNEAK
        if (scene == L"home-scroll")
        {
            scroll = t * start.ScrollWheel(-2 * WHEEL_DELTA, start.viewport.X + 1, start.viewport.Y + 1, 0);
            const Layout grid(width, height, view.navigation, scroll);
            Require(grid.maxScroll == WHEEL_DELTA && grid.items[0].rect.Equals(start.items[0].rect),
                "Home should overflow by one row below the fixed avatar");
            if (t == 1) Require(hit(grid, Settings) == int(overflow.size()) - 1, "Cannot reach last Home tile");
        }
        if (scene == L"sneak")
        {
            view.values[SneakKey] = L"PageDown";
            view.mainColor = 0xff8800;
            SwitchMotion motion;
            motion.Sample(view, 0);
            const auto& rows = Controls(Page::Sneak);
            view.enabled[rows[1] == SneakKey ? rows[2] : rows[1]] = t > 0;
            motion.Sample(view, 0);
            motion.Sample(view, t * 120);
        }
#endif
        if (scene == L"scroll" || scene == L"zoom-bottom" || scene == L"zoom-switches" || scene == L"suspend" || scene == L"background")
        {
            const Layout zoom(width, height, view.navigation);
            scroll = zoom.ScrollWheel(-10 * WHEEL_DELTA, zoom.viewport.X + 1, zoom.viewport.Y + 1, 0);
            Require(scroll > 0 && scroll == zoom.maxScroll, "Zoom does not reach the bottom");
            if (scene == L"scroll") scroll *= t;
        }
#ifdef VISUAL_ZOOM_SETTINGS
        if (scene == L"suspend" || scene == L"background")
        {
            const Layout zoom(width, height, view.navigation, scroll);
            view.navigation.index = hit(zoom, MenuSensitivity30);
            view.values[MenuSensitivity30] = L"-1._";
        }
        if (scene == L"zoom-switches")
        {
            SwitchMotion motion;
            motion.Sample(view, 0);
            view.enabled[MenuEaseOut] = false;
            view.enabled[MenuShowCurrentFov] = true;
            motion.Sample(view, 0);
            motion.Sample(view, t * 120);
        }
#endif
        if (scene == L"drag")
        {
            const Layout zoom(width, height, view.navigation);
            const auto* row = zoom.Find(MenuFirstFov);
            const auto index = row->index;
            const RowParts parts(row->rect, MenuFirstFov);
#ifdef VISUAL_FOV
            const float mid = row->rect.Y + row->rect.Height / 2;
            Require(zoom.Hit(parts.label.X + 1, mid) == -1 && zoom.Hit(parts.value.X - 1, mid) == -1 &&
                zoom.Hit(parts.value.X + parts.value.Width / 2, mid) == index,
                "Only the value box should activate numeric editing");
#endif
            const float x = parts.track.X + parts.track.Width * t;
            const float y = parts.track.Y + parts.track.Height / 2;
            Require(parts.OnSlider(x, y) && zoom.Hit(x, y) == index, "Slider hit test failed");
            view.progress[MenuFirstFov] = t;
#ifdef VISUAL_ZOOM_SETTINGS
            view.values[MenuFirstFov] = t == 1 ? L"107.4" : std::to_wstring(std::lround(5 + 102.4f * t));
#else
            view.values[MenuFirstFov] = t == 0 ? L"0.5" : std::to_wstring(std::lround(.5f + 139.5f * t));
#endif
        }

#ifdef VISUAL_PAGE_LAYERS
        const int percent = int(std::lround(100 * t));
        if (scene == L"fps-position")
        {
            for (auto key : {MenuFpsX, MenuFpsY})
            {
                view.values[key] = std::to_wstring(percent);
                view.progress[key] = percent / 100.f;
                const Layout fps(width, height, view.navigation);
                const auto* row = fps.Find(key);
                Require(row != nullptr, "Missing position control");
                const RowParts parts(row->rect, key);
                Require(fps.Hit(parts.ThumbCenter(view.progress[key]), parts.track.Y) == row->index,
                    "Position slider hit test failed");
            }
        }
#endif
#ifdef VISUAL_HUD_BLUR
        if (scene == L"fps-position") view.mainColor = 0xff8800;
#endif
        auto menu = std::make_shared<MenuPixels>();
        menu->width = width;
        menu->height = height;
        menu->blur = float(blur);
#ifdef VISUAL_ICON_MENU
#ifdef VISUAL_LAYERED_BLUR
        menu->blur = view.enabled[BlurEnabled] ? float(blur) : 0;
        menu->panel = view.enabled[PanelEnabled] ? float(blur) : 0;
        menu->rows = view.enabled[BoxEnabled] ? float(blur) : 0;
#endif
        if (scene == L"main-color") menu->blur = 0;
#ifdef VISUAL_GRID_MOTION
        if (defaults)
        {
            const auto strength = [&](Control key, int level)
            {
                view.values[key] = std::to_wstring(level);
                view.progress[key] = float(level) / kMaxBlur;
                return view.enabled[Dependency(key)] ? float(level) : 0.f;
            };
            menu->blur = strength(BlurStrength, kDefaultBlur);
            menu->panel = strength(PanelStrength, kDefaultPanelBlur);
            menu->rows = strength(BoxStrength, kDefaultBoxBlur);
        }
        const auto sampled = GridLayout(Layout(width, height, view.navigation, scroll), view);
        menu->SetBlurMasks(sampled, view);
#ifdef VISUAL_HUD_BLUR
        if (scene == L"tab-settings")
        {
            tablist::Settings settings;
            settings.blur = int(std::lround(8 * t));
            menu->preview = tablist::Preview(settings, painter.PixelFont(), width, height, view.mainColor, sampled.panel.X);
            Require(menu->preview && menu->preview->x >= sampled.panel.GetRight() &&
                menu->preview->blur == settings.blur, "Tab List preview must fit beside the settings");
        }
#endif
#else
        if (scene == L"close" || scene == L"hud-close") menu->frozen.value.store(1);
#ifdef VISUAL_ORIGINAL_AVATAR
        menu->SetBlurMasks(Layout(width, height, view.navigation, scroll), view);
#else
        const auto bounds = start.panel;
        menu->clip = D2D1::RoundedRect(D2D1::RectF(bounds.X, bounds.Y, bounds.GetRight(), bounds.GetBottom()),
            bounds.Height * .052f, bounds.Height * .052f);
#endif
#endif
#endif
        menu->bgra = size.Empty();
#ifdef VISUAL_NOTICES
        menuOpacity.store(1);
        if (scene == L"suspend" && t >= .25f && t <= .75f)
        {
            // A suspended frame has neither menu pixels nor background blur.
            menuOpacity.store(0);
            return surface.Render({});
        }
#ifdef VISUAL_BACKGROUND_MENU
        if (scene == L"background" && t >= .25f && t <= .75f)
        {
            // An opaque or translucent application covers both the blurred
            // game and its owned sharp menu surface.
            Require(MenuOverlay::Paint(menu->bgra.data(), width, height, painter, view, scroll, true),
                "Cannot paint the background menu");
#ifdef VISUAL_RETAINED_MENU
            auto sceneOnly = surface.Render(menu, {}, 0, false);
            auto plain = std::make_shared<MenuPixels>(*menu);
            std::fill(plain->bgra.begin(), plain->bgra.end(), BYTE{});
            Require(Differences(sceneOnly, surface.Render(plain), 0) == 0,
                "The game buffer must not contain a second copy of the artwork");
#else
            auto sceneOnly = surface.Render(menu);
#endif
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x)
                {
                    const auto i = size_t(y * width + x) * 4;
#ifdef VISUAL_RETAINED_MENU
                    const auto remaining = 255 - menu->bgra[i + 3];
                    for (int c = 0; c < 3; ++c)
                        sceneOnly[i + c] = BYTE(menu->bgra[i + c] + (remaining * sceneOnly[i + c] + 127) / 255);
#endif
                    if (t > .375f && t < .625f && x >= width / 2)
                    {
                        const BYTE shade = y < height / 10 ? 52 : 103;
                        const int alpha = std::abs(t - .5f) < .05f ? 255 : 128;
                        const int app[] = {shade, shade / 2, 128};
                        for (int c = 0; c < 3; ++c)
                            sceneOnly[i + c] = BYTE((alpha * app[c] + (255 - alpha) * sceneOnly[i + c] + 127) / 255);
                    }
                }
            return sceneOnly;
        }
#endif
        if (scene == L"started" || scene == L"closing" || scene == L"notice-menu")
        {
            auto notice = std::make_shared<NoticePixels>();
            const auto kind = scene == L"closing" ? Notice::Closing : Notice::Started;
            {
                Gdiplus::Bitmap banner(notice->width, notice->height, notice->width * 4,
                    PixelFormat32bppPARGB, notice->bgra);
#ifdef VISUAL_MEASURED_NOTICES
                Require(painter.DrawNotice(banner, kind, kDefaultMainColor, &notice->widths), "Cannot paint notification");
#elif defined(VISUAL_NOTICE_WIDTH)
                Require(painter.DrawNotice(banner, kind, kDefaultMainColor, &notice->textWidth), "Cannot paint notification");
#else
                Require(painter.DrawNotice(banner, kind), "Cannot paint notification");
#endif
            }
            notice->animation.kind = kind;
            // Keep the frame within the fully visible hold. The compositor
            // reads the wall clock, so do not claim deterministic slide timing.
            notice->animation.start = double(GetTickCount64()) - 600;
#ifdef VISUAL_MAIN_COLOR
            // Sample both animation phases in the same order as the game.
            if (scene != L"notice-menu")
            {
                const double elapsed = t <= .5 ? 2 * t * Notification::kSlideMs :
                    notice->animation.Duration() - 2 * (1 - t) * Notification::kSlideMs;
                return surface.Render({}, notice, 0, true, nullptr, notice->animation.start + elapsed);
            }
#endif
            auto standalone = surface.Render({}, notice);
            if (scene != L"notice-menu") return standalone;
            menu->blur = 0;
#ifdef VISUAL_LAYERED_BLUR
            menu->panel = menu->rows = 0;
#endif
            auto together = surface.Render(menu, notice);
            Require(Differences(together, standalone, 2) == 0, "Zero-blur menu changed the notification");
#ifdef VISUAL_RETAINED_MENU
            menu = std::make_shared<MenuPixels>(*menu);
            Require(MenuOverlay::Paint(menu->bgra.data(), width, height, painter, home, 0, false),
                "Cannot paint Home behind the startup notice");
            menu->blur = float(blur);
#ifdef VISUAL_LAYERED_BLUR
            menu->panel = menu->rows = float(blur);
#endif
#ifdef VISUAL_NOTICE_SAMPLE
            CheckNoticeResize({640, 360}, {480, 720}, painter, home, notice);
            CheckNoticeResize({640, 360}, {320, 960}, painter, home, notice);
            CheckNoticeResize({320, 960}, {640, 360}, painter, home, notice);
            for (const int elapsed : {130, 330, 600})
            {
                const double time = notice->animation.start + elapsed;
                menuOpacity.store(elapsed == 130 ? .85f : 1.f);
                NoticeSample shown;
                auto alone = surface.Render({}, notice, 0, false, &shown, time, true);
                Require(shown.retained && shown.progress == notice->Progress(time),
                    "Missing standalone banner");
                WarpSurface::Composite(alone, {}, shown);
                const auto standaloneReference = surface.Render({}, notice, 0, true, nullptr, time);
                // The transparent intermediate rounds both color and alpha
                // before desktop blending, including partial entrance opacity.
                const int tolerance = elapsed == 600 ? 2 : 3;
                Require(Differences(alone, standaloneReference, tolerance) == 0,
                    "The standalone surface lost sharp banner pixels");
                // Delay the next worker update across five game presentations.
                // Keep the entire committed banner, even outside the Home panel.
                const auto reference = surface.Render(menu, notice, 0, true, nullptr, time);
                for (int frame = 0; frame <= 5; ++frame)
                {
                    NoticeSample pending;
                    together = surface.Render(menu, notice, 0, false, &pending, time + frame, true);
                    Require(pending.retained && pending.pixels == notice, "The sharp banner changed owner");
                    WarpSurface::Composite(together, menu, shown);
                    // During entry the game's moving mask can change even
                    // while the sharp pixels are held. Compare the aligned
                    // entrance and every frame during the stationary hold.
                    if (elapsed == 130)
                    {
                        // At fractional menu scale, direct-to-opaque sampling
                        // rounds differently from a transparent surface. Compare
                        // the combined surface to two independently composited
                        // layers, keeping the same pixel tolerance and order.
                        auto expected = surface.Render(menu, notice, 0, false, nullptr, time + frame, true);
                        WarpSurface::Composite(expected, menu, {});
                        WarpSurface::Composite(expected, {}, shown);
                        Require(Differences(together, expected, tolerance) == 0,
                            "The scaled Home surface changed retained banner composition");
                    }
                    else if (elapsed == 600 || !frame)
                    {
                        Require(Differences(together, reference, tolerance) == 0,
                            "Home obscured or duplicated the retained notice");
                    }
                    else
                    {
                        auto expected = surface.Render(menu, notice, 0, true, nullptr, time + frame, true);
                        WarpSurface::Composite(expected, {}, shown);
                        Require(Differences(together, expected, 3) == 0,
                            "A delayed entrance lost or duplicated sharp pixels");
                    }
                }
                std::printf("Standalone, Home and five delayed startup frames matched at %d ms\n", elapsed);
            }
#else
            together = surface.Render(menu, notice);
#endif
#endif
            return together;
        }
        if (hud || scene == L"open" || scene == L"open-press" || scene == L"close")
        {
            const bool opening = scene == L"open" || scene == L"open-press" || scene == L"hud-open";
#ifdef VISUAL_GRID_MOTION
            Motion visibility{opening ? 0.f : 1.f, opening ? 1.f : 0.f, 0, opening ? double(openingMs) : double(closingMs)};
#else
            Motion visibility{opening ? 0.f : 1.f, opening ? 1.f : 0.f, 0, opening ? openingMs : 140.};
#endif
            menuOpacity.store(scene == L"fov-only" || scene == L"fps-only" || scene == L"hud-large" || scene == L"hud-dpi" ? 0.f :
#ifdef VISUAL_LAYERED_BLUR
                opening ? t : CloseProgress(visibility, visibility.duration * t));
#else
                visibility.At(visibility.duration * t, true));
#endif
        }
        if (scene == L"switch")
        {
            SwitchMotion motion;
            motion.Sample(view, 0);
            view.enabled[MenuNametagHud] = true;
            motion.Sample(view, 0);
            motion.Sample(view, t * 120);
        }
#endif
        {
            Gdiplus::Bitmap bitmap(width, height, width * 4, PixelFormat32bppPARGB, menu->bgra.data());
#ifdef VISUAL_NOTICES
            if (scene == L"slide" || scene == L"return")
            {
#ifdef VISUAL_PAGE_LAYERS
                const bool back = scene == L"return";
                menu->background = size.Empty();
                Gdiplus::Bitmap background(width, height, width * 4, PixelFormat32bppPARGB, menu->background.data());
                auto& incoming = back ? home : view;
                const Layout layout(width, height, incoming.navigation);
#ifdef VISUAL_ORIGINAL_AVATAR
                auto& source = back ? view : home;
                SwitchMotion motion;
                motion.Sample(source, 0);
                motion.Sample(incoming, 0);
                motion.Sample(incoming, t * 155);
                menu->outgoing = size.Empty();
                Gdiplus::Bitmap old(width, height, width * 4, PixelFormat32bppPARGB, menu->outgoing.data());
                const Layout oldLayout(width, height, source.navigation);
                Require(painter.DrawContent(old, oldLayout, source), "Outgoing page failed");
#ifdef VISUAL_PAGE_BOXES
                menu->outgoingBoxes.Set(oldLayout, source);
#endif
                menu->SetBlurMasks(layout, incoming);
#else
                const auto& p = layout.panel;
                menu->clip = D2D1::RoundedRect(D2D1::RectF(p.X, p.Y, p.GetRight(), p.GetBottom()),
                    p.Height * .052f, p.Height * .052f);
#endif
                Require(painter.Draw(bitmap, layout, incoming, &background), "Page layers failed");
#ifdef VISUAL_PAGE_BOXES
                if (checkSlide) CheckSlideBlur(size, surface, menu, source, oldLayout, back);
#endif
                return surface.Render(menu, {}, PageOffset({back ? -1.f : 1.f, 0, 0, 150}, t * 150));
#else
                const Motion slide{1, 0, 0, 150};
#ifdef VISUAL_ZOOM_SETTINGS
                const float offset = scene == L"return" ? 1 + PageOffset({-1, 0, 0, 150}, t * 150) :
                    PageOffset(slide, t * 150);
#else
                const float offset = slide.At((scene == L"return" ? 1 - t : t) * 150);
#endif
                const Layout outgoing(width, height, home.navigation, 0, offset - 1);
                const Layout incoming(width, height, view.navigation, 0, offset);
                Require(painter.Draw(bitmap, incoming, view, &outgoing, &home), "Page slide failed");
#endif
            }
            else
#endif
#ifdef VISUAL_GRID_MOTION
                Require(painter.Draw(bitmap, sampled, view), "Menu paint failed");
#else
                Require(painter.Draw(bitmap, Layout(width, height, view.navigation, scroll), view), "Menu paint failed");
#endif
        }
#ifdef VISUAL_LAYERED_BLUR
        if (scene == L"boxes-only" || scene == L"menu-only")
        {
            // Present draws only masked scene blur into the game buffer.
            const auto sceneOnly = surface.Render(menu, {}, 0, false);
            auto plain = std::make_shared<MenuPixels>(*menu);
            std::fill(plain->bgra.begin(), plain->bgra.end(), BYTE{});
            Require(Differences(sceneOnly, surface.Render(plain), 0) == 0,
                "Masked blur without background blur must survive separate artwork presentation");
        }
#endif
#ifdef VISUAL_GRID_MOTION
        if (scene == L"general")
        {
            // A mask must cut out exactly the same Gaussian as a full
            // screen pass at that level, including over a different blur.
            auto test = std::make_shared<MenuPixels>(*menu);
            test->blur = 2;
            test->panel = 3;
            test->rows = 6;
            const auto masked = surface.Render(test, {}, 0, false);
            test->panel = test->rows = 0;
            const auto check = [&](float level, D2D1_RECT_F area)
            {
                test->blur = level;
                const auto full = surface.Render(test, {}, 0, false);
                unsigned checked = 0;
                for (int y = int(std::ceil(area.top)); y < int(area.bottom); ++y)
                    for (int x = int(std::ceil(area.left)); x < int(area.right); ++x)
                    {
                        const auto i = (size_t(y) * width + x) * 4;
                        for (int c = 0; c < 3; ++c)
                            Require(std::abs(int(masked[i+c]) - full[i+c]) <= 1,
                                "Masked Gaussian differs from full-screen reference");
                        ++checked;
                    }
                Require(checked > 0, "Empty blur comparison");
            };
            check(2, D2D1::RectF(0, 0, 10, 10));
            const auto& p = menu->clip.rect;
            check(3, D2D1::RectF(p.left + menu->clip.radiusX, p.top + 2,
                p.right - menu->clip.radiusX, p.top + 6));
#ifdef VISUAL_PAGE_BOXES
            const auto& b = menu->incomingBoxes.shapes[0];
#else
            const auto& b = menu->boxes[0];
#endif
            check(6, D2D1::RectF(b.rect.left + b.radiusX, b.rect.top + 2,
                b.rect.right - b.radiusX, b.rect.bottom - 2));
            const auto& bar = menu->bar;
            check(6, D2D1::RectF(bar.rect.left + bar.radiusX, bar.rect.top + 2,
                bar.rect.right - bar.radiusX, bar.rect.bottom - 2));
        }
#endif
        auto image = surface.Render(menu);
#ifdef VISUAL_FOV
#ifdef VISUAL_PAGE_LAYERS
#ifdef VISUAL_HUD_BLUR
        if (scene == L"fps-position") CompositeHud(image, size, true, 70, 32, 96, {percent, percent}, true, false, &surface, menu);
        else if (hud)
        {
            const bool large = scene == L"hud-large", dpi = scene == L"hud-dpi";
            CompositeHud(image, size, scene != L"fov-only", large ? 107.4f : dpi ? 70.f : scene == L"fps-only" ? 0.f : 25.5f,
                large ? fpscounter::kMaximumFontSize : dpi ? 31 : fpscounter::kDefaultFontSize,
                large || dpi ? 144 : 96, {}, false, scene == L"hud-close", &surface, menu);
        }
#else
        if (scene == L"fps-position") CompositeHud(image, size, true, 70, 32, 96, {percent, percent}, true);
#endif
#endif
#ifndef VISUAL_HUD_BLUR
        if (scene == L"hud-dpi") CompositeHud(image, size, true, 70, 31, 144);
        else if (scene == L"hud-large") CompositeHud(image, size, true, 107.4f, fpscounter::kMaximumFontSize, 144);
        else if (scene == L"fps-only") CompositeHud(image, size, true, 0, fpscounter::kDefaultFontSize);
        else if (hud) CompositeHud(image, size, scene != L"fov-only", 25.5f, fpscounter::kDefaultFontSize
#ifdef VISUAL_LAYERED_BLUR
            , 96, {}, false, scene == L"hud-close"
#endif
            );
#endif
#endif
        return image;
    }

    struct Session
    {
        Painter painter;
        ~Session() { painter.Stop(); }
    };

    void TestComparison()
    {
        const Pixels original{10, 20, 30, 255, 40, 50, 60, 255};
        const Pixels changed{12, 18, 30, 0, 40, 53, 56, 255};
        Pixels mask(original.size());
        Require(Differences(original, changed, 2, &mask) == 1 && mask[2] == 0 && mask[6] == 255,
            "Count a pixel once when any RGB channel exceeds tolerance");
        Require(Differences(original, changed, 4) == 0 && Differences(original, changed, 0) == 2,
            "Comparison must ignore alpha and include the threshold");
        std::puts("Visual RGB comparison and difference mask tests passed.");
    }
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        if (argc == 2 && std::wstring(argv[1]) == L"--self-test")
        {
            TestComparison();
            return 0;
        }
        Require(argc == 13, "Run visual-test.ps1 from the repository root");
        const Canvas size{std::stoi(argv[1]), std::stoi(argv[2])};
        const int blur = std::stoi(argv[3]), frames = std::stoi(argv[4]), tolerance = std::stoi(argv[5]);
        const fs::path output = argv[6], reference = argv[7], background = argv[8];
        const std::wstring request = argv[9];
        Require(size.width >= 320 && size.width <= 7680 && size.height >= 200 && size.height <= 4320 &&
            blur >= -1 && blur <= kMaxBlur && frames >= 1 && frames <= 300 && tolerance >= 0 && tolerance <= 255,
            "Invalid visual test parameters");
        Session session;
        Require(session.painter.Start(argv[10], argv[11], argv[12]),
            "Cannot load the avatar or game font. Check Minecraftia or the installed Mojangles.ttf.");
        auto scenePixels = size.Background(background);
        WarpSurface surface(size.width, size.height, scenePixels);
        std::vector<std::wstring> scenes{L"home", L"general", L"zoom", L"zoom-bottom", L"fps",
            L"nametag", L"hover", L"press", L"scroll", L"drag"};
#ifdef VISUAL_NOTICES
        for (auto scene : {L"open", L"open-press", L"close", L"slide", L"return", L"switch", L"started", L"closing", L"notice-menu"})
            scenes.emplace_back(scene);
#endif
#ifdef VISUAL_FOV
        for (auto scene : {L"hud-open", L"hud-close", L"fov-only", L"fps-only", L"hud-large", L"zoom-in", L"zoom-out", L"zoom-partial"}) scenes.emplace_back(scene);
#ifdef VISUAL_ZOOM_SETTINGS
#ifdef VISUAL_PAGE_LAYERS
        scenes.emplace_back(L"fps-position");
#ifdef VISUAL_BACKGROUND_MENU
        scenes.emplace_back(L"background");
#endif
#endif
#ifdef VISUAL_EASE_STRENGTH
        for (auto scene : {L"zoom-gentle", L"zoom-strong"}) scenes.emplace_back(scene);
#ifdef VISUAL_ZOOM_DEPTH
        scenes.emplace_back(L"zoom-wheel");
#endif
#endif
        for (auto scene : {L"zoom-deep", L"zoom-linear", L"hud-dpi", L"zoom-switches", L"suspend"}) scenes.emplace_back(scene);
#endif
#ifdef VISUAL_MAIN_COLOR
        scenes.emplace_back(L"main-color");
#ifdef VISUAL_SNEAK
        scenes.emplace_back(L"home-scroll");
        scenes.emplace_back(L"sneak");
#ifdef VISUAL_AUTO_REQ
        scenes.emplace_back(L"auto-req");
#ifdef VISUAL_TAB_LIST
        for (auto scene : {L"tab-list", L"tab-settings", L"tab-custom", L"tab-favorites"}) scenes.emplace_back(scene);
#endif
#ifdef VISUAL_TABS
#ifdef VISUAL_LAYERED_BLUR
        for (auto scene : {L"gear", L"favorite", L"confirm", L"menu-only", L"boxes-only", L"background-only"})
            scenes.emplace_back(scene);
#endif
#ifdef VISUAL_GRID_MOTION
        scenes.emplace_back(L"navigation-back");
#endif
        for (auto scene : {L"navigation", L"packs", L"packs-invalid", L"module-toggle", L"binding"}) scenes.emplace_back(scene);
#endif
#endif
#endif
#endif
#ifdef VISUAL_ICON_MENU
        scenes.emplace_back(L"player");
#endif
        const bool privateFont = AddFontResourceExW(argv[11], FR_PRIVATE, nullptr) != 0;
#endif
        Require(request == L"all" || std::find(scenes.begin(), scenes.end(), request) != scenes.end(),
            "Scene unavailable in this renderer version");
        bool passed = true;
        for (const auto& scene : scenes)
        {
            if (request != L"all" && request != scene) continue;
#if defined(VISUAL_ICON_MENU) && !defined(VISUAL_ORIGINAL_AVATAR)
            if (scene == L"player")
            {
                packs::Apartment apartment;
                const auto directory = fs::path(argv[11]).parent_path().parent_path() / L"skin_packs" / L"vanilla";
                const auto key = skin::Selection("game_skintypefull:c18e65aa-7b21-4637-9b63-8ad63622ef01_Steve\n");
#ifdef VISUAL_LOCAL_SKIN
                const auto game = fs::canonical(directory.parent_path().parent_path().parent_path());
                const skin::Folder pack((game / L"data/skin_packs/vanilla").make_preferred().wstring());
                auto texture = skin::DecodeTexture(skin::Resolve(pack, key).value());
#else
                const auto file = skin::Resolve(directory.wstring(), key);
                auto texture = skin::DecodeTexture(packs::ReadFileBytes(file, 512 * 1024).value());
#endif
                Require(!texture.pixels.empty(), "Cannot load the installed vanilla skin");
                session.painter.SetSkin(texture.width, texture.height, texture.pixels.data());
            }
#endif
#ifdef VISUAL_FOV
            const bool zoomMotion = IsZoomMotion(scene);
#else
            const bool zoomMotion = false;
#endif
            const bool hud = scene == L"hud-open" || scene == L"hud-close" || zoomMotion;
            const bool motion = hud || scene == L"tab-list" || scene == L"tab-settings" || scene == L"favorite" || scene == L"packs" || scene == L"navigation-back" || scene == L"navigation" || scene == L"module-toggle" || scene == L"binding" || scene == L"auto-req" || scene == L"home-scroll" || scene == L"sneak" || scene == L"started" || scene == L"closing" || scene == L"fps-position" || scene == L"suspend" || scene == L"background" || scene == L"zoom-switches" || scene == L"gear" || scene == L"hover" || scene == L"press" || scene == L"scroll" || scene == L"drag" ||
                scene == L"slide" || scene == L"return" || scene == L"open" || scene == L"open-press" || scene == L"close" || scene == L"switch";
            const int count = motion ? frames : 1;
            for (int i = 0; i < count; ++i)
            {
                const float t = count > 1 ? float(i) / (count - 1) : scene == L"press" ? .2f : .5f;
                auto pixels =
#ifdef VISUAL_FOV
                    zoomMotion ? ZoomFrame(size, scenePixels, scene, t) :
#endif
                    DrawFrame(size, session.painter, surface, scene, t, blur, i == 0 && background.empty());
                const auto name = scene + (count > 1 ? L"-" + std::to_wstring(1000 + i).substr(1) : L"");
                const auto file = name + L".png";
                size.Save(output / file, pixels);
                std::wprintf(L"%ls", file.c_str());
                const auto changed = Differences(pixels, scenePixels, 2);
                // Near the end of the fade, 8-bit output can legitimately round
                // every channel back to the background before the final sample.
#ifdef VISUAL_NOTICES
                float opacity = menuOpacity.load();
#ifdef VISUAL_MAIN_COLOR
                if (scene == L"started" || scene == L"closing")
                    opacity = Notification::Arrival(2 * (std::min)(t, 1 - t));
#endif
                if (!hud && scene != L"fov-only" && scene != L"fps-only" && scene != L"hud-large" && scene != L"hud-dpi" && opacity == 0) Require(changed == 0, "Closed menu changed the background");
                if (opacity >= .02f)
#endif
                    Require(changed > 0, "Unexpected blank frame");
                if (!reference.empty())
                {
                    auto mask = size.Empty();
                    const auto diff = Differences(pixels, size.Load(reference / file), tolerance, &mask);
                    std::wprintf(L"  %zu differing pixels", diff);
                    if (diff)
                    {
                        passed = false;
                        size.Save(output / (name + L"-diff.png"), mask);
                    }
                }
                std::wprintf(L"\n");
            }
        }
#ifdef VISUAL_FOV
        if (privateFont) RemoveFontResourceExW(argv[11], FR_PRIVATE, nullptr);
#endif
        return passed ? 0 : 1;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "Visual test failed: %s\n", error.what());
        return 2;
    }
}
