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
            const bool switchOnly = control == MenuNametagHud || control == MenuShowCurrentFov ||
                control == SneakEnabled || control == AutoReqEnabled;
            if (!switchOnly)
            {
                const bool key = control == SneakKey || control == ActivationKey || control == OpenKey || control == CloseKeys || control == MainColor;
                const float width = h * (control == MainColor ? 4.5f : key && characters > 4 ? (std::min)(5.f, characters * .32f) : 1.4f);
                value = {right - width, center - h * .35f, width, h * .70f};
                limit = value.X - gap;
                if (!key)
                {
                    const float start = row.X + row.Width * .51f;
                    track = {start, center - h * .085f, limit - start - thumb / 2, h * .17f};
                    limit = start - thumb / 2 - h * .035f;
                }
            }
            if (switchOnly || RowSwitch(control) != control)
            {
                toggle = {limit - h * .70f, center - h * .35f, h * .70f, h * .70f};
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

        float Travel() const { return track.Width - thumb; }
        float ThumbCenter(float progress) const
        {
            return track.X + thumb / 2 + std::clamp(progress, 0.f, 1.f) * Travel();
        }
        float ProgressAt(float x) const
        {
            return std::clamp((x - ThumbCenter(0)) / Travel(), 0.f, 1.f);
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
        Gdiplus::RectF panel, bar, tabs[3];
        int TabAt(float x, float y) const
        {
            for (int i = 0; i < 3; ++i)
                if (tabs[i].Contains(x, y)) return i;
            return -1;
        }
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
        int columns, slots;
        std::vector<int> visualRows;

        Layout(int width, int height, const Navigation& nav, float requestedScroll = 0, float pageOffset = 0,
            float rasterScale = 1.f)
        {
            using Gdiplus::RectF;
            // Use reference-pixel proportions. The panel remains stationary
            // across pages, including when a partial row is added to Home.
            const float u = (std::min)({width * .94f / 1564, height * .92f / 986,
                (std::max)(.34f * rasterScale, (std::min)(height / 1440.f, width / 2566.f))});
            const int homeRows = int(nav.home.get().size()) / Navigation::kHomeColumns;
            const int visible = std::clamp(homeRows, 1, 5);
            const float w = 1564 * u;
            const float h = (302 + 110 * visible) * u;
            panel = RectF((width - w) / 2, (height - h + 128 * u) / 2, w, h);
            bar = RectF((width - 874 * u) / 2, panel.Y - 128 * u, 874 * u, 98 * u);
            const float widths[] = {196, 314, 286};
            float tabX = bar.X + 13 * u;
            for (int i = 0; i < 3; ++i)
            {
                tabs[i] = {tabX, bar.Y + 12 * u, widths[i] * u, 74 * u};
                tabX += (widths[i] + 26) * u;
            }
            const bool home = nav.page == Page::Home;
            const float gap = (home ? 24 : 14) * u;
            const float inset = (home ? 48 : 34) * u;
            const float diameter = (home ? 216 : 106) * u;
            const float shift = w * PageTravel(pageOffset);
            opacity = 1.f - std::clamp(std::abs(pageOffset), 0.f, 1.f);
            const float left = panel.X + inset + shift;
            const float inner = w - inset * 2;
            const float avatarX = home ? panel.X + (w - diameter) / 2 : panel.X + inset;
            const auto& controls = nav.Items();
            if (!controls.empty())
                items.push_back({Avatar, RectF(avatarX + shift, panel.Y + (home ? 32 : 34) * u, diameter, diameter), 0});
            fontSize = (home ? 47 : 40) * u;
            const float top = panel.Y + (home ? 278 : 158) * u;
            if (!home)
                title = RectF(left + diameter + gap, panel.Y + 24 * u, inner - 2 * (diameter + gap), 112 * u);
            columns = home ? Navigation::kHomeColumns : 1;
            int count = 0;
            visualRows.resize(controls.size());
            for (size_t i = 1; i < controls.size(); ++i)
            {
                if (RowSwitch(controls[i]) == controls[i]) ++count;
                visualRows[i] = (count - 1) / columns;
            }
            const int rows = nav.page == Page::Packs ? nav.packRows : (count + columns - 1) / columns;
            viewport = RectF(left, top, inner, panel.GetBottom() - inset - top);
            slots = home ? visible : (std::min)(kVisibleSettingsRows, 2 + visible);
            rowPitch = (viewport.Height + gap) / slots;
            rowHeight = rowPitch - gap;
            maxScroll = (std::max)(0, rows - slots) * WHEEL_DELTA;
            const float contentHeight = rows * rowPitch - gap;
            const float overflow = (std::max)(0, rows - slots) * rowPitch;
            scroll = std::clamp(requestedScroll, 0.f, static_cast<float>(maxScroll));
            const float offset = (std::min)(overflow, scroll * rowPitch / WHEEL_DELTA);
            if (maxScroll > 0)
            {
                const float thumbWidth = (std::min)(inset * .8f, (std::max)(4.f * rasterScale, h * .016f * .8f));
                const float thumbHeight = viewport.Height * viewport.Height / contentHeight;
                const float thumbTop = viewport.Y + (viewport.Height - thumbHeight) * offset / overflow;
                scrollThumb = RectF(viewport.GetRight() + (inset - thumbWidth) / 2, thumbTop, thumbWidth, thumbHeight);
            }
            const float cellWidth = (inner - gap * (columns - 1)) / columns;
            for (int i = 1; i < static_cast<int>(controls.size()); ++i)
            {
                const auto control = controls[i];
                if (!home && i + 1 < controls.size() && RowSwitch(controls[i + 1]) == control) continue;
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
            const float bottom = (std::max)(0, row + 1 - slots) * float(WHEEL_DELTA);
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
                if (opacity <= 0) return -1;
                const bool tile = columns == Navigation::kHomeColumns && item.control != Avatar;
                // Do not lose the hover or a second click during contraction.
                const auto rect = tile && motion ? item.Scaled((std::max)(0.f, motion->scale[item.control])) : item.rect;
                if (item.control != Avatar && (!tile || maxScroll) && !viewport.Contains(x, y)) continue;
                if (!rect.Contains(x, y)) continue;
                if (item.control == CloseKeys) return -1;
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
        unsigned mainColor = kDefaultMainColor;
        float scale[Settings + 1]{};
        float progress[BlurStrength + 1]{};
        std::optional<float> sliderPosition[BlurStrength + 1];
        std::optional<Control> dragging;
        float DisplayProgress(Control key) const { return sliderPosition[key].value_or(progress[key]); }
        std::optional<float> tabPosition;
        std::vector<std::wstring> packs;
        std::vector<bool> packActions;
        uint64_t packRevision = 0;
        int packFocus = -1;
        bool canApply = false;
        float valueScale[BlurStrength + 1]{};
        std::wstring values[BlurStrength + 1];
        bool enabled[BlurStrength + 1]{};
        std::optional<float> switchPosition[BlurStrength + 1];
    };

    struct SwitchMotion
    {
        std::optional<Motion> positions[BlurStrength + 1];

        std::optional<Motion> tab;
        std::wstring lastValue[BlurStrength + 1];
        Motion valuePulse[BlurStrength + 1];
        std::optional<Motion> sliders[BlurStrength + 1];

        // A closing bitmap holds the last sampled position. On reversal,
        // resume the same easing curve without spending time behind the fade.
        void Resume(double sampledAt, double now)
        {
            if (tab) tab->start += now - sampledAt;
            for (auto& pulse : valuePulse) pulse.start += now - sampledAt;
            for (auto& slider : sliders)
                if (slider) slider->start += now - sampledAt;
            for (auto& position : positions)
                if (position && position->At(sampledAt) != position->to)
                    position->start += now - sampledAt;
        }

        bool Sample(View& view, double now, View* outgoing = nullptr)
        {
            const float targetTab = float(ActiveTab(view.navigation.page));
            if (!tab) tab = Motion{targetTab, targetTab};
            if (targetTab != tab->to) tab = Motion{tab->At(now), targetTab, now, 155};
            view.tabPosition = tab->At(now);
            bool moving = *view.tabPosition != targetTab;
            for (const auto key : view.navigation.Items())
            {
                if (key == Avatar || view.navigation.page == Page::Home) continue;
                auto& last = lastValue[key];
                auto& pulse = valuePulse[key];
                if (!last.empty() && last != view.values[key]) pulse = {.12f, 0, now, 115};
                last = view.values[key];
                view.valueScale[key] = pulse.At(now);
                moving |= view.valueScale[key] > 0;
                // Keyboard and typed changes travel to the saved endpoint.
                // A pointer drag must stay exactly under the grab point.
                auto& slider = sliders[key];
                const float end = view.progress[key];
                if (!slider || view.dragging == key) slider = Motion{end, end};
                else if (slider->to != end) slider = Motion{slider->At(now), end, now, 95};
                view.sliderPosition[key] = slider->At(now);
                moving |= view.sliderPosition[key] != end;
            }
            for (auto key : view.navigation.home.get())
            {
                if (key == Avatar || key == MenuPacks) continue;
                auto& position = positions[key];
                const float target = view.enabled[key] ? 1.f : 0.f;
                if (!position || view.navigation.page != Page::Home) position = Motion{target, target};
                position->Animate(target, now, 120);
                view.switchPosition[key] = position->At(now);
                moving |= view.switchPosition[key] != target;
            }
            for (auto control : {MenuInEnabled, MenuOutEnabled, MenuSmoothing, MenuNametagHud, MenuEaseOut, MenuShowCurrentFov, SneakEnabled, AutoReqEnabled})
            {
                const auto page = control == MenuNametagHud ? Page::Nametag :
                    control == SneakEnabled ? Page::Sneak : control == AutoReqEnabled ? Page::AutoReq : Page::Zoom;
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

    struct MenuFace
    {
        const wchar_t* name;
        int style;
    };

    // Some fonts register their bold face as a separate regular family.
    template<typename Available>
    MenuFace SelectMenuFace(Available available)
    {
        for (MenuFace face : {MenuFace{L"Proxima Soft", Gdiplus::FontStyleBold},
            {L"Proxima Soft Bold", Gdiplus::FontStyleBold}, {L"Proxima Soft Bold", Gdiplus::FontStyleRegular},
            {L"Arial Rounded MT Bold", Gdiplus::FontStyleBold}, {L"Arial Rounded MT Bold", Gdiplus::FontStyleRegular},
            {L"Segoe UI", Gdiplus::FontStyleBold}})
            if (available(face.name, face.style)) return face;
        return {};
    }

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
            (void)titlePath;
            const auto face = SelectMenuFace([&](const wchar_t* name, int style)
            {
                menuFont_ = std::make_unique<Gdiplus::FontFamily>(name);
                return menuFont_->IsAvailable() && menuFont_->IsStyleAvailable(style);
            });
            if (!face.name) return false;
            menuStyle_ = face.style;
            return ready_ = family_->IsAvailable() && avatar_->GetLastStatus() == Gdiplus::Ok;
        }

        void Stop()
        {
            ready_ = false;
            family_.reset();
            privateFonts_.reset();
            menuFont_.reset();
            avatar_.reset();
            if (token_) Gdiplus::GdiplusShutdown(token_);
            token_ = 0;
        }

        bool Ready() const { return ready_; }

        // Upload the capsule, portrait and lettering once as a single atlas.
        // Animation samples three independent regions without stretching the ink.
        bool DrawNotice(Gdiplus::Bitmap& target, Notice kind, unsigned mainColor = kDefaultMainColor,
            NoticeWidths* widths = nullptr) const
        {
            using namespace Gdiplus;
            if (!family_ || !family_->IsAvailable() || !avatar_) return false;
            const RectF panel(32, 32, kNoticeSpan - 64, 200);
            if (!PaintPanel(target, panel, panel.Height / 2, false, .395f)) return false;
            Graphics graphics(&target);
            graphics.SetSmoothingMode(SmoothingModeAntiAlias);
            GraphicsPath inner;
            Rounded(inner, RectF(52, 52, kNoticeSpan - 104, 160), 80);
            // Do not stack a second antialiased black arc under the left
            // silhouette. The portrait owns that edge throughout expansion.
            graphics.SetClip(Rect(132, 52, kNoticeSpan - 132, 160));
            SolidBrush fill(Color(184, 0, 0, 0));
            graphics.FillPath(&fill, &inner);
            graphics.ResetClip();
            DrawAvatar(graphics, RectF(kNoticeAvatar, 52, 160, 160));
            if (!DrawBrand(graphics, kind, mainColor, widths)) return false;
            graphics.Flush(FlushIntentionSync);
            return graphics.GetLastStatus() == Ok;
        }

        bool Draw(Gdiplus::Bitmap& target, const Layout& layout, const View& view,
            Gdiplus::Bitmap* background = nullptr) const
        {
            using namespace Gdiplus;
            if (!ready_) return false;
            const auto& panel = layout.panel;
            const float radius = (std::min)(panel.Width, panel.Height) * .052f;
            auto& glass = background ? *background : target;
            if (!PaintPanel(glass, panel, radius)) return false;
            DrawNavigation(glass, layout, view, radius);
            Graphics graphics(&target);
            if (graphics.GetLastStatus() != Ok) return false;
            graphics.SetSmoothingMode(SmoothingModeAntiAlias);
            graphics.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            GraphicsPath clip;
            Rounded(clip, panel, radius);
            graphics.SetClip(&clip);
            DrawPage(graphics, layout, view);
            if (const auto* avatar = layout.Find(Avatar)) DrawAvatar(graphics, avatar->rect);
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

        bool DrawBrand(Gdiplus::Graphics& graphics, Notice kind, unsigned mainColor, NoticeWidths* widths) const
        {
            using namespace Gdiplus;
            GraphicsPath brand, client, closing, error, oldVersion;
            RectF a, b, c, d, e;
            auto shape = [&](GraphicsPath& path, const wchar_t* text, RectF& bounds)
            {
                return path.AddString(text, -1, family_.get(), FontStyleRegular, 120, PointF(0,0), nullptr) == Ok &&
                    path.GetBounds(&bounds) == Ok && !bounds.IsEmptyArea();
            };
            const bool status = kind == Notice::Closing;
            if (!shape(brand, L"SkyDon", a) || !shape(client, L"Client", b) ||
                !shape(closing, L"Closing...", c) || !shape(error, L"ERROR", d) ||
                !shape(oldVersion, L"OLD Version", e)) return false;
            const float gap = 42;
            const float width = status ? (std::max)(a.Width + gap + b.Width, c.Width) : (std::max)(a.Width, b.Width);
            const float scale = 56.f / (std::max)(a.Height, b.Height);
            const float span = (std::max)(300.f, std::ceil(width * scale));
            const float widest = (std::max)(span, std::ceil(scale *
                (std::max)({a.Width + gap + b.Width, c.Width, d.Width, e.Width})));
            if (widest > kNoticeTextLimit) return false;
            if (widths) *widths = {span, widest};
            const auto ink = [&](GraphicsPath& label, RectF bounds, float left, float center, Color color)
            {
                Matrix position(scale, 0, 0, scale, left - bounds.X * scale,
                    center - (bounds.Y + bounds.Height / 2) * scale);
                label.Transform(&position);
                SolidBrush brush(color);
                return graphics.FillPath(&brush, &label) == Ok;
            };
            const Color white(255, 255, 255, 255);
            return ink(brand, a, kNoticeText, 95, Color(0xff000000u | mainColor)) &&
                ink(client, b, status ? kNoticeText + (a.Width + gap) * scale : kNoticeText, status ? 95.f : 169.f, white) &&
                (!status || ink(closing, c, kNoticeText, 169, white));
        }

        void DrawNavigation(Gdiplus::Bitmap& target, const Layout& layout, const View& view, float radius) const
        {
            using namespace Gdiplus;
            Graphics graphics(&target);
            graphics.SetSmoothingMode(SmoothingModeAntiAlias);
            const float u = layout.bar.Height / 98;
            auto edge = [&](RectF rect, float r, float width, Color color)
            {
                GraphicsPath path;
                Rounded(path, rect, r);
                Pen pen(color, width);
                graphics.DrawPath(&pen, &path);
            };
            auto glass = [&](RectF rect, float r, bool bar)
            {
                if (bar)
                {
                    for (int i = 12; i >= 1; --i)
                        edge(rect, r, 4 * u * i, Color(BYTE(2 * (13 - i)), 0, 0, 0));
                    GraphicsPath path;
                    Rounded(path, rect, r);
                    SolidBrush fill(Color(32, 255, 255, 255));
                    graphics.FillPath(&fill, &path);
                }
                for (int i = 0; i < 12; ++i)
                {
                    auto inner = rect;
                    inner.Inflate(-i * 2 * u, -i * 2 * u);
                    edge(inner, r - i * 2 * u, 3 * u, Color(BYTE(4 * (12 - i)), 255, 255, 255));
                }
                edge(rect, r, 4 * u, Color(128, 255, 255, 255));
            };
            glass(layout.panel, radius, false);
            glass(layout.bar, layout.bar.Height / 2, true);
            RectF outlines[3];
            for (int i = 0; i < 3; ++i)
            {
                auto bounds = layout.tabs[i];
                GraphicsPath glyphs;
                glyphs.AddString(kTabLabels[i], -1, menuFont_.get(), menuStyle_, 47 * u, PointF(), nullptr);
                RectF ink;
                if (glyphs.GetBounds(&ink) != Ok || ink.Width <= 0) return;
                const float fit = (std::min)(1.f, (bounds.Width - 36 * u) / ink.Width);
                const float x = bounds.X + (bounds.Width - ink.Width * fit) / 2;
                Matrix place(fit, 0, 0, fit, x - ink.X * fit,
                    bounds.Y + (bounds.Height - ink.Height * fit) / 2 - ink.Y * fit);
                glyphs.Transform(&place);
                SolidBrush brush(Color(255,255,255,255));
                graphics.FillPath(&brush, &glyphs);
                outlines[i] = {x - 20 * u, bounds.Y, ink.Width * fit + 40 * u, bounds.Height};
            }
            const float t = view.tabPosition.value_or(float(ActiveTab(view.navigation.page)));
            const int a = (std::min)(1, int(t));
            auto active = outlines[a];
            active.X += (t - a) * (outlines[a+1].X - active.X);
            active.Width += (t - a) * (outlines[a+1].Width - active.Width);
            for (int i = 6; i > 0; --i)
                edge(active, active.Height / 2, (4 + 3 * i) * u, Color(BYTE(5 * (7 - i)),255,255,255));
            edge(active, active.Height / 2, 5 * u, Color(128,255,255,255));
        }

        void DrawPage(Gdiplus::Graphics& graphics, const Layout& layout, const View& view) const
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
            const Color accent((UINT(alpha(255)) << 24) | view.mainColor), white(alpha(255),255,255,255);

            auto text = [&](const std::wstring& value, RectF rect, float size, StringAlignment align, Color color)
            {
                if (value.empty() || rect.Width <= 0 || rect.Height <= 0) return;
                GraphicsPath path;
                path.AddString(value.c_str(), -1, menuFont_.get(), menuStyle_, size, PointF(0, 0), nullptr);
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
            auto square = [&](RectF rect, Control key)
            {
                const float t = view.switchPosition[key].value_or(view.enabled[key] ? 1.f : 0.f);
                const auto mix = [t](BYTE channel, int base) { return BYTE(base + (channel - base) * t + .5f); };
                const auto color = [&](float opacity, int base)
                {
                    return Color(alpha(opacity), mix(0,base), mix(204,base), mix(255,base));
                };
                for (int i = 4; i > 0 && t > 0; --i)
                {
                    auto halo = rect;
                    halo.Inflate(i * rect.Width * .045f, i * rect.Width * .045f);
                    box(halo, halo.Height * .32f, color(18 * t, 80));
                }
                box(rect, rect.Height * .30f, color(240 + 15 * t, 83));
                return color(255,255);
            };
            for (const auto& item : layout.items)
            {
                RectF rect = item.rect;
                if (item.control == Avatar)
                {
                    const auto page = view.navigation.page;
                    if (page != Page::Home)
                    {
                        const auto heading = page == Page::Zoom ? MenuZoom : page == Page::Fps ? MenuFps :
                            page == Page::Nametag ? MenuNametag : page == Page::Sneak ? MenuSneak :
                            page == Page::AutoReq ? MenuAutoReq : page == Page::Packs ? MenuPacks : Settings;
                        text(Label(heading), layout.title, layout.fontSize * 2.45f, StringAlignmentCenter, white);
                    }
                    if (page != Page::Home || layout.maxScroll)
                        graphics.SetClip(layout.viewport, CombineModeIntersect);
                    if (page == Page::Packs)
                    {
                        auto row = layout.viewport;
                        row.Height = layout.rowHeight;
                        row.Y -= layout.scroll * layout.rowPitch / WHEEL_DELTA;
                        int index = -1;
                        for (const auto& line : view.packs)
                        {
                            ++index;
                            if (row.Y >= layout.viewport.GetBottom()) break;
                            if (row.GetBottom() <= layout.viewport.Y) { row.Y += layout.rowPitch; continue; }
                            box(row, row.Height * .28f, controlFill);
                            if (index == view.packFocus)
                            {
                                GraphicsPath outline;
                                Rounded(outline, row, row.Height * .28f);
                                Pen pen(accent, row.Height * .055f);
                                graphics.DrawPath(&pen, &outline);
                            }
                            auto inner = row;
                            inner.Inflate(-row.Height * .24f, 0);
                            text(line, inner, layout.fontSize, StringAlignmentNear,
                                (index == 0 && view.canApply) || line.rfind(L"On  #", 0) == 0 ? accent : white);
                            row.Y += layout.rowPitch;
                        }
                    }
                    continue;
                }
                if (view.navigation.page == Page::Home)
                {
                    rect = item.Scaled(view.scale[item.control]);
                    const auto h = rect.Height;
                    box(rect, h * .33f, controlFill);
                    const auto label = item.control == MenuPacks ? white :
                        square({rect.GetRight() - .85f*h, rect.Y + .18f*h, .64f*h, .64f*h}, item.control);
                    rect.X += h * .29f;
                    rect.Width -= h * 1.33f;
                    const auto& status = view.values[item.control];
                    if (!status.empty()) rect.Height *= .60f;
                    text(Label(item.control), rect, h * (status.empty() ? .55f : .45f), StringAlignmentNear, label);
                    if (!status.empty())
                    {
                        rect.Y += rect.Height;
                        rect.Height = .33f*h;
                        text(status, rect, h * .29f, StringAlignmentNear, white);
                    }
                }
                else
                {
                    box(rect, rect.Height * .32f, controlFill);
                    const RowParts parts(rect, item.control, view.values[item.control].size());
                    const auto label = parts.toggle.IsEmptyArea() ? white : square(parts.toggle, RowSwitch(item.control));
                    text(Label(item.control), parts.label, layout.fontSize, StringAlignmentNear, label);
                    if (!parts.track.IsEmptyArea())
                    {
                        const auto& track = parts.track;
                        const float x = parts.ThumbCenter(view.DisplayProgress(item.control));
                        box(track, track.Height / 2, Color(alpha(255),161,161,161));
                        if (x > track.X)
                            box({track.X, track.Y, x - track.X, track.Height}, track.Height / 2, accent);
                        const float d = parts.thumb;
                        SolidBrush indicator(white);
                        graphics.FillEllipse(&indicator, x - d / 2, rect.Y + (rect.Height - d) / 2, d, d);
                    }
                    if (!parts.value.IsEmptyArea())
                    {
                        auto value = parts.value;
                        box(value, value.Height * .27f, Color(alpha(51),255,255,255));
                        value.Inflate(-value.Height * .10f, -value.Height * .05f);
                        if (item.control == MainColor)
                        {
                            const float side = value.Height * .72f;
                            const RectF swatch(value.X + side * .25f, value.Y + (value.Height - side) / 2, side, side);
                            box(swatch, side * .18f, accent);
                            value.X += side * 1.4f;
                            value.Width -= side * 1.4f;
                        }
                        text(view.values[item.control], value, layout.fontSize * (1 + view.valueScale[item.control]),
                            StringAlignmentCenter, white);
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

        // Signed distance to a rounded rectangle, given offsets from its straight edges.
        static float EdgeDistance(float dx, float dy, float radius)
        {
            if (dx <= 0 || dy <= 0) return (std::max)(dx, dy) - radius;
            return std::sqrt(dx * dx + dy * dy) - radius;
        }

        static bool PaintPanel(Gdiplus::Bitmap& target, const Gdiplus::RectF& panel, float radius, bool closing = false, float peak = .43f)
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
                        peak * GlowProfile(distance, glowWidth);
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
        std::unique_ptr<Gdiplus::FontFamily> menuFont_;
        int menuStyle_ = 0;
        std::unique_ptr<Gdiplus::FontFamily> family_;
    };
}
