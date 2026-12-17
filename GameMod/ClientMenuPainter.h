#pragma once

#include "ClientMenu.h"
#include <objidl.h>
#include <gdiplus.h>
#include <memory>
#include <optional>
#include <string>
#pragma comment(lib, "gdiplus.lib")

namespace clientmenu
{
    struct Item
    {
        Control control;
        Gdiplus::RectF rect;
        int index;

        Gdiplus::RectF Scaled(float extra) const
        {
            auto bounds = rect;
            bounds.Inflate(rect.Width * extra / 2, rect.Height * extra / 2);
            return bounds;
        }
    };

    // Pointer input and painting use the same bounds.
    struct RowParts
    {
        Gdiplus::RectF label, toggle, track, value;
        float thumb;

        RowParts(const Gdiplus::RectF& row, Control control, size_t characters = 0)
        {
            const float h = row.Height;
            const float gap = h * .21f;
            const float right = row.GetRight() - h * .13f;
            const float center = row.Y + h / 2;
            thumb = h * .44f;
            float limit = right;
            if (control != MenuNametagHud)
            {
                const bool key = control == ActivationKey || control == OpenKey || control == CloseKeys || control == CurrentFov;
                const float width = h * (control == CurrentFov ? 3.5f :
                    key && characters > 4 ? (std::min)(5.f, characters * .32f) : 1.4f);
                value = {right - width, center - h * .35f, width, h * .70f};
                limit = value.X - gap;
                if (!key)
                {
                    const float start = row.X + row.Width * .51f;
                    track = {start, center - h * .085f, limit - start - thumb / 2, h * .17f};
                    limit = start - thumb / 2 - h * .035f;
                }
            }
            if (control == MenuNametagHud || RowSwitch(control) != control)
            {
                toggle = {limit - h * 1.55f, center - h * .35f, h * 1.55f, h * .70f};
                limit = toggle.X - gap;
            }
            label = {row.X + gap, row.Y, limit - row.X - gap, h};
        }

        bool OnValue(float x, float y) const
        {
            if (!value.Contains(x, y)) return false;
            const float r = value.Height * .27f;
            const float dx = x - std::clamp(x, value.X + r, value.GetRight() - r);
            const float dy = y - std::clamp(y, value.Y + r, value.GetBottom() - r);
            return dx * dx + dy * dy <= r * r;
        }

        bool OnSlider(float x, float y) const
        {
            if (track.IsEmptyArea()) return false;
            auto hit = track;
            hit.Inflate(thumb / 2, thumb / 2);
            return hit.Contains(x, y);
        }
    };

    struct Layout
    {
        static constexpr int kVisibleSettingsRows = 6;
        Gdiplus::RectF panel;
        std::vector<Item> items;
        float fontSize;
        float opacity;
        Gdiplus::RectF title;
        Gdiplus::RectF viewport;
        Gdiplus::RectF scrollThumb;
        float scroll = 0; // Wheel units, with WHEEL_DELTA units per row.
        int maxScroll = 0;
        float rowHeight = 0;
        float rowPitch = 0;
        int columns;
        std::vector<int> visualRows;

