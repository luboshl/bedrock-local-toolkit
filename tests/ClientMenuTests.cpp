#include <windows.h>
#include <stdexcept>
#include <cstdio>
#include <utility>
#include <vector>
#include "../GameMod/ClientMenuPainter.h"
#include "../GameMod/ClientMenuOverlay.h"
#include "../GameMod/FpsCounter.h"

using namespace clientmenu;

void Check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

void TestMotion()
{
    MenuPixels menu;
    Check(MenuScale(0) == .85f && OpeningAlpha(0) == 0 && MenuScale(1) == 1 && OpeningAlpha(1) == 1,
        "menu scale and opacity endpoints");
    for (double duration : {10., 140., 300., 340., 500.})
    {
        const Motion opening{0, 1, 0, duration}, closing{1, 0, 0, duration};
        for (int ms = 0; ms <= duration; ++ms)
        {
            const float in = opening.Linear(ms), out = CloseProgress(closing, ms);
            Check(std::abs(menu.Alpha(in) + menu.Alpha(out) - 1) < 1e-6f &&
                std::abs(menu.Scale(in) + menu.Scale(out) - 1.85f) < 1e-6f &&
                menu.Scale(in) >= .85f && menu.Scale(in) <= 1.f &&
                (ms == duration || (menu.Alpha(in) < 1 && menu.Alpha(out) > 0)),
                "visibility retraces the same pose without settling or early completion");
        }
    }
    View favorite;
    favorite.navigation.Show(Page::Zoom);
    SwitchMotion stars;
    stars.Sample(favorite, 0);
    favorite.navigation.SetFavorites(1u << MenuZoom);
    stars.Sample(favorite, 100);
    Check(stars.Sample(favorite, 160) && favorite.star == .5f, "star eases to cyan");
    stars.Sample(favorite, 220);
    favorite.navigation.SetFavorites(0);
    stars.Sample(favorite, 220);
    Check(stars.Sample(favorite, 280) && favorite.star == .5f && !stars.Sample(favorite, 340) && favorite.star == 0,
        "star eases back to white in 120 ms");
    Motion slide{1, 0, 100, 150};
    Check(PageOffset(slide, 100) == 1 && PageOffset(slide, 175) == .125f && PageOffset(slide, 250) == 0 &&
        PageOffset({-1, 0, 100, 150}, 175) == -.125f,
        "Settings ease out over 150 ms and return in reverse");
    for (auto control : {MenuInEnabled, MenuOutEnabled, MenuSmoothing, MenuNametagHud, MenuEaseOut, MenuShowCurrentFov,
        TabAvatars, TabTitle, TabCount})
    {
        View view;
        SwitchMotion switches;
        view.navigation.Show(control >= TabAvatars && control <= TabCount ? Page::TabList :
            control == MenuNametagHud ? Page::Nametag : Page::Zoom);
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
        Check(switches.Sample(home, 470) && switches.Sample(view, 480) && view.switchPosition[control] == 1.f &&
            !switches.Sample(view, 650) && view.tabWeight[0] == 0.f,
            "a fully hidden page discards stale switch motion");
    }

    View tabView;
    SwitchMotion motion;
    motion.Sample(tabView, 0);
    tabView.navigation.Show(Page::Favorites);
    tabView.navigation.Move(1, 0);
    Check(tabView.navigation.Items().empty() && !tabView.navigation.OpenSettings(),
        "Favorites has no keyboard targets");
    Check(motion.Sample(tabView, 10) && motion.Sample(tabView, 87.5) && tabView.tabWeight[0] == .5f && tabView.tabWeight[1] == .5f &&
        Layout(1280,720,tabView.navigation).items.size() == 1, "Favorites changes the active circle and has no hidden Home targets");
    tabView.navigation.Show(Page::General);
    Check(motion.Sample(tabView, 87.5) && tabView.tabWeight[0] == .5f && tabView.tabWeight[1] == .5f &&
        !motion.Sample(tabView, 243) && tabView.tabWeight[2] == 1 && tabView.tabWeight[0] == 0, "rapid tab change starts at the displayed position");
    tabView.progress[BlurStrength] = 1;
    Check(motion.Sample(tabView, 250) && motion.Sample(tabView, 297.5) &&
        tabView.DisplayProgress(BlurStrength) == .5f, "a keyboard slider change animates through its midpoint");
    tabView.dragging = BlurStrength;
    tabView.progress[BlurStrength] = .37f;
    motion.Sample(tabView, 300);
    Check(tabView.DisplayProgress(BlurStrength) == .37f, "a drag interrupts easing at the exact grab point");
    Notification banner;
    banner.Update(false, false, 1);
    Check(banner.kind == Notice::None && !banner.announced, "preparing and failed startup never celebrate success");
    banner.Update(true, false, 100);
    Check(banner.kind == Notice::Started && banner.Progress(100) == 0 &&
        Notification::Arrival(banner.Progress(210)) == .875f && Notification::Expansion(banner.Progress(320)) == 0 &&
        Notification::Expansion(banner.Progress(430)) == .5f && banner.Progress(540) == 1 &&
        banner.Progress(5540) == 1 && banner.Progress(5650) == .75f &&
        banner.Progress(5980) == 0, "arrival and expansion surround a five-second hold");
    for (int i = 0; i <= 20; ++i)
    {
        const auto progress = float(i) / 20;
        auto panel = NoticeSample::Panel(D2D1::RectF(0, 0, 1280, 720), progress);
        const float h = panel.bottom - panel.top;
        Check(std::abs(panel.left + panel.right - 1280) < .001f &&
            std::abs((panel.right - panel.left) / h - (1 + 1.74f * Notification::Expansion(progress))) < .001f,
            "a circular avatar arrives before the capsule expands symmetrically");
    }
    banner.Update(true, false, 8000);
    Check(banner.Progress(8000) == 0 && banner.start == 100, "normal gameplay cannot replay the notice");
    banner = {};
    banner.Update(true, false, 0);
    banner.announced = true;
    banner.Update(true, true, 600);
    banner.Update(true, true, 800);
    Check(banner.kind == Notice::Closing && banner.start == 1040 && banner.Progress(600) == 1 &&
        banner.Progress(820) == .5f && banner.Progress(1040) == 0 && banner.Progress(1150) == .25f &&
        banner.Progress(1480) == 1 && banner.Progress(6480) == 1 && banner.Progress(6920) == 0,
        "F10 dismisses the existing notice and holds Closing for five seconds");
    banner = {};
    banner.Update(true, false, 0);
    banner.announced = true;
    const auto visible = banner.Progress(50);
    banner.Update(true, true, 50);
    Check(std::abs(banner.Progress(50) - visible) < .001f && banner.start < 270,
        "interrupting a partial slide starts the outgoing motion at its visible position");
    banner = {};
    banner.Update(true, false, 2000);
    Check(banner.kind == Notice::Started && banner.Progress(2500) == 1, "a new session announces separately");
}

