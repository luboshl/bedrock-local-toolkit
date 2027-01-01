#pragma once

#include "ClientMenu.h"
#include <objidl.h>
#include <gdiplus.h>
#include <array>
#include <atomic>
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

        static Gdiplus::RectF Square(const Gdiplus::RectF& row, float right)
        {
            const float side = row.Height * (50.f / 82);
            return {right - side, row.Y + (row.Height - side) / 2, side, side};
        }

        RowParts(const Gdiplus::RectF& row, Control control, size_t characters = 0)
        {
            const float h = row.Height;
            const float gap = h * .21f;
            const float right = row.GetRight() - h * .13f;
            const float center = row.Y + h / 2;
            thumb = h * (38.f / 82);
            float limit = right;
            if (control == ResetSettings) return;
            const bool switchOnly = control == MenuNametagHud || control == MenuShowCurrentFov ||
                control == TabAvatars || control == TabTitle || control == TabCount ||
                control == UseCustomKey || control == AutoReqEnabled;
            if (!switchOnly)
            {
                const bool key = control == TabKey || control == SneakKey || control == ActivationKey || control == OpenKey || control == MainColor;
                const float width = h * (control == MainColor ? 4.5f : key && characters > 4 ? (std::min)(5.f, characters * .32f) : 1.4f);
                value = {right - width, center - h * .35f, width, h * .70f};
                limit = value.X - gap;
                if (!key)
                {
                    const float start = row.X + row.Width * .503f;
                    track = {start, center - h * .0915f, limit - start, h * .183f};
                    limit = start - h * .16f;
                }
            }
            if (switchOnly || RowSwitch(control) != control)
            {
                toggle = Square(row, switchOnly ? row.GetRight() - h * (18.f / 82) : limit);
                limit = toggle.X - gap;
            }
            label = {row.X, row.Y, limit - row.X, h};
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
            hit.Inflate(thumb * .15f, thumb / 2);
            return hit.Contains(x, y);
        }
    };

    struct Layout
    {
        static constexpr int kVisibleSettingsRows = 6;
        Gdiplus::RectF panel, bar, tabs[3], favorite;
        float toastHeight;
        float PanelRadius() const { return (std::min)(panel.Width, panel.Height) * .06f; }
        float BarRadius() const { return bar.Height / 2; }
        static bool InsideRounded(const Gdiplus::RectF& box, float radius, float x, float y)
        {
            if (!box.Contains(x, y)) return false;
            const float dx = (std::max)(0.f, std::abs(x - (box.X + box.Width / 2)) - (box.Width / 2 - radius));
            const float dy = (std::max)(0.f, std::abs(y - (box.Y + box.Height / 2)) - (box.Height / 2 - radius));
            return dx * dx + dy * dy <= radius * radius;
        }
        bool OnGlass(float x, float y) const
        {
            return InsideRounded(panel, PanelRadius(), x, y) || InsideRounded(bar, BarRadius(), x, y);
        }
        static Gdiplus::RectF Gear(const Gdiplus::RectF& rect, Control)
        {
            const float h = rect.Height;
            return {rect.GetRight() - h * (139.f/86),
                rect.Y + h * (18.f/86), h * (50.f/86), h * (50.f/86)};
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
        Gdiplus::RectF scrollTrack, scrollThumb;
        float ScrollTravel() const { return scrollTrack.Height - scrollThumb.Height; }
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
            // Keep enough room above the pill for a legible prompt at rest.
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
            const float gap = (home ? 24.75f : 15.5f) * u;
            const float columnGap = 22 * u;
            const float inset = (home ? 44 : 34) * u;
            const float diameter = (home ? 216 : 96) * u;
            const float shift = w * PageTravel(pageOffset);
            opacity = 1.f - std::clamp(std::abs(pageOffset), 0.f, 1.f);
            const float left = panel.X + inset + shift;
            const float inner = w - inset * 2;
            const float avatarX = home ? panel.X + (w - diameter) / 2 : panel.X + inset;
            const auto& controls = nav.Items();
            if (home || !controls.empty())
                items.push_back({Avatar, RectF(avatarX + shift, panel.Y + (home ? 32 : 34) * u, diameter, diameter), 0});
            if (Module(nav.page) != Settings)
                favorite = RectF(left + inner - diameter, panel.Y + 34 * u, diameter, diameter);
            fontSize = (home ? 49 : 42) * u;
            const float top = panel.Y + (home ? 277 : 189) * u;
            if (!home)
                title = RectF(left + diameter + gap, panel.Y + 40 * u, inner - 2 * (diameter + gap), 112 * u);
            columns = home ? Navigation::kHomeColumns : 1;
            int count = 0;
            visualRows.resize(controls.size());
            for (size_t i = 1; i < controls.size(); ++i)
            {
                if (RowSwitch(controls[i]) == controls[i]) ++count;
                visualRows[i] = (count - 1) / columns;
            }
            const int rows = (count + columns - 1) / columns;
            slots = home ? 5 : kVisibleSettingsRows;
            rowHeight = (home ? 86 : 82) * u;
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
                scrollTrack = RectF(viewport.GetRight() + (inset - thumbWidth) / 2, viewport.Y, thumbWidth, viewport.Height);
                scrollThumb = RectF(scrollTrack.X, thumbTop, thumbWidth, thumbHeight);
            }
            const float cellWidth = (inner - columnGap * (columns - 1)) / columns;
            for (int i = 1; i < static_cast<int>(controls.size()); ++i)
            {
                const auto control = controls[i];
                if (!home && i + 1 < controls.size() && RowSwitch(controls[i + 1]) == control) continue;
                const float x = left + ((i - 1) % columns) * (cellWidth + columnGap);
                const float y = top + visualRows[i] * rowPitch - offset;
                if (y + rowHeight <= viewport.Y + .001f || y >= viewport.GetBottom() - .001f)
                    continue;
                const float boxWidth = control == ResetSettings ?
                    rowHeight * (nav.page == Page::General ? 6.4f : 4.55f) : cellWidth;
                items.push_back({control, RectF(x + (cellWidth - boxWidth) / 2, y, boxWidth, rowHeight), i});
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
            return (viewport.Contains(x, y) || scrollTrack.Contains(x, y))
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
            if (opacity <= 0 || !panel.Contains(x, y)) return -1;
            int fallback = -1;
            // The last painted box is on top during a grid transition.
            for (int i = static_cast<int>(items.size()) - 1; i >= 0; --i)
            {
                const auto& item = items[i];
                const bool tile = columns == Navigation::kHomeColumns && item.control != Avatar;
                if (item.control != Avatar && (!tile || maxScroll) && !viewport.Contains(x, y)) continue;
                if (tile)
                {
                    const float scale = motion ? motion->scale[item.control] : 0;
                    const auto painted = item.Scaled(scale);
                    if (InsideRounded(painted, painted.Height * .33f, x, y)) return item.index;
                    // Preserve the original rectangular target at an isolated
                    // corner or during contraction. Any painted tile wins first.
                    if (fallback < 0 && item.rect.Contains(x, y)) fallback = item.index;
                    continue;
                }
                const auto& rect = item.rect;
                if (!rect.Contains(x, y)) continue;
                if (item.control == Avatar && columns == Navigation::kHomeColumns) return -1;
                if (item.control != Avatar)
                {
                    const RowParts parts(rect, item.control);
                    if (RowSwitch(item.control) != item.control && parts.toggle.Contains(x, y))
                        return item.index - 1;
                    if (!parts.track.IsEmptyArea() && !parts.OnSlider(x, y) && !parts.OnValue(x, y))
                        return -1;
                }
                return item.index;
            }
            return fallback;
        }
    };

    // Grid units keep interrupted motion independent of the raster size.
    struct TilePosition
    {
        float column, row;
    };
    using TilePositions = std::array<std::optional<TilePosition>, Settings + 1>;

    struct View
    {
        TilePositions tiles{};
        bool movingTiles = false;
        Navigation navigation;
        unsigned mainColor = kDefaultMainColor;
        float gear[Settings + 1]{};
        std::optional<float> star;
        bool confirmReset = false;
        std::wstring toast;
        float toastOpacity = 0;
        float scale[Settings + 1]{};
        float progress[ResetSettings + 1]{};
        std::optional<float> sliderPosition[ResetSettings + 1];
        std::optional<Control> dragging;
        float DisplayProgress(Control key) const { return sliderPosition[key].value_or(progress[key]); }
        std::optional<float> tabWeight[3];
        float valueScale[ResetSettings + 1]{};
        std::wstring values[ResetSettings + 1];
        bool enabled[ResetSettings + 1]{};
        std::optional<float> switchPosition[ResetSettings + 1];
    };

    inline Layout GridLayout(Layout layout, const View& view)
    {
        if (!Grid(view.navigation.page) || layout.maxScroll) return layout;
        if (view.movingTiles)
            layout.items.erase(std::remove_if(layout.items.begin(), layout.items.end(), [&](const Item& item)
            {
                return item.control != Avatar && !view.tiles[item.control];
            }), layout.items.end());
        const float gap = layout.rowHeight * (22.f / 86);
        // Use the same sampled rectangles for paint, masks and queued input.
        for (auto& item : layout.items)
        {
            if (item.control == Avatar) continue;
            const auto& position = view.tiles[item.control];
            if (!position) continue;
            item.rect.X = layout.viewport.X + position->column * (item.rect.Width + gap);
            item.rect.Y = layout.viewport.Y + position->row * layout.rowPitch;
        }
        return layout;
    }

    struct GridMotion
    {
        std::optional<Page> page;
        TilePositions source{}, displayed{};
        Motion travel{};
        // Several bitmaps can be prepared for one destination. Give each
        // change its own identity, even when reversing to the previous tab.
        uint64_t pending = 0;

        void Confirm(double now)
        {
            if (!pending) return;
            travel.start = now;
            pending = 0;
        }

        bool Sample(View& view, double now)
        {
            const Page next = view.navigation.page;
            if (!Grid(next))
            {
                *this = {};
                return false;
            }
            if (page && next != *page)
            {
                static std::atomic<uint64_t> nextId{};
                pending = ++nextId;
                source = displayed;
                travel = {1, 0, 0, 155};
            }
            page = next;
            const float remaining = pending ? 1.f : travel.At(now);
            displayed = {};
            int index = 0;
            for (const auto key : view.navigation.Items())
            {
                if (key == Avatar) continue;
                TilePosition tile{float(index % Navigation::kHomeColumns), float(index / Navigation::kHomeColumns)};
                ++index;
                if (remaining && source[key])
                {
                    // Use one fraction for both axes and every shared box.
                    // Moving one axis first can send two neighbours through
                    // exactly the same slot when they exchange columns.
                    tile.column += (source[key]->column - tile.column) * remaining;
                    tile.row += (source[key]->row - tile.row) * remaining;
                }
                displayed[key] = tile;
            }
            // Reveal new tiles only after shared boxes clear their slots.
            // Reserve the remaining path so a tile cannot flash on and off.
            if (remaining)
            {
                for (auto key : view.navigation.Items())
                {
                    if (source[key] || !displayed[key]) continue;
                    int slot = 0;
                    for (auto other : view.navigation.Items())
                    {
                        if (other == Avatar) continue;
                        const float x = float(slot % Navigation::kHomeColumns);
                        const float y = float(slot / Navigation::kHomeColumns);
                        ++slot;
                        if (!source[other] || !displayed[other]) continue;
                        const auto crosses = [](float start, float end, float at, float clearance)
                        {
                            return (std::min)(start, end) < at + clearance && (std::max)(start, end) > at - clearance;
                        };
                        if (crosses(displayed[other]->column, x, displayed[key]->column, .98f) &&
                            crosses(displayed[other]->row, y, displayed[key]->row, .81f))
                        {
                            displayed[key].reset();
                            break;
                        }
                    }
                }
            }
            view.movingTiles = remaining > 0;
            view.tiles = displayed;
            return remaining > 0;
        }
    };

    struct SwitchMotion
    {
        GridMotion grid;
        std::optional<Motion> positions[ResetSettings + 1];

        std::optional<Motion> tabs[3], stars[Settings + 1];
        std::wstring lastValue[ResetSettings + 1];
        Motion valuePulse[ResetSettings + 1];
        std::optional<Motion> sliders[ResetSettings + 1];

        // A closing bitmap holds the last sampled position. On reversal,
        // resume the same easing curve without spending time behind the fade.
        void Resume(double sampledAt, double now)
        {
            grid.travel.start += now - sampledAt;
            for (auto& star : stars)
                if (star) star->start += now - sampledAt;
            for (auto& tab : tabs)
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
            bool moving = grid.Sample(view, now);
            for (int i = 0; i < 3; ++i)
            {
                const float target = view.navigation.page == kTabs[i] ? 1.f : 0.f;
                auto& tab = tabs[i];
                if (!tab) tab = Motion{target, target};
                if (target != tab->to) tab = Motion{tab->At(now), target, now, 155};
                view.tabWeight[i] = tab->At(now);
                moving |= *view.tabWeight[i] != target;
            }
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
                if (key == Avatar) continue;
                auto& position = positions[key];
                const float target = view.enabled[key] ? 1.f : 0.f;
                if (!position || !Grid(view.navigation.page)) position = Motion{target, target};
                position->Animate(target, now, 120);
                view.switchPosition[key] = position->At(now);
                moving |= view.switchPosition[key] != target;
            }
            for (auto* layer : {&view, outgoing})
            {
                if (!layer) continue;
                const auto module = Module(layer->navigation.page);
                if (module == Settings) continue;
                auto& star = stars[module];
                const float target = view.navigation.Favorite(module) ? 1.f : 0.f;
                if (!star) star = Motion{target, target};
                star->Animate(target, now, 120);
                layer->star = star->At(now);
                moving |= layer->star != target;
            }
            for (auto control : {MenuInEnabled, MenuOutEnabled, MenuSmoothing, MenuNametagHud, MenuEaseOut, MenuShowCurrentFov, UseCustomKey, AutoReqEnabled, BlurEnabled,
                PanelEnabled, BoxEnabled, TabAvatars, TabTitle, TabCount})
            {
                const auto page = control >= TabKey && control <= TabCount ? Page::TabList :
                    (control == BlurEnabled || control == PanelEnabled || control == BoxEnabled) ? Page::General : control == MenuNametagHud ? Page::Nametag :
                    control == UseCustomKey ? Page::Sneak : control == AutoReqEnabled ? Page::AutoReq : Page::Zoom;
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
            family_.reset();
            privateFonts_.reset();
            menuFont_.reset();
            avatar_.reset();
            if (token_) Gdiplus::GdiplusShutdown(token_);
            token_ = 0;
        }

        bool Ready() const { return ready_; }
        const Gdiplus::FontFamily* PixelFont() const { return ready_ ? family_.get() : nullptr; }

        // Upload the capsule, portrait and lettering once as a single atlas.
        // Animation samples three independent regions without stretching the ink.
        bool DrawNotice(Gdiplus::Bitmap& target, Notice kind, unsigned mainColor = kDefaultMainColor,
            NoticeWidths* widths = nullptr) const
        {
            using namespace Gdiplus;
            if (!family_ || !family_->IsAvailable() || !avatar_) return false;
            const RectF panel(32, 32, kNoticeSpan - 64, 200);
            if (!PaintPanel(target, panel, panel.Height / 2, true)) return false;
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
            const float radius = layout.PanelRadius();
            auto& glass = background ? *background : target;
            if (!PaintPanel(glass, panel, radius)) return false;
            DrawNavigation(glass, layout, view);
            return DrawContent(target, layout, view, background);
        }

        bool DrawContent(Gdiplus::Bitmap& target, const Layout& layout, const View& view,
            Gdiplus::Bitmap* background = nullptr, bool showToast = true) const
        {
            using namespace Gdiplus;
            Graphics graphics(&target);
            if (graphics.GetLastStatus() != Ok) return false;
            graphics.SetSmoothingMode(SmoothingModeAntiAlias);
            graphics.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            GraphicsPath clip;
            Rounded(clip, layout.panel, layout.PanelRadius());
            graphics.SetClip(&clip);
            DrawPage(graphics, layout, view, background, showToast);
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

        static Gdiplus::Color ActiveColor(unsigned rgb, float weight, BYTE alpha)
        {
            const Gdiplus::Color accent(0xff000000u | rgb);
            const auto channel = [weight](BYTE value) { return BYTE(255 - (255 - value) * weight + .5f); };
            return Gdiplus::Color(alpha, channel(accent.GetR()), channel(accent.GetG()), channel(accent.GetB()));
        }

        void DrawNavigation(Gdiplus::Bitmap& target, const Layout& layout, const View& view) const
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
            GraphicsPath path;
            Rounded(path, layout.bar, layout.BarRadius());
            SolidBrush fill(Color(184, 0, 0, 0));
            graphics.FillPath(&fill, &path);
            edge(layout.bar, layout.BarRadius(), (std::max)(1.f, 4 * u), Color(178, 255, 255, 255));
            for (int i = 0; i < 3; ++i)
            {
                auto bounds = layout.tabs[i];
                bounds.Inflate(-4 * u, -4 * u);
                const float active = view.tabWeight[i].value_or(view.navigation.page == kTabs[i] ? 1.f : 0.f);
                SolidBrush circle(ActiveColor(view.mainColor, active, BYTE(46 + 209 * active)));
                graphics.FillEllipse(&circle, bounds);
                bounds.Inflate(-13 * u, -13 * u);
                // Alpha centroids of the house and star are 8 and 7 source
                // pixels below the center of their 128-pixel atlas cells.
                if (i < 2) bounds.Y -= bounds.Height * (i == 0 ? 8.f : 7.f) / 128;
                Icon(graphics, i, bounds, Color(255,255,255));
            }
        }

        void DrawPage(Gdiplus::Graphics& graphics, const Layout& layout, const View& view,
            Gdiplus::Bitmap* background, bool showToast) const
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

            enum class Type { Body, Heading, Value, Label };
            auto text = [&](const std::wstring& value, RectF rect, float size, StringAlignment align, Color color,
                Type type = Type::Body)
            {
                if (value.empty() || rect.Width <= 0 || rect.Height <= 0) return;
                const auto* font = type == Type::Heading && title_ ? title_.get() :
                    type == Type::Value ? family_.get() : menuFont_.get();
                const int style = font == menuFont_.get() ? menuStyle_ : FontStyleRegular;
                GraphicsPath path;
                path.AddString(value.c_str(), -1, font, style, size, PointF(0, 0), nullptr);
                RectF ink;
                if (path.GetBounds(&ink) != Ok || ink.Width <= 0 || ink.Height <= 0) return;
                RectF reference = ink;
                float scale = (std::min)({1.f, rect.Width / ink.Width, rect.Height / ink.Height});
                if (type == Type::Label)
                {
                    // Center capitals on a common baseline. Descenders must not raise the whole label.
                    GraphicsPath cap;
                    cap.AddString(L"F", 1, font, style, size, PointF(0, 0), nullptr);
                    if (cap.GetBounds(&reference) != Ok || reference.Height <= 0) return;
                    const float capHeight = rect.Height * (Grid(view.navigation.page) ? 34.f / 86 : 29.f / 82);
                    scale = capHeight / reference.Height;
                    // Fit long labels while keeping left, top and bottom cap insets equal.
                    if (ink.Width > reference.Height / 2)
                        scale = (std::min)(scale, (rect.Width - rect.Height / 2) / (ink.Width - reference.Height / 2));
                    if (scale <= 0) return;
                    rect.X += (rect.Height - scale * reference.Height) / 2;
                }
                const float space = rect.Width - ink.Width * scale;
                const float x = rect.X + (align == StringAlignmentFar ? space : align == StringAlignmentCenter ? space / 2 : 0);
                Matrix position(scale, 0, 0, scale, x - ink.X * scale,
                    rect.Y + (rect.Height - reference.Height * scale) / 2 - reference.Y * scale);
                path.Transform(&position);
                SolidBrush brush(color);
                target->FillPath(&brush, &path);
            };
            auto square = [&](RectF rect, float t)
            {
                box(rect, rect.Height * .28f, ActiveColor(view.mainColor, t, alpha(46 + 209 * t)));
                return ActiveColor(view.mainColor, t, alpha(255));
            };
            auto indicator = [&](RectF rect, Control key)
            {
                return square(rect, view.switchPosition[key].value_or(view.enabled[key] ? 1.f : 0.f));
            };
            auto headerButton = [&](RectF rect, int icon, Color color, float weight = 1.f)
            {
                box(rect, rect.Height * .38f, Color(alpha(46 * weight),255,255,255));
                GraphicsPath outline;
                Rounded(outline, rect, rect.Height * .38f);
                Pen pen(Color(alpha(105 * weight), 255,255,255), rect.Height * .05f);
                graphics.DrawPath(&pen, &outline);
                const float inset = rect.Width * (icon == 4 ? .07f : .15f);
                rect.Inflate(-inset, -inset);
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
                        DrawAvatar(graphics, rect);
                    else
                    {
                        const auto heading = Module(page);
                        std::wstring name = Label(heading);
                        std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return wchar_t(towupper(c)); });
                        text(name, layout.title, layout.fontSize * 3.2f, StringAlignmentCenter, white, Type::Heading);
                        headerButton(rect, 3, white);
                        if (heading != Settings)
                        {
                            const float t = view.star.value_or(view.navigation.Favorite(heading) ? 1.f : 0.f);
                            headerButton(layout.favorite, 1, ActiveColor(view.mainColor, t, alpha(255)));
                        }
                    }
                    if (!Grid(page) || layout.maxScroll)
                        graphics.SetClip(layout.viewport, CombineModeIntersect);
                    continue;
                }
                if (Grid(view.navigation.page))
                {
                    rect = item.Scaled(view.scale[item.control]);
                    const auto h = rect.Height;
                    rowBox(rect);
                    const auto label = indicator({rect.GetRight() - h * (68.f/86), rect.Y + h * (18.f/86), h * (50.f/86), h * (50.f/86)}, item.control);
                    if (Configurable(item.control))
                    {
                        auto gear = Layout::Gear(rect, item.control);
                        headerButton(gear, 4, white, view.gear[item.control]);
                    }
                    rect.Width -= h * 2.05f;
                    const auto& status = view.values[item.control];
                    if (!status.empty()) rect.Height *= .60f;
                    text(item.control == MenuAutoReq ? L"Auto RQ" : Label(item.control), rect, status.empty() ? layout.fontSize * (1 + view.scale[item.control]) : h * .45f, StringAlignmentNear, label, Type::Label);
                    if (!status.empty())
                    {
                        rect.X += (rect.Height - rect.Height * 34.f / 86) / 2;
                        rect.Y += rect.Height;
                        rect.Height = .33f*h;
                        text(status, rect, h * .29f, StringAlignmentNear, white);
                    }
                }
                else
                {
                    rowBox(rect);
                    if (item.control == ResetSettings)
                    {
                        const auto label = view.navigation.page != Page::General ? L"RESET SETTINGS" :
                            view.confirmReset ? L"CONFIRM RESET ALL" : L"RESET ALL SETTINGS";
                        rect.Inflate(-rect.Height * .25f, 0);
                        text(label, rect, rect.Height * .49f, StringAlignmentCenter, white);
                        continue;
                    }
                    const RowParts parts(rect, item.control, view.values[item.control].size());
                    const auto label = parts.toggle.IsEmptyArea() ? white : indicator(parts.toggle, RowSwitch(item.control));
                    const auto parent = Dependency(item.control);
                    const float active = parent == item.control ? 1.f :
                        view.switchPosition[parent].value_or(view.enabled[parent] ? 1.f : 0.f);
                    const auto dim = [&](Color color)
                    {
                        const float brightness = .27f + .73f * active;
                        return Color(color.GetA(), BYTE(color.GetR() * brightness),
                            BYTE(color.GetG() * brightness), BYTE(color.GetB() * brightness));
                    };
                    text(Label(item.control), parts.label, layout.fontSize, StringAlignmentNear, label, Type::Label);
                    if (!parts.track.IsEmptyArea())
                    {
                        const auto& track = parts.track;
                        const float x = parts.ThumbCenter(view.DisplayProgress(item.control));
                        box(track, track.Height / 2, dim(Color(alpha(255),161,161,161)));
                        if (x > track.X)
                            box({track.X, track.Y, x - track.X, track.Height}, track.Height / 2, dim(accent));
                        const float d = parts.thumb;
                        SolidBrush handle(dim(accent));
                        graphics.FillEllipse(&handle, x - d / 2, rect.Y + (rect.Height - d) / 2, d, d);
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
                            StringAlignmentCenter, Color(alpha(64 + 191 * active),255,255,255), Type::Value);
                    }
                }
            }
            graphics.Restore(saved);
            if (layout.maxScroll > 0)
            {
                const auto& thumb = layout.scrollThumb;
                box(layout.scrollTrack, thumb.Width / 2, Color(alpha(76),255,255,255));
                box(thumb, thumb.Width / 2, white);
            }
            if (showToast && !view.toast.empty() && view.toastOpacity > 0)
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
                const size_t split = view.toast == L"Press a key" ? 8 :
                    view.toast.size() >= 9 && view.toast.compare(view.toast.size()-9, 9, L"FAVORITES") == 0 ? view.toast.size() - 9 : view.toast.size();
                const auto prefix = view.toast.substr(0, split);
                const auto emphasis = view.toast.substr(split);
                const float size = h * .61f;
                const auto measure = [&](const std::wstring& value)
                {
                    GraphicsPath path;
                    if (value.empty()) return 0.f;
                    path.AddString(value.c_str(), -1, menuFont_.get(), menuStyle_, size, PointF(0, 0), nullptr);
                    RectF ink;
                    path.GetBounds(&ink);
                    return ink.Width;
                };
                const float left = measure(prefix), right = measure(emphasis), gap = right ? h * .17f : 0;
                const float width = (std::min)(layout.panel.Width, left + gap + right + h * .6f);
                RectF toast(bar.X + (bar.Width - width)/2, (bar.Y-h)/2 + h * .18f * (1-view.toastOpacity), width, h);
                box(toast, h/2, Color(alpha(184 * view.toastOpacity),0,0,0));
                toast.Inflate(-h * .3f, 0);
                const BYTE a = alpha(255 * view.toastOpacity);
                if (right) toast.Width = left;
                text(prefix, toast, size, StringAlignmentCenter, Color(a,255,255,255));
                toast.X += left + gap;
                toast.Width = right;
                text(emphasis, toast, size, StringAlignmentCenter, ActiveColor(view.mainColor, 1, a));
            }
        }

        // Signed distance to a rounded rectangle, given offsets from its straight edges.
        static float EdgeDistance(float dx, float dy, float radius)
        {
            if (dx <= 0 || dy <= 0) return (std::max)(dx, dy) - radius;
            return std::sqrt(dx * dx + dy * dy) - radius;
        }

        static bool PaintPanel(Gdiplus::Bitmap& target, const Gdiplus::RectF& panel, float radius, bool notice = false)
        {
            using namespace Gdiplus;
            constexpr ARGB panelAlpha = 32; // Pure white at 12.5% opacity.
            const float glowWidth = (std::min)({radius * 1.9f, panel.X - .5f, panel.Y - .5f, target.GetHeight() - panel.GetBottom() - .5f});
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
                auto shade = [&](float dx) -> ARGB
                {
                    const float distance = EdgeDistance(dx, dy, radius);
                    if (!notice && distance < .5f)
                    {
                        const float falloff = std::clamp(1 + distance / radius, 0.f, 1.f);
                        const float stroke = (std::max)(1.f, radius * .07f);
                        const float light = .28f * falloff * falloff + .46f *
                            std::clamp(.5f + stroke + distance, 0.f, 1.f);
                        const float cover = (std::min)(1.f, .5f - distance);
                        const auto white = ARGB(cover * 255 * light + .5f);
                        return ((white + ARGB((1-cover) * 41 + .5f)) << 24) | (white * 0x010101);
                    }
                    if (distance <= -.5f) return panelAlpha * 0x01010101;
                    const float glow = (notice ? .395f : .16f) * GlowProfile(distance, glowWidth);
                    const float coverage = std::clamp(.5f - distance, 0.f, 1.f);
                    const auto white = static_cast<ARGB>(panelAlpha * coverage + .5f);
                    const auto alpha = static_cast<ARGB>(panelAlpha * coverage +
                        255 * (1 - coverage) * glow + .5f);
                    return (alpha << 24) | (white * 0x010101);
                };
                if (dy - radius >= glowWidth)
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
        std::unique_ptr<Gdiplus::Bitmap> avatar_, icons_;
        std::unique_ptr<Gdiplus::PrivateFontCollection> titleFonts_;
        std::unique_ptr<Gdiplus::FontFamily> title_;
        std::unique_ptr<Gdiplus::PrivateFontCollection> privateFonts_;
        std::unique_ptr<Gdiplus::FontFamily> menuFont_;
        int menuStyle_ = 0;
        std::unique_ptr<Gdiplus::FontFamily> family_;
    };
}
