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
        for (const auto& item : home.items)
            if (item.control != Avatar)
                Check(item.rect.Height > 0 && item.rect.GetBottom() <= home.footer.Y,
                    "Home tiles leave room for feedback");
    }
    for (const auto page : {Page::Home, Page::General, Page::Zoom, Page::Nametag, Page::Fps})
    {
        nav.Show(page);
        Layout compact(480, 320, nav);
        for (const auto& item : compact.items)
        {
            const auto rect = item.rect;
            Check(rect.Width > 0 && rect.Height > 0 && compact.panel.Contains(rect), "small window bounds");
            const int index = compact.Hit(rect.X + rect.Width/2, rect.Y + rect.Height/2);
            if (item.control == OpenKey || item.control == CloseKeys)
                Check(index == -1, "fixed shortcuts are read-only");
            else
                Check(index >= 0 && Controls(page)[index] == item.control, "hit test matches displayed control");
        }
    }
    nav.Show(Page::Zoom);
    Layout first(320, 200, nav);
    Layout last(320, 200, nav, 100);
    Check(first.visibleRows < 8 && last.firstRow > 0 && last.items.back().control == MenuSmoothingStrength,
        "scroll reveals the last setting when rows overflow");
    nav.index = 8;
    Layout focused(320, 200, nav);
    Check(focused.items.back().control == nav.Selected(), "keyboard focus scrolls into view");
    nav.Show(Page::Home);
    Check(nav.OpenSettings() && nav.page == Page::Zoom, "open Zoom settings");
    nav.Move(0, -1);
    Check(nav.Selected() == Avatar, "keyboard path to Home");
    nav.Show(Page::Home);
    nav.Move(0, 1);
    Check(nav.Selected() == MenuFps && nav.OpenSettings() && nav.page == Page::Fps, "Home grid navigation");
}

void TestSurface(const wchar_t* avatarPath, const wchar_t* fontPath)
{
    Painter painter;
    Check(painter.Start(avatarPath, fontPath), "load avatar and game font");
    for (const int width : {640, 1280})
    {
        const int height = width * 9 / 16;
        Gdiplus::Bitmap bitmap(width, height, PixelFormat32bppPARGB);
        View view;
        for (Page page : {Page::Home, Page::Zoom, Page::Nametag, Page::Fps, Page::General})
        {
            view.navigation.Show(page);
            {
                Gdiplus::Graphics graphics(&bitmap);
                graphics.Clear(Gdiplus::Color(1, 0, 0, 0));
                painter.Draw(graphics, Layout(width, height, view.navigation), view);
            }
            Gdiplus::Color outside, center;
            Check(bitmap.GetPixel(0, 0, &outside) == Gdiplus::Ok && outside.GetA() == 1,
                "outside panel remains visually transparent and receives pointer input");
            Check(bitmap.GetPixel(width / 2, height / 2, &center) == Gdiplus::Ok && center.GetA() > 1,
                "panel is visible on every page");
            if (page == Page::Home)
            {
                const Layout layout(width, height, view.navigation);
                Gdiplus::Bitmap withFeedback(width, height, PixelFormat32bppPARGB);
                view.feedback = L"Could not save bedrock-toolkit.ini";
                {
                    Gdiplus::Graphics graphics(&withFeedback);
                    graphics.Clear(Gdiplus::Color(1, 0, 0, 0));
                    painter.Draw(graphics, layout, view);
                }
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
        if (argc == 3) TestSurface(argv[1], argv[2]);
        std::puts(argc == 3 ? "Client Menu layout and window rendering tests passed." :
            "Client Menu layout tests passed. window rendering skipped (game font unavailable).");
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "Client Menu test failed: %s\n", error.what());
        return 1;
    }
}