void TestLayout()
{
    Navigation nav;
    Layout layout(2566, 1440, nav);
    Check(nav.Items() == std::vector<Control>{Avatar,MenuDay,MenuAutoReq,MenuFps,MenuBright,
        MenuNametag,MenuPacks,MenuTabList,MenuSneak,MenuZoom}, "alphabetical row-major Home registry");
    Check(layout.panel.Width == 1564 && std::abs(layout.items[0].rect.Width - 216.f) < 1.f,
        "reference proportions");
    for (const auto& dimensions : {std::pair<int, int>{320, 200}, {480, 320}, {640, 360}, {2566, 1440}})
    {
        Layout home(dimensions.first, dimensions.second, nav);
        const float peak = MenuScale(1);
        const float safeTop = dimensions.second * (1 - 1 / peak) / 2;
        const float safeLeft = dimensions.first * (1 - 1 / peak) / 2;
        Check(home.bar.Y - home.bar.Height * .03f >= safeTop &&
            home.panel.GetBottom() <= dimensions.second - safeTop && home.panel.X >= safeLeft &&
            home.panel.GetRight() <= dimensions.first - safeLeft, "navigation and glass stay visible at peak scale");
        Check(home.toastHeight >= 24 && home.toastHeight + 8 < home.bar.Y,
            "compact notification retains readable text and clearance above navigation");
        const auto& tile = home.items[1].rect;
        Check(home.items.size() == Controls(Page::Home).size() && tile.Width / tile.Height > 8.f && tile.Width / tile.Height < 8.6f &&
            std::abs((home.items[2].rect.X - tile.GetRight()) / tile.Height - 22.f / 86) < .001f &&
            std::abs((home.items[4].rect.Y - tile.GetBottom()) / tile.Height - 24.75f / 86) < .001f,
            "Home uses reference module sizes and gaps");
        for (int count : {3, 5, 7, 9, 11})
        {
            auto items = Controls(Page::Home);
            items.insert(items.end(), {MenuZoom, MenuDay, Settings});
            items.resize(count + 1);
            Navigation extra;
            extra.home = items;
            const Layout grid(dimensions.first, dimensions.second, extra, 1000);
            Check(grid.items.back().index == count && grid.items.back().rect.X == tile.X &&
                std::abs(grid.rowHeight - tile.Height) < .01f && grid.maxScroll == (count == 11 ? 120 : 0),
                "odd module counts retain the final left cell and scroll after five rows");
            for (int index = 1; index <= count; ++index)
            {
                const Layout selected(dimensions.first, dimensions.second, extra, grid.ScrollToIndex(index));
                const auto& rect = selected.items[index - int(selected.scroll / WHEEL_DELTA) * 2].rect;
                Check(selected.Hit(rect.X + 2, rect.Y + 2) == index, "keyboard selection reveals the correct row");
            }
            extra.index = 0;
            extra.Move(0, -1);
            Check(extra.index == count, "Up from avatar reaches the partial last row");
        }
        Check(home.bar.GetBottom() < home.panel.Y && home.tabs[0].Width == home.tabs[1].Width &&
            home.TabAt(home.tabs[1].X + 1, home.tabs[1].Y + 1) == 1, "separate fitted navigation targets");
        Navigation extra;
        extra.index = 6;
        extra.Move(0, 1);
        Check(extra.Selected() == MenuSneak && extra.OpenSettings() && extra.page == Page::Sneak,
            "right column opens Toggle Sneak settings");
        const auto& avatar = home.items.front().rect;
        Navigation general;
        general.Show(Page::General);
        const Layout settings(dimensions.first, dimensions.second, general);
        Check(std::abs(avatar.X * 2 + avatar.Width - dimensions.first) < .01f &&
            !home.Find(Settings) && avatar.Width > 1.3f * settings.Find(Avatar)->rect.Width &&
            home.Hit(avatar.X + avatar.Width / 2, avatar.Y + avatar.Height / 2) == -1 &&
            home.Hit(home.items[4].rect.X + 2, home.items[6].rect.Y + 2) == 6,
            "the stationary portrait does not navigate");
        for (const auto& item : home.items)
            if (item.control != Avatar)
                Check(item.rect.Height > 0 && item.rect.GetBottom() <= home.viewport.GetBottom() + .01f,
                    "Home tiles stay within the grid");
        Check(home.panel.Equals(settings.panel) && std::abs(home.rowHeight / settings.rowHeight - 86.f / 82) < .001f &&
            settings.rowPitch < home.rowPitch, "settings have the tighter reference pitch");
    }
    for (const auto [width, height] : {std::pair{320, 480}, {480, 720}, {720, 1280}, {320, 1280},
        {1080, 1080}, {1280, 720}, {2560, 1080}})
    {
        const float banner = StartupHeight(float(width), float(height));
        Check(std::abs(banner - (std::min)(height * .135f, width * .92f / 3.06f)) < .001f,
            "startup grows by half when space allows and its glow fits narrow clients");
        const Layout home(width, height, Navigation{});
        const auto avatar = home.Find(Avatar)->rect;
        const auto tile = home.Find(MenuZoom)->rect;
        Check(home.bar.Y > 0 && home.panel.GetBottom() < height &&
            std::abs(avatar.X * 2 + avatar.Width - width) < .001f && avatar.GetBottom() < tile.Y &&
            tile.Width / tile.Height > 8.f && tile.Width / tile.Height < 8.6f &&
            home.Hit(avatar.X + avatar.Width / 2, avatar.Y + avatar.Height / 2) == -1,
            "centered Home portrait fits below navigation without compressing the grid");
        for (auto page : {Page::General, Page::Zoom, Page::Nametag, Page::Fps, Page::Sneak, Page::AutoReq, Page::TabList})
        {
            Navigation settings;
            settings.Show(page);
            const Layout pageLayout(width, height, settings);
            Check(pageLayout.panel.Equals(home.panel) && pageLayout.Find(Avatar)->rect.GetBottom() < pageLayout.viewport.Y &&
                pageLayout.Find(Avatar)->rect.GetRight() < pageLayout.title.X && pageLayout.viewport.GetBottom() < pageLayout.panel.GetBottom(),
                "all Settings pages share the expanded panel and preserve the header and viewport");
            for (const auto& item : pageLayout.items)
            {
                if (item.control == Avatar) continue;
                const RowParts parts(item.rect, item.control);
                if (item.control == ResetSettings) continue;
                Check(parts.label.Width > 0 && (parts.track.IsEmptyArea() || parts.Travel() > 0),
                    "narrow Settings rows retain labels and usable slider travel");
            }
        }
    }
    for (const auto page : {Page::Home, Page::General, Page::Zoom, Page::Nametag, Page::Fps, Page::Sneak, Page::AutoReq, Page::TabList})
    {
        nav.Show(page);
        Layout compact(480, 320, nav);
        for (const auto& dimensions : {std::pair<int, int>{480, 320}, {1928, 1104}, {3840, 2400}})
        {
            const Layout start(dimensions.first, dimensions.second, nav);
            const Layout end(dimensions.first, dimensions.second, nav, static_cast<float>(start.maxScroll));
            const auto& lastBox = end.items[1].rect;
            const float left = end.items[1].rect.X - end.panel.X;
            const float right = page == Page::Home ? end.Find(MenuBright)->rect.GetRight() : lastBox.GetRight();
            Check(end.items.back().control == Controls(page).back() &&
                std::abs(left - (end.panel.GetRight() - right)) < .01f &&
                end.panel.GetBottom() - end.viewport.GetBottom() >= left &&
                std::abs(start.items[1].rect.Y - start.viewport.Y) < .01f,
                "equal horizontal margins and short lists start below the header");
            if (page != Page::Home)
            {
                const auto& reset = end.items.back().rect;
                Check(end.items.back().control == ResetSettings &&
                    std::abs(reset.X + reset.Width / 2 - dimensions.first / 2.f) < .01f &&
                    end.Hit(reset.X + reset.Width / 2, reset.Y + reset.Height / 2) == int(Controls(page).size()-1),
                    "each settings page ends with a centered clickable reset");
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
            const RowParts parts(rect, item.control);
            const bool numeric = page != Page::Home && !header && !parts.track.IsEmptyArea();
            const auto& hit = numeric ? parts.value : rect;
            const int index = compact.Hit(hit.X + hit.Width / 2, header ? rect.Y + rect.Height / 2 : y);
            if (numeric)
            {
                Check(std::abs(parts.ThumbCenter(0) - parts.thumb / 2 - parts.track.X) < .001f &&
                    std::abs(parts.ThumbCenter(1) + parts.thumb / 2 - parts.track.GetRight()) < .001f,
                    "both ends of a slider contain the full thumb");
                Check(compact.Hit(parts.label.X + 1, y) < 0 && compact.Hit(parts.value.X - 1, y) < 0 &&
                    compact.Hit(parts.value.X, parts.value.Y) < 0, "row, label and rounded corners reject editing");
            }
            if (item.control == Avatar && page == Page::Home)
                Check(index == -1, "Home avatar is decorative");
            else
                Check(index >= 0 && Controls(page)[index] == item.control, "hit test matches displayed control");
        }
    }
    for (const auto& item : layout.items)
    {
        if (item.control == Avatar) continue;
        const auto& rect = item.rect;
        for (const float edge : {.22f,.84f})
            Check(layout.Hit(rect.GetRight() - edge * rect.Height, rect.Y + rect.Height * .5f) == item.index,
                "both edges of every square activate the same module");
    }
    nav.Show(Page::General);
    nav.Move(0, 1);
    Check(nav.Selected() == OpenKey, "keyboard navigation reaches the editable opening shortcut");
    nav.Move(0, 1);
    Check(nav.Selected() == BlurEnabled, "keyboard navigation reaches the blur switch");
    nav.Move(0, 1);
    Check(nav.Selected() == BlurStrength, "keyboard navigation reaches blur intensity");
    const Layout general(640, 360, nav);
    const auto row = general.Find(BlurStrength)->rect;
    const RowParts parts(row, BlurStrength);
    Check(parts.OnSlider(parts.track.X, parts.track.Y) && !parts.OnSlider(parts.value.X, parts.value.Y) &&
        parts.label.GetRight() < parts.track.X && parts.track.GetRight() < parts.value.X,
        "track, label and value use separate bounds");
    HomeMotion motion;
    Check(motion.Advance(MenuZoom, 100) && motion.scale[MenuZoom] > 0 && !motion.scale[MenuFps],
        "hover expands only the pointed tile");
    const auto& tile = layout.Find(MenuZoom)->rect;
    Check(layout.Hit(tile.X - 1, tile.Y + tile.Height / 2, &motion) == layout.Find(MenuZoom)->index &&
        layout.Hit(tile.X - 1, tile.Y + tile.Height / 2) == -1, "expanded Home edges remain clickable");
    HomeMotion gears;
    Check(gears.Advance(MenuZoom, 25, true) && gears.gear[MenuZoom] > 0 && gears.gear[MenuZoom] < 1 &&
        !gears.gear[MenuFps], "gear hover animates only the targeted square");
    for (int i = 0; i < 16; ++i) gears.Advance(MenuZoom, 50 + 25 * i, false);
    Check(gears.gear[MenuZoom] == 0, "leaving the gear clears its highlight even over the same tile");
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
    Check(first.items.size() < Controls(Page::Zoom).size() && last.scroll > 0 && last.items.back().control == ResetSettings,
        "scroll reveals the last setting when rows overflow");
    const Layout entry(320, 200, nav, 0, 1);
    Check(entry.opacity == 0 && first.opacity == 1 &&
        std::abs(entry.viewport.X - first.viewport.X - first.panel.Width * .05f) < .001f,
        "Settings travel the last five percent from the right and fade in from zero");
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
    nav.Move(-1, 0);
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
    const float unit = panel.Width / 1564;
    auto read = [&](float inset)
    {
        Gdiplus::Color pixel;
        Check(bitmap.GetPixel(center, int(panel.GetBottom() - inset * unit), &pixel) == Gdiplus::Ok,
            "read glass edge");
        return pixel;
    };
    Check(read(3).GetA() > 85 && read(3).GetR() > 100 && read(9).GetA() > read(30).GetA(),
        "white stroke with inward glow");
    Check(read(-10).GetR() == 0 && read(-10).GetA() > read(-30).GetA() &&
        read(-30).GetA() > read(-75).GetA(), "black glow fades outside the lower edge");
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
            for (int x = int(bounds.X); x < bounds.GetRight() - bounds.Height * 1.75f; ++x)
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
        Check(lines == 1, "single-line module title");
        Check(left > bounds.X && right < bounds.GetRight() && top > bounds.Y && bottom < bounds.GetBottom(),
            "Home title fits inside its tile");
        const float inset = bounds.Height * (26.f / 86);
        Check(std::abs(left - bounds.X - inset) < 2 && std::abs(top - bounds.Y - inset) < 3,
            "Home labels use the cap inset at left and top");
        if (item.control == MenuFps)
            Check(std::abs(bounds.GetBottom() - bottom - 1 - inset) < 2, "capital baseline matches the top inset");
    }
}

