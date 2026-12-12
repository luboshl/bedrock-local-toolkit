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
        const auto& avatar = home.items.front().rect;
        Check(std::abs(avatar.Y - home.panel.Y - (home.viewport.Y - avatar.GetBottom())) < .01f &&
            std::abs(avatar.X * 2 + avatar.Width - dimensions.first) < .01f,
            "portrait is centered in the space above Home tiles");
        for (const auto& item : home.items)
            if (item.control != Avatar)
                Check(item.rect.Height > 0 && item.rect.GetBottom() <= home.footer.Y + .01f,
                    "Home tiles leave room for feedback");
        Check(std::abs(home.items[1].rect.X - home.panel.X -
            (home.panel.GetBottom() - home.items.back().rect.GetBottom())) < .01f,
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
                std::abs(left - (end.panel.GetBottom() - lastBox.GetBottom())) < .01f,
                "The last visible box has equal left, right and bottom panel margins");
        }
        for (const auto& item : compact.items)
        {
            const auto rect = item.rect;
            Check(rect.Width > 0 && rect.Height > 0 && (item.control == Avatar ? compact.panel.Contains(rect) : compact.viewport.IntersectsWith(rect)), "small window bounds");
            const float y = (std::max)(rect.Y, compact.viewport.Y) +
                ((std::min)(rect.GetBottom(), compact.viewport.GetBottom()) - (std::max)(rect.Y, compact.viewport.Y)) / 2;
            const int index = compact.Hit(rect.X + rect.Width / 2, item.control == Avatar ? rect.Y + rect.Height / 2 : y);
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
        if (item.control == Avatar) continue;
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
        Check(lines == (item.control == MenuBright ? 2 : 1), "only Full Bright has two lines");
        Check(left > bounds.X && right < bounds.GetRight() && top > bounds.Y && bottom < bounds.GetBottom(),
            "Home title fits inside its tile");
        Check(std::abs(left + right + 1 - bounds.X - bounds.GetRight()) < 3 &&
            std::abs(top + bottom + 1 - bounds.Y - bounds.GetBottom()) < 3,
            "Home title is centered by its ink");
        Check(bottom - top + 1 >= 2 * layout.fontSize, "all six Minecraft Ten headings use the larger scale");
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
                                "each settled wheel step displays only complete, equally sized rows");
                }
            }
            Check(painter.Draw(bitmap, layout, view), "draw menu");
            if (page == Page::Home && *titlePath) CheckTitles(layout, width, pixels);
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
                &control) == Gdiplus::Ok && std::abs(int(control.GetA()) - 202) <= 1 &&
                control.GetR() <= 11 && control.GetG() <= 11 && control.GetB() <= 11,
                "the black control at 76 percent opacity is composited over the panel");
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
        if (argc >= 3) TestSurface(argv[1], argv[2], argc == 4 ? argv[3] : L"");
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
