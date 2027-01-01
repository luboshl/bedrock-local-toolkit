#pragma once

#include "ClientMenuDxgi.h"
#include "ClientMenuPainter.h"
#include "ClientMenuProfile.h"
#include "ScreenInput.h"
#include "vendor/minhook/include/MinHook.h"
#include <array>
#include <chrono>
#include <cstring>
#include <intrin.h>
#include <mutex>
#include <optional>
#include <utility>

namespace clientmenu
{
    // These entry points come from COM objects created by the system runtime.
    // Keep the original and installed bytes so detach can verify ownership.
    struct GraphicsHook
    {
        void* target = nullptr;
        void* trampoline = nullptr;
        std::array<BYTE, 16> before{}, installed{};
        bool enabled = false;
        bool verified = false;

        static bool VerifiedForwarder(void* method, HMODULE owner, const std::array<BYTE, 16>& code,
            FARPROC expected)
        {
            if (!expected || code[0] != 0xff || code[1] != 0x25) return false;
            int32_t displacement = 0;
            std::memcpy(&displacement, code.data() + 2, sizeof(displacement));
            const auto slot = reinterpret_cast<uintptr_t>(method) + 6 + displacement;
            MEMORY_BASIC_INFORMATION memory{};
            FARPROC destination = nullptr;
            return VirtualQuery(reinterpret_cast<void*>(slot), &memory, sizeof(memory)) &&
                memory.Type == MEM_IMAGE && memory.AllocationBase == owner &&
                nametag::Read(slot, &destination, sizeof(destination)) && destination == expected;
        }

        template<typename Method>
        bool Install(void* method, HMODULE owner, void* detour, Method& original, FARPROC expectedForwarder = nullptr)
        {
            MEMORY_BASIC_INFORMATION memory{};
            if (!owner || !VirtualQuery(method, &memory, sizeof(memory)) ||
                memory.Type != MEM_IMAGE || memory.AllocationBase != owner ||
                (memory.Protect & 0xff) != PAGE_EXECUTE_READ ||
                !nametag::Read(reinterpret_cast<uintptr_t>(method), before.data(), before.size()))
                return false;
            // Reject pre-existing jump patches and verify the prologue again before enabling.
            if (before[0] == 0xe9 || before[0] == 0xeb || before[0] == 0xcc ||
                (before[0] == 0xff && before[1] == 0x25 &&
                    !VerifiedForwarder(method, owner, before, expectedForwarder))) return false;
            if (MH_CreateHook(method, detour, &trampoline) != MH_OK) return false;
            target = method;
            original = reinterpret_cast<Method>(trampoline);
            if (!nametag::Matches(reinterpret_cast<uintptr_t>(target), before.data(), before.size()) ||
                MH_EnableHook(target) != MH_OK) return false;
            enabled = true;
            return verified = nametag::Read(reinterpret_cast<uintptr_t>(target), installed.data(), installed.size());
        }

        bool Disable()
        {
            if (!target) return true;
            const auto address = reinterpret_cast<uintptr_t>(target);
            if (enabled)
            {
                if (!verified || !nametag::Matches(address, installed.data(), installed.size()) ||
                    MH_DisableHook(target) != MH_OK) return false;
                enabled = false;
            }
            return nametag::Matches(address, before.data(), before.size());
        }

        bool Remove()
        {
            if (!target) return true;
            if (MH_RemoveHook(target) != MH_OK) return false;
            *this = {};
            return true;
        }
    };

    struct MenuPage
    {
        View view;
        float scroll;
        float offset;
    };

    // Shared by the bitmap and navigation events without retaining raster pixels.
    struct MenuState
    {
        MenuPage primary;
        std::optional<MenuPage> outgoing;
        SwitchMotion switches;
        double sampledAt;
        bool moving, selected, keyboard;
        float scrollVelocity;
        uint64_t scrollRevision;
    };