void TestHudFit(HDC dc)
{
    constexpr UINT dpi = 144;
    constexpr LONG margin = 12;
    const HFONT font = toolkitfont::Create(dc, fpscounter::RasterHeight(31, dpi));
    const HFONT fpsFont = toolkitfont::Create(dc, fpscounter::Dip(31, dpi));
    Check(font && fpsFont, "select supersampled FOV and native FPS fonts");
    struct Capture
    {
        RECT fps{}, fov{};
        std::vector<uint32_t> fpsPixels, fovPixels;
    };
    const auto capture = [&](LONG width, LONG height, fpscounter::Position position, bool fps = true, bool fov = true)
    {
        Capture result;
        const RECT client{0, 0, width, height};
        Check(fpscounter::PaintHud(dc, font, fpsFont, client, fpscounter::HudLabel(fps, 60, fov ? 70.f : 0.f),
            [&](RECT panel, SIZE size, const uint32_t* pixels, LONG pitch, bool right)
            {
                Check(panel.left >= margin && panel.top >= margin && panel.bottom <= height - margin &&
                    panel.right <= width - margin && panel.right - panel.left == size.cx && panel.bottom - panel.top == size.cy,
                    "HUD panels preserve DPI-scaled client margins");
                (right ? result.fov : result.fps) = panel;
                auto& image = right ? result.fovPixels : result.fpsPixels;
                for (LONG y = 0; y < size.cy; ++y)
                    image.insert(image.end(), pixels + y * pitch, pixels + y * pitch + size.cx);
                const auto ink = fpscounter::InkBounds(image.data(), size.cx, size.cy);
                Check(ink.left == ink.top && ink.left == size.cx - ink.right && ink.top == size.cy - ink.bottom,
                    "HUD backgrounds preserve equal padding around the painted glyphs");
                Check(std::find(image.begin(), image.end(), fpscounter::Pixel(255)) != image.end(), "visible HUD ink");
                return true;
            }, dpi, position), "render narrow HUD");
        Check(fps == !result.fpsPixels.empty() && fov == !result.fovPixels.empty(), "only requested panels are presented");
        if (fps && fov)
            Check(result.fps.right + margin <= result.fov.left || result.fps.bottom + margin <= result.fov.top,
                "positioned FPS leaves a gap to FOV");
        return result;
    };
    const auto full = capture(1280, 720, {});
    Check(std::find(full.fpsPixels.begin(), full.fpsPixels.end(), 0xff00baffu) != full.fpsPixels.end() &&
        std::find(full.fovPixels.begin(), full.fovPixels.end(), 0xff00baffu) == full.fovPixels.end(),
        "the FPS counter uses Main Color and leaves FOV white");
    const LONG pairWidth = full.fps.right + margin + 1280 - full.fov.left;
    for (const LONG width : {pairWidth, 540L})
    {
        for (const int x : {0, 100})
        {
            const auto view = capture(width, 320, {x, 0});
            if (width >= pairWidth)
                Check(view.fpsPixels == full.fpsPixels && view.fovPixels == full.fovPixels,
                    "both HUD bitmaps retain the configured size up to the exact fit boundary");
        }
    }
    const auto narrow = capture(320, 200, {100, 0});
    Check(narrow.fpsPixels.size() < full.fpsPixels.size() && narrow.fovPixels.size() < full.fovPixels.size(),
        "both panels shrink when their combined width exceeds the client");
    const auto raised = capture(320, 200, {100, 100});
    const auto fpsOnly = capture(320, 200, {}, true, false);
    const auto fovOnly = capture(320, 200, {}, false, true);
    Check(raised.fpsPixels == fpsOnly.fpsPixels && raised.fovPixels == fovOnly.fovPixels &&
        raised.fps.right == 320 - margin, "vertically separated labels use the whole width");
    const auto shortView = capture(1280, full.fps.bottom - full.fps.top + 2 * margin - 1, {});
    Check(shortView.fpsPixels.size() < full.fpsPixels.size(), "height limits also preserve client margins");
    DeleteObject(font);
    DeleteObject(fpsFont);
}

