#include <windows.h>
#include <stdexcept>
#include <cstdio>
#include <utility>
#include "../GameMod/ClientMenuPainter.h"
#include "../GameMod/FpsCounter.h"

using namespace clientmenu;

void Check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

void TestMotion()
{
    Motion opening;
    opening.Animate(1, 100, 150, true);
    Check(MenuScale(opening.At(100, true)) == .9f && opening.At(175, true) == .875f &&
        opening.At(250, true) == 1, "menu fades from 90 percent scale and eases out");
    opening.Animate(0, 175, 140, true);
    Check(opening.At(175, true) == .875f && opening.At(320, true) == 0,
        "interrupted opening closes from its current opacity");
    Motion slide{1, 0, 100, 150};
    Check(slide.At(125) > .9f && slide.At(175) == .5f && slide.At(225) < .1f && slide.At(250) == 0,
        "Settings slide eases in and out over 150 ms");
    for (auto control : {MenuInEnabled, MenuOutEnabled, MenuSmoothing, MenuNametagHud})
    {
        View view;
        SwitchMotion switches;
        view.navigation.Show(control == MenuNametagHud ? Page::Nametag : Page::Zoom);
        Check(!switches.Sample(view, 100), "switches start at the stored state");
        view.enabled[control] = true;
        Check(switches.Sample(view, 150) && switches.Sample(view, 210) && view.switchPosition[control] == .5f,
            "all switches share the same eased travel");
        view.enabled[control] = false;
        Check(switches.Sample(view, 210) && view.switchPosition[control] == .5f &&
            !switches.Sample(view, 270) && view.switchPosition[control] == 0.f,
            "reversed switches stay continuous and finish on the correct side");
        View home;
        view.enabled[control] = true;
        Check(switches.Sample(view, 300) && switches.Sample(home, 360, &view) &&
            view.switchPosition[control] == .5f, "a moving switch remains animated on the outgoing page");
        switches.Resume(360, 460);
        Check(switches.Sample(home, 460, &view) && view.switchPosition[control] == .5f,
            "an outgoing switch resumes from its displayed position after a frozen close");
        Check(!switches.Sample(home, 470) && !switches.Sample(view, 480) && view.switchPosition[control] == 1.f,
            "a fully hidden page discards stale switch motion");
    }

    Notification banner;
    banner.Update(false, false, 1);
    Check(banner.kind == Notice::None && !banner.announced, "preparing and failed startup never celebrate success");
    banner.Update(true, false, 100);
    Check(banner.kind == Notice::Started && banner.Progress(100) == 0 && banner.Progress(210) == .875f &&
        banner.Progress(320) == 1 && banner.Progress(5320) == 1 && banner.Progress(5430) == .875f &&
        banner.Progress(5540) == 0, "arrival and departure surround a five-second hold");
    banner.Update(true, false, 8000);
    Check(banner.Progress(8000) == 0 && banner.start == 100, "normal gameplay cannot replay the notice");
    banner = {};
    banner.Update(true, false, 0);
    banner.announced = true;
    banner.Update(true, true, 600);
    banner.Update(true, true, 800);
    Check(banner.kind == Notice::Closing && banner.start == 820 && banner.Progress(600) == 1 &&
        banner.Progress(710) == .875f && banner.Progress(820) == 0 && banner.Progress(930) == .875f &&
        banner.Progress(1040) == 1 && banner.Progress(1640) == 1 && banner.Progress(1860) == 0,
        "F10 eases the existing notice out and Closing in with a bounded 600 ms hold");
    banner = {};
    banner.Update(true, false, 0);
    banner.announced = true;
    const auto visible = banner.Progress(50);
    banner.Update(true, true, 50);
    Check(std::abs(banner.Progress(50) - visible) < .001f && banner.start < 270,
        "interrupting a partial slide starts the outgoing motion at its visible position");
    banner = {};
    banner.Update(true, false, 2000);
    Check(banner.kind == Notice::Started && banner.Progress(2300) == 1, "a new session announces separately");
}