        Layout(int width, int height, const Navigation& nav, float requestedScroll = 0, float pageOffset = 0,
            float rasterScale = 1.f)
        {
            using Gdiplus::RectF;
            // Match the reference panel aspect ratio, including on ultrawide
            // and portrait windows. Use more of the available space when small.
            const float h = (std::min)({height * .86f, width * .92f / 1.82f,
                (std::max)(320.f * rasterScale, (std::min)(height * .69f, width * .70f / 1.82f))});
            const float w = h * 1.82f;
            panel = RectF((width - w) / 2, (height - h) / 2, w, h);
            const bool home = nav.page == Page::Home;
            const float gap = h * (home ? .055f : .016f);
            const float inset = h * (home ? .048f : .04f);
            const float diameter = h * .185f;
            // Keep the shared avatar fixed. Page offsets stay normalized for reversals.
            const float progress = 1.f - std::clamp(std::abs(pageOffset), 0.f, 1.f);
            // Give the outgoing tiles a head start so labels never cross the tile text.
            const float shift = w * (home ? pageOffset * (2.f + pageOffset) : pageOffset * .75f);
            opacity = home ? progress : std::clamp((progress - .16f) / .84f, 0.f, 1.f);
            const float left = panel.X + inset + shift;
            const float inner = w - inset * 2;
            items.push_back({Avatar, RectF(panel.X + h * .04f, panel.Y + h * .04f, diameter, diameter), 0});
            fontSize = h * .045f;
            const float top = panel.Y + h * (home ? .338f : .252f);
            if (!home)
                title = RectF(left + diameter + gap, panel.Y + inset, inner - 2 * (diameter + gap), diameter);
            const auto& controls = Controls(nav.page);
            columns = home ? 3 : 1;
            int count = 0;
            visualRows.resize(controls.size());
            for (size_t i = 1; i < controls.size(); ++i)
            {
                if (RowSwitch(controls[i]) == controls[i]) ++count;
                visualRows[i] = (count - 1) / columns;
            }
            const int rows = (count + columns - 1) / columns;
            viewport = RectF(left, top, inner, panel.GetBottom() - inset - top);
            const int slots = home ? rows : kVisibleSettingsRows;
            rowPitch = (viewport.Height + gap) / slots;
            rowHeight = rowPitch - gap;
            maxScroll = (std::max)(0, rows - slots) * WHEEL_DELTA;
            const float contentHeight = rows * rowPitch - gap;
            const float overflow = (std::max)(0, rows - slots) * rowPitch;
            scroll = std::clamp(requestedScroll, 0.f, static_cast<float>(maxScroll));
            const float offset = (std::min)(overflow, scroll * rowPitch / WHEEL_DELTA);
            if (maxScroll > 0)
            {
                const float thumbWidth = (std::min)(inset * .8f, (std::max)(4.f * rasterScale, gap * .8f));
                const float thumbHeight = viewport.Height * viewport.Height / contentHeight;
                const float thumbTop = viewport.Y + (viewport.Height - thumbHeight) * offset / overflow;
                scrollThumb = RectF(viewport.GetRight() + (inset - thumbWidth) / 2, thumbTop, thumbWidth, thumbHeight);
            }
            const float cellWidth = (inner - gap * (columns - 1)) / columns;
            for (int i = 1; i < static_cast<int>(controls.size()); ++i)
            {
                const auto control = controls[i];
                if (i + 1 < controls.size() && RowSwitch(controls[i + 1]) == control) continue;
                const float x = left + ((i - 1) % columns) * (cellWidth + gap);
                const float y = top + visualRows[i] * rowPitch - offset;
                if (y + rowHeight <= viewport.Y + .001f || y >= viewport.GetBottom() - .001f)
                    continue;
                items.push_back({control, RectF(x, y, cellWidth, rowHeight), i});
            }
        }

        float ScrollToIndex(int index) const
        {
            if (index == 0 || !maxScroll) return scroll;
            const int row = visualRows[index];
            const float bottom = (std::max)(0, row + 1 - kVisibleSettingsRows) * float(WHEEL_DELTA);
            const float top = static_cast<float>((std::min)(row * WHEEL_DELTA, maxScroll));
            return std::clamp(scroll, bottom, top);
        }

        float ScrollWheel(int delta, float x, float y, float target) const
        {
            return viewport.Contains(x, y)
                ? std::clamp(target - delta * .65f, 0.f, static_cast<float>(maxScroll)) : target;
        }

        const Item* Find(Control control) const
        {
            for (const auto& item : items)
                if (item.control == control) return &item;
            return nullptr;
        }

