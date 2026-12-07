#pragma once

#include "ClientMenu.h"
#include <objidl.h>
#include <gdiplus.h>
#include <memory>
#include <string>
#pragma comment(lib, "gdiplus.lib")

namespace clientmenu
{
    struct Item
    {
        Control control;
        Gdiplus::RectF rect;
        int index;
    };

    struct Layout
    {
        Gdiplus::RectF panel;
        std::vector<Item> items;
        float fontSize;
        Gdiplus::RectF footer;
        int firstRow = 0;
        int visibleRows = 0;

        Layout(int width, int height, const Navigation& nav, int scroll = -1)
        {
            using Gdiplus::RectF;
            const float w = (std::min)(width * .96f, (std::max)(width * .61f, 460.f));
            const float h = (std::min)(height * .96f, (std::max)(height * .60f, 320.f));
            panel = RectF((width - w) / 2, (height - h) / 2, w, h);
            const float gap = (std::min)(w / 65, h / 40);
            const float diameter = (std::min)(h / 4, w / 5);
            items.push_back({Avatar, RectF((width - diameter) / 2, panel.Y + gap, diameter, diameter), 0});
            const float left = panel.X + gap * 2;
            const float top = panel.Y + diameter + gap * 3;
            const float inner = w - gap * 4;
            fontSize = (std::max)(9.f, (std::min)(w / 40, h / 24));
            footer = RectF(left, panel.GetBottom() - fontSize * 1.7f - gap, inner, fontSize * 1.7f);
            const auto& controls = Controls(nav.page);
            const int count = static_cast<int>(controls.size()) - 1;
            const int columns = nav.page == Page::Home ? 3 : nav.page == Page::General ? 2 : 1;
            const int rows = (count + columns - 1) / columns;
            const float bottom = footer.Y - gap;
            visibleRows = std::clamp(int((bottom - top + gap) / (24.f + gap)), 1, rows);
            if (nav.page == Page::Home) visibleRows = rows;
            firstRow = std::clamp(scroll < 0 ? (nav.index - 1) / columns - visibleRows + 1 : scroll, 0, rows - visibleRows);
            const float cellHeight = (std::min)((bottom - top - gap * (visibleRows - 1)) / visibleRows,
                nav.page == Page::Home ? h : h / 8) * (nav.page == Page::Home ? .92f : 1.f);
            const float cellWidth = (inner - gap * (columns - 1)) / columns;
            for (int i = firstRow * columns; i < (std::min)(count, (firstRow + visibleRows) * columns); ++i)
                items.push_back({controls[i + 1], RectF(left + (i % columns) * (cellWidth + gap),
                    top + (i / columns - firstRow) * (cellHeight + gap), controls[i + 1] == BlurStrength ? inner : cellWidth, cellHeight), i + 1});
        }

        // The General slider shares these endpoints for painting and pointer input.
        static Gdiplus::RectF BlurTrack(const Gdiplus::RectF& row)
        {
            return {row.X + row.Width * .55f, row.Y + row.Height * .5f,
                row.Width * .35f, (std::max)(2.f, row.Height * .08f)};
        }

        static int BlurAt(const Gdiplus::RectF& row, float x)
        {
            const auto track = BlurTrack(row);
            return int(std::lround(std::clamp((x - track.X) / track.Width, 0.f, 1.f) * kMaxBlur));
        }

        int Hit(float x, float y) const
        {
            for (int i = 0; i < static_cast<int>(items.size()); ++i)
            {
                const auto& rect = items[i].rect;
                if (!rect.Contains(x, y)) continue;
                if (items[i].control == OpenKey || items[i].control == CloseKeys) return -1;
                if (items[i].control == Avatar)
                {
                    const float dx = (x - rect.X) / rect.Width - .5f;
                    const float dy = (y - rect.Y) / rect.Height - .5f;
                    if (dx * dx + dy * dy > .25f) return -1;
                }
                return items[i].index;
            }
            return -1;
        }

        bool OverSettingsList(Page page, float x, float y) const
        {
            if (page == Page::Home || items.size() <= 1) return false;
            auto bounds = items[1].rect;
            for (size_t i = 2; i < items.size(); ++i)
                Gdiplus::RectF::Union(bounds, bounds, items[i].rect);
            return bounds.Contains(x, y);
        }
    };

    struct View
    {
        Navigation navigation;
        int pressed = -1;
        int blur = kDefaultBlur;
        std::wstring feedback;
        std::wstring values[BlurStrength + 1];
        bool enabled[BlurStrength + 1]{};
    };