void TestLayout()
{
    Navigation nav;
    Layout layout(2566, 1440, nav);
    Check(layout.panel.Width > 1790 && layout.panel.Width < 1810 && std::abs(layout.items[0].rect.Width - 277.f) < 1.f,
        "reference proportions");
    for (const auto& dimensions : {std::pair<int, int>{320, 200}, {480, 320}, {2566, 1440}})
    {
        Layout home(dimensions.first, dimensions.second, nav);
        const auto& tile = home.items[1].rect;
        Check(home.items.size() == 7 && tile.Width / tile.Height > 1.8f && tile.Width / tile.Height < 2.1f &&
            std::abs(home.items[2].rect.X - tile.GetRight() - (home.items[4].rect.Y - tile.GetBottom())) < .01f,
            "Home retains module sizes and equal gaps");
        const auto gear = home.Find(Settings)->rect;
        Check(gear.GetBottom() < home.viewport.Y && gear.X > home.items.front().rect.GetRight() &&
            home.Hit(gear.X + gear.Width / 2, gear.Y + gear.Height / 2) == Settings &&
            home.Hit(home.items[3].rect.X + 2, home.items[4].rect.Y + 2) == -1,
            "the header gear replaces the sixth tile without overlapping the portrait");
        const auto& avatar = home.items.front().rect;
        Check(std::abs(avatar.Y - home.panel.Y - (home.viewport.Y - avatar.GetBottom())) < .01f &&
            std::abs(avatar.X * 2 + avatar.Width - dimensions.first) < .01f,
            "portrait is centered in the space above Home tiles");
        for (const auto& item : home.items)
            if (item.control != Avatar)
                Check(item.rect.Height > 0 && item.rect.GetBottom() <= home.footer.Y + .01f,
                    "Home tiles leave room for feedback");
        Check(std::abs(home.items[1].rect.X - home.panel.X -
            (home.panel.GetBottom() - home.Find(MenuBright)->rect.GetBottom())) < .01f,
            "Home grid has equal left and bottom margins");
    }
    for (const auto page : {Page::Home, Page::General, Page::Zoom, Page::Nametag, Page::Fps})
    {
        nav.Show(page);
        Layout compact(480, 320, nav);
        for (const auto& dimensions : {std::pair<int, int>{480, 320}, {1928, 1104}, {3840, 2400}})
        {
            const Layout start(dimensions.first, dimensions.second, nav);
            const Layout end(dimensions.first, dimensions.second, nav, static_cast<float>(start.maxScroll));
            const auto& lastBox = end.items.back().rect;
            const float left = end.items[1].rect.X - end.panel.X;
            Check(end.items.back().control == Controls(page).back() &&
                std::abs(left - (end.panel.GetRight() - lastBox.GetRight())) < .01f &&
                std::abs(left - (end.panel.GetBottom() - end.viewport.GetBottom())) < .01f &&
                std::abs(start.items[1].rect.Y - start.viewport.Y) < .01f,
                "equal viewport margins and short lists start below the header");
            if (page != Page::Home)
            {
                const auto& avatar = start.items.front().rect;
                Check(std::abs(avatar.Y - start.panel.Y - left) < .01f &&
                    std::abs(avatar.X - start.panel.X - left) < .01f &&
                    avatar.GetRight() < start.title.X && avatar.Width < start.panel.Height * .2f &&
                    std::abs(start.title.X * 2 + start.title.Width - dimensions.first) < .01f,
                    "small top-left portrait and centered title");
            }
        }
        for (const auto& item : compact.items)
        {
            const auto rect = item.rect;
            const bool header = item.control == Avatar || item.control == Settings;
            Check(rect.Width > 0 && rect.Height > 0 && (header ? compact.panel.Contains(rect) : compact.viewport.IntersectsWith(rect)), "small window bounds");
            const float y = (std::max)(rect.Y, compact.viewport.Y) +
                ((std::min)(rect.GetBottom(), compact.viewport.GetBottom()) - (std::max)(rect.Y, compact.viewport.Y)) / 2;
            const int index = compact.Hit(rect.X + rect.Width / 2, header ? rect.Y + rect.Height / 2 : y);
            if (item.control == CloseKeys)
                Check(index == -1, "fixed shortcuts are read-only");
            else
                Check(index >= 0 && Controls(page)[index] == item.control, "hit test matches displayed control");
        }
    }
    nav.Show(Page::General);
    nav.Move(0, 1);
    Check(nav.Selected() == OpenKey, "keyboard navigation reaches the editable opening shortcut");
    nav.Move(0, 1);
    Check(nav.Selected() == BlurStrength, "keyboard navigation skips the fixed closing label");
    const Layout general(640, 360, nav);
    const auto row = general.items.back().rect;
    const RowParts parts(row, BlurStrength);
    Check(parts.OnSlider(parts.track.X, parts.track.Y) && !parts.OnSlider(parts.value.X, parts.value.Y) &&
        parts.label.GetRight() < parts.track.X && parts.track.GetRight() < parts.value.X,
        "track, label and value use separate bounds");
    HomeMotion motion;
    Check(motion.Advance(MenuZoom, 100) && motion.scale[MenuZoom] > 0 && !motion.scale[MenuFps],
        "hover expands only the pointed tile");
    const auto& tile = layout.items[1].rect;
    Check(layout.Hit(tile.X - 1, tile.Y + tile.Height / 2, &motion) == 1 &&
        layout.Hit(tile.X - 1, tile.Y + tile.Height / 2) == -1, "expanded Home edges remain clickable");
    motion.Press(MenuZoom, 100);
    Check(motion.Advance(MenuZoom, 125) && motion.scale[MenuZoom] < 0 && motion.scale[MenuZoom] >= -.03f &&
        motion.releaseAt > 155 && motion.releaseAt < 158, "shallow press releases about 1.5 times faster");
    for (int i = 0; i < 15; ++i) motion.Advance(MenuZoom, 200 + i * 25);
    Check(motion.scale[MenuZoom] > 0, "release returns to the hover size");
    for (int i = 0; i < 15; ++i) motion.Advance(-1, 600 + i * 25);
    Check(!motion.scale[MenuZoom] && !motion.Advance(-1, 1000), "idle Home stops requesting frames");
    nav.Show(Page::Zoom);
    Layout first(320, 200, nav);
    Layout last(320, 200, nav, static_cast<float>(first.maxScroll));
    Check(first.items.size() < Controls(Page::Zoom).size() && last.scroll > 0 && last.items.back().control == MenuSmoothingStrength,
        "scroll reveals the last setting when rows overflow");
    const Layout middle(320, 200, nav, first.maxScroll / 2.f);
    Check(std::abs(first.scrollThumb.Y - first.viewport.Y) < .01f &&
        std::abs(last.scrollThumb.GetBottom() - last.viewport.GetBottom()) < .01f &&
        first.scrollThumb.Y < middle.scrollThumb.Y && middle.scrollThumb.Y < last.scrollThumb.Y &&
        first.scrollThumb.Height < first.viewport.Height &&
        first.items[1].rect.GetRight() < first.scrollThumb.X && general.scrollThumb.IsEmptyArea() &&
        std::abs((first.items[1].rect.X - first.panel.X) -
            (first.panel.GetRight() - first.items[1].rect.GetRight())) < .01f,
        "scroll thumb travels along a reserved gutter and is absent on short pages");
    nav.index = 8;
    Layout focused(320, 200, nav, static_cast<float>(first.ScrollToIndex(nav.index)));
    Check(std::any_of(focused.items.begin(), focused.items.end(), [&](const Item& item) {
        return item.control == nav.Selected() && item.rect.Y >= focused.viewport.Y - .001f &&
            item.rect.GetBottom() <= focused.viewport.GetBottom() + .001f;
    }), "keyboard focus scrolls into view");
    nav.Show(Page::Home);
    Check(nav.OpenSettings() && nav.page == Page::Zoom, "open Zoom settings");
    nav.Move(0, -1);
    Check(nav.Selected() == Avatar, "keyboard path to Home");
    nav.Show(Page::Home);
    nav.Move(0, 1);
    Check(nav.Selected() == MenuFps && nav.OpenSettings() && nav.page == Page::Fps, "Home grid navigation");
}