    // Built by the worker once per bitmap. A queued press retains the hit
    // geometry without keeping any raster pixels or graphics resources alive.
    struct MenuGeometry
    {
        uint64_t session;
        int width, height;
        Page page;
        Layout layout;
        HomeMotion home;
        float offset;
        bool interactive;
        unsigned favorites;
        std::array<bool, ResetSettings + 1> disabled{};
        std::array<float, ResetSettings + 1> progress;
        std::unique_ptr<const View> outgoingHome;

        MenuGeometry(uint64_t generation, int clientWidth, int clientHeight, const View& view, Layout bounds,
            const HomeMotion& tiles, float pageOffset, bool enabled, const View* outgoing)
            : session(generation), width(clientWidth), height(clientHeight), page(view.navigation.page),
              layout(std::move(bounds)), home(tiles), offset(pageOffset), interactive(enabled)
        {
            favorites = view.navigation.favorites;
            for (int i = 0; i <= ResetSettings; ++i)
            {
                const auto parent = Dependency(Control(i));
                disabled[i] = parent != i && !view.enabled[parent];
                progress[i] = view.DisplayProgress(Control(i));
            }
            // A delayed press can still freeze a slide after the worker has
            // already prepared its endpoint and discarded the outgoing Home.
            if (offset > 0 && outgoing) outgoingHome = std::make_unique<View>(*outgoing);
        }
    };

    struct MenuInput
    {
        std::shared_ptr<const MenuGeometry> geometry;
        float opacity = 0;
        std::shared_ptr<const MenuState> state;
        std::optional<float> presentedOffset;

        float Offset() const { return presentedOffset.value_or(geometry ? geometry->offset : 0); }
        float PageX(float x) const
        {
            return x - PageTravel(presentedOffset.value_or(0)) * geometry->layout.panel.Width;
        }

        bool MatchesClient(int width, int height) const
        {
            return geometry && geometry->width == width && geometry->height == height;
        }

        bool Fits(int width, int height) const
        {
            return MatchesClient(width, height) && geometry->interactive;
        }

        int TabAt(int x, int y, int width, int height) const
        {
            if (!Fits(width, height)) return -1;
            return geometry->layout.TabAt(ToMenuCoordinate(x, width, opacity), ToMenuCoordinate(y, height, opacity));
        }

        int Hit(int x, int y, int width, int height) const
        {
            if (!Fits(width, height) || std::abs(Offset()) >= 1.f) return -1;
            const float px = ToMenuCoordinate(x, width, opacity);
            const float py = ToMenuCoordinate(y, height, opacity);
            if (!geometry->layout.panel.Contains(px, py)) return -1;
            const auto& layout = geometry->layout;
            const int hit = layout.Hit(PageX(px), py, &geometry->home);
            for (const auto& item : layout.items)
                if (hit == item.index && geometry->disabled[item.control]) return -1;
            return hit;
        }

        bool ScrollAt(int x, int y, int width, int height) const
        {
            if (!Fits(width,height) || std::abs(Offset()) >= 1.f) return false;
            const float px = ToMenuCoordinate(x, width, opacity);
            const float py = ToMenuCoordinate(y, height, opacity);
            const auto& layout = geometry->layout;
            return layout.panel.Contains(px,py) && layout.scrollTrack.Contains(PageX(px),py);
        }

        bool FavoriteAt(int x, int y, int width, int height) const
        {
            if (!Fits(width,height) || std::abs(Offset()) >= 1.f) return false;
            const float px = ToMenuCoordinate(x, width, opacity);
            const float py = ToMenuCoordinate(y, height, opacity);
            return geometry->layout.panel.Contains(px,py) && geometry->layout.favorite.Contains(PageX(px),py);
        }

        bool GearAt(Control key, int x, int y) const
        {
            if (!geometry || !Grid(geometry->page) || !Configurable(key)) return false;
            const auto* item = geometry->layout.Find(key);
            if (!item) return false;
            const float px = ToMenuCoordinate(x, geometry->width, opacity);
            const float py = ToMenuCoordinate(y, geometry->height, opacity);
            return Layout::Gear(item->Scaled(geometry->home.scale[key]), key).Contains(PageX(px), py);
        }
    };

    namespace menupresent
    {
        using Microsoft::WRL::ComPtr;
        using Present = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
        using Execute = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);