        int Hit(float x, float y, const HomeMotion* motion = nullptr) const
        {
            if (!panel.Contains(x, y)) return -1;
            for (int i = 0; i < static_cast<int>(items.size()); ++i)
            {
                const auto& item = items[i];
                if (item.control != Avatar && opacity <= 0) continue;
                const bool tile = columns == 3 && item.control != Avatar;
                // Do not lose the hover or a second click during contraction.
                const auto rect = tile && motion ? item.Scaled((std::max)(0.f, motion->scale[item.control])) : item.rect;
                if (!tile && item.control != Avatar && !viewport.Contains(x, y)) continue;
                if (!rect.Contains(x, y)) continue;
                if (item.control == CloseKeys || item.control == CurrentFov) return -1;
                if (item.control == Avatar)
                {
                    const float dx = (x - rect.X) / rect.Width - .5f;
                    const float dy = (y - rect.Y) / rect.Height - .5f;
                    if (dx * dx + dy * dy > .25f) return -1;
                }
                if (!tile && item.control != Avatar)
                {
                    const RowParts parts(rect, item.control);
                    if (RowSwitch(item.control) != item.control && parts.toggle.Contains(x, y))
                        return item.index - 1;
                    if (!parts.track.IsEmptyArea() && !parts.OnSlider(x, y) && !parts.OnValue(x, y))
                        return -1;
                }
                return items[i].index;
            }
            return -1;
        }
    };

    struct View
    {
        Navigation navigation;
        float scale[MenuBright + 1]{};
        float progress[BlurStrength + 1]{};
        std::wstring values[BlurStrength + 1];
        bool enabled[BlurStrength + 1]{};
        std::optional<float> switchPosition[BlurStrength + 1];
    };

    struct SwitchMotion
    {
        std::optional<Motion> positions[BlurStrength + 1];

        // A closing bitmap holds the last sampled position. On reversal,
        // resume the same easing curve without spending time behind the fade.
        void Resume(double sampledAt, double now)
        {
            for (auto& position : positions)
                if (position && position->At(sampledAt) != position->to)
                    position->start += now - sampledAt;
        }

        bool Sample(View& view, double now, View* outgoing = nullptr)
        {
            bool moving = false;
            for (auto control : {MenuInEnabled, MenuOutEnabled, MenuSmoothing, MenuNametagHud})
            {
                const auto page = control == MenuNametagHud ? Page::Nametag : Page::Zoom;
                auto* layer = view.navigation.page == page ? &view : outgoing;
                auto& position = positions[control];
                if (!layer || layer->navigation.page != page)
                {
                    position.reset();
                    continue;
                }
                const float target = layer->enabled[control] ? 1.f : 0.f;
                if (!position) position = Motion{target, target};
                position->Animate(target, now, 120);
                layer->switchPosition[control] = position->At(now);
                moving |= layer->switchPosition[control] != target;
            }
            return moving;
        }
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

        bool DrawNotice(Gdiplus::Bitmap& target, Notice kind) const
        {
            using namespace Gdiplus;
            if (!family_ || !family_->IsAvailable()) return false;
            if (kind == Notice::Started)
            {
                Graphics graphics(&target);
                graphics.Clear(Color(0,0,0,0));
                graphics.SetSmoothingMode(SmoothingModeAntiAlias);
                const RectF avatar(178, 52, 160, 160);
                DrawBrand(graphics, avatar, 1);
                DrawAvatar(graphics, avatar);
                graphics.Flush(FlushIntentionSync);
                return graphics.GetLastStatus() == Ok;
            }
            const RectF panel(32, 32, 800, 200);
            if (!PaintPanel(target, panel, 40, true)) return false;
            Graphics graphics(&target);
            graphics.SetSmoothingMode(SmoothingModeAntiAlias);
            const auto* font = titleFamily_ ? titleFamily_.get() : family_.get();
            GraphicsPath label;
            label.AddString(L"Closing", -1, font, FontStyleRegular, 120, PointF(0,0), nullptr);
            RectF ink;
            if (label.GetBounds(&ink) != Ok || ink.Width <= 0 || ink.Height <= 0) return false;
            const float scale = (std::min)(panel.Width * .84f / ink.Width, panel.Height * .46f / ink.Height);
            Matrix place(scale, 0, 0, scale, panel.X + (panel.Width - ink.Width * scale) / 2 - ink.X * scale,
                panel.Y + (panel.Height - ink.Height * scale) / 2 - ink.Y * scale);
            label.Transform(&place);
            SolidBrush brush(Color(255,255,255,255));
            graphics.FillPath(&brush, &label);
            graphics.Flush(FlushIntentionSync);
            return graphics.GetLastStatus() == Ok;
        }