void CheckFalloff(Gdiplus::Bitmap& bitmap, const Gdiplus::RectF& panel)
{
    const int center = static_cast<int>(panel.X + panel.Width / 2);
    const int top = static_cast<int>(std::floor(panel.Y)) - 1;
    const int bottom = static_cast<int>(std::ceil(panel.GetBottom()));
    auto alpha = [&](int y)
    {
        Gdiplus::Color pixel;
        Check(bitmap.GetPixel(center, y, &pixel) == Gdiplus::Ok, "read effect pixel");
        Check(!pixel.GetR() && !pixel.GetG() && !pixel.GetB(), "the exterior effects are black");
        return int(pixel.GetA());
    };
    Check(alpha(bottom) > alpha(top) + 35, "the drop shadow darkens the lower edge");
    Check(alpha(bottom + 2) > 160, "the solid shadow extends below the panel");
    const float radius = panel.Height * .052f;
    for (const float side : {panel.X + radius, panel.GetRight() - radius})
    {
        Gdiplus::Color edge;
        const float sign = side < center ? -1.f : 1.f;
        const float y = panel.GetBottom() - radius + .9f * radius;
        Check(bitmap.GetPixel(int(side + sign * .72f * radius), int(y), &edge) == Gdiplus::Ok &&
            edge.GetA() > 160 && !edge.GetR(), "the full shadow silhouette reaches both rounded corners");
    }
    for (const int step : {-1, 1})
    {
        int y = step < 0 ? top : bottom;
        int previous = alpha(y);
        int levels = 1;
        while (previous > 0)
        {
            y += step;
            int current = alpha(y);
            Check(current <= previous && (step > 0 || previous - current <= 24), "the glow fades smoothly outwards");
            if (current != previous) ++levels;
            previous = current;
        }
        if (step < 0) Check(levels >= 8, "the glow resolves more than a handful of bands");
    }
}

