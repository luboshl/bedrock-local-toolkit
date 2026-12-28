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
                control == SneakEnabled || control == AutoReqEnabled || control == BlurEnabled;
            if (!switchOnly)
            {
                const bool key = control == SneakKey || control == ActivationKey || control == OpenKey || control == MainColor;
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
                toggle = {limit - h * 1.24f, center - h * .34f, h * 1.24f, h * .68f};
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
        Gdiplus::RectF panel, bar, tabs[3], favorite;
        float toastHeight;
        static Gdiplus::RectF Gear(const Gdiplus::RectF& rect, Control key)
        {
            const float h = rect.Height;
            return {rect.GetRight() - (key == MenuPacks ? .85f : 1.65f) * h,
                rect.Y + .18f * h, .64f * h, .64f * h};
        }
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
            // Reserve the outer tenth for the 120% opening overshoot. Keep
            // enough room above the pill for a legible prompt at rest.
            const float topMargin = std::clamp(34.f * rasterScale, height * .10f, height * .20f);
            const float u = (std::min)({width * .8f / 1564, (height * .9f - topMargin) / 986,
                height * .4f / 558,
                (std::max)(.34f * rasterScale, (std::min)(height / 1440.f, width / 2566.f))});
            const float w = 1564 * u;
            const float h = 856 * u;
            const float center = (std::max)(height / 2.f, topMargin + 558 * u);
            panel = RectF((width - w) / 2, center - h / 2, w, h);
            bar = RectF((width - 264 * u) / 2, panel.Y - 130 * u, 264 * u, 94 * u);
            toastHeight = (std::min)(bar.Y * .72f, (std::max)(24.f * rasterScale, bar.Height * .7f));
            for (int i = 0; i < 3; ++i)
                tabs[i] = {bar.X + (12 + 82 * i) * u, bar.Y + 10 * u, 74 * u, 74 * u};
            const bool home = Grid(nav.page);
            const float gap = 24 * u;
            const float inset = (home ? 48 : 34) * u;
            const float diameter = (home ? 216 : 88) * u;
            const float shift = w * PageTravel(pageOffset);
            opacity = 1.f - std::clamp(std::abs(pageOffset), 0.f, 1.f);
            const float left = panel.X + inset + shift;
            const float inner = w - inset * 2;
            const float avatarX = home ? panel.X + (w - diameter) / 2 : panel.X + inset;
            const auto& controls = nav.Items();
            if (!controls.empty())
                items.push_back({Avatar, RectF(avatarX + shift, panel.Y + (home ? 32 : 34) * u, diameter, diameter), 0});
            if (Module(nav.page) != Settings)
                favorite = RectF(left + inner - diameter, panel.Y + 34 * u, diameter, diameter);
            fontSize = 46 * u;
            const float top = panel.Y + (home ? 282 : 186) * u;
            if (!home)
                title = RectF(left + diameter + gap, panel.Y + 34 * u, inner - 2 * (diameter + gap), 112 * u);
            columns = home ? Navigation::kHomeColumns : 1;
            int count = 0;
            visualRows.resize(controls.size());
            for (size_t i = 1; i < controls.size(); ++i)
            {
                if (RowSwitch(controls[i]) == controls[i]) ++count;
                visualRows[i] = (count - 1) / columns;
            }
            const int rows = nav.page == Page::Packs ? nav.packRows : (count + columns - 1) / columns;
            slots = home ? 5 : kVisibleSettingsRows;
            rowHeight = 86 * u;
            rowPitch = rowHeight + gap;
            viewport = RectF(left, top, inner, slots * rowPitch - gap);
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
                if (item.control == Avatar && columns == Navigation::kHomeColumns) return -1;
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
        std::wstring toast;
        float toastOpacity = 0;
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
            const float targetTab = float(view.navigation.Tab());
            if (!tab) tab = Motion{targetTab, targetTab};
            if (targetTab != tab->to) tab = Motion{tab->At(now), targetTab, now, 155};
            view.tabPosition = tab->At(now);
            bool moving = *view.tabPosition != targetTab;
            for (const auto key : view.navigation.Items())
            {
                if (key == Avatar || Grid(view.navigation.page)) continue;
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
                if (!position || !Grid(view.navigation.page)) position = Motion{target, target};
                position->Animate(target, now, 120);
                view.switchPosition[key] = position->At(now);
                moving |= view.switchPosition[key] != target;
            }
            for (auto control : {MenuInEnabled, MenuOutEnabled, MenuSmoothing, MenuNametagHud, MenuEaseOut, MenuShowCurrentFov, SneakEnabled, AutoReqEnabled, BlurEnabled})
            {
                const auto page = control == BlurEnabled ? Page::General : control == MenuNametagHud ? Page::Nametag :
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
            icons_ = std::make_unique<Gdiplus::Bitmap>((avatarFile.substr(0, avatarFile.find_last_of(L"\\/") + 1) + L"menu-icons.png").c_str());
            if (icons_->GetWidth() != 640 || icons_->GetHeight() != 128) return false;
            if (!titlePath.empty())
            {
                titleFonts_ = std::make_unique<Gdiplus::PrivateFontCollection>();
                title_ = std::make_unique<Gdiplus::FontFamily>();
                int count = 0;
                if (titleFonts_->AddFontFile(titlePath.c_str()) != Gdiplus::Ok ||
                    titleFonts_->GetFamilies(1, title_.get(), &count) != Gdiplus::Ok || count != 1) return false;
            }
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
            title_.reset();
            titleFonts_.reset();
            icons_.reset();
            skin_.reset();
            family_.reset();
            privateFonts_.reset();
            menuFont_.reset();
            avatar_.reset();
            if (token_) Gdiplus::GdiplusShutdown(token_);
            token_ = 0;
        }

        void SetSkin(UINT width, UINT height, BYTE* pixels)
        {
            using namespace Gdiplus;
            skin_.reset();
            if (!pixels || (width != 64 && width != 128) || (height != width && height*2 != width)) return;
            auto image = std::make_unique<Bitmap>(width, height, PixelFormat32bppPARGB);
            Rect bounds(0,0,width,height);
            BitmapData data{};
            if (image->LockBits(&bounds, ImageLockModeWrite, PixelFormat32bppPARGB, &data) != Ok) return;
            for (UINT y = 0; y < height; ++y)
                std::copy_n(pixels + y*width*4, width*4, static_cast<BYTE*>(data.Scan0) + y*data.Stride);
            if (image->UnlockBits(&data) == Ok) skin_ = std::move(image);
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
            DrawPage(graphics, layout, view, background);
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

        void DrawPortrait(Gdiplus::Graphics& graphics, const Gdiplus::RectF& rect) const
        {
            using namespace Gdiplus;
            if (!skin_) return DrawAvatar(graphics, rect);
            const auto saved = graphics.Save();
            GraphicsPath circle;
            circle.AddEllipse(rect);
            SolidBrush cyan(Color(255,0,204,255));
            graphics.FillEllipse(&cyan, rect);
            graphics.SetClip(&circle, CombineModeIntersect);
            graphics.SetInterpolationMode(InterpolationModeNearestNeighbor);
            graphics.SetPixelOffsetMode(PixelOffsetModeHalf);
            const float u = rect.Width / 100;
            const float texel = skin_->GetWidth() / 64.f;
            // Project the head, outer layer and shirt from standard skin UVs.
            auto face = [&](int x, int y, int w, int h, PointF a, PointF b, PointF c)
            {
                PointF points[]{a,b,c};
                for (auto& point : points)
                {
                    point.X = rect.X + u * point.X;
                    point.Y = rect.Y + u * point.Y;
                }
                graphics.DrawImage(skin_.get(), points, 3, x*texel, y*texel, w*texel, h*texel, UnitPixel);
            };
            face(20,20,8,12, {34,60}, {76,67}, {34,121});
            face(44,20,4,12, {16,65}, {35,60}, {16,126});
            face(44,20,4,12, {76,67}, {94,72}, {76,126});
            for (int layer : {0,32})
            {
                face(layer,8,8,8, {13,26}, {39,13}, {13,76});
                face(layer+8,8,8,8, {39,13}, {87,22}, {39,63});
            }
            graphics.Restore(saved);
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

        void Icon(Gdiplus::Graphics& graphics, int index, Gdiplus::RectF rect, Gdiplus::Color color) const
        {
            using namespace Gdiplus;
            // Each cell is a proportionally scaled original with its alpha intact.
            const ColorMatrix tint = {{
                {color.GetR()/255.f,0,0,0,0}, {0,color.GetG()/255.f,0,0,0},
                {0,0,color.GetB()/255.f,0,0}, {0,0,0,color.GetA()/255.f,0}, {0,0,0,0,1}
            }};
            ImageAttributes attributes;
            attributes.SetColorMatrix(&tint);
            graphics.DrawImage(icons_.get(), rect, 128.f * index, 0.f, 128.f, 128.f, UnitPixel, &attributes);
        }

        void DrawNavigation(Gdiplus::Bitmap& target, const Layout& layout, const View& view, float radius) const
        {
            using namespace Gdiplus;
            Graphics graphics(&target);
            graphics.SetSmoothingMode(SmoothingModeAntiAlias);
            const float u = layout.bar.Height / 94;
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
                    SolidBrush fill(Color(150, 0, 0, 0));
                    graphics.FillPath(&fill, &path);
                }
                for (int i = 0; !bar && i < 12; ++i)
                {
                    auto inner = rect;
                    inner.Inflate(-i * 2 * u, -i * 2 * u);
                    edge(inner, r - i * 2 * u, 3 * u, Color(BYTE(4 * (12 - i)), 255, 255, 255));
                }
                edge(rect, r, 4 * u, Color(128, 255, 255, 255));
            };
            glass(layout.panel, radius, false);
            glass(layout.bar, layout.bar.Height / 2, true);
            const float t = view.tabPosition.value_or(float(view.navigation.Tab()));
            for (int i = 0; i < 3; ++i)
            {
                auto bounds = layout.tabs[i];
                bounds.Inflate(-4 * u, -4 * u);
                SolidBrush black(Color(130, 0, 0, 0));
                graphics.FillEllipse(&black, bounds);
                bounds.Inflate(-13 * u, -13 * u);
                const float f = (std::min)(1.f, std::abs(t-i));
                Icon(graphics, i, bounds, Color(255, BYTE(255*f), BYTE(204 + 51*f), 255));
            }
            auto active = layout.tabs[0];
            active.X += t * (layout.tabs[1].X - active.X);
            for (int i = 6; i > 0; --i)
                edge(active, active.Height / 2, (4 + 3 * i) * u, Color(BYTE(5 * (7 - i)),255,255,255));
            edge(active, active.Height / 2, 5 * u, Color(128,255,255,255));
        }

        void DrawPage(Gdiplus::Graphics& graphics, const Layout& layout, const View& view,
            Gdiplus::Bitmap* background) const
        {
            using namespace Gdiplus;
            if (layout.opacity <= 0) return;
            const auto saved = graphics.Save();
            const auto alpha = [&](float a) { return BYTE(a * layout.opacity + .5f); };
            const Color controlFill(alpha(184), 0, 0, 0);
            auto* target = &graphics;
            auto box = [&](RectF bounds, float r, Color fill)
            {
                GraphicsPath path;
                Rounded(path, bounds, r);
                SolidBrush brush(fill);
                target->FillPath(&brush, &path);
            };
            const Color accent((UINT(alpha(255)) << 24) | view.mainColor), white(alpha(255),255,255,255);

            auto text = [&](const std::wstring& value, RectF rect, float size, StringAlignment align, Color color, bool heading = false)
            {
                if (value.empty() || rect.Width <= 0 || rect.Height <= 0) return;
                GraphicsPath path;
                path.AddString(value.c_str(), -1, heading && title_ ? title_.get() : menuFont_.get(),
                    heading && title_ ? FontStyleRegular : menuStyle_, size, PointF(0, 0), nullptr);
                RectF ink;
                if (path.GetBounds(&ink) != Ok || ink.Width <= 0 || ink.Height <= 0) return;
                const float scale = (std::min)({1.f, rect.Width / ink.Width, rect.Height / ink.Height});
                const float space = rect.Width - ink.Width * scale;
                const float x = rect.X + (align == StringAlignmentFar ? space : align == StringAlignmentCenter ? space / 2 : 0);
                Matrix position(scale, 0, 0, scale, x - ink.X * scale,
                    rect.Y + (rect.Height - ink.Height * scale) / 2 - ink.Y * scale);
                path.Transform(&position);
                SolidBrush brush(color);
                target->FillPath(&brush, &path);
            };
            auto indicator = [&](RectF rect, Control key)
            {
                const float t = view.switchPosition[key].value_or(view.enabled[key] ? 1.f : 0.f);
                const auto mix = [t](BYTE channel, int base) { return BYTE(base + (channel - base) * t + .5f); };
                const auto color = [&](float opacity, int base)
                {
                    return Color(alpha(opacity), mix(0,base), mix(204,base), mix(255,base));
                };
                if (key < Settings)
                    box(rect, rect.Height * .30f, color(255,255));
                else
                {
                    box(rect, rect.Height / 2, color(255,83));
                    const float d = rect.Height * .8f;
                    SolidBrush knob(white);
                    graphics.FillEllipse(&knob, rect.X + rect.Height * .1f + t * (rect.Width - rect.Height),
                        rect.Y + rect.Height * .1f, d, d);
                }
                return color(255,255);
            };
            auto headerButton = [&](RectF rect, int icon, Color color)
            {
                box(rect, rect.Height * .32f, controlFill);
                GraphicsPath outline;
                Rounded(outline, rect, rect.Height * .32f);
                Pen pen(Color(alpha(128), 255,255,255), rect.Height * .045f);
                graphics.DrawPath(&pen, &outline);
                rect.Inflate(-rect.Width * .18f, -rect.Height * .18f);
                Icon(graphics, icon, rect, color);
            };
            auto rowBox = [&](RectF rect) { box(rect, rect.Height * .33f, controlFill); };
            for (const auto& item : layout.items)
            {
                RectF rect = item.rect;
                if (item.control == Avatar)
                {
                    const auto page = view.navigation.page;
                    if (Grid(page))
                        DrawPortrait(graphics, rect);
                    else
                    {
                        const auto heading = Module(page);
                        std::wstring name = Label(heading);
                        std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return wchar_t(towupper(c)); });
                        text(name, layout.title, layout.fontSize * 3.2f, StringAlignmentCenter, white, true);
                        headerButton(rect, 3, white);
                        if (heading != Settings)
                            headerButton(layout.favorite, 1, view.navigation.Favorite(heading) ? Color(alpha(255),0,204,255) : white);
                    }
                    if (!Grid(page) || layout.maxScroll)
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
                            rowBox(row);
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
                if (Grid(view.navigation.page))
                {
                    rect = item.Scaled(view.scale[item.control]);
                    const auto h = rect.Height;
                    rowBox(rect);
                    const auto label = item.control == MenuPacks ? white :
                        indicator({rect.GetRight() - .85f*h, rect.Y + .18f*h, .64f*h, .64f*h}, item.control);
                    if (Configurable(item.control))
                    {
                        auto gear = Layout::Gear(rect, item.control);
                        box(gear, gear.Height * .3f, Color(alpha(55),255,255,255));
                        gear.Inflate(-gear.Width * .145f, -gear.Height * .145f);
                        Icon(graphics, 4, gear, white);
                    }
                    rect.X += h * .21f;
                    rect.Width -= h * 2.05f;
                    const auto& status = view.values[item.control];
                    if (!status.empty()) rect.Height *= .60f;
                    text(Label(item.control), rect, status.empty() ? layout.fontSize * (1 + view.scale[item.control]) : h * .45f, StringAlignmentNear, label);
                    if (!status.empty())
                    {
                        rect.Y += rect.Height;
                        rect.Height = .33f*h;
                        text(status, rect, h * .29f, StringAlignmentNear, white);
                    }
                }
                else
                {
                    rowBox(rect);
                    const RowParts parts(rect, item.control, view.values[item.control].size());
                    const auto label = parts.toggle.IsEmptyArea() ? white : indicator(parts.toggle, RowSwitch(item.control));
                    const auto parent = Dependency(item.control);
                    const float active = parent == item.control ? 1.f :
                        view.switchPosition[parent].value_or(view.enabled[parent] ? 1.f : 0.f);
                    const auto dim = [&](Color color, float a)
                    {
                        return Color(BYTE(color.GetA() * (a + (1-a)*active)), color.GetR(), color.GetG(), color.GetB());
                    };
                    text(Label(item.control), parts.label, layout.fontSize, StringAlignmentNear, dim(label, .25f));
                    if (!parts.track.IsEmptyArea())
                    {
                        const auto& track = parts.track;
                        const float x = parts.ThumbCenter(view.DisplayProgress(item.control));
                        box(track, track.Height / 2, dim(Color(alpha(255),161,161,161), .5f));
                        if (x > track.X)
                            box({track.X, track.Y, x - track.X, track.Height}, track.Height / 2, dim(accent, .5f));
                        const float d = parts.thumb;
                        SolidBrush handle(dim(white, .5f));
                        graphics.FillEllipse(&handle, x - d / 2, rect.Y + (rect.Height - d) / 2, d, d);
                        if (active < 1)
                        {
                            const Color shade(alpha(128 * (1-active)),0,0,0);
                            box(track, track.Height / 2, shade);
                            SolidBrush cover(shade);
                            graphics.FillEllipse(&cover, x-d/2, rect.Y + (rect.Height-d)/2, d,d);
                        }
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
                            StringAlignmentCenter, dim(white, .25f));
                    }
                }
            }
            graphics.Restore(saved);
            if (layout.maxScroll > 0)
            {
                const auto& thumb = layout.scrollThumb;
                box(thumb, thumb.Width / 2, white);
            }
            if (!view.toast.empty() && view.toastOpacity > 0)
            {
                // Toasts belong to the stationary glass above the navigation.
                // Page layers are clipped to the panel during a slide.
                std::unique_ptr<Graphics> stationary;
                if (background)
                {
                    stationary = std::make_unique<Graphics>(background);
                    stationary->SetSmoothingMode(SmoothingModeAntiAlias);
                    target = stationary.get();
                }
                else graphics.ResetClip();
                const auto& bar = layout.bar;
                const float h = layout.toastHeight;
                const float width = (std::min)(layout.panel.Width, h * (.42f * view.toast.size() + 1.2f));
                RectF toast(bar.X + (bar.Width - width)/2, (bar.Y-h)/2, width, h);
                box(toast, h/2, Color(alpha(210 * view.toastOpacity),0,0,0));
                toast.Inflate(-h * .38f, 0);
                text(view.toast, toast, h * .58f, StringAlignmentCenter, Color(alpha(255 * view.toastOpacity),255,255,255));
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
            const float glowWidth = closing ? radius * .7f : (std::min)({radius * 1.9f, panel.X - .5f, panel.Y - .5f, target.GetHeight() - panel.GetBottom() - .5f});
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
        std::unique_ptr<Gdiplus::Bitmap> avatar_, icons_, skin_;
        std::unique_ptr<Gdiplus::PrivateFontCollection> titleFonts_;
        std::unique_ptr<Gdiplus::FontFamily> title_;
        std::unique_ptr<Gdiplus::PrivateFontCollection> privateFonts_;
        std::unique_ptr<Gdiplus::FontFamily> menuFont_;
        int menuStyle_ = 0;
        std::unique_ptr<Gdiplus::FontFamily> family_;
    };
}