        bool Draw(Gdiplus::Bitmap& target, const Layout& layout, const View& view,
            const Layout* previous = nullptr, const View* outgoing = nullptr) const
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
            GraphicsPath clip;
            Rounded(clip, panel, radius);
            graphics.SetClip(&clip);
            const auto& avatar = layout.Find(Avatar)->rect;
            const auto* home = view.navigation.page == Page::Home ? &layout : previous;
            if (home) DrawBrand(graphics, avatar, home->opacity * home->opacity);
            if (previous && outgoing && view.navigation.page != Page::Home)
                DrawPage(graphics, *previous, *outgoing, radius);
            DrawPage(graphics, layout, view, radius);
            if (previous && outgoing && view.navigation.page == Page::Home)
                DrawPage(graphics, *previous, *outgoing, radius);
            DrawAvatar(graphics, avatar);
            graphics.Flush(FlushIntentionSync);
            return graphics.GetLastStatus() == Ok;
        }

    private:
        static void Rounded(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& bounds, float r)
        {
            r = (std::min)(r, (std::min)(bounds.Width, bounds.Height) / 2);
            path.AddArc(bounds.X, bounds.Y, r*2, r*2, 180, 90);
            path.AddArc(bounds.GetRight()-r*2, bounds.Y, r*2, r*2, 270, 90);
            path.AddArc(bounds.GetRight()-r*2, bounds.GetBottom()-r*2, r*2, r*2, 0, 90);
            path.AddArc(bounds.X, bounds.GetBottom()-r*2, r*2, r*2, 90, 90);
            path.CloseFigure();
        }

        void DrawAvatar(Gdiplus::Graphics& graphics, const Gdiplus::RectF& rect) const
        {
            using namespace Gdiplus;
            TextureBrush portrait(avatar_.get(), WrapModeClamp);
            Matrix transform(rect.Width / avatar_->GetWidth(), 0, 0,
                rect.Height / avatar_->GetHeight(), rect.X, rect.Y);
            portrait.SetTransform(&transform);
            graphics.FillEllipse(&portrait, rect);
        }

        void DrawBrand(Gdiplus::Graphics& graphics, const Gdiplus::RectF& avatar, float opacity) const
        {
            using namespace Gdiplus;
            const float d = avatar.Height;
            const BYTE alpha = BYTE(255 * opacity);
            const RectF capsule(avatar.X, avatar.Y, d * 3.175f, d);
            auto ring = capsule;
            ring.Inflate(d * .125f, d * .125f);
            GraphicsPath outer, inner;
            Rounded(outer, ring, ring.Height / 2);
            Rounded(inner, capsule, d / 2);
            SolidBrush rim(Color(alpha, 157, 196, 255)), fill(Color(alpha, 41, 52, 69));
            graphics.FillPath(&rim, &outer);
            graphics.FillPath(&fill, &inner);
            const auto line = [&](const wchar_t* text, float top, Color color)
            {
                GraphicsPath label;
                label.AddString(text, -1, family_.get(), FontStyleRegular, 120, PointF(0,0), nullptr);
                RectF ink;
                if (label.GetBounds(&ink) != Ok || ink.Width <= 0 || ink.Height <= 0) return;
                const float scale = (std::min)(d * .35f / ink.Height, d * 1.68f / ink.Width);
                Matrix position(scale, 0, 0, scale, avatar.GetRight() + d * .05f - ink.X * scale,
                    avatar.Y + d * top - ink.Y * scale);
                label.Transform(&position);
                SolidBrush brush(color);
                graphics.FillPath(&brush, &label);
            };
            line(L"SkyDon", .085f, Color(alpha, 0, 204, 255));
            line(L"Client", .56f, Color(alpha, 255, 255, 255));
        }