void CheckTitles(const Layout& layout, int width, const std::vector<BYTE>& pixels)
{
    for (const auto& item : layout.items)
    {
        if (item.control == Avatar || item.control == Settings) continue;
        const auto bounds = item.rect;
        int left = width, top = int(bounds.GetBottom()), right = 0, bottom = 0, lines = 0;
        bool inLine = false;
        for (int y = int(bounds.Y); y < bounds.GetBottom(); ++y)
        {
            bool visible = false;
            for (int x = int(bounds.X); x < bounds.GetRight(); ++x)
            {
                if (pixels[(y * width + x) * 4 + 3] < 235) continue;
                visible = true;
                left = (std::min)(left, x);
                right = (std::max)(right, x);
                top = (std::min)(top, y);
                bottom = (std::max)(bottom, y);
            }
            if (visible && !inLine) ++lines;
            inLine = visible;
        }
        Check(lines == (item.control == MenuBright || item.control == MenuDay ? 2 : 1), "two-line module titles");
        Check(left > bounds.X && right < bounds.GetRight() && top > bounds.Y && bottom < bounds.GetBottom(),
            "Home title fits inside its tile");
        Check(std::abs(left + right + 1 - bounds.X - bounds.GetRight()) < 3 &&
            std::abs(top + bottom + 1 - bounds.Y - bounds.GetBottom()) < 3,
            "Home title is centered by its ink");
        Check(bottom - top + 1 >= 1.25f * layout.fontSize, "all five Minecraft Ten headings use the reference scale");
    }
}