        inline GraphicsHook presentHook, executeHook;
        inline Present originalPresent;
        inline Execute originalExecute;
        inline std::atomic<HWND> window{};
        inline std::atomic<bool> observing{false};
        inline std::atomic<bool> drawing{false};
        inline std::atomic<ULONGLONG> lastFrame{0};
        inline std::atomic<ULONGLONG> lastClearFrame{0};
        inline std::atomic<ULONGLONG> lastDraw{0};
        inline std::atomic<HRESULT> drawResult{S_OK};
        inline uintptr_t gameBase;
        inline volatile LONG callbacks;
        inline std::mutex graphicsMutex;
        // A worker can submit its next frame before another worker presents.
        // Each thread keeps its own evidence; the module holds the COM references
        // so detach can release even a submission whose worker never presented.
        using Queue = ComPtr<ID3D12CommandQueue>;
        struct Submission
        {
            Queue queue;
            uint64_t generation = 0;
        };
        // Process termination may stop the graphics threads before the
        // loader runs DLL static destructors. Never call COM or GDI+ under
        // that lock. Normal detach explicitly drains and resets each owner
        // on the worker, before FreeLibraryAndExitThread.
        template<typename T>
        union GraphicsStorage
        {
            T value;
            GraphicsStorage() : value{} {}
            ~GraphicsStorage() {}
        };
        inline GraphicsStorage<std::array<Submission, 64>> submissions;
        inline auto& pendingQueues = submissions.value;
        inline std::mutex submissionMutex;
        inline uint64_t nextGeneration = 0;
        inline thread_local Submission* frame = nullptr;
        inline thread_local uint64_t frameGeneration = 0;
        inline thread_local bool frameRefused = false;

        inline void RecordSubmission(ID3D12CommandQueue* queue)
        {
            if (frameRefused) return;
            std::lock_guard lock(submissionMutex);
            if (frame)
            {
                frameRefused = frame->generation != frameGeneration || frame->queue.Get() != queue;
                return;
            }
            // Workers can exit without presenting. Recycle the oldest slot only
            // under pressure. A displaced worker must refuse its entire frame.
            frame = &pendingQueues.front();
            for (auto& pending : pendingQueues)
            {
                if (!pending.queue)
                {
                    frame = &pending;
                    break;
                }
                if (pending.generation < frame->generation) frame = &pending;
            }
            frame->queue = queue;
            frame->generation = frameGeneration = ++nextGeneration;
        }

        inline Queue TakeSubmission()
        {
            Queue queue;
            if (frame)
            {
                std::lock_guard lock(submissionMutex);
                if (frame->generation == frameGeneration) queue = std::move(frame->queue);
                frame = nullptr;
            }
            if (std::exchange(frameRefused, false)) return {};
            return queue;
        }

        inline std::shared_ptr<const MenuPixels> pixels;
        inline std::shared_ptr<const NoticePixels> noticePixels;
        inline tablist::Display tabDisplay;

        inline bool CheckTabPresentation(uint64_t hold, bool foreground, bool menu, bool gameplay)
        {
            return tabDisplay.Check(hold, foreground && !menu && gameplay);
        }

        inline GraphicsStorage<DxgiPainter> compositor;
        inline auto& painter = compositor.value;
        inline std::atomic<uint64_t> menuSerial{0};

        struct MenuFrame
        {
            std::shared_ptr<const MenuPixels> bitmap;
            float opacity = 0;
            uint64_t serial = 0;
            std::optional<float> offset;
        };

        class PresentedMenu
        {
        public:
            uint64_t Reset(MenuFrame* lastShown = nullptr, bool resuming = false, bool keepNotice = false)
            {
                std::lock_guard lock(mutex_);
                pending_ = {};
                opening_ = {};
                if (lastShown)
                {
                    *lastShown = shown_;
                    if (!keepNotice)
                    {
                        notice_ = {};
                        noticeSerial_ = menuSerial.load();
                    }
                }
                if (lastShown && shown_.bitmap) handoff_ = shown_;
                else if (!resuming && !lastShown) handoff_ = {};
                passive_.store(handoff_.bitmap != nullptr);
                visible_ = {};
                shown_ = {};
                firstShown_.reset();
                gridId_ = 0;
                return ++session_;
            }

