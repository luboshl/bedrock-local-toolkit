#pragma once

#include "TabList.h"
#include <objidl.h>
#include <gdiplus.h>

namespace tablist
{
    inline std::shared_ptr<Frame> Paint(const List& list, const Settings& settings,
        const Gdiplus::FontFamily* font, int width, int height)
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
        const float scale = (std::min)({height * settings.scale / 144000.f, width * .98f / w,
            height * .98f / h, 4096.f / w, 2160.f / h});
        auto frame = std::make_shared<Frame>();
        frame->width = UINT(std::ceil(w * scale));
        frame->height = UINT(std::ceil(h * scale));
        frame->screenWidth = width;
        frame->screenHeight = height;
        frame->x = MulDiv(width - int(frame->width), settings.x, 100);
        frame->y = MulDiv(height - int(frame->height), settings.y, 100);
        frame->key = settings.key;
        frame->pixels.resize(frame->width * frame->height * 4);
        Bitmap bitmap(frame->width, frame->height, frame->width * 4, PixelFormat32bppPARGB, frame->pixels.data());
        Graphics canvas(&bitmap);
        if (canvas.Clear(Color(BYTE(MulDiv(settings.opacity, 255, 100)), 0, 0, 0)) != Ok ||
            canvas.ScaleTransform(scale, scale) != Ok) return {};
        SolidBrush cyan(Color(255,0,204,255)), white(Color(255,255,255,255));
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
            const auto factor = (std::min)({size / cap.Height, available / ink.Width, 1.35f * size / ink.Height});
            const float left = centered ? x - ink.Width * factor / 2 : x;
            Matrix move(factor, 0, 0, factor, left - ink.X * factor, centerY - (cap.Y + cap.Height / 2) * factor);
            path.Transform(&move);
            canvas.FillPath(&brush, &path);
            return left;
        };
        canvas.SetSmoothingMode(SmoothingModeAntiAlias);
        if (showTitle) label(list.title, w/2, 16 + 19.5f*text, 35*text, w-32, cyan, true);
        if (settings.count)
        {
            const float center = top - 31*text;
            const float left = label(std::to_wstring(list.count), w/2 + 11*text, center, 18*text, w-44, white, true);
            canvas.FillEllipse(&white, left-18*text, center-9*text, 9*text, 9*text);
            canvas.FillPie(&white, left-22*text, center+text, 17*text, 16*text, 180.f, 180.f);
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
                canvas.DrawImage(&face, RectF(x, y-avatar/2, avatar, avatar), 0.f, 0.f, 8.f, 8.f, UnitPixel);
                canvas.SetPixelOffsetMode(PixelOffsetModeDefault);
            }
            label(player.name, x + indent, y, 17 * text, column-indent-22, player.local ? cyan : white, false);
        }
        return canvas.GetLastStatus() == Ok ? frame : nullptr;
    }
}