void TestFpsInk(const wchar_t* fontPath)
{
    Check(AddFontResourceExW(fontPath, FR_PRIVATE, nullptr) > 0, "load private FPS font");
    const HDC dc = CreateCompatibleDC(nullptr);
    Check(dc != nullptr, "create FPS test surface");
    for (const int height : {12, 31, 32, 48})
    {
        const HFONT font = toolkitfont::Create(dc, height);
        Check(font != nullptr, "select toolkit FPS font");
        const auto oldFont = SelectObject(dc, font);
        for (const auto text : {L"FPS: --", L"FPS: 60", L"FPS: 120", L"FPS: 240", L"FPS: 9", L"FPS: 1000"})
        {
            SIZE extent{};
            Check(GetTextExtentPoint32W(dc, text, lstrlenW(text), &extent), "measure FPS glyphs");
            const LONG width = extent.cx + 16, rows = extent.cy + 12;
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = width;
            info.bmiHeader.biHeight = -rows;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            const HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
            Check(bitmap != nullptr, "allocate FPS mask");
            const auto oldBitmap = SelectObject(dc, bitmap);
            PatBlt(dc, 0, 0, width, rows, BLACKNESS);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255,255,255));
            Check(TextOutW(dc, 8, 6, text, lstrlenW(text)) && GdiFlush(), "rasterize FPS glyphs");
            SIZE panel{};
            auto pixels = static_cast<uint32_t*>(bits);
            Check(fpscounter::CenterText(pixels, width, rows, panel) &&
                panel.cx <= width && panel.cx >= width - 1 && panel.cy <= rows && panel.cy >= rows - 1,
                "retain FPS dimensions except a single spare pixel");
            RECT ink{width, rows, 0, 0};
            for (LONG y = 0; y < panel.cy; ++y)
                for (LONG x = 0; x < panel.cx; ++x)
                    if (pixels[y * width + x] & 255)
                    {
                        ink.left = (std::min)(ink.left, x);
                        ink.right = (std::max)(ink.right, x + 1);
                        ink.top = (std::min)(ink.top, y);
                        ink.bottom = (std::max)(ink.bottom, y + 1);
                    }
            Check(!IsRectEmpty(&ink) && ink.left == panel.cx - ink.right && ink.top == panel.cy - ink.bottom,
                "visible FPS ink has equal margins on both axes at each digit count");
            SelectObject(dc, oldBitmap);
            DeleteObject(bitmap);
        }
        SelectObject(dc, oldFont);
        DeleteObject(font);
    }
    DeleteDC(dc);
    RemoveFontResourceExW(fontPath, FR_PRIVATE, nullptr);
}