            // Only the blurred scene is drawn in the game. Keep its strength
            // synchronized with the worker's last confirmed visual state.
            MenuFrame BackgroundFrame(bool includeClosing = false)
            {
                std::lock_guard lock(mutex_);
                // Closing retires the input session but keeps fading the
                // frozen bitmap. Only a foreground fade can use that pose.
                return shown_.bitmap && (includeClosing || shown_.bitmap->geometry->session == session_) ?
                    shown_ : handoff_;
            }

            bool HasArtwork()
            {
                std::lock_guard lock(mutex_);
                return shown_.bitmap || handoff_.bitmap;
            }

            // The sharp startup banner has one owner throughout its life,
            // including the outgoing slide when Closing interrupts it.
            static bool RetainNotice(const std::shared_ptr<const NoticePixels>& active)
            {
                return active && (active->animation.kind == Notice::Started || active->outgoing);
            }

            // Notice-only frames can precede the first interactive frame on
            // activation. Track the actual game sample separately from input.
            void ConfirmNotice(uint64_t serial, const NoticeSample& sample, bool visible, HWND game = window.load())
            {
                std::lock_guard lock(mutex_);
                if (serial <= noticeSerial_) return;
                noticeSerial_ = serial;
                notice_ = visible ? sample : NoticeSample{};
                noticeWindow_ = game;
                notice_.serial = serial;
            }

            NoticeSample ForegroundNotice(const std::shared_ptr<const NoticePixels>& active)
            {
                std::lock_guard lock(mutex_);
                return active && notice_.retained && noticeWindow_ == window.load() &&
                    (active == notice_.pixels || active->outgoing == notice_.pixels) ? notice_ : NoticeSample{};
            }

            // Select the blur source independently of the notice. Failed
            // background draws never consume the retry or a held image.
            template<typename Draw>
            HRESULT DrawScene(const MenuFrame& active, bool allowHeld, bool notice, Draw draw)
            {
                // The candidate is for Submit after Present. Blur follows
                // the last committed artwork, never a pending opening or
                // closing sample that the worker might discard on focus loss.
                const auto scene = active.bitmap || allowHeld ? BackgroundFrame(active.bitmap != nullptr) : MenuFrame{};
                return notice || (scene.bitmap && (scene.bitmap->HasBlur() || scene.bitmap->preview)) ? draw(scene) : S_OK;
            }

            void SetPassive(const std::shared_ptr<const MenuPixels>& image, float opacity = 0)
            {
                std::lock_guard lock(mutex_);
                handoff_ = {image, opacity};
                passive_.store(image != nullptr);
            }

            bool HasPassive()
            {
                // Ordinary gameplay, including Zoom, needs no menu lock.
                return passive_.load();
            }

            std::optional<LARGE_INTEGER> FirstShown()
            {
                std::lock_guard lock(mutex_);
                return firstShown_;
            }

            void AnchorGrid(GridMotion& grid)
            {
                if (!grid.pending) return;
                std::lock_guard lock(mutex_);
                if (grid.pending == gridId_) grid.Confirm(gridStarted_);
            }

            void Opening(Motion motion)
            {
                std::lock_guard lock(mutex_);
                opening_ = motion;
            }

            MenuFrame Begin(double now = ClockMs())
            {
                std::lock_guard lock(mutex_);
                MenuFrame sample{drawing.load() ? std::atomic_load(&pixels) : nullptr, menuOpacity.load(), ++menuSerial};
                if (sample.bitmap && firstShown_ && opening_.duration > 0)
                    sample.opacity = opening_.Linear(now);
                if (sample.bitmap && !sample.bitmap->background.empty())
                {
                    const auto& slide = sample.bitmap->slide;
                    // Closing retains both the last uploaded texture and the
                    // transform of its last successful foreground presentation.
                    if (sample.bitmap->geometry->session != session_) sample.offset = shown_.offset;
                    else if (slide.start != slideId_) sample.offset = slide.from;
                    else sample.offset = PageOffset(slide, slide.start + (now - slideStarted_));
                }
                return sample;
            }