    class Painter
    {
    public:
        bool Start(const std::wstring& avatarFile, const std::wstring& fontPath, const std::wstring& titlePath = {})
        {
            Gdiplus::GdiplusStartupInput options;
            if (Gdiplus::GdiplusStartup(&token_, &options, nullptr) != Gdiplus::Ok) return false;
            avatar_ = std::make_unique<Gdiplus::Bitmap>(avatarFile.c_str());
            family_ = std::make_unique<Gdiplus::FontFamily>(L"Minecraftia");
            if (!family_->IsAvailable())
            {
                privateFonts_ = std::make_unique<Gdiplus::PrivateFontCollection>();
                if (privateFonts_->AddFontFile(fontPath.c_str()) != Gdiplus::Ok) return false;
                family_ = std::make_unique<Gdiplus::FontFamily>(L"Mojangles", privateFonts_.get());
            }
            if (!titlePath.empty())
            {
                titleFonts_ = std::make_unique<Gdiplus::PrivateFontCollection>();
                titleFamily_ = std::make_unique<Gdiplus::FontFamily>();
                INT count = 0;
                if (titleFonts_->AddFontFile(titlePath.c_str()) != Gdiplus::Ok ||
                    titleFonts_->GetFamilies(1, titleFamily_.get(), &count) != Gdiplus::Ok || count != 1 ||
                    !titleFamily_->IsAvailable()) titleFamily_.reset();
            }
            return ready_ = family_->IsAvailable() && avatar_->GetLastStatus() == Gdiplus::Ok;
        }

        void Stop()
        {
            ready_ = false;
            family_.reset();
            privateFonts_.reset();
            titleFamily_.reset();
            titleFonts_.reset();
            avatar_.reset();
            if (token_) Gdiplus::GdiplusShutdown(token_);
            token_ = 0;
        }

        bool Ready() const { return ready_; }

