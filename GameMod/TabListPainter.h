#pragma once

#include "TabList.h"
#include "ClientMenu.h"
#include <objidl.h>
#include <gdiplus.h>
#include <iterator>

namespace tablist
{
    inline std::shared_ptr<Frame> Paint(const List& list, const Settings& settings,
        const Gdiplus::FontFamily* font, int width, int height,
        unsigned mainColor = clientmenu::kDefaultMainColor, int previewWidth = 0)
    {
        using namespace Gdiplus;
        if (!font || list.players.empty() || list.players.size() > 64 ||
            width < 100 || height < 100 || width > 16384 || height > 16384) return {};
        const Grid grid(int(list.players.size()), settings.rows);
        const float text = settings.text / 24.f;
        const float avatar = settings.avatars ? float(settings.avatar) : 0;
        const float indent = settings.avatars ? avatar + 8 : 0;
        const float line = (std::max)(avatar, text * 26);
        const float pitch = line + 13.7f;
        const float column = (grid.columns == 1 ? 255.f : 231.f) * text + indent;
        const float w = column * grid.columns + (grid.columns == 1 ? 32 : 12);
        const bool showTitle = settings.title && !list.title.empty();
        const float top = 16 + (showTitle ? 56 * text : 0) + (settings.count ? 42 * text : 0);
        const float h = top + (grid.rows - 1) * pitch + line + 14;
        const float scale = (std::min)({height * settings.scale / 144000.f, (previewWidth ? previewWidth : width) * .98f / w,
            height * .98f / h, 4096.f / w, 2160.f / h});
        auto frame = std::make_shared<Frame>();
        frame->width = UINT(std::ceil(w * scale));
        frame->height = UINT(std::ceil(h * scale));
        frame->screenWidth = width;
        frame->screenHeight = height;
        frame->x = MulDiv(width - int(frame->width), settings.x, 100);
        frame->y = MulDiv(height - int(frame->height), settings.y, 100);
        frame->key = settings.key;
        frame->blur = settings.blur;
        if (previewWidth)
        {
            // Keep the sample beside the settings so no slider is obscured.
            frame->x = MulDiv(previewWidth - int(frame->width), settings.x, 100);
            if (settings.x >= 50) frame->x += width - previewWidth;
        }
        frame->pixels.resize(frame->width * frame->height * 4);
        Bitmap bitmap(frame->width, frame->height, frame->width * 4, PixelFormat32bppPARGB, frame->pixels.data());
        Graphics canvas(&bitmap);
        if (canvas.Clear(Color(BYTE(MulDiv(settings.opacity, 255, 100)), 0, 0, 0)) != Ok) return {};
        SolidBrush accent(Color(0xff000000u | mainColor)), white(Color(255,255,255,255));
        const auto snap = [scale](float value) { return std::round(value * scale); };
        GraphicsPath capital;
        RectF cap;
        if (capital.AddString(L"H", 1, font, FontStyleRegular, 100, PointF(), nullptr) != Ok ||
            capital.GetBounds(&cap) != Ok || cap.Height <= 0) return {};
        const auto label = [&](const std::wstring& value, float x, float centerY,
            float size, float available, SolidBrush& brush, bool centered)
        {
            GraphicsPath path;
            RectF ink;
            if (path.AddString(value.c_str(), -1, font, FontStyleRegular, 100, PointF(), nullptr) != Ok ||
                path.GetBounds(&ink) != Ok || ink.Width <= 0 || ink.Height <= 0) return 0.f;
            // Rasterize directly at the final device size. Snap the ink
            // origin and common capital line after fitting the glyph run.
            const auto factor = (std::min)({(std::max)(1.f, snap(size)) / cap.Height,
                available * scale / ink.Width, 1.35f * size * scale / ink.Height});
            const float left = std::round(x * scale - (centered ? ink.Width * factor / 2 : 0));
            const float topEdge = std::round(centerY * scale - cap.Height * factor / 2);
            Matrix move(factor, 0, 0, factor, left - ink.X * factor, topEdge - cap.Y * factor);
            path.Transform(&move);
            canvas.SetSmoothingMode(cap.Height * factor >= 7 ? SmoothingModeNone : SmoothingModeAntiAlias);
            canvas.FillPath(&brush, &path);
            return left;
        };
        canvas.SetSmoothingMode(SmoothingModeAntiAlias);
        if (showTitle) label(list.title, w/2, 16 + 19.5f*text, 35*text, w-32, accent, true);
        if (settings.count)
        {
            const float center = top - 31*text;
            const float left = label(std::to_wstring(list.count), w/2 + 11*text, center, 18*text, w-44, white, true);
            canvas.SetSmoothingMode(SmoothingModeAntiAlias);
            canvas.FillEllipse(&white, left-snap(18*text), snap(center-9*text), snap(9*text), snap(9*text));
            canvas.FillPie(&white, left-snap(22*text), snap(center+text), snap(17*text), snap(16*text), 180.f, 180.f);
        }
        for (int i = 0; i < int(list.players.size()); ++i)
        {
            const auto& player = list.players[i];
            const float x = (grid.columns == 1 ? 16.f : 20.f) + (i / grid.rows) * column;
            const float y = top + (i % grid.rows) * pitch + line / 2;
            if (settings.avatars && player.face[0])
            {
                auto pixels = player.face;
                Bitmap face(8, 8, 32, PixelFormat32bppARGB, reinterpret_cast<BYTE*>(pixels.data()));
                canvas.SetInterpolationMode(InterpolationModeNearestNeighbor);
                canvas.SetPixelOffsetMode(PixelOffsetModeHalf);
                canvas.DrawImage(&face, RectF(snap(x), snap(y-avatar/2), snap(avatar), snap(avatar)), 0.f, 0.f, 8.f, 8.f, UnitPixel);
                canvas.SetPixelOffsetMode(PixelOffsetModeDefault);
            }
            label(player.name, x + indent, y, 17 * text, column-indent-22, player.local ? accent : white, false);
        }
        return canvas.GetLastStatus() == Ok ? frame : nullptr;
    }

    inline std::shared_ptr<Frame> Preview(const Settings& settings, const Gdiplus::FontFamily* font,
        int width, int height, unsigned mainColor, float margin)
    {
        if (margin < 2) return {};
        List list;
        list.title = L"Example world";
        constexpr const wchar_t* names[] = {L"You", L"Pine_Kite", L"Orchid", L"Cloud", L"Rook",
            L"Frostbyte", L"Oak", L"Starling"};
        constexpr uint32_t hair[] = {0xff633b20, 0xff30252e, 0xff241d20, 0xffcf8461, 0xffe0bc88};
        for (size_t i = 0; i < std::size(names); ++i)
        {
            auto& player = list.players.emplace_back();
            player.local = i == 0;
            player.name = names[i];
            player.face.fill(0xffffcfab - uint32_t(i % 4) * 0x00151512);
            const auto color = hair[i % std::size(hair)];
            std::fill_n(player.face.begin(), 16, color);
            for (int n : {16,17,23,24,31}) player.face[n] = color;
            for (int n : {33,38}) player.face[n] = 0xffffffff;
            for (int n : {34,37}) player.face[n] = hair[(i+2) % std::size(hair)];
            player.face[51] = player.face[52] = 0xffae6556;
        }
        list.count = list.players.size();
        return Paint(list, settings, font, width, height, mainColor, int(margin));
    }
}