            MenuFrame Freeze(uint64_t& session)
            {
                std::lock_guard lock(mutex_);
                opening_ = {};
                // Discard pending input and any completion already in flight.
                visible_ = {};
                firstShown_.reset();
                gridId_ = 0;
                pending_ = {};
                last_ = menuSerial.load();
                session = ++session_;
                std::atomic_store(&pixels, shown_.bitmap);
                menuOpacity.store(shown_.opacity);
                return shown_;
            }

            float Reopen()
            {
                std::lock_guard lock(mutex_);
                pending_ = {};
                last_ = menuSerial.load();
                menuOpacity.store(shown_.opacity);
                return shown_.opacity;
            }

            float Opacity()
            {
                std::lock_guard lock(mutex_);
                const auto& visible = shown_.bitmap ? shown_ : handoff_;
                return visible.bitmap ? visible.bitmap->Alpha(visible.opacity) : 0.f;
            }

            MenuInput Read()
            {
                std::lock_guard lock(mutex_);
                return visible_;
            }

            // Only the worker commits surface updates. Coalesce successful
            // game presentations, never allowing a late callback to replace
            // a newer sample or cross a suspension, close or reopen.
            bool Submit(const MenuFrame& sample, HRESULT draw, HRESULT present, bool foreground)
            {
                if (!foreground || draw != S_OK || present != S_OK || !sample.bitmap || !sample.bitmap->geometry)
                    return false;
                std::lock_guard lock(mutex_);
                if (sample.serial <= last_ || sample.serial <= pending_.serial ||
                    (sample.bitmap->geometry->session != session_ && sample.bitmap != shown_.bitmap)) return false;
                pending_ = sample;
                return true;
            }

            MenuFrame Take()
            {
                std::lock_guard lock(mutex_);
                auto sample = std::exchange(pending_, MenuFrame{});
                return sample.serial > last_ ? sample : MenuFrame{};
            }

            // A successful surface commit can race focus loss. The artwork
            // really changed even though its input and timers must not start.
            bool RetainCommit(const MenuFrame& rendered)
            {
                if (!rendered.bitmap || !rendered.bitmap->geometry) return false;
                std::lock_guard lock(mutex_);
                if (rendered.bitmap->geometry->session != session_ || rendered.serial <= last_) return false;
                last_ = rendered.serial;
                shown_ = rendered;
                visible_ = {};
                firstShown_.reset();
                pending_ = {};
                return true;
            }

            // Callbacks can finish out of order. Neither a late completion
            // nor a presentation from a closed menu may replace newer input.
            bool Complete(const MenuFrame& rendered, HRESULT draw, HRESULT present, bool foreground, double now = ClockMs())
            {
                if (!foreground || present != S_OK || !rendered.bitmap || !rendered.bitmap->geometry) return false;
                std::lock_guard lock(mutex_);
                const bool current = rendered.bitmap->geometry->session == session_;
                if ((!current && rendered.bitmap != shown_.bitmap) || rendered.serial <= last_) return false;
                last_ = rendered.serial;
                MenuInput input;
                if (draw == S_OK)
                {
                    // The initial transparent composition starts the clock
                    // without granting input until visible pixels are committed.
                    if (current && !firstShown_) QueryPerformanceCounter(&firstShown_.emplace());
                    shown_ = rendered.opacity > 0 ? rendered : MenuFrame{};
                    // The frozen closing bitmap can update the displayed
                    // opacity but cannot restore its expired input session.
                    if (current && shown_.bitmap)
                    {
                        handoff_ = {};
                        passive_.store(false);
                        // Only the first visible foreground commit can start
                        // this grid movement. A repaint must not reset its clock.
                        if (const auto& state = rendered.bitmap->state)
                        {
                            const auto id = state->switches.grid.pending;
                            if (id && id != gridId_)
                            {
                                gridId_ = id;
                                gridStarted_ = now;
                            }
                        }
                        if (rendered.offset && slideId_ != rendered.bitmap->slide.start)
                        {
                            slideId_ = rendered.bitmap->slide.start;
                            slideStarted_ = now;
                        }
                        input = {rendered.bitmap->geometry, rendered.opacity, rendered.bitmap->state, rendered.offset};
                    }
                }
                if (visible_.geometry == input.geometry && visible_.opacity == input.opacity &&
                    visible_.presentedOffset == input.presentedOffset) return false;
                visible_ = std::move(input);
                return true;
            }