        void Draw(Gdiplus::Graphics& graphics, const Layout& layout, const View& view) const
        {
            using namespace Gdiplus;
            if (!ready_) return;
            graphics.SetSmoothingMode(SmoothingModeAntiAlias);
            graphics.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            const auto& panel = layout.panel;
            const float radius = (std::min)(panel.Width, panel.Height) * .052f;
            auto roundedPath = [](GraphicsPath& path, RectF bounds, float r)
            {
                r = (std::min)(r, (std::min)(bounds.Width, bounds.Height) / 2);
                path.AddArc(bounds.X, bounds.Y, r*2, r*2, 180, 90);
                path.AddArc(bounds.GetRight()-r*2, bounds.Y, r*2, r*2, 270, 90);
                path.AddArc(bounds.GetRight()-r*2, bounds.GetBottom()-r*2, r*2, r*2, 0, 90);
                path.AddArc(bounds.X, bounds.GetBottom()-r*2, r*2, r*2, 90, 90);
                path.CloseFigure();
            };
            auto box = [&](RectF bounds, float r, Color fill)
            {
                GraphicsPath path;
                roundedPath(path, bounds, r);
                SolidBrush brush(fill);
                graphics.FillPath(&brush, &path);
            };
            // Shadows surround the panel without changing its fill opacity.
            GraphicsPath panelPath;
            roundedPath(panelPath, panel, radius);
            const auto shadowClip = graphics.Save();
            graphics.SetClip(&panelPath, CombineModeExclude);
            for (int offset = 4; offset > 0; --offset)
            {
                RectF shadow = panel;
                shadow.Inflate(radius * offset / 20, radius * offset / 20);
                box(shadow, radius, Color(static_cast<BYTE>(7 + offset * 2),0,0,0));
            }
            for (int offset = 5; offset > 0; --offset)
            {
                RectF shadow = panel;
                shadow.Inflate(radius * offset / 18, radius * offset / 18);
                shadow.Y += radius * offset / 4;
                box(shadow, radius, Color(static_cast<BYTE>(5 + offset * 2),0,0,0));
            }
            graphics.Restore(shadowClip);
            box(panel, radius, Color(51,255,255,255));
            const Color cyan(255,0,204,255), white(255,255,255,255);
            auto text = [&](const std::wstring& value, RectF rect, float size, StringAlignment align, Color color,
                const FontFamily* family = nullptr)
            {
                Font font(family ? family : family_.get(), size, FontStyleRegular, UnitPixel);
                StringFormat format;
                format.SetAlignment(align);
                format.SetLineAlignment(StringAlignmentCenter);
                format.SetTrimming(StringTrimmingEllipsisCharacter);
                SolidBrush brush(color);
                graphics.DrawString(value.c_str(), -1, &font, rect, &format, &brush);
            };
            for (const auto& item : layout.items)
            {
                RectF rect = item.rect;
                if (item.control == Avatar)
                {
                    TextureBrush portrait(avatar_.get(), WrapModeClamp);
                    Matrix transform(rect.Width / avatar_->GetWidth(), 0, 0,
                        rect.Height / avatar_->GetHeight(), rect.X, rect.Y);
                    portrait.SetTransform(&transform);
                    graphics.FillEllipse(&portrait, rect);
                    continue;
                }
                if (view.pressed == item.control)
                    rect.Inflate(-rect.Width * .012f, -rect.Height * .025f);
                box(rect, radius * .55f, Color(191,0,0,0));
                if (item.control == BlurStrength)
                {
                    auto label = rect;
                    label.X += layout.fontSize * .38f;
                    label.Width *= .51f;
                    text(Label(BlurStrength), label, layout.fontSize, StringAlignmentNear, cyan);
                    const auto track = Layout::BlurTrack(rect);
                    SolidBrush rail(white), thumb(cyan);
                    graphics.FillRectangle(&rail, track);
                    const float x = track.X + track.Width * view.blur / kMaxBlur;
                    const float r = (std::min)(rect.Height * .19f, layout.fontSize * .5f);
                    graphics.FillEllipse(&thumb, x-r, track.Y + track.Height/2-r, 2*r, 2*r);
                    auto value = rect;
                    value.Width *= .09f;
                    value.X = rect.GetRight() - value.Width;
                    text(std::to_wstring(view.blur), value, layout.fontSize, StringAlignmentCenter, white);
                    continue;
                }
                rect.Inflate(-layout.fontSize * .38f, 0);
                if (view.navigation.page == Page::Home)
                {
                    const auto& status = view.values[item.control];
                    // Center the visible glyph bounds, including any wrapped title lines.
                    StringFormat centered;
                    centered.SetAlignment(StringAlignmentCenter);
                    GraphicsPath title, detail;
                    const RectF area(0, 0, rect.Width, rect.Height * 3);
                    title.AddString(Label(item.control), -1, titleFamily_ ? titleFamily_.get() : family_.get(),
                        FontStyleRegular, layout.fontSize * 1.45f, area, &centered);
                    RectF ink, detailInk{};
                    title.GetBounds(&ink);
                    float gap = 0;
                    if (!status.empty())
                    {
                        detail.AddString(status.c_str(), -1, family_.get(), FontStyleRegular, layout.fontSize,
                            area, &centered);
                        detail.GetBounds(&detailInk);
                        gap = layout.fontSize * .35f;
                    }
                    const float block = ink.Height + gap + detailInk.Height;
                    const float scale = (std::min)(1.f, rect.Height * .9f / (std::max)(1.f, block));
                    const float top = rect.Y + (rect.Height - block * scale) / 2;
                    SolidBrush brush(view.enabled[item.control] ? cyan : white);
                    auto line = [&](GraphicsPath& path, RectF bounds, float y)
                    {
                        Matrix position(scale, 0, 0, scale,
                            rect.X + (rect.Width - bounds.Width * scale) / 2 - bounds.X * scale,
                            y - bounds.Y * scale);
                        path.Transform(&position);
                        graphics.FillPath(&brush, &path);
                    };
                    line(title, ink, top);
                    if (!status.empty()) line(detail, detailInk, top + (ink.Height + gap) * scale);
                }
                else
                {
                    const float size = (std::min)(layout.fontSize, rect.Height * .62f);
                    auto label = rect;
                    label.Width *= .74f;
                    const std::wstring fullLabel = Label(item.control);
                    const auto parenthesis = fullLabel.find(L'(');
                    if (parenthesis == std::wstring::npos)
                        text(fullLabel, label, size, StringAlignmentNear, cyan);
                    else
                    {
                        const std::wstring name = fullLabel.substr(0, parenthesis);
                        const std::wstring detail = fullLabel.substr(parenthesis);
                        Font labelFont(family_.get(), size, FontStyleRegular, UnitPixel);
                        RectF measured;
                        graphics.MeasureString(name.c_str(), -1, &labelFont, PointF(0, 0), &measured);
                        auto nameRect = label;
                        nameRect.Width = measured.Width + 1;
                        auto detailRect = label;
                        detailRect.X += nameRect.Width;
                        detailRect.Width -= nameRect.Width;
                        text(name, nameRect, size, StringAlignmentNear, cyan);
                        text(detail, detailRect, size, StringAlignmentNear, white);
                    }
                    auto value = rect;
                    value.X += label.Width;
                    value.Width -= label.Width;
                    text(view.values[item.control], value, size, StringAlignmentFar, white);
                }
            }
            text(view.feedback, layout.footer, layout.fontSize, StringAlignmentCenter, cyan);
        }

    private:
        ULONG_PTR token_{};
        bool ready_ = false;
        std::unique_ptr<Gdiplus::Bitmap> avatar_;
        std::unique_ptr<Gdiplus::PrivateFontCollection> privateFonts_;
        std::unique_ptr<Gdiplus::PrivateFontCollection> titleFonts_;
        std::unique_ptr<Gdiplus::FontFamily> titleFamily_;
        std::unique_ptr<Gdiplus::FontFamily> family_;
    };
}
