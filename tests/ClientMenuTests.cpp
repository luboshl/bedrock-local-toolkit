#include <windows.h>
#include <stdexcept>
#include <cstdio>
#include <utility>
#include "../GameMod/ClientMenuPainter.h"

using namespace clientmenu;

void Check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

void TestLayout()
{
    Navigation nav;
    Layout layout(2566, 1440, nav);
    Check(layout.panel.Width > 1560 && layout.panel.Width < 1570 && std::abs(layout.items[0].rect.Width - 216.f) < .01f,
        "reference proportions");
    for (const auto& dimensions : {std::pair<int, int>{320, 200}, {480, 320}, {2566, 1440}})
    {
        Layout home(dimensions.first, dimensions.second, nav);
        const auto avatar = home.items.front().rect;
        Check(std::abs((avatar.Y - home.panel.Y) - (home.items[1].rect.Y - avatar.GetBottom())) < .01f &&
            std::abs(avatar.X + avatar.Width / 2 - dimensions.first / 2.f) < .01f,
            "Home portrait is centered between the panel top and the tiles");
        for (const auto& item : home.items)
            if (item.control != Avatar)
                Check(item.rect.Height > 0 && item.rect.GetBottom() <= home.footer.Y + .01f,
                    "Home tiles leave room for feedback");
        Check(std::abs(home.items[2].rect.X - home.items[1].rect.GetRight() -
            (home.items[4].rect.Y - home.items[1].rect.GetBottom())) < .01f &&
            std::abs(home.panel.GetRight() - home.items[3].rect.GetRight() -
                (home.items[1].rect.X - home.panel.X)) < .01f, "Home grid gaps and side insets match");
        Check(std::abs(home.items[1].rect.X - home.panel.X -
            (home.panel.GetBottom() - home.items.back().rect.GetBottom())) < .01f,
            "Home grid has equal left and bottom margins");
    }
    for (const auto page : {Page::Home, Page::General, Page::Zoom, Page::Nametag, Page::Fps})
    {
        nav.Show(page);
        Layout compact(480, 320, nav);
        Navigation reference;
        reference.Show(Page::Zoom);
        const Layout zoom(480, 320, reference);
        const float inset = compact.viewport.X - compact.panel.X;
        Check(std::abs(inset - (compact.panel.GetRight() - compact.viewport.GetRight())) < .01f &&
            std::abs(inset - (compact.panel.GetBottom() - compact.viewport.GetBottom())) < .01f,
            "left, right and bottom margins match across pages");
        Check(compact.panel.Equals(zoom.panel) && compact.footer.Equals(zoom.footer),
            "short pages keep the full centered Zoom panel and footer");
        const Layout end(480, 320, nav, static_cast<float>(compact.maxScroll));
        if (page != Page::Home)
            for (const auto& item : compact.items)
                if (item.control != Avatar)
                    Check(item.rect.Width == zoom.items[1].rect.Width && item.rect.Height == zoom.rowHeight,
                        "every setting uses the full Zoom row width and height");
        Check(std::abs(end.items[1].rect.X - end.panel.X -
            (end.panel.GetBottom() - end.viewport.GetBottom())) < .01f,
            "The settings viewport has the same bottom margin as the left edge");
        for (const auto& item : compact.items)
        {
            const auto rect = item.rect;
            Check(rect.Width > 0 && rect.Height > 0 && (item.control == Avatar ? compact.panel.Contains(rect) : compact.viewport.IntersectsWith(rect)), "small window bounds");
            const float y = (std::max)(rect.Y, compact.viewport.Y) +
                ((std::min)(rect.GetBottom(), compact.viewport.GetBottom()) - (std::max)(rect.Y, compact.viewport.Y)) / 2;
            const int index = compact.Hit(rect.X + rect.Width / 2, item.control == Avatar ? rect.Y + rect.Height / 2 : y);
            if (item.control == CloseKeys)
                Check(index == -1, "the close hint is read-only");
            else
                Check(index >= 0 && Controls(page)[index] == item.control, "hit test matches displayed control");
        }
    }
    nav.Show(Page::Zoom);
    for (auto [width, height] : {std::pair{320, 200}, {500, 260}, {933, 525}, {1920, 1080}, {3840, 2160}})
    {
        const Layout start(width, height, nav);
        Check(start.maxScroll % WHEEL_DELTA == 0, "list ends on a whole notch");
        for (int position = 0; position <= start.maxScroll; position += WHEEL_DELTA)
        {
            const Layout page(width, height, nav, static_cast<float>(position));
            Check(page.items.size() == size_t(page.visibleRows + 1) &&
                std::abs(page.items[1].rect.Y - page.viewport.Y) < .01f &&
                std::abs(page.items.back().rect.GetBottom() - page.viewport.GetBottom()) < .01f,
                "every whole wheel stop shows complete settings from top to bottom");
        }
    }
    nav.Show(Page::General);
    nav.Move(0, 1);
    Check(nav.Selected() == OpenKey, "keyboard navigation reaches the menu shortcut");
    nav.Move(0, 1);
    Check(nav.Selected() == BlurStrength, "keyboard navigation skips the close hint");
    const Layout general(640, 360, nav);
    const auto row = general.items.back().rect;
    const auto track = Layout::BlurTrack(row);
    Check(Layout::BlurAt(row, row.X) == 0 && Layout::BlurAt(row, row.GetRight()) == kMaxBlur &&
        Layout::BlurAt(row, track.X + track.Width / 2) == kMaxBlur / 2, "slider range and midpoint");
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
        return item.control == nav.Selected() && focused.viewport.Contains(item.rect);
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
    Check(alpha(bottom) >= 165 && alpha(bottom) > alpha(top) + 80, "solid black shadow below the panel");
    int levels = 1;
    for (int y = top; alpha(y); --y)
    {
        const int change = alpha(y) - alpha(y - 1);
        Check(change >= 0 && change <= 24, "outer glow fades smoothly");
        if (change) ++levels;
    }
    Check(levels >= 8, "the glow retains smooth gradation");
    int largestDrop = 0;
    for (int y = bottom; alpha(y); ++y)
    {
        const int change = alpha(y) - alpha(y + 1);
        Check(change >= 0, "the shadow has one silhouette");
        largestDrop = (std::max)(largestDrop, change);
    }
    Check(largestDrop >= 70, "the shadow ends at a sharp antialiased edge");
}