        private:
            std::mutex mutex_;
            static double ClockMs()
            {
                LARGE_INTEGER now{}, frequency{};
                QueryPerformanceCounter(&now);
                QueryPerformanceFrequency(&frequency);
                return double(now.QuadPart) * 1000 / double(frequency.QuadPart);
            }
            Motion opening_{};
            double slideId_ = -1, slideStarted_ = 0;
            uint64_t gridId_ = 0;
            double gridStarted_ = 0;
            std::atomic<bool> passive_{false};
            MenuInput visible_;
            MenuFrame shown_, handoff_, pending_;
            NoticeSample notice_;
            HWND noticeWindow_ = nullptr;
            uint64_t noticeSerial_ = 0;
            std::optional<LARGE_INTEGER> firstShown_;
            uint64_t session_ = 0, last_ = 0;
        };
        inline PresentedMenu presentedMenu;

        class ResumeFrame
        {
        public:
            // Only the worker arms and cancels requests. A Present already
            // in flight when gameplay returns cannot complete a new request.
            bool Ready()
            {
                if (!armed_)
                {
                    pending_.store(++sequence_);
                    armed_ = true;
                }
                return pending_.load() == 0;
            }

            void Cancel()
            {
                pending_.store(0);
                armed_ = false;
            }

            uint64_t Pending() const { return pending_.load(); }

            void Complete(uint64_t request, bool gameplay, HRESULT present, bool foreground)
            {
                if (request && gameplay && foreground && present == S_OK)
                    pending_.compare_exchange_strong(request, 0);
            }

        private:
            std::atomic<uint64_t> pending_{0};
            uint64_t sequence_ = 0;
            bool armed_ = false;
        };
        inline ResumeFrame resumeFrame;

        inline MenuFrame BeginForegroundFrame()
        {
            auto menuFrame = presentedMenu.Begin();
            // A screen can replace gameplay between worker ticks, including
            // during the closing fade. Notices keep their own presentation.
            if (menuFrame.bitmap && !screens::AllowsShortcuts()) menuFrame.bitmap.reset();
            return menuFrame;
        }

        struct Callback
        {
            Callback() { InterlockedIncrement(&callbacks); }
            ~Callback() { InterlockedDecrement(&callbacks); }
        };

        inline void STDMETHODCALLTYPE OnExecute(ID3D12CommandQueue* queue, UINT count,
            ID3D12CommandList* const* lists)
        {
            const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
            Callback callback;
            if (observing.load() && caller == gameBase + profile::kSubmit &&
                queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT)
                RecordSubmission(queue);
            originalExecute(queue, count, lists);
        }

