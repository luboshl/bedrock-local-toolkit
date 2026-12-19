#pragma once

#include "ClientMenuDxgi.h"
#include "ClientMenuPainter.h"
#include "ClientMenuProfile.h"
#include "ScreenInput.h"
#include "vendor/minhook/include/MinHook.h"
#include <array>
#include <chrono>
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

        template<typename Method>
        bool Install(void* method, HMODULE owner, void* detour, Method& original)
        {
            MEMORY_BASIC_INFORMATION memory{};
            if (!owner || !VirtualQuery(method, &memory, sizeof(memory)) ||
                memory.Type != MEM_IMAGE || memory.AllocationBase != owner ||
                (memory.Protect & 0xff) != PAGE_EXECUTE_READ ||
                !nametag::Read(reinterpret_cast<uintptr_t>(method), before.data(), before.size()))
                return false;
            // Reject pre-existing jump patches and verify the prologue again before enabling.
            if (before[0] == 0xe9 || before[0] == 0xeb || before[0] == 0xcc ||
                (before[0] == 0xff && before[1] == 0x25)) return false;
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
        std::array<float, BlurStrength + 1> progress;
        std::unique_ptr<const View> outgoingHome;

        MenuGeometry(uint64_t generation, int clientWidth, int clientHeight, const View& view, Layout bounds,
            const HomeMotion& tiles, float pageOffset, bool enabled, const View* outgoing)
            : session(generation), width(clientWidth), height(clientHeight), page(view.navigation.page),
              layout(std::move(bounds)), home(tiles), offset(pageOffset), interactive(enabled)
        {
            std::copy_n(view.progress, progress.size(), progress.begin());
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
            return x - presentedOffset.value_or(0) * kPageTravel * geometry->layout.panel.Width;
        }

        bool MatchesClient(int width, int height) const
        {
            return geometry && geometry->width == width && geometry->height == height;
        }

        bool Fits(int width, int height) const
        {
            return MatchesClient(width, height) && geometry->interactive;
        }

        int Hit(int x, int y, int width, int height) const
        {
            if (!Fits(width, height) || std::abs(Offset()) >= 1.f) return -1;
            const float px = ToMenuCoordinate(x, width, opacity);
            const float py = ToMenuCoordinate(y, height, opacity);
            if (!geometry->layout.panel.Contains(px, py)) return -1;
            return geometry->layout.Hit(PageX(px), py, &geometry->home);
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
        // A visible popup with zero blur still replaces the native crosshair.
        constexpr int kOverlayHidden = -1;
        inline std::atomic<int> backgroundBlur{kOverlayHidden};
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
        inline std::array<Submission, 64> pendingQueues{};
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
        inline DxgiPainter painter;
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
            uint64_t Reset(MenuFrame* lastShown = nullptr)
            {
                std::lock_guard lock(mutex_);
                handoff_ = lastShown ? shown_ : MenuFrame{};
                if (lastShown) *lastShown = handoff_;
                visible_ = {};
                shown_ = {};
                firstShown_.reset();
                return ++session_;
            }

            // Keep the last confirmed artwork visible across focus loss while
            // the worker prepares the popup. This copy grants no input and
            // cannot advance the resume handshake or the presentation clock.
            MenuFrame BackgroundFrame()
            {
                std::lock_guard lock(mutex_);
                return shown_.bitmap && shown_.bitmap->geometry->session == session_ ? shown_ : handoff_;
            }

            void EndHandoff()
            {
                std::lock_guard lock(mutex_);
                handoff_ = {};
            }

            bool PopupReplaced()
            {
                std::lock_guard lock(mutex_);
                // Present can return while its first frame is still queued.
                // Keep the passive window for one more successful presentation.
                return firstShown_ && shown_.serial > firstSerial_;
            }

            std::optional<LARGE_INTEGER> FirstShown()
            {
                std::lock_guard lock(mutex_);
                return firstShown_;
            }

            MenuFrame Begin(double now = ClockMs())
            {
                std::lock_guard lock(mutex_);
                MenuFrame sample{drawing.load() ? std::atomic_load(&pixels) : nullptr, menuOpacity.load(), ++menuSerial};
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
                // Discard pending input and any completion already in flight.
                visible_ = {};
                firstShown_.reset();
                last_ = menuSerial.load();
                session = ++session_;
                std::atomic_store(&pixels, shown_.bitmap);
                menuOpacity.store(shown_.opacity);
                return shown_;
            }

            float Reopen()
            {
                std::lock_guard lock(mutex_);
                last_ = menuSerial.load();
                menuOpacity.store(shown_.opacity);
                return shown_.opacity;
            }

            float Opacity()
            {
                std::lock_guard lock(mutex_);
                return shown_.opacity;
            }

            MenuInput Read()
            {
                std::lock_guard lock(mutex_);
                return visible_;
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
                    shown_ = rendered.opacity > 0 ? rendered : MenuFrame{};
                    // The frozen closing bitmap can update the displayed
                    // opacity but cannot restore its expired input session.
                    if (current && shown_.bitmap)
                    {
                        if (!firstShown_)
                        {
                            firstSerial_ = rendered.serial;
                            QueryPerformanceCounter(&firstShown_.emplace());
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
                return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
            }
            double slideId_ = -1, slideStarted_ = 0;
            MenuInput visible_;
            MenuFrame shown_, handoff_;
            std::optional<LARGE_INTEGER> firstShown_;
            uint64_t session_ = 0, last_ = 0, firstSerial_ = 0;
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
            if (observing.load() && caller == gameBase + profile::kPresent && !(flags & DXGI_PRESENT_TEST))
            {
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
                        if (GetForegroundWindow() == gameWindow)
                        {
                            foregroundFrame = true;
                            if (drawing.load() || std::atomic_load(&noticePixels))
                            {
                                std::lock_guard lock(graphicsMutex);
                                notice = std::atomic_load(&noticePixels);
                                menuFrame = BeginForegroundFrame();
                                if (menuFrame.bitmap || notice)
                                    drawn = painter.Draw(chain3.Get(), candidate.Get(), menuFrame.bitmap, notice,
                                        &progress, menuFrame.opacity, menuFrame.offset.value_or(0));
                                if (menuFrame.bitmap) drawResult.store(drawn);
                            }
                        }
                        else
                        {
                            const auto bridge = presentedMenu.BackgroundFrame();
                            const auto blur = backgroundBlur.load();
                            if ((bridge.bitmap || blur > 0) && gameWindow == window.load() &&
                                GetForegroundWindow() != gameWindow && !IsIconic(gameWindow) &&
                                IsWindowVisible(gameWindow) && screens::AllowsShortcuts())
                            {
                                std::lock_guard lock(graphicsMutex);
                                // The popup takes over the artwork. Only the
                                // verified Minecraft buffer receives the blur.
                                const auto artwork = blur == kOverlayHidden ? bridge.bitmap : nullptr;
                                drawResult.store(painter.Draw(chain3.Get(), candidate.Get(), artwork, {}, nullptr,
                                    bridge.opacity, bridge.offset.value_or(0), float(blur)));
                            }
                        }
                    }
                }
            }
            const bool gameplay = resume && foregroundFrame && screens::AllowsShortcuts();
            const HRESULT result = originalPresent(chain, interval, flags);
            const bool foreground = foregroundFrame && gameWindow == window.load() && GetForegroundWindow() == gameWindow;
            const auto now = GetTickCount64();
            if (presentedMenu.Complete(menuFrame, drawn, result, foreground))
                PostMessageW(gameWindow, WM_NULL, 0, 0);
            if (menuFrame.bitmap && foreground && drawn == S_OK && result == S_OK) lastDraw.store(now);
            if (notice) notice->Presented(progress, drawn, result, foreground, now, menuFrame.serial);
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
            backgroundBlur.store(kOverlayHidden);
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
