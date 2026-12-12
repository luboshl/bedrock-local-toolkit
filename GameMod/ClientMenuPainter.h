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
        Gdiplus::RectF title;
        Gdiplus::RectF viewport;
        Gdiplus::RectF scrollThumb;
        float scroll = 0; // Wheel units, with WHEEL_DELTA units per row.
        int maxScroll = 0;
        float rowHeight = 0;
        float rowPitch = 0;
        int columns;

        Layout(int width, int height, const Navigation& nav, float requestedScroll = 0)
        {
            using Gdiplus::RectF;
            // Reserve 4% on each side for the glow and 6% below for the longer shadow.
            const float w = (std::min)(width * .92f, (std::max)(width * .61f, 460.f));
            const float h = (std::min)(height * .88f, (std::max)(height * .60f, 320.f));
            panel = RectF((width - w) / 2, (height - h) / 2, w, h);
            const float gap = (std::min)(w / 65, h / 40);
            const float diameter = (std::min)(h / 4, w / 5);
            items.push_back({Avatar, RectF((width - diameter) / 2, panel.Y + gap, diameter, diameter), 0});
            fontSize = (std::max)(9.f, (std::min)(w / 40, h / 24));
            const float inset = (std::max)(gap * 2, fontSize * 1.1f);
            const float left = panel.X + inset;
            float top = panel.Y + diameter + gap * 3;
            const float inner = w - inset * 2;
            if (nav.page != Page::Home)
            {
                title = RectF(left, top - gap, inner, fontSize * 1.8f);
                top = title.GetBottom() + gap;
            }
            footer = RectF(left, panel.GetBottom() - inset, inner, inset);
            const auto& controls = Controls(nav.page);
            const int count = static_cast<int>(controls.size()) - 1;
            columns = nav.page == Page::Home ? 3 : nav.page == Page::General ? 2 : 1;
            const int rows = (count + columns - 1) / columns;
            viewport = RectF(left, top, inner, footer.Y - top);
            const float fitHeight = (viewport.Height - gap * (rows - 1)) / rows;
            const float preferredHeight = (std::min)((std::max)(24.f, fontSize * 2.f), viewport.Height);
            rowHeight = nav.page == Page::Home ? fitHeight : (std::max)(preferredHeight, fitHeight);
            rowPitch = rowHeight + gap;
            if (nav.page != Page::Home && fitHeight > preferredHeight)
            {
                rowHeight = (std::min)(fitHeight, (std::max)(preferredHeight, h / 8));
                rowPitch = rowHeight + gap;
                const float unused = (fitHeight - rowHeight) * rows;
                const float shift = unused / 2;
                panel.Y += shift;
                panel.Height -= unused;
                items.front().rect.Y += shift;
                title.Y += shift;
                top += shift;
                viewport.Y = top;
                viewport.Height -= unused;
                footer.Y -= shift;
            }
            const float contentHeight = rows * rowPitch - gap;
            const float overflow = (std::max)(0.f, contentHeight - viewport.Height);
            maxScroll = int(std::ceil(overflow / rowPitch * WHEEL_DELTA - .001f));
            scroll = std::clamp(requestedScroll, 0.f, static_cast<float>(maxScroll));
            const float offset = (std::min)(overflow, scroll * rowPitch / WHEEL_DELTA);
            if (maxScroll > 0)
            {
                const float thumbWidth = (std::max)(2.f, gap * .4f);
                const float thumbHeight = viewport.Height * viewport.Height / contentHeight;
                const float thumbTop = viewport.Y + (viewport.Height - thumbHeight) * offset / overflow;
                scrollThumb = RectF(viewport.GetRight() + (inset - thumbWidth) / 2, thumbTop, thumbWidth, thumbHeight);
            }
            const float cellWidth = (inner - gap * (columns - 1)) / columns;
            for (int i = 0; i < count; ++i)
            {
                const auto control = controls[i + 1];
                const float x = left + (i % columns) * (cellWidth + gap);
                const float y = top + (i / columns) * rowPitch - offset;
                if (y + rowHeight <= viewport.Y + .001f || y >= viewport.GetBottom() - .001f)
                    continue;
                items.push_back({control, RectF(x, y, control == BlurStrength ? inner : cellWidth, rowHeight), i + 1});
            }
        }

        int ScrollToIndex(int index) const
        {
            if (index == 0) return static_cast<int>(std::lround(scroll));
            const int row = (index - 1) / columns;
            const float hidden = row * rowPitch + rowHeight - viewport.Height;
            const int bottom = std::clamp(int(std::ceil(hidden / rowPitch * WHEEL_DELTA)), 0, maxScroll);
            const int top = (std::min)(row * WHEEL_DELTA, maxScroll);
            return std::clamp(static_cast<int>(std::lround(scroll)), bottom, top);
        }

        float ScrollWheel(int delta, float x, float y, float target) const
        {
            return viewport.Contains(x, y)
                ? std::clamp(target - delta, 0.f, static_cast<float>(maxScroll)) : target;
        }

        // The General slider shares these endpoints for painting and pointer input.
        static Gdiplus::RectF BlurTrack(const Gdiplus::RectF& row)
        {
            const float height = (std::max)(2.f, row.Height * .08f);
            return {row.X + row.Width * .55f, row.Y + (row.Height - height) / 2,
                row.Width * .35f, height};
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
                if (items[i].control != Avatar && !viewport.Contains(x, y)) continue;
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

        bool Draw(Gdiplus::Bitmap& target, const Layout& layout, const View& view) const
        {
            using namespace Gdiplus;
            if (!ready_) return false;
            const auto& panel = layout.panel;
            const float radius = (std::min)(panel.Width, panel.Height) * .052f;
            if (!PaintPanel(target, panel, radius)) return false;
            Graphics graphics(&target);
            if (graphics.GetLastStatus() != Ok) return false;
            graphics.SetSmoothingMode(SmoothingModeAntiAlias);
            graphics.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            auto box = [&](RectF bounds, float r, Color fill)
            {
                GraphicsPath path;
                r = (std::min)(r, (std::min)(bounds.Width, bounds.Height) / 2);
                path.AddArc(bounds.X, bounds.Y, r*2, r*2, 180, 90);
                path.AddArc(bounds.GetRight()-r*2, bounds.Y, r*2, r*2, 270, 90);
                path.AddArc(bounds.GetRight()-r*2, bounds.GetBottom()-r*2, r*2, r*2, 0, 90);
                path.AddArc(bounds.X, bounds.GetBottom()-r*2, r*2, r*2, 90, 90);
                path.CloseFigure();
                SolidBrush brush(fill);
                graphics.FillPath(&brush, &path);
            };
            const Color cyan(255,0,204,255), white(255,255,255,255);
            const auto* headingFont = titleFamily_ ? titleFamily_.get() : family_.get();
            auto text = [&](const std::wstring& value, RectF rect, float size, StringAlignment align, Color color)
            {
                if (value.empty() || rect.Width <= 0 || rect.Height <= 0) return;
                GraphicsPath path;
                path.AddString(value.c_str(), -1, family_.get(), FontStyleRegular, size, PointF(0, 0), nullptr);
                RectF ink;
                if (path.GetBounds(&ink) != Ok || ink.Width <= 0 || ink.Height <= 0) return;
                const float scale = (std::min)({1.f, rect.Width / ink.Width, rect.Height / ink.Height});
                const float space = rect.Width - ink.Width * scale;
                const float x = rect.X + (align == StringAlignmentFar ? space : align == StringAlignmentCenter ? space / 2 : 0);
                Matrix position(scale, 0, 0, scale, x - ink.X * scale,
                    rect.Y + (rect.Height - ink.Height * scale) / 2 - ink.Y * scale);
                path.Transform(&position);
                SolidBrush brush(color);
                graphics.FillPath(&brush, &path);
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
                    if (view.navigation.page != Page::Home)
                    {
                        const auto page = view.navigation.page;
                        const auto heading = page == Page::Zoom ? MenuZoom : page == Page::Fps ? MenuFps :
                            page == Page::Nametag ? MenuNametag : Settings;
                        GraphicsPath title;
                        title.AddString(Label(heading), -1, headingFont, FontStyleRegular,
                            layout.fontSize * 1.6f, PointF(0, 0), nullptr);
                        RectF ink;
                        if (title.GetBounds(&ink) == Ok && ink.Width > 0 && ink.Height > 0)
                        {
                            const auto& bounds = layout.title;
                            const float scale = (std::min)({1.f, bounds.Width / ink.Width, bounds.Height / ink.Height});
                            Matrix position(scale, 0, 0, scale, bounds.X + (bounds.Width - ink.Width * scale) / 2 - ink.X * scale,
                                bounds.Y + (bounds.Height - ink.Height * scale) / 2 - ink.Y * scale);
                            title.Transform(&position);
                            SolidBrush brush(white);
                            graphics.FillPath(&brush, &title);
                        }
                        graphics.SetClip(layout.viewport);
                    }
                    continue;
                }
                if (view.pressed == item.control)
                    rect.Inflate(-rect.Width * .012f, -rect.Height * .025f);
                box(rect, radius * .55f, Color(207,0,0,0));
                if (item.control == BlurStrength)
                {
                    auto label = rect;
                    label.X += layout.fontSize * .85f;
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
                const float rightPadding = layout.fontSize * .38f;
                const float leftPadding = view.navigation.page == Page::Home ? rightPadding : layout.fontSize * .85f;
                rect.X += leftPadding;
                rect.Width -= leftPadding + rightPadding;
                if (view.navigation.page == Page::Home)
                {
                    const auto& status = view.values[item.control];
                    // Center the visible glyph bounds, including any wrapped title lines.
                    StringFormat centered;
                    centered.SetAlignment(StringAlignmentCenter);
                    GraphicsPath title, detail;
                    centered.SetFormatFlags(StringFormatFlagsNoWrap);
                    const RectF area(0, 0, rect.Width * 4, rect.Height * 3);
                    const wchar_t* caption = item.control == MenuBright ? L"Full\nBright" : Label(item.control);
                    title.AddString(caption, -1, headingFont, FontStyleRegular, layout.fontSize * 1.8f,
                        area, &centered);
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
                    const float scale = (std::min)({1.f, rect.Height * .9f / (std::max)(1.f, block),
                        rect.Width / (std::max)({1.f, ink.Width, detailInk.Width})});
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
                        nameRect.Width = (std::min)(measured.Width + 1, label.Width * .8f);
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
            graphics.ResetClip();
            if (layout.maxScroll > 0)
            {
                const auto& thumb = layout.scrollThumb;
                box(thumb, thumb.Width / 2, Color(128, 255, 255, 255));
            }
            text(view.feedback, layout.footer, layout.fontSize, StringAlignmentCenter, cyan);
            graphics.Flush(FlushIntentionSync);
            return graphics.GetLastStatus() == Ok;
        }

    private:
        // Signed distance to a rounded rectangle, given offsets from its straight edges.
        static float EdgeDistance(float dx, float dy, float radius)
        {
            if (dx <= 0 || dy <= 0) return (std::max)(dx, dy) - radius;
            return std::sqrt(dx * dx + dy * dy) - radius;
        }

        static float Fade(float distance, float width)
        {
            const float t = std::clamp(distance / width, 0.f, 1.f);
            return 1.f - t * t * (3.f - 2.f * t);
        }

        static bool PaintPanel(Gdiplus::Bitmap& target, const Gdiplus::RectF& panel, float radius)
        {
            using namespace Gdiplus;
            constexpr ARGB panelAlpha = 32; // Pure white at 12.5% opacity.
            const float glowWidth = radius * .7f;
            const float shadowOffset = radius * .95f;
            const float shadowSoftness = radius * 1.35f;
            const float halfW = panel.Width / 2, halfH = panel.Height / 2;
            const float centerX = panel.X + halfW, centerY = panel.Y + halfH;
            Rect bounds(0, 0, target.GetWidth(), target.GetHeight());
            // Between the corner centers, both distances depend only on the scanline.
            const int flatStart = std::clamp(int(std::ceil(panel.X + radius - .5f)), 0, bounds.Width);
            const int flatEnd = std::clamp(int(std::ceil(panel.GetRight() - radius - .5f)), flatStart, bounds.Width);
            BitmapData pixels{};
            if (target.LockBits(&bounds, ImageLockModeWrite, PixelFormat32bppPARGB, &pixels) != Ok)
                return false;
            for (int y = 0; y < bounds.Height; ++y)
            {
                auto* row = reinterpret_cast<ARGB*>(static_cast<BYTE*>(pixels.Scan0) + y * pixels.Stride);
                const float py = y + .5f - centerY;
                const float dy = std::abs(py) - (halfH - radius);
                const float shadowY = std::abs(py - shadowOffset) - (halfH - radius);
                auto shade = [&](float dx) -> ARGB
                {
                    const float distance = EdgeDistance(dx, dy, radius);
                    if (distance <= -.5f)
                        return panelAlpha * 0x01010101; // Premultiplied white.
                    const float glow = .28f * Fade(distance, glowWidth);
                    // Inset the shadow silhouette to concentrate it beneath the panel.
                    const float shadowDistance = EdgeDistance(dx, shadowY, radius) + radius * .42f;
                    const float shadow = .50f * Fade(shadowDistance + shadowSoftness / 2, shadowSoftness);
                    const float coverage = std::clamp(.5f - distance, 0.f, 1.f);
                    const auto white = static_cast<ARGB>(panelAlpha * coverage + .5f);
                    const auto alpha = static_cast<ARGB>(panelAlpha * coverage +
                        255 * (1 - coverage) * (glow + shadow * (1 - glow)) + .5f);
                    return (alpha << 24) | (white * 0x010101);
                };
                if (dy - radius >= glowWidth && shadowY - radius >= shadowSoftness / 2)
                {
                    std::fill_n(row, bounds.Width, 0);
                    continue;
                }
                for (int x = 0; x < flatStart; ++x)
                    row[x] = shade(centerX - (x + .5f) - (halfW - radius));
                std::fill(row + flatStart, row + flatEnd, shade(0));
                for (int x = flatEnd; x < bounds.Width; ++x)
                    row[x] = shade(x + .5f - centerX - (halfW - radius));
            }
            return target.UnlockBits(&pixels) == Ok;
        }
        ULONG_PTR token_{};
        bool ready_ = false;
        std::unique_ptr<Gdiplus::Bitmap> avatar_;
        std::unique_ptr<Gdiplus::PrivateFontCollection> privateFonts_;
        std::unique_ptr<Gdiplus::PrivateFontCollection> titleFonts_;
        std::unique_ptr<Gdiplus::FontFamily> titleFamily_;
        std::unique_ptr<Gdiplus::FontFamily> family_;
    };
}