        inline HRESULT STDMETHODCALLTYPE OnPresent(IDXGISwapChain* chain, UINT interval, UINT flags)
        {
            const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
            Callback callback;
            const auto resume = resumeFrame.Pending();
            const HWND gameWindow = window.load();
            bool foregroundFrame = false;
            MenuFrame menuFrame;
            std::shared_ptr<const NoticePixels> notice;
            HRESULT drawn = S_OK;
            float progress = 0;
            NoticeSample sampledNotice;
            std::shared_ptr<const tablist::Frame> tab;
            uint64_t tabHold = 0;
            if (observing.load() && caller == gameBase + profile::kPresent && !(flags & DXGI_PRESENT_TEST))
            {
                const auto observedHold = tabDisplay.Current();
                const auto candidate = TakeSubmission();
                ComPtr<IDXGISwapChain3> chain3;
                HWND output = nullptr;
                BOOL fullscreen = TRUE;
                if (candidate && gameWindow && SUCCEEDED(chain->QueryInterface(IID_PPV_ARGS(&chain3))) &&
                    SUCCEEDED(chain3->GetHwnd(&output)) && output == gameWindow &&
                    SUCCEEDED(chain3->GetFullscreenState(&fullscreen, nullptr)) && !fullscreen)
                {
                    ComPtr<ID3D12Device> fromQueue, fromChain;
                    if (SUCCEEDED(candidate->GetDevice(IID_PPV_ARGS(&fromQueue))) &&
                        SUCCEEDED(chain3->GetDevice(IID_PPV_ARGS(&fromChain))) && fromQueue.Get() == fromChain.Get())
                    {
                        tabHold = observedHold;
                        foregroundFrame = GetForegroundWindow() == gameWindow;
                        if (foregroundFrame)
                        {
                            notice = std::atomic_load(&noticePixels);
                            if (drawing.load() || notice) menuFrame = BeginForegroundFrame();
                        }
                        // A held menu and startup banner can share one game
                        // presentation. Neither path draws the sharp menu into
                        // the game buffer, even during activation or suspension.
                        auto fps = foregroundFrame ? fpscounter::background.Read(gameWindow) : fpscounter::Background{};
                        if (menuFrame.bitmap || tabHold || fps.alpha || notice || !foregroundFrame || presentedMenu.HasPassive())
                        {
                            const bool allowHeld = !menuFrame.bitmap && gameWindow == window.load() &&
                                IsWindowVisible(gameWindow) && !IsIconic(gameWindow) && screens::AllowsShortcuts();
                            if (tabHold && CheckTabPresentation(tabHold, foregroundFrame, drawing.load(),
                                allowHeld && !(GetAsyncKeyState(VK_MENU) & 0x8000)))
                            {
                                tab = tabDisplay.Read(tabHold);
                                if (tab && !(GetAsyncKeyState(tab->key) & 0x8000)) tab.reset();
                            }
                            if (fps.alpha && !(allowHeld || (menuFrame.bitmap && screens::AllowsShortcuts()))) fps = {};
                            drawn = presentedMenu.DrawScene(menuFrame, allowHeld, tab || notice || fps.alpha,
                                [&](const MenuFrame& scene)
                                {
                                    const bool retain = presentedMenu.RetainNotice(notice);
                                    std::lock_guard lock(graphicsMutex);
                                    if (tab) tab = tabDisplay.Read(tabHold);
                                    return painter.Draw(chain3.Get(), candidate.Get(), scene.bitmap, notice,
                                        &progress, scene.opacity, scene.offset.value_or(0), false, &sampledNotice, retain,
                                        double(GetTickCount64()), tab, fps);
                                });
                            if (menuFrame.bitmap) drawResult.store(drawn);
                        }
                    }
                }
            }
            const bool gameplay = resume && foregroundFrame && screens::AllowsShortcuts();
            const HRESULT result = originalPresent(chain, interval, flags);
            const bool foreground = foregroundFrame && gameWindow == window.load() && GetForegroundWindow() == gameWindow;
            if (tabHold && tabDisplay.Current() == tabHold)
                CheckTabPresentation(tabHold, foreground, drawing.load(),
                    (!resume || gameplay) && foreground && screens::AllowsShortcuts());
            const auto now = GetTickCount64();
            if (notice)
            {
                const bool visible = foreground && drawn == S_OK && result == S_OK;
                // The verified game frame establishes eligibility. Only the
                // worker can confirm visibility of retained sharp pixels.
                if (!visible || !sampledNotice.retained)
                    notice->Presented(progress, drawn, result, foreground, now, menuFrame.serial);
                presentedMenu.ConfirmNotice(menuFrame.serial, sampledNotice, visible, gameWindow);
            }
            presentedMenu.Submit(menuFrame, drawn, result, foreground);
            if (foreground && result == S_OK)
            {
                lastFrame.store(now);
                if (!notice || (!progress && drawn == S_OK)) lastClearFrame.store(now);
            }
            resumeFrame.Complete(resume, gameplay, result, foreground);
            return result;
        }