void CheckHomeTitles(const Layout& layout, int width, const std::vector<BYTE>& pixels)
{
    for (const auto& item : layout.items)
    {
        if (item.control == Avatar) continue;
        const auto& rect = item.rect;
        int left = width, right = 0, top = int(rect.GetBottom()), bottom = 0;
        for (int y = int(rect.Y); y < rect.GetBottom(); ++y)
            for (int x = int(rect.X); x < rect.GetRight(); ++x)
            {
                if (pixels[(size_t(y) * width + x) * 4 + 3] < 230) continue;
                left = (std::min)(left, x);
                right = (std::max)(right, x);
                top = (std::min)(top, y);
                bottom = (std::max)(bottom, y);
            }
        Check(right > left && bottom > top && left > rect.X && top > rect.Y &&
            right < rect.GetRight() - 1 && bottom < rect.GetBottom() - 1,
            "each Home title fits within the tile");
        Check(std::abs(left + right + 1 - rect.X * 2 - rect.Width) < 3 &&
            std::abs(top + bottom + 1 - rect.Y * 2 - rect.Height) < 3,
            "Home title ink stays centered on both axes");
        if (item.control == MenuZoom || item.control == MenuFps)
            Check(bottom - top + 1 > layout.fontSize * 1.8f, "short titles use the larger display size");
    }
}

void TestSurface(const wchar_t* avatarPath, const wchar_t* fontPath, const wchar_t* titlePath)
{
    Painter painter;
    Check(painter.Start(avatarPath, fontPath, titlePath), "load avatar and game font");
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
        for (Page page : {Page::Home, Page::Zoom, Page::Nametag, Page::Fps, Page::General})
        {
            view.navigation.Show(page);
            view.values[OpenKey] = L"BACKSPACE";
            view.values[CloseKeys] = L"Esc / BACKSPACE";
            view.values[MenuSensitivity45] = L"25";
            const Layout layout(width, height, view.navigation);
            Check(painter.Draw(bitmap, layout, view), "draw menu");
            if (page == Page::Home)
            {
                CheckHomeTitles(layout, width, pixels);
                View unavailable = view;
                for (auto control : {MenuZoom, MenuNametag, MenuDay, MenuFps, MenuBright})
                    unavailable.values[control] = L"(unavailable)";
                Check(painter.Draw(bitmap, layout, unavailable), "draw Home status labels");
                CheckHomeTitles(layout, width, pixels);
                Check(painter.Draw(bitmap, layout, view), "restore Home without status labels");
            }
            const auto baseline = pixels;
            if (page == Page::Zoom || page == Page::Fps)
            {
                const auto& area = layout.viewport;
                const auto step = layout.ScrollWheel(-WHEEL_DELTA / 2, area.X + 1, area.Y + 1, layout.scroll);
                const bool longList = layout.maxScroll > 0;
                Check(step == (std::min)(layout.maxScroll, WHEEL_DELTA / 2), "only overflowing rows scroll");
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
                Check(view.navigation.Selected() == OpenKey && layout.items[1].control == OpenKey,
                    "the selection comparison exercises the menu shortcut");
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
                &control) == Gdiplus::Ok && std::abs(int(control.GetA()) - 199) <= 1 &&
                control.GetR() <= 11 && control.GetG() <= 11 && control.GetB() <= 11,
                "the black control at 75 percent opacity is composited over the panel");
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
        TestLayout();
        if (argc >= 3) TestSurface(argv[1], argv[2], argc >= 4 ? argv[3] : L"");
        std::puts(argc >= 4 ? "Client Menu layout and bitmap rendering tests passed with Minecraft Ten." :
            argc == 3 ? "Client Menu layout and bitmap rendering tests passed." :
            "Client Menu layout tests passed. Bitmap rendering skipped (game font unavailable).");
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "Client Menu test failed: %s\n", error.what());
        return 1;
    }
}
