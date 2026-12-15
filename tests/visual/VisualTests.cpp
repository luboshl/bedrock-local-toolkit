#include <windows.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "ClientMenuPainter.h"
#include "WarpSurface.h"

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
        view.values[ActivationKey] = L"T";
        view.values[OpenKey] = L"K";
        view.values[CloseKeys] = L"Esc / K";
        auto number = [&](Control key, int value, float minimum, float maximum) {
            view.values[key] = std::to_wstring(value);
            view.progress[key] = (value - minimum) / (maximum - minimum);
        };
        number(MenuFirstFov, 25, .5f, 140);
        number(MenuThirdFov, 29, .5f, 140);
        number(MenuTransition, 125, 0, 500);
        number(MenuZoomOutDuration, 500, 0, 500);
        number(MenuSensitivity100, 30, -50, 50);
        number(MenuSensitivity30, -20, -50, 50);
        number(MenuSensitivity1, -45, -50, 50);
        number(MenuSmoothingStrength, 10, 1, 10);
        number(MenuFpsSize, 32, 12, 48);
        number(BlurStrength, blur, 0, kMaxBlur);
        return view;
    }

    // Exercise production layout, hit testing, navigation and animation with
    // fixed data. No input is sent and no settings are loaded or saved.
    Pixels DrawFrame(Canvas size, Painter& painter, WarpSurface& surface,
        const std::wstring& scene, float t, int blur)
    {
        const auto [width, height] = size;
        auto home = SampleView(Page::Home, blur);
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
        if (scene == L"hover" || scene == L"press")
        {
            HomeMotion motion;
            const int tile = hit(start, MenuZoom);
            for (int ms = 16; ms <= 160; ms += 16) motion.Advance(tile, ms);
            if (scene == L"press") motion.Press(MenuZoom, 160);
            else motion = {};
            const int end = int(160 * t);
            for (int ms = 16; ms <= end; ms += 16)
                motion.Advance(tile, ms + (scene == L"press" ? 160 : 0));
            std::copy_n(motion.scale, Settings + 1, home.scale);
        }
        else if (scene != L"home" && scene != L"open" && scene != L"close")
        {
            const auto tile = scene == L"general" ? Settings : scene == L"fps" ? MenuFps :
                scene == L"nametag" || scene == L"switch" ? MenuNametag : MenuZoom;
            auto nav = home.navigation;
            nav.index = hit(start, tile);
            Require(nav.OpenSettings(), "Cannot navigate to settings");
            page = nav.page;
        }

        auto view = page == Page::Home ? home : SampleView(page, blur);
        float scroll = 0;
        if (scene == L"scroll" || scene == L"zoom-bottom")
        {
            const Layout zoom(width, height, view.navigation);
            scroll = zoom.ScrollWheel(-10 * WHEEL_DELTA, zoom.viewport.X + 1, zoom.viewport.Y + 1, 0);
            Require(scroll > 0 && scroll == zoom.maxScroll, "Zoom does not reach the bottom");
            if (scene == L"scroll") scroll *= t;
        }
        if (scene == L"drag")
        {
            const Layout zoom(width, height, view.navigation);
            const auto index = hit(zoom, MenuFirstFov);
            const RowParts parts(zoom.Find(MenuFirstFov)->rect, MenuFirstFov);
            const float x = parts.track.X + parts.track.Width * t;
            const float y = parts.track.Y + parts.track.Height / 2;
            Require(parts.OnSlider(x, y) && zoom.Hit(x, y) == index, "Slider hit test failed");
            view.progress[MenuFirstFov] = t;
            view.values[MenuFirstFov] = t == 0 ? L"0.5" : std::to_wstring(std::lround(.5f + 139.5f * t));
        }

        auto menu = std::make_shared<MenuPixels>();
        menu->width = width;
        menu->height = height;
        menu->blur = float(blur);
        menu->bgra = size.Empty();
#ifdef VISUAL_NOTICES
        menuOpacity.store(1);
        if (scene == L"started" || scene == L"closing" || scene == L"notice-menu")
        {
            auto notice = std::make_shared<NoticePixels>();
            const auto kind = scene == L"closing" ? Notice::Closing : Notice::Started;
            {
                Gdiplus::Bitmap banner(notice->width, notice->height, notice->width * 4,
                    PixelFormat32bppPARGB, notice->bgra);
                Require(painter.DrawNotice(banner, kind), "Cannot paint notification");
            }
            notice->animation.kind = kind;
            // Keep the frame within the fully visible hold. The compositor
            // reads the wall clock, so do not claim deterministic slide timing.
            notice->animation.start = double(GetTickCount64()) - 300;
            auto standalone = surface.Render({}, notice);
            if (scene != L"notice-menu") return standalone;
            menu->blur = 0;
            auto together = surface.Render(menu, notice);
            Require(Differences(together, standalone, 2) == 0, "Zero-blur menu changed the notification");
            return together;
        }
        if (scene == L"open" || scene == L"close")
        {
            const bool opening = scene == L"open";
            Motion visibility{opening ? 0.f : 1.f, opening ? 1.f : 0.f, 0, opening ? 150. : 140.};
            menuOpacity.store(visibility.At(visibility.duration * t, true));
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
                const Motion slide{1, 0, 0, 150};
                const float offset = slide.At((scene == L"return" ? 1 - t : t) * 150);
                const Layout outgoing(width, height, home.navigation, 0, offset - 1);
                const Layout incoming(width, height, view.navigation, 0, offset);
                Require(painter.Draw(bitmap, incoming, view, &outgoing, &home), "Page slide failed");
            }
            else
#endif
                Require(painter.Draw(bitmap, Layout(width, height, view.navigation, scroll), view), "Menu paint failed");
        }
        return surface.Render(menu);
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
            blur >= 0 && blur <= kMaxBlur && frames >= 1 && frames <= 300 && tolerance >= 0 && tolerance <= 255,
            "Invalid visual test parameters");
        Session session;
        Require(session.painter.Start(argv[10], argv[11], argv[12]),
            "Cannot load the avatar or game font. Check Minecraftia or the installed Mojangles.ttf.");
        const auto scenePixels = size.Background(background);
        WarpSurface surface(size.width, size.height, scenePixels);
        std::vector<std::wstring> scenes{L"home", L"general", L"zoom", L"zoom-bottom", L"fps",
            L"nametag", L"hover", L"press", L"scroll", L"drag"};