void TestFpsInk(const wchar_t* fontPath)
{
    Check(AddFontResourceExW(fontPath, FR_PRIVATE, nullptr) > 0, "load private FPS font");
    const HDC dc = CreateCompatibleDC(nullptr);
    Check(dc != nullptr, "create FPS test surface");
    TestHudFit(dc);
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
            Check(fpscounter::CenterText(pixels, width, rows, panel, 6) && panel.cx <= width && panel.cy <= rows,
                "crop the panel to the ink and common padding");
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
            Check(!IsRectEmpty(&ink) && ink.left == 6 && ink.top == ink.left && ink.left == panel.cx - ink.right && ink.top == panel.cy - ink.bottom,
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

void TestMenuOverlay(const Painter& painter)
{
    const HWND game = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", nullptr, WS_POPUP,
        20, 40, 640, 360, nullptr, nullptr, nullptr, nullptr);
    Check(game != nullptr, "create a game client for the passive menu");
    const auto foreground = GetForegroundWindow();
    const auto dpi = GetThreadDpiAwarenessContext();
    MenuOverlay overlay;
    View view;
    view.navigation.Show(Page::Zoom);
    view.values[MenuSensitivity30] = L"-1._";
    ShowWindow(game, SW_SHOWNOACTIVATE);
    int snapshots = 0, blur = 3;
    bool valid = true;
    const auto show = [&]
    {
        return overlay.Refresh(game, painter, [&] { ++snapshots; return view; }, 250, false, [&] { return valid; }, blur);
    };
    auto image = std::make_shared<MenuPixels>();
    image->width = 640;
    image->height = 360;
    image->blur = float(blur);
    image->bgra.resize(640 * 360 * 4);
    Check(MenuOverlay::Paint(image->bgra.data(), 640, 360, painter, view, 250, true), "prepare retained image");
    const auto hr = overlay.Present(game, image, .47f, 0, [&] { return valid; });
    if (hr != S_OK) std::printf("Retained menu error 0x%08lx, win32 %lu\n", hr, GetLastError());
    Check(hr == S_OK && IsWindowVisible(overlay.Window()) && overlay.Opacity() == .47f, "present retained menu");
    auto startup = std::make_shared<NoticePixels>();
    {
        Gdiplus::Bitmap banner(startup->width, startup->height, startup->width * 4, PixelFormat32bppPARGB, startup->bgra);
        Check(painter.DrawNotice(banner, Notice::Started, kDefaultMainColor, &startup->widths), "paint the overlapping startup banner");
    }
    startup->animation.kind = Notice::Started;
    const auto notice = NoticeSample{startup, .83f, {640, 360}, true};
    const auto window = overlay.Window();
    Check(overlay.Present(game, {}, 0, 0, [&] { return valid; }, notice) == S_OK &&
        overlay.Window() == window && !overlay.Artwork() && IsWindowVisible(window),
        "a standalone startup banner stays visible on dismissal");
    Check(overlay.Present(game, image, .47f, 0, [&] { return valid; }, notice) == S_OK &&
        overlay.Window() == window &&
        overlay.Artwork() == image && overlay.Opacity() == .47f,
        "an updated banner can cover the retained page without changing menu geometry");
    overlay.Park();
    Check(overlay.Present(game, {}, 0, 0, [&] { return valid; }, notice, true) == S_OK &&
        IsWindowVisible(window) && !overlay.VisibleMenu() && overlay.Artwork() == image &&
        overlay.Opacity() == .47f, "a foreground native screen shows only startup, preserving the parked page");
    overlay.Park();
    Check(!IsWindowVisible(window) && overlay.Artwork() == image &&
        overlay.Present(game, image, .47f, 0, [&] { return valid; }) == S_OK && overlay.VisibleMenu(),
        "focus loss hides the standalone banner and gameplay restores the parked menu without the banner");
    overlay.SyncVisible(game, {}, [&] { return valid; });
    ++snapshots;
    const auto popup = overlay.Window();
    constexpr LONG_PTR styles = WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    Check((GetWindowLongPtrW(popup, GWL_EXSTYLE) & styles) == styles &&
        GetForegroundWindow() == foreground && GetWindow(popup, GW_OWNER) == game &&
        WindowFromPoint({320, 180}) != popup,
        "the passive menu belongs to the game without taking focus or input");
    RECT rect{};
    const auto matches = [&]
    {
        RECT expected{};
        return GetWindowRect(game, &expected) && GetWindowRect(popup, &rect) && EqualRect(&expected, &rect);
    };
    Check(matches() && show() && snapshots == 1, "a stationary overlay reuses its raster");
    view.navigation.index = 1;
    const auto refreshSelection = [&](int width, int height, bool resized)
    {
        std::vector<BYTE> expected(width * height * 4), other(expected);
        Check(MenuOverlay::Paint(expected.data(), width, height, painter, view, 250, resized) &&
            MenuOverlay::Paint(other.data(), width, height, painter, view, 250, !resized) &&
            (resized || expected != other), "keyboard selection can be scrolled offscreen");
        overlay.Invalidate();
        Check(overlay.Refresh(game, painter, [&] { return view; }, 250, true,
            [&] { return valid; }, blur, {}, {640, 360}) && overlay.Artwork()->bgra == expected,
            "only a client resize reveals a scrolled-away keyboard selection");
    };
    refreshSelection(640, 360, false);
    Check(SetWindowPos(game, nullptr, -480, -80, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) &&
        show() && matches() && snapshots == 1, "follow negative desktop coordinates without repainting");
    Check(SetWindowPos(game, nullptr, 0, 0, 480, 720, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) &&
        show() && matches() && snapshots == 2, "repaint a resized client at the new dimensions");
    Check(show() && !(GetWindowLongPtrW(popup, GWL_EXSTYLE) & WS_EX_TOPMOST) &&
        GetWindow(game, GW_HWNDPREV) == popup, "a resized passive menu stays immediately above its owner");
    refreshSelection(480, 720, true);
    refreshSelection(480, 720, true);
    view.navigation.Show(Page::General);
    view.values[BlurStrength] = L"3";
    view.progress[BlurStrength] = 3.f / 8;
    overlay.Invalidate();
    Check(show() && snapshots == 3, "accepted settings invalidate a reused popup");
    const auto previous = overlay.Artwork();
    blur = 8;
    view.values[BlurStrength] = L"8";
    view.progress[BlurStrength] = 1;
    Check(show() && overlay.Artwork()->blur == 8 && overlay.Artwork()->bgra != previous->bgra &&
        show() && snapshots == 4, "a stationary General page refreshes its blur value and slider exactly once");
    Check(overlay.Opacity() == .47f, "passive resize and settings updates preserve the partial opening");
    const auto cached = overlay.Artwork();
    int checks = 0;
    Check(overlay.Present(game, image, 1, 0, [&] { return ++checks == 1; }) == S_FALSE &&
        overlay.Artwork() == cached && overlay.Opacity() == .47f && IsWindowVisible(popup),
        "losing focus before the final commit leaves the retained frame intact");
    valid = false;
    Check(overlay.Present(game, image, 1, 0, [&] { return valid; }) == S_FALSE &&
        overlay.Artwork() == cached && overlay.Opacity() == .47f && IsWindowVisible(popup),
        "failed revalidation retains the previous presentation and opacity");
    valid = true;
    overlay.Park();
    Check(!IsWindowVisible(popup) && show() && overlay.Artwork() == cached && snapshots == 4,
        "reuse the same artwork after a native Minecraft screen");
    View home;
    home.navigation.Show(Page::Home);
    home.enabled[MenuZoom] = true;
    const auto raster = [&](const View& page)
    {
        auto result = std::make_shared<MenuPixels>();
        result->width = 480;
        result->height = 720;
        result->blur = float(blur);
        result->bgra.resize(480 * 720 * 4);
        Check(MenuOverlay::Paint(result->bgra.data(), 480, 720, painter, page, 0, false), "paint a Home tile");
        return result;
    };
    const auto neutral = raster(home);
    for (const bool press : {false, true})
    {
        HomeMotion displayed;
        if (press) displayed.Press(MenuZoom, 1);
        displayed.Advance(MenuZoom, 24);
        auto active = home;
        active.scale[MenuZoom] = displayed.scale[MenuZoom];
        const auto scaled = raster(active);
        Check(scaled->bgra != neutral->bgra &&
            overlay.Present(game, scaled, .42f, 0, [&] { return true; }) == S_OK, "show a scaled Home tile");
        HomeMotion prepared;
        Check(prepared.Suspend(&displayed), "a pending neutral page cannot conceal the displayed tile motion");
        overlay.Invalidate();
        int reads = 0;
        const auto refresh = [&]
        {
            return overlay.Refresh(game, painter, [&] { ++reads; return home; }, 0, false, [&] { return true; }, blur);
        };
        Check(refresh() && overlay.Artwork()->bgra == neutral->bgra && overlay.Opacity() == .42f &&
            refresh() && reads == 1, "one passive redraw restores exactly the neutral tile and label at held opacity");
    }
    overlay.Hide();
    Check(!overlay.Window() && !IsWindow(popup), "close releases the composition target and window");
    Check(AreDpiAwarenessContextsEqual(dpi, GetThreadDpiAwarenessContext()) && GetForegroundWindow() == foreground,
        "success and failure preserve the worker DPI context and foreground");
    DestroyWindow(game);
}

void TestSurface(const wchar_t* avatarPath, const wchar_t* fontPath, const wchar_t* titlePath)
{
    Painter painter;
    Check(painter.Start(avatarPath, fontPath, titlePath), "load avatar and game font");
    const auto select = [](bool proxima, bool rounded, bool segoe)
    {
        return SelectMenuFace([&](const wchar_t* name, int style)
        {
            if (wcscmp(name, L"Proxima Soft") == 0) return proxima && style == Gdiplus::FontStyleBold;
            if (wcscmp(name, L"Arial Rounded MT Bold") == 0) return rounded && style == Gdiplus::FontStyleRegular;
            return segoe && wcscmp(name, L"Segoe UI") == 0 && style == Gdiplus::FontStyleBold;
        });
    };
    const auto first = select(true, true, true), second = select(false, true, false), last = select(false, false, true);
    Check(first.name && !wcscmp(first.name, L"Proxima Soft") && first.style == Gdiplus::FontStyleBold &&
        second.name && !wcscmp(second.name, L"Arial Rounded MT Bold") && second.style == Gdiplus::FontStyleRegular &&
        last.name && !wcscmp(last.name, L"Segoe UI") && last.style == Gdiplus::FontStyleBold &&
        !select(false, false, false).name, "menu selects installed bold faces in preference order");
    TestMenuOverlay(painter);
    {
        View home, settings;
        settings.navigation.Show(Page::Zoom);
        Layout page(1280, 720, settings.navigation);
        Gdiplus::Bitmap foreground(1280, 720, PixelFormat32bppPARGB);
        Gdiplus::Bitmap background(1280, 720, PixelFormat32bppPARGB);
        Check(painter.Draw(foreground, page, settings, &background), "draw separate panel and content");
        const auto& row = page.Find(ActivationKey)->rect;
        Gdiplus::Color base, content;
        background.GetPixel(int(row.X + row.Width / 3), int(row.Y + row.Height / 2), &base);
        foreground.GetPixel(int(row.X + row.Width / 3), int(row.Y + row.Height / 2), &content);
        Check(base.GetA() == 0 && content.GetA() >= 184, "only the incoming content moves over the panel");
        for (int frame = 0; frame <= 9; ++frame)
        {
            const double ms = frame * 1000. / 60;
            const float offset = PageOffset({1, 0, 0, 150}, ms);
            Layout incoming(1280, 720, settings.navigation, 0, offset);
            Layout returning(1280, 720, home.navigation, 0, -offset);
            Check(offset == -PageOffset({-1, 0, 0, 150}, ms) &&
                incoming.opacity == returning.opacity &&
                incoming.Find(Avatar)->rect.Width == page.Find(Avatar)->rect.Width &&
                std::abs(incoming.Find(Avatar)->rect.X - page.Find(Avatar)->rect.X -
                    offset * page.panel.Width * .05f) < .001f &&
                std::abs(returning.Find(Avatar)->rect.X + returning.Find(Avatar)->rect.Width / 2 -
                    (640 - offset * page.panel.Width * .05f)) < .001f, "60 Hz Settings and Home entrances mirror each other");
        }
    }
    int brandPixels = 0;
    float widest = 0;
    for (const auto kind : {Notice::Started, Notice::Closing})
    {
        Gdiplus::Bitmap banner(NoticePixels::width, NoticePixels::height, PixelFormat32bppPARGB);
        NoticeWidths widths;
        Check(painter.DrawNotice(banner, kind, 0xff8800, &widths) &&
            (kind == Notice::Started ? widths.label == 300 : widths.label > 300), "expand the capsule to fit Closing");
        Check(!widest || widest == widths.widest, "all states share the same width cap");
        widest = widths.widest;
        for (const float client : {480.f, 320.f})
        {
            const auto panel = NoticeSample::Panel(D2D1::RectF(0, 0, client, 800), 1, widths);
            const float height = panel.bottom - panel.top;
            Check(std::abs(height - (std::min)(108.f, client * .92f * 200 / (312 + widest))) < .001f &&
                std::abs(panel.left + panel.right - client) < .001f &&
                panel.right - panel.left + .32f * height <= client * .92f + .001f,
                "portrait height follows actual content including glow, with a centered capsule");
        }
        Gdiplus::Color edge;
        banner.GetPixel(53, 132, &edge);
        Check(edge.GetA() == 32, "no black inset under the left avatar edge");
        int orange = 0, white = 0;
        for (int y = 52; y < 212; ++y)
            for (int x = kNoticeText; x < kNoticeText + widths.label; ++x)
            {
                Gdiplus::Color pixel;
                banner.GetPixel(x, y, &pixel);
                if (pixel.GetValue() == 0xffff8800) ++orange;
                if (pixel.GetValue() == 0xffffffff) ++white;
                Check(pixel.GetValue() != 0xff00baff, "the notice uses the active accent");
            }
        Check(orange && white && (!brandPixels || orange == brandPixels),
            "both branding colors fit and the brand keeps identical glyphs");
        brandPixels = orange;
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
                "the glow fades to transparent before the window edge");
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
                        {
                            const RowParts parts(item.rect, item.control);
                            if (!parts.track.IsEmptyArea())
                                Check(std::abs(parts.ThumbCenter(0) - parts.thumb / 2 - parts.track.X) < .001f &&
                                    std::abs(parts.ThumbCenter(1) + parts.thumb / 2 - parts.track.GetRight()) < .001f &&
                                    parts.ProgressAt(parts.track.X) == 0 && parts.ProgressAt(parts.track.GetRight()) == 1 &&
                                    std::abs(parts.ProgressAt(parts.ThumbCenter(.37f)) - .37f) < .001f,
                                    "all slider thumbs stay within the track and invert pointer travel");
                            Check((item.control == ResetSettings || item.rect.Width == zoom.items[1].rect.Width) && item.rect.Height == zoom.rowHeight &&
                                item.rect.Y >= layout.viewport.Y - .001f &&
                                item.rect.GetBottom() <= layout.viewport.GetBottom() + .001f,
                                "whole-row offsets display complete, equally sized rows");
                        }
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
                Check(at(.2f) == 0xff00baff && at(.8f) == 0xffa1a1a1 && at(.5f) == 0xff00baff,
                    "progress and thumb use the same accent with a grey remaining track");
                const auto& thumb = layout.scrollThumb;
                Check(pixel(thumb.X + thumb.Width / 2, thumb.Y + thumb.Height / 2) == 0xffffffff &&
                    thumb.Width >= 4 && thumb.X > layout.viewport.GetRight(), "thick white scrollbar in its own gutter");
                if (width >= 1280)
                {
                    const float x = track.X + track.Width / 2, y = track.Y + track.Height / 2;
                    Check(pixel(x + parts.thumb * .41f, y + parts.thumb * .41f) != 0xff00baff &&
                        pixel(x, y + parts.thumb * .4f) == 0xff00baff, "accent slider thumb has a circular edge");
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
                                if (color == 0xff00baff) firstCyan = (std::min)(firstCyan, i);
                            }
                        Check(firstWhite < width && firstCyan == width, "disabled and independent settings use white labels");
                        Check(std::abs(firstWhite - label.X - label.Height * (26.5f / 82)) < 3,
                            "settings labels have cap-height left padding");
                    }
                }
                const auto& value = parts.value;
                const auto box = pixel(value.X + value.Width * .12f, value.Y + value.Height / 2);
                Check((box >> 24) >= 197 && (box >> 24) <= 199, "20 percent value fill over the row");
            }
            if (page == Page::Nametag)
            {
                const auto toggle = RowParts(layout.items[1].rect, MenuNametagHud).toggle;
                const int y = int(toggle.Y + toggle.Height / 2);
                const int x = int(toggle.X + toggle.Height / 2);
                const int other = int(toggle.GetRight() - toggle.Height / 3);
                Gdiplus::Color left, right;
                bitmap.GetPixel(x, y, &left);
                bitmap.GetPixel(other, y, &right);
                Check(toggle.Height == toggle.Width && left.GetR() < 100 && right.GetR() < 100, "grey inactive square");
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
                Check(middle.GetB() > 83 && middle.GetB() < 255 && left.GetValue() == middle.GetValue(), "stationary square blends toward cyan");
                switches.Sample(view, 230);
                Check(painter.Draw(bitmap, layout, view), "draw enabled Nametag switch");
                bitmap.GetPixel(x, y, &left);
                bitmap.GetPixel(other, y, &right);
                Check(left.GetValue() == 0xff00baff && right.GetValue() == left.GetValue(),
                    "solid cyan enabled square");
            }
            if (page == Page::Home)
            {
                if (*titlePath) CheckTitles(layout, width, pixels);
                auto enabled = view;
                enabled.enabled[MenuZoom] = true;
                enabled.mainColor = 0xff8800;
                Check(painter.Draw(bitmap, layout, enabled), "draw enabled Home module with a custom accent");
                const auto& tile = layout.Find(MenuZoom)->rect;
                Gdiplus::Color square;
                bitmap.GetPixel(int(tile.GetRight() - tile.Height * .5f), int(tile.Y + tile.Height * .5f), &square);
                bool accentTitle = false;
                for (int y = int(tile.Y); y < tile.GetBottom(); ++y)
                    for (int x = int(tile.X); x < tile.X + tile.Width / 2; ++x)
                    {
                        const auto pixel = pixels.data() + (size_t(y) * width + x) * 4;
                        accentTitle |= pixel[0] == 0 && pixel[1] == 136 && pixel[2] == 255 && pixel[3] == 255;
                    }
                Check(square.GetValue() == 0xffff8800 && accentTitle, "module title and square match custom Main Color");
                Check(painter.Draw(bitmap, layout, view), "restore disabled Home bitmap");
            }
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
                        baseline.begin() + start), "scroll leaves the header, avatar and panel stationary");
                }
                if (longList)
                {
                    Check(scrolled.Hit(area.X + 2, area.Y - 1) == -1, "hidden part of a row rejects clicks");
                    const Layout end(width, height, view.navigation, static_cast<float>(layout.maxScroll));
                    Check(end.items.back().control == ResetSettings &&
                        std::abs(end.items.back().rect.GetBottom() - area.GetBottom()) < .01f,
                        "last setting is fully visible at the scroll limit");
                }
            }
            view.navigation.Move(1, 0);
            if (page == Page::General)
                Check(view.navigation.Selected() == OpenKey && layout.items.back().control == ResetSettings,
                    "the selection comparison exercises the visible menu shortcut");
            Check(painter.Draw(bitmap, layout, view) && pixels == baseline,
                "changing selection adds no outlines or other marks");
            const auto panel = layout.panel;
            if (page == Page::Home) CheckFalloff(bitmap, panel);
            const auto row = layout.items[1].rect;
            Gdiplus::Color outside, fill, control;
            Check(bitmap.GetPixel(0, 0, &outside) == Gdiplus::Ok && outside.GetA() == 0,
                "menu bitmap is transparent outside the panel and glow");
            Check(bitmap.GetPixel(static_cast<int>(panel.X + panel.Width * .85f),
                static_cast<int>(panel.Y + panel.Height / 5), &fill) == Gdiplus::Ok &&
                fill.GetA() == 0,
                "the center of the panel has no fill");
            Check(bitmap.GetPixel(static_cast<int>(row.X + row.Height * .24f), static_cast<int>(row.Y + row.Height / 2),
                &control) == Gdiplus::Ok && std::abs(int(control.GetA()) - 184) <= 1 &&
                control.GetR() <= 13 && control.GetG() <= 13 && control.GetB() <= 16,
                "the black control at 72 percent opacity is composited over the panel");
            const auto portrait = layout.items.front().rect;
            int blended = 0;
            for (int x = int(portrait.X); x < portrait.GetRight(); ++x)
                for (int y = int(portrait.Y); y < portrait.GetBottom(); ++y)
                {
                    Gdiplus::Color pixel;
                    bitmap.GetPixel(x, y, &pixel);
                    if (pixel.GetA() > 40 && pixel.GetA() < 255) ++blended;
                }
            if (page == Page::Home)
                Check(blended > portrait.Width, "the circular portrait has antialiased edge coverage");
            for (int y = int(std::ceil(layout.viewport.GetBottom())) + 1; y < panel.GetBottom() - panel.Width * .035f; ++y)
                Check(pixels[(y * width + width / 2) * 4 + 3] == 0, "the bottom margin contains no status text");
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