void TestSurface(const wchar_t* avatarPath, const wchar_t* fontPath, const wchar_t* titlePath)
{
    Painter painter;
    Check(painter.Start(avatarPath, fontPath, titlePath), "load avatar and game font");
    {
        View home, settings;
        settings.navigation.Show(Page::Zoom);
        Layout left(1280, 720, home.navigation, 0, -.5f), right(1280, 720, settings.navigation, 0, .5f);
        Gdiplus::Bitmap transition(1280, 720, PixelFormat32bppPARGB);
        Check(painter.Draw(transition, right, settings, &left, &home), "draw both pages during a slide");
        const auto& panel = right.panel;
        const auto& tile = left.Find(MenuDay)->rect;
        const auto& row = right.Find(ActivationKey)->rect;
        Gdiplus::Color oldPage, newPage, outside;
        transition.GetPixel(int(tile.X + 8), int(tile.Y + tile.Height / 2), &oldPage);
        transition.GetPixel(int(row.X + 5), int(row.Y + row.Height / 2), &newPage);
        transition.GetPixel(int(panel.GetRight() + 40), int(row.Y + row.Height / 2), &outside);
        Check(oldPage.GetA() >= 190 && newPage.GetA() >= 190 && !outside.GetA() &&
            right.Hit(row.X + 5, row.Y + 5) == 1 && right.Hit(panel.GetRight() + 40, row.Y + 5) == -1,
            "both page contents move inside the fixed panel and hidden portions cannot receive input");
    }
    for (const auto kind : {Notice::Started, Notice::Closing})
    {
        Gdiplus::Bitmap banner(864, 264, PixelFormat32bppPARGB);
        Check(painter.DrawNotice(banner, kind), "rasterize a status notification");
        int left = 864, right = 0, top = 264, bottom = 0, cyan = 0, white = 0;
        for (int y = 0; y < 264; ++y)
            for (int x = 0; x < 864; ++x)
            {
                Gdiplus::Color pixel;
                banner.GetPixel(x, y, &pixel);
                if (pixel.GetA() < 250) continue;
                if (pixel.GetValue() == 0xff00ccff) ++cyan;
                if (pixel.GetValue() == 0xffffffff) ++white;
                left = (std::min)(left, x);
                right = (std::max)(right, x);
                top = (std::min)(top, y);
                bottom = (std::max)(bottom, y);
            }
        Check(white && (cyan > 0) == (kind == Notice::Started) && std::abs(left + right - 863) < 4 &&
            std::abs(top + bottom - 263) < 4, "centered notification ink uses cyan only for the startup brand");
    }
    for (const auto [width, height] : {std::pair{320, 200}, {480, 320}, {320, 720}, {1280, 320}})
    {
        View view;
        Gdiplus::Bitmap bitmap(width, height, PixelFormat32bppPARGB);
        Check(painter.Draw(bitmap, Layout(width, height, view.navigation), view), "draw compact menu");
        auto checkTransparent = [&](int x, int y)
        {
            Gdiplus::Color pixel;
            Check(bitmap.GetPixel(x, y, &pixel) == Gdiplus::Ok && pixel.GetA() == 0,
                "the glow and shadow fade to transparent before the window edge");
        };
        for (int x = 0; x < width; ++x)
        {
            checkTransparent(x, 0);
            checkTransparent(x, height - 1);
        }
        for (int y = 0; y < height; ++y)
        {
            checkTransparent(0, y);
            checkTransparent(width - 1, y);
        }
    }
    struct Surface { int width, height; float dpi; };
    for (const auto [width, height, dpi] : {Surface{640, 360, 96}, {933, 525, 120},
        {1280, 720, 96}, {1920, 1080, 144}, {2566, 1440, 192}})
    {
        std::vector<BYTE> pixels(static_cast<size_t>(width) * height * 4);
        Gdiplus::Bitmap bitmap(width, height, width * 4, PixelFormat32bppPARGB, pixels.data());
        Check(bitmap.SetResolution(dpi, dpi) == Gdiplus::Ok, "set surface DPI");
        View view;
        view.navigation.Show(Page::Zoom);
        const Layout zoom(width, height, view.navigation);
        for (Page page : {Page::Home, Page::Zoom, Page::Nametag, Page::Fps, Page::General})
        {
            view.navigation.Show(page);
            const Layout layout(width, height, view.navigation);
            if (page != Page::Home)
            {
                Check(layout.panel.Equals(zoom.panel) && layout.viewport.Equals(zoom.viewport) &&
                    layout.maxScroll % WHEEL_DELTA == 0, "all Settings use the same whole-row viewport");
                for (int step = 0; step <= layout.maxScroll; step += WHEEL_DELTA)
                {
                    const Layout atRow(width, height, view.navigation, static_cast<float>(step));
                    for (const auto& item : atRow.items)
                        if (item.control != Avatar)
                            Check(item.rect.Width == zoom.items[1].rect.Width && item.rect.Height == zoom.rowHeight &&
                                item.rect.Y >= layout.viewport.Y - .001f &&
                                item.rect.GetBottom() <= layout.viewport.GetBottom() + .001f,
                                "whole-row offsets display complete, equally sized rows");
                }
            }
            view.values[ActivationKey] = L"T";
            view.values[MenuFirstFov] = L"70";
            view.progress[MenuFirstFov] = .5f;
            Check(painter.Draw(bitmap, layout, view), "draw menu");
            if (page == Page::Zoom)
            {
                const RowParts parts(layout.Find(MenuFirstFov)->rect, MenuFirstFov);
                const auto& track = parts.track;
                const auto pixel = [&](float x, float y)
                {
                    Gdiplus::Color color;
                    Check(bitmap.GetPixel(int(x), int(y), &color) == Gdiplus::Ok, "read settings pixel");
                    return color.GetValue();
                };
                const auto at = [&](float fraction)
                {
                    return pixel(track.X + track.Width * fraction, track.Y + track.Height / 2);
                };
                Check(at(.2f) == 0xff00ccff && at(.8f) == 0xffa1a1a1 && at(.5f) == 0xffffffff,
                    "opaque cyan progress, white thumb and grey remaining track");
                const auto& thumb = layout.scrollThumb;
                Check(pixel(thumb.X + thumb.Width / 2, thumb.Y + thumb.Height / 2) == 0xffffffff &&
                    thumb.Width >= 4 && thumb.X > layout.viewport.GetRight(), "thick white scrollbar in its own gutter");
                if (width >= 1280)
                {
                    const float x = track.X + track.Width / 2, y = track.Y + track.Height / 2;
                    Check(pixel(x + parts.thumb * .41f, y + parts.thumb * .41f) != 0xffffffff &&
                        pixel(x, y + parts.thumb * .4f) == 0xffffffff, "white slider thumb has a circular edge");
                    for (const auto& item : layout.items)
                    {
                        if (item.control == Avatar) continue;
                        const auto label = RowParts(item.rect, item.control).label;
                        int firstWhite = width, firstCyan = width;
                        for (int j = int(label.Y); j < label.GetBottom(); ++j)
                            for (int i = int(label.X); i < label.GetRight(); ++i)
                            {
                                const auto color = pixel(float(i), float(j));
                                if (color == 0xffffffff) firstWhite = (std::min)(firstWhite, i);
                                if (color == 0xff00ccff) firstCyan = (std::min)(firstCyan, i);
                            }
                        Check(firstWhite < width && firstCyan < width &&
                            (firstWhite < firstCyan) == (item.control == MenuTransition || item.control == MenuZoomOutDuration),
                            "Zoom labels use the requested cyan and white word order");
                    }
                }
                const auto& value = parts.value;
                const auto box = pixel(value.X + value.Width * .12f, value.Y + value.Height / 2);
                Check((box >> 24) >= 203 && (box >> 24) <= 207, "20 percent value fill over the row");
            }
            if (page == Page::Nametag)
            {
                const auto toggle = RowParts(layout.items[1].rect, MenuNametagHud).toggle;
                const int y = int(toggle.Y + toggle.Height / 2);
                const int x = int(toggle.X + toggle.Height / 2);
                const int other = int(toggle.GetRight() - toggle.Height / 2);
                Gdiplus::Color left, right;
                bitmap.GetPixel(x, y, &left);
                bitmap.GetPixel(other, y, &right);
                Check(left.GetR() > right.GetR() && left.GetA() < 255, "OFF indicator on the left");
                SwitchMotion switches;
                View home;
                switches.Sample(view, 100);
                view.enabled[MenuNametagHud] = true;
                switches.Sample(view, 110);
                switches.Sample(home, 160, &view);
                switches.Sample(view, 170, &home);
                Check(painter.Draw(bitmap, layout, view), "draw moving Nametag switch");
                Gdiplus::Color middle;
                bitmap.GetPixel((x + other) / 2, y, &middle);
                bitmap.GetPixel(x, y, &left);
                Check(middle.GetR() > 175 && left.GetR() < middle.GetR() && left.GetB() > left.GetR() &&
                    left.GetA() < 255, "moving switch shows a centered indicator and intermediate tint together");
                switches.Sample(view, 230);
                Check(painter.Draw(bitmap, layout, view), "draw enabled Nametag switch");
                bitmap.GetPixel(x, y, &left);
                bitmap.GetPixel(other, y, &right);
                Check(left.GetValue() == 0xff00ccff && right.GetValue() == 0xffffffff,
                    "ON indicator on the right over cyan");
            }
            if (page == Page::Home && *titlePath) CheckTitles(layout, width, pixels);
            const auto baseline = pixels;
            if (page == Page::Zoom || page == Page::Fps)
            {
                const auto& area = layout.viewport;
                const auto step = layout.ScrollWheel(-WHEEL_DELTA / 2, area.X + 1, area.Y + 1, layout.scroll);
                const bool longList = layout.maxScroll > 0;
                Check(step == (std::min)(layout.maxScroll, 39), "only overflowing rows scroll");
                const Layout scrolled(width, height, view.navigation, step);
                Check(painter.Draw(bitmap, scrolled, view), "draw scrolled settings");
                Check((pixels != baseline) == longList, "short list stays still and long list moves");
                for (int y = 0; y < height; ++y)
                {
                    if (y >= int(std::floor(area.Y)) && y <= int(std::ceil(area.GetBottom()))) continue;
                    const size_t start = size_t(y) * width * 4;
                    Check(std::equal(pixels.begin() + start, pixels.begin() + start + width * 4,
                        baseline.begin() + start), "scroll leaves the header, avatar, footer and panel stationary");
                }
                if (longList)
                {
                    Check(scrolled.Hit(area.X + 2, area.Y - 1) == -1, "hidden part of a row rejects clicks");
                    const Layout end(width, height, view.navigation, static_cast<float>(layout.maxScroll));
                    Check(end.items.back().control == MenuSmoothingStrength &&
                        std::abs(end.items.back().rect.GetBottom() - area.GetBottom()) < .01f,
                        "last setting is fully visible at the scroll limit");
                }
            }
            view.navigation.Move(1, 0);
            if (page == Page::General)
                Check(view.navigation.Selected() == OpenKey && layout.items.back().control == BlurStrength,
                    "the selection comparison exercises the visible menu shortcut");
            Check(painter.Draw(bitmap, layout, view) && pixels == baseline,
                "changing selection adds no outlines or other marks");
            const auto panel = layout.panel;
            if (page == Page::Home) CheckFalloff(bitmap, panel);
            const auto row = layout.items[1].rect;
            Gdiplus::Color outside, fill, control;
            Check(bitmap.GetPixel(0, 0, &outside) == Gdiplus::Ok && outside.GetA() == 0,
                "menu bitmap is transparent outside the panel and shadows");
            Check(bitmap.GetPixel(static_cast<int>(panel.X + panel.Width / 4),
                static_cast<int>(panel.Y + panel.Height / 5), &fill) == Gdiplus::Ok &&
                fill.GetA() == 32 && fill.GetR() == 255 && fill.GetG() == 255 && fill.GetB() == 255,
                "the panel is white at 12.5 percent opacity");
            Check(bitmap.GetPixel(static_cast<int>(row.X + 2), static_cast<int>(row.Y + row.Height / 2),
                &control) == Gdiplus::Ok && std::abs(int(control.GetA()) - 193) <= 1 &&
                control.GetR() <= 13 && control.GetG() <= 13 && control.GetB() <= 13,
                "the black control at 72 percent opacity is composited over the panel");
            const auto portrait = layout.items.front().rect;
            int blended = 0;
            for (int x = int(portrait.X); x < portrait.GetRight(); ++x)
                for (int y = int(portrait.Y); y < portrait.GetBottom(); ++y)
                {
                    Gdiplus::Color pixel;
                    bitmap.GetPixel(x, y, &pixel);
                    if (pixel.GetA() > 32 && pixel.GetA() < 255) ++blended;
                }
            Check(blended > portrait.Width, "the circular portrait has antialiased edge coverage");
            if (page == Page::Home)
            {
                Gdiplus::Bitmap withFeedback(width, height, PixelFormat32bppPARGB);
                view.feedback = L"Could not save bedrock-toolkit.ini";
                Check(painter.Draw(withFeedback, layout, view), "draw feedback");
                bool changed = false;
                for (int y = static_cast<int>(layout.footer.Y); y < layout.footer.GetBottom() && !changed; ++y)
                    for (int x = static_cast<int>(layout.footer.X); x < layout.footer.GetRight(); ++x)
                    {
                        Gdiplus::Color before, after;
                        Check(bitmap.GetPixel(x, y, &before) == Gdiplus::Ok &&
                            withFeedback.GetPixel(x, y, &after) == Gdiplus::Ok, "read footer pixels");
                        if (before.GetValue() != after.GetValue()) { changed = true; break; }
                    }
                Check(changed, "Home feedback is rendered in the footer");
                view.feedback.clear();
            }
        }
    }
    painter.Stop();
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        TestMotion();
        TestLayout();
        if (argc >= 3)
        {
            TestFpsInk(argv[2]);
            TestSurface(argv[1], argv[2], argc == 4 ? argv[3] : L"");
        }
        std::puts(argc >= 3 ? "Client Menu layout and bitmap rendering tests passed." :
            "Client Menu layout tests passed. Bitmap rendering skipped (game font unavailable).");
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "Client Menu test failed: %s\n", error.what());
        return 1;
    }
}