#ifdef VISUAL_NOTICES
        for (auto scene : {L"open", L"close", L"slide", L"return", L"switch", L"started", L"closing", L"notice-menu"})
            scenes.emplace_back(scene);
#endif
        Require(request == L"all" || std::find(scenes.begin(), scenes.end(), request) != scenes.end(),
            "Scene unavailable in this renderer version");
        bool passed = true;
        for (const auto& scene : scenes)
        {
            if (request != L"all" && request != scene) continue;
            const bool motion = scene == L"hover" || scene == L"press" || scene == L"scroll" || scene == L"drag" ||
                scene == L"slide" || scene == L"return" || scene == L"open" || scene == L"close" || scene == L"switch";
            const int count = motion ? frames : 1;
            for (int i = 0; i < count; ++i)
            {
                const float t = count > 1 ? float(i) / (count - 1) : scene == L"press" ? .2f : .5f;
                auto pixels = DrawFrame(size, session.painter, surface, scene, t, blur);
                const auto name = scene + (count > 1 ? L"-" + std::to_wstring(1000 + i).substr(1) : L"");
                const auto file = name + L".png";
                size.Save(output / file, pixels);
                std::wprintf(L"%ls", file.c_str());
                const auto changed = Differences(pixels, scenePixels, 2);
                // Near the end of the fade, 8-bit output can legitimately round
                // every channel back to the background before the final sample.
#ifdef VISUAL_NOTICES
                const float opacity = menuOpacity.load();
                if (opacity == 0) Require(changed == 0, "Closed menu changed the background");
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
        return passed ? 0 : 1;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "Visual test failed: %s\n", error.what());
        return 2;
    }
}