        inline bool Start(uintptr_t base)
        {
            if (!profile::Verify(base)) return false;
            gameBase = base;
            const HWND probe = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP,
                0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
            if (!probe) return false;
            ComPtr<IDXGIFactory2> factory;
            ComPtr<ID3D12Device> device;
            ComPtr<ID3D12CommandQueue> queue;
            ComPtr<IDXGISwapChain1> chain;
            D3D12_COMMAND_QUEUE_DESC queueDesc{};
            DXGI_SWAP_CHAIN_DESC1 chainDesc{};
            chainDesc.Width = chainDesc.Height = 64;
            chainDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            chainDesc.SampleDesc.Count = 1;
            chainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            chainDesc.BufferCount = 2;
            chainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

            bool ready = false;
            if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
                SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) &&
                SUCCEEDED(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue))) &&
                SUCCEEDED(factory->CreateSwapChainForHwnd(queue.Get(), probe, &chainDesc, nullptr, nullptr, &chain)))
            {
                const auto presentMethods = *reinterpret_cast<void***>(chain.Get());
                const auto queueMethods = *reinterpret_cast<void***>(queue.Get());
                ready = presentHook.Install(presentMethods[8], GetModuleHandleW(L"dxgi.dll"),
                    reinterpret_cast<void*>(&OnPresent), originalPresent) &&
                    executeHook.Install(queueMethods[10], GetModuleHandleW(L"D3D12Core.dll"),
                        reinterpret_cast<void*>(&OnExecute), originalExecute);
            }
            chain.Reset();
            DestroyWindow(probe);
            observing.store(ready);
            return ready;
        }

        inline bool Stop(HMODULE module, SIZE_T size)
        {
            drawing.store(false);
            observing.store(false);
            if (!presentHook.Disable() || !executeHook.Disable() ||
                InterlockedCompareExchange(&callbacks, 0, 0) != 0) return false;
            if (presentHook.target || executeHook.target)
            {
                std::array<MEMORY_BASIC_INFORMATION, 2> memory{};
                const void* trampolines[]{presentHook.trampoline, executeHook.trampoline};
                for (size_t i = 0; i < memory.size(); ++i)
                    if (trampolines[i] && !VirtualQuery(trampolines[i], &memory[i], sizeof(memory[i]))) return false;
                nametag::FrozenThreads frozen;
                if (!frozen.Freeze() || !frozen.Outside(reinterpret_cast<uintptr_t>(module), size) ||
                    InterlockedCompareExchange(&callbacks, 0, 0) != 0) return false;
                for (const auto& range : memory)
                    if (range.BaseAddress && !frozen.Outside(reinterpret_cast<uintptr_t>(range.BaseAddress),
                        range.RegionSize)) return false;
            }
            if (!presentHook.Remove() || !executeHook.Remove()) return false;
            painter.Reset();
            pendingQueues = {};
            lastFrame.store(0);
            lastClearFrame.store(0);
            lastDraw.store(0);
            presentedMenu.Reset();
            presentedMenu.ConfirmNotice(++menuSerial, {}, false);
            std::atomic_store(&pixels, std::shared_ptr<const MenuPixels>{});
            std::atomic_store(&noticePixels, std::shared_ptr<const NoticePixels>{});
            return true;
        }
    }

    inline bool RemoveMenuInputHook(GraphicsHook& hook, HMODULE module, SIZE_T size, volatile LONG& callbacks)
    {
        if (!hook.target) return true;
        MEMORY_BASIC_INFORMATION memory{};
        if (!hook.Disable() || !VirtualQuery(hook.trampoline, &memory, sizeof(memory)) ||
            InterlockedCompareExchange(&callbacks, 0, 0) != 0)
            return false;
        {
            nametag::FrozenThreads frozen;
            if (!frozen.Freeze() || !frozen.Outside(reinterpret_cast<uintptr_t>(module), size) ||
                !frozen.Outside(reinterpret_cast<uintptr_t>(memory.BaseAddress), memory.RegionSize) ||
                InterlockedCompareExchange(&callbacks, 0, 0) != 0) return false;
        }
        return hook.Remove();
    }
}