        void DrawPage(Gdiplus::Graphics& graphics, const Layout& layout, const View& view, float radius) const
        {
            using namespace Gdiplus;
            if (layout.opacity <= 0) return;
            const auto saved = graphics.Save();
            const auto alpha = [&](float a) { return BYTE(a * layout.opacity + .5f); };
            const Color controlFill(alpha(184), 0, 0, 0);
            auto box = [&](RectF bounds, float r, Color fill)
            {
                GraphicsPath path;
                Rounded(path, bounds, r);
                SolidBrush brush(fill);
                graphics.FillPath(&brush, &path);
            };
            const Color cyan(alpha(255),0,204,255), white(alpha(255),255,255,255);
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
                    if (view.navigation.page != Page::Home)
                    {
                        const auto page = view.navigation.page;
                        const auto heading = page == Page::Zoom ? MenuZoom : page == Page::Fps ? MenuFps :
                            page == Page::Nametag ? MenuNametag : Settings;
                        GraphicsPath title;
                        title.AddString(Label(heading), -1, headingFont, FontStyleRegular,
                            layout.fontSize * 2.75f, PointF(0, 0), nullptr);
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
                        graphics.SetClip(layout.viewport, CombineModeIntersect);
                    }
                    continue;
                }
                if (view.navigation.page == Page::Home)
                {
                    const float scale = 1 + view.scale[item.control];
                    rect = item.Scaled(view.scale[item.control]);
                    box(rect, radius * .62f, controlFill);
                    rect.Inflate(-rect.Width * .07f, 0);
                    const auto& status = view.values[item.control];
                    // Center the visible glyph bounds, including any wrapped title lines.
                    StringFormat centered;
                    centered.SetAlignment(StringAlignmentCenter);
                    GraphicsPath title, detail;
                    centered.SetFormatFlags(StringFormatFlagsNoWrap);
                    const RectF area(0, 0, rect.Width * 4, rect.Height * 3);
                    const wchar_t* caption = item.control == MenuBright ? L"Full\nBright" :
                        item.control == MenuDay ? L"Always\nDay" : Label(item.control);
                    title.AddString(caption, -1, headingFont, FontStyleRegular, layout.fontSize * 2.05f,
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
                    // Fit long captions across the tile before reducing their
                    // height. Limit condensation on unusually narrow windows.
                    const float fit = (std::min)({scale, rect.Height * .9f / (std::max)(1.f, block),
                        rect.Width / (std::max)({1.f, ink.Width * .62f, detailInk.Width})});
                    const float top = rect.Y + (rect.Height - block * fit) / 2;
                    SolidBrush brush(view.enabled[item.control] ? cyan : white);
                    auto line = [&](GraphicsPath& path, RectF bounds, float y)
                    {
                        const float widthScale = (std::min)(fit, rect.Width / (std::max)(1.f, bounds.Width));
                        Matrix position(widthScale, 0, 0, fit,
                            rect.X + (rect.Width - bounds.Width * widthScale) / 2 - bounds.X * widthScale,
                            y - bounds.Y * fit);
                        path.Transform(&position);
                        graphics.FillPath(&brush, &path);
                    };
                    line(title, ink, top);
                    if (!status.empty()) line(detail, detailInk, top + (ink.Height + gap) * fit);
                }
                else
                {
                    box(rect, rect.Height * .28f, controlFill);
                    const RowParts parts(rect, item.control, view.values[item.control].size());
                    DrawSettingLabel(graphics, item.control, parts.label, layout.fontSize, cyan, white);
                    if (!parts.toggle.IsEmptyArea())
                    {
                        const auto& toggle = parts.toggle;
                        const auto key = RowSwitch(item.control);
                        const float t = view.switchPosition[key].value_or(view.enabled[key] ? 1.f : 0.f);
                        box(toggle, toggle.Height / 2, Color(alpha(51 + 204*t), BYTE(255 - 255*t),
                            BYTE(255 - 51*t), 255));
                        const float pad = toggle.Height * .12f;
                        const float d = toggle.Height - 2 * pad;
                        SolidBrush indicator(Color(alpha(153 + 102*t),255,255,255));
                        graphics.FillEllipse(&indicator, toggle.X + pad + t * (toggle.Width - toggle.Height),
                            toggle.Y + pad, d, d);
                    }
                    if (!parts.track.IsEmptyArea())
                    {
                        const auto& track = parts.track;
                        const float x = track.X + view.progress[item.control] * track.Width;
                        box(track, track.Height / 2, Color(alpha(255),161,161,161));
                        if (x > track.X)
                            box({track.X, track.Y, x - track.X, track.Height}, track.Height / 2, cyan);
                        const float d = parts.thumb;
                        SolidBrush indicator(white);
                        graphics.FillEllipse(&indicator, x - d / 2, rect.Y + (rect.Height - d) / 2, d, d);
                    }
                    if (!parts.value.IsEmptyArea())
                    {
                        auto value = parts.value;
                        if (item.control != CurrentFov)
                            box(value, value.Height * .27f, Color(alpha(51),255,255,255));
                        value.Inflate(-value.Height * .10f, -value.Height * .05f);
                        text(view.values[item.control], value, layout.fontSize,
                            item.control == CurrentFov ? StringAlignmentFar : StringAlignmentCenter, white);
                    }
                }
            }
            graphics.Restore(saved);
            if (layout.maxScroll > 0)
            {
                const auto& thumb = layout.scrollThumb;
                box(thumb, thumb.Width / 2, white);
            }
        }

        void DrawSettingLabel(Gdiplus::Graphics& graphics, Control control, const Gdiplus::RectF& area,
            float size, Gdiplus::Color cyan, Gdiplus::Color white) const
        {
            using namespace Gdiplus;
            const bool suffix = control == MenuTransition || control == MenuZoomOutDuration ||
                control == MenuSmoothingStrength || control == MenuNametagHud || control == MenuFpsSize ||
                control == BlurStrength || control == CurrentFov;
            const std::wstring label = Label(control);
            const auto split = control == MenuNametagHud ? label.find(L" HUD") :
                suffix || control == OpenKey || control == CloseKeys ? label.find(' ') : label.rfind(' ');
            GraphicsPath first, second;
            first.AddString(label.c_str(), static_cast<int>(split), family_.get(), FontStyleRegular,
                size, PointF(0, 0), nullptr);
            second.AddString(label.c_str() + split + 1, -1, family_.get(), FontStyleRegular,
                size, PointF(0, 0), nullptr);
            RectF a, b;
            if (first.GetBounds(&a) != Ok || second.GetBounds(&b) != Ok) return;
            const float top = (std::min)(a.Y, b.Y);
            const float height = (std::max)(a.GetBottom(), b.GetBottom()) - top;
            const float gap = size * .32f;
            const float scale = (std::min)({1.f, area.Width / (a.Width + gap + b.Width), area.Height / height});
            const float y = area.Y + (area.Height - scale * height) / 2 - scale * top;
            auto draw = [&](GraphicsPath& path, float x, Color color)
            {
                Matrix transform(scale, 0, 0, scale, area.X + x * scale, y);
                path.Transform(&transform);
                SolidBrush brush(color);
                graphics.FillPath(&brush, &path);
            };
            draw(first, -a.X, suffix ? white : cyan);
            draw(second, a.Width + gap - b.X, suffix ? cyan : white);
        }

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

        static bool PaintPanel(Gdiplus::Bitmap& target, const Gdiplus::RectF& panel, float radius, bool closing = false)
        {
            using namespace Gdiplus;
            constexpr ARGB panelAlpha = 32; // Pure white at 12.5% opacity.
            const float glowWidth = closing ? radius * .7f : (std::min)({radius * 1.9f, panel.X - .5f, panel.Y - .5f});
            const float shadowOffset = radius * .53f;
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
                    const float glow = closing ? .28f * Fade(distance, glowWidth) :
                        .34f * Fade(distance, glowWidth * .4f) + .32f * Fade(distance, glowWidth);
                    const float shadow = closing ? .68f * std::clamp(.5f - EdgeDistance(dx, shadowY, radius), 0.f, 1.f) : 0.f;
                    const float coverage = std::clamp(.5f - distance, 0.f, 1.f);
                    const auto white = static_cast<ARGB>(panelAlpha * coverage + .5f);
                    const auto alpha = static_cast<ARGB>(panelAlpha * coverage +
                        255 * (1 - coverage) * (glow + shadow * (1 - glow)) + .5f);
                    return (alpha << 24) | (white * 0x010101);
                };
                if (dy - radius >= glowWidth && shadowY - radius >= .5f)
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
