#pragma once

#include "NativePackSettings.h"
#include <atomic>

namespace packs
{
    inline constexpr ULONGLONG kSelectionTimeoutMs = 60000;
    enum class Phase { Idle, Requested, Save, Written, Resuming, Finished, Refused, Failed, TimedOut };
    struct Request
    {
        std::atomic<Phase> phase{Phase::Idle};
        uintptr_t client{}, game{}, manager{}, atlasLoader{};
        ULONGLONG started{};
        bool began = false;
    };

    // The two temporary instance tables contain only Minecraft functions.
    // Keep a single immutable copy per receiver type alive for the process:
    // another rendering thread could still hold a previously read table
    // after the instance pointer has been restored or the DLL unloaded.
    struct GraphicsTable
    {
        uintptr_t original{}, alternate{};
        bool Prepare(uintptr_t table, size_t count, size_t index, uintptr_t allow)
        {
            if (alternate) return original == table;
            auto entries = static_cast<uintptr_t*>(HeapAlloc(GetProcessHeap(), 0, (count + 1) * sizeof(uintptr_t)));
            if (!entries) return false;
            if (!nametag::Read(table - 8, entries, (count + 1) * sizeof(uintptr_t)))
            {
                HeapFree(GetProcessHeap(), 0, entries);
                return false;
            }
            entries[index + 1] = allow;
            original = table;
            alternate = reinterpret_cast<uintptr_t>(entries + 1);
            return true;
        }

        bool Exchange(uintptr_t receiver, bool install) const
        {
            const auto prior = install ? original : alternate;
            const auto next = install ? alternate : original;
            return InterlockedCompareExchange64(reinterpret_cast<volatile LONG64*>(receiver),
                LONG64(next), LONG64(prior)) == LONG64(prior);
        }
    };

    struct Runtime
    {
        GraphicsTable listener, platform;
        uintptr_t device{};
        bool disabled = false;

        struct Capture { uintptr_t unused, game; };

        static uintptr_t Pointer(uintptr_t address)
        {
            uintptr_t value{};
            return nametag::Read(address, &value, sizeof(value)) ? value : uintptr_t{};
        }

        // A graphics resume alone can leave the old item mesh in the hand.
        // Recreate the generated textures and queue the native hot reload for
        // both atlases. Minecraft owns all queued jobs and their captures.
        static void BuildAtlases(uintptr_t base, uintptr_t game)
        {
            Capture task{0, game};
            uintptr_t result[2]{};
            reinterpret_cast<void*(*)(uintptr_t*, Capture*)>(base + 0x12D8390)(result, &task);
            reinterpret_cast<void(*)(Capture*)>(base + 0x12A8F90)(&task);
        }

        static bool RefreshClient(uintptr_t base, uintptr_t game, uintptr_t client)
        {
            // Use the same thread-local item registry scope as the renderer.
            // Enter consumes the weak reference returned by the getter.
            const auto hand = Pointer(client + 0x638);
            const auto meshes = Pointer(client + 0x660);
            const auto items = Pointer(client + 0x668);
            const auto renderers = Pointer(client + 0x648);
            if (!hand || !meshes || !items || !renderers) return false;
            uintptr_t registry[2]{}, guard[3]{};
            reinterpret_cast<void*(*)(uintptr_t, uintptr_t*)>(base + 0x12474C0)(game + 0x38, registry);
            if (!registry[1]) return false;
            reinterpret_cast<void(*)(uintptr_t*, uintptr_t*)>(base + 0x31DAAF0)(guard, registry);
            uintptr_t actorItems[2]{};
            __try
            {
                // Held items can use a separate renderer registered by the
                // actor render dispatcher. Keep the native shared owner until
                // the refresh is complete.
                reinterpret_cast<void*(*)(uintptr_t, uintptr_t*, uintptr_t)>(base + 0x309ADE0)(
                    renderers, actorItems, base + 0x13923B70);
                // Match the hot reloader's per-client order. Item texture
                // loading short-circuits while the old map is populated.
                using Refresh = void(*)(uintptr_t);
                reinterpret_cast<Refresh>(base + 0x5CDEF00)(meshes);
                reinterpret_cast<Refresh>(base + 0x5F11FB0)(items + 0x1B0);
                reinterpret_cast<Refresh>(base + 0x5F0FED0)(items);
                if (actorItems[0] && actorItems[0] != items)
                {
                    reinterpret_cast<Refresh>(base + 0x5F11FB0)(actorItems[0] + 0x1B0);
                    reinterpret_cast<Refresh>(base + 0x5F0FED0)(actorItems[0]);
                }
                reinterpret_cast<Refresh>(base + 0x6059C50)(hand);
            }
            __finally
            {
                __try { reinterpret_cast<void(*)(uintptr_t*)>(base + 0x8D40F0)(actorItems); }
                __finally { reinterpret_cast<void(*)(uintptr_t*)>(base + 0x31DAE50)(guard); }
            }
            return true;
        }

        struct Native
        {
            static bool Matches(uintptr_t base) { return profile::Matches(base); }
            static bool Excluded(uintptr_t base, uintptr_t game)
            {
                return reinterpret_cast<bool(*)(uintptr_t)>(base + 0x12515A0)(game);
            }
            static Phase Dispatch(Runtime& runtime, uintptr_t base, const Request& op, const char*& reason)
            {
                if (!runtime.PrepareGraphics(base, op.game, reason)) return Phase::Refused;
                if (!runtime.Reload(base, op, reason))
                {
                    runtime.disabled = true;
                    return Phase::Failed;
                }
                return Phase::Resuming;
            }
        };

        // Global selection policy also applies while Minecraft is rendering
        // a transition. Do not query or prepare a graphics device here.
        template<class Access>
        bool CheckSelection(uintptr_t base, uintptr_t game, uintptr_t& manager, const char*& reason)
        {
            reason = "packs-profile-mismatch";
            if (disabled || !Access::Matches(base) || Pointer(game) != base + 0x10346FC0 ||
                Pointer(game + 0x38) != base + 0x10347810 ||
                Pointer(game + 0x90) != base + 0x10347940 || Pointer(game + 0xC0) != base + 0x10347AF0) return false;
            reason = "packs-global-disabled";
            if (Access::Excluded(base, game)) return false;
            manager = Pointer(game + 0x230);
            unsigned char flags[3]{};
            if (!manager || !Pointer(manager + 0x138) || !Pointer(manager + 0x58) ||
                !nametag::Read(manager + 0x188, flags, 3) || flags[0] || flags[1] || flags[2] != 1) return false;
            return true;
        }

        static bool GraphicsReady(uintptr_t game)
        {
            unsigned state{};
            if (!nametag::Read(game + 0x2DC, &state, sizeof(state)) || state != 3) return false;
            const auto loader = Pointer(game + 0x6A8);
            unsigned char ready{};
            uintptr_t pending{};
            return loader && nametag::Read(loader + 0x40, &pending, sizeof(pending)) && !pending &&
                Pointer(game + 0x14D0) && Pointer(game + 0x14D8) &&
                nametag::Read(loader + 0x48, &ready, 1) && ready == 1;
        }

        bool PrepareGraphics(uintptr_t base, uintptr_t game, const char*& reason)
        {
            reason = "packs-platform-unverified";
            device = Pointer(game + 0x188);
            const auto table = Pointer(device);
            const auto policy = Pointer(table + 0x8C0);
            if (!device || table < base + 0x100F3000 || table >= base + 0x138E0000 ||
                policy < base + 0x1000 || policy >= base + 0x100F3000) return false;
            constexpr unsigned char no[] = {0x31, 0xC0, 0xC3};
            constexpr unsigned char noByte[] = {0x32, 0xC0, 0xC3};
            if (!nametag::Matches(policy, no, sizeof(no)) && !nametag::Matches(policy, noByte, sizeof(noByte)) &&
                policy != base + 0x21E410) return false;
            return listener.Prepare(base + 0x10347AF0, 7, 2, base + 0x21E410) &&
                platform.Prepare(table, 512, 0x8C0 / 8, base + 0x21E410);
        }

        template<class Access = Native>
        bool CanOpenSettings(uintptr_t base, uintptr_t game, const char*& reason)
        {
            uintptr_t manager{};
            __try { return CheckSelection<Access>(base, game, manager, reason); }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                reason = "packs-native-fault";
                disabled = true;
                return false;
            }
        }

        // The supported game has one recovery entry for the complete sequence.
        // A changed owner or an unexpected return gives no authority to finish
        // on a replacement object or run a full resume on a partial suspension.
        template<class Steps>
        bool SuspendAndResume(Steps& steps, const char*& reason)
        {
            for (const auto& step : profile::stages)
            {
                reason = "packs-suspend-owner-lost";
                if (!steps.Verified()) return false;
                reason = "packs-suspend-unexpected-result";
                if (!steps.Suspend(step.method)) return false;
            }
            reason = "packs-resume-owner-lost";
            if (!steps.Verified()) return false;
            reason = "packs-resume-failed";
            return steps.Resume();
        }

        struct GraphicsSteps
        {
            Runtime& runtime;
            uintptr_t base, manager, loader;
            native::Session session;

            bool Verified() const
            {
                const auto game = session.game;
                return profile::Matches(base) && session.Current() &&
                    Pointer(game + 0x90) == base + 0x10347940 &&
                    Pointer(game + 0xC0) == runtime.listener.original &&
                    Pointer(game + 0x230) == manager && Pointer(game + 0x6A8) == loader &&
                    Pointer(game + 0x188) == runtime.device && Pointer(runtime.device) == runtime.platform.original;
            }
            bool Suspend(uintptr_t method) const
            {
                Capture receiver{0, session.game};
                return reinterpret_cast<bool(*)(Capture*)>(base + method)(&receiver);
            }
            bool Resume() const
            {
                // The platform decision is synchronous during queue construction.
                // Every queued callback and its receiver belong to Minecraft.
                if (!runtime.platform.Exchange(runtime.device, true)) return false;
                bool restored = false;
                __try { reinterpret_cast<void(*)(uintptr_t)>(base + 0x121C380)(session.game + 0x90); }
                __finally { restored = runtime.platform.Exchange(runtime.device, false); }
                return restored;
            }
        };

        bool Reload(uintptr_t base, const Request& op, const char*& reason)
        {
            reason = "packs-graphics-owner-lost";
            const auto game = op.game, manager = op.manager;
            GraphicsSteps steps{*this, base, manager, Pointer(game + 0x6A8), {}};
            if (!steps.loader || !steps.session.Read(game) || steps.session.client != op.client ||
                !steps.Verified()) return false;
            reason = "packs-composition-failed";
            auto quiet = reinterpret_cast<volatile char*>(manager + 0x188);
            if (!listener.Exchange(game + 0xC0, true)) return false;
            bool restored = false;
            __try
            {
                // A full notification destroys level-owned resources that
                // the in-world graphics resume path would not recreate.
                *quiet = 1;
                reinterpret_cast<void(*)(uintptr_t, bool)>(base + 0x11BFED0)(game, false);
            }
            __finally
            {
                *quiet = 0;
                restored = listener.Exchange(game + 0xC0, false);
            }
            if (!restored || quiet[1] || quiet[2] != 1) return false;

            return SuspendAndResume(steps, reason);
        }

        struct ResumeSteps
        {
            uintptr_t base, game, client, manager, loader;

            bool Verified() const
            {
                uintptr_t pending{};
                return profile::Matches(base) && Pointer(game) == base + 0x10346FC0 &&
                    Pointer(game + 0x38) == base + 0x10347810 && Pointer(game + 0x230) == manager &&
                    Pointer(client) == base + 0x105DB3E0 && Pointer(client + 0x1D0) == game &&
                    loader && Pointer(game + 0x6A8) == loader &&
                    nametag::Read(loader + 0x40, &pending, sizeof(pending)) && !pending;
            }
            void Build() const { BuildAtlases(base, game); }
            bool Complete(unsigned job) const
            {
                return reinterpret_cast<bool(*)(uintptr_t, unsigned)>(base + 0x1B77930)(loader, job);
            }
            bool Refresh() const { return RefreshClient(base, game, client); }
        };

        // Resume can span many updates. Earlier verification cannot authorize a
        // later stage, even when both completion queries run in the same update.
        template<class Steps>
        Phase FinishResume(Request& op, const Steps& steps, const char*& reason)
        {
            const auto mismatch = [&] {
                disabled = true;
                reason = "packs-resume-profile-mismatch";
                return Phase::TimedOut;
            };
            if (!op.atlasLoader)
            {
                if (!steps.loader || !steps.Verified()) return mismatch();
                op.atlasLoader = steps.loader;
                steps.Build();
                return Phase::Resuming;
            }
            // A replacement loader can report unrelated jobs as complete.
            const auto stillOwned = [&] { return steps.loader == op.atlasLoader && steps.Verified(); };
            for (unsigned job : {6u, 7u})
            {
                if (!stillOwned()) return mismatch();
                if (!steps.Complete(job)) return Phase::Resuming;
            }
            if (!stillOwned()) return mismatch();
            if (!steps.Refresh())
            {
                disabled = true;
                reason = "packs-registry-unavailable";
                return Phase::Failed;
            }
            reason = "packs-resume-finished";
            return Phase::Finished;
        }

        template<class Access = Native>
        Phase Advance(Request& op, uintptr_t base, uintptr_t game, ULONGLONG age, bool gameplay, const char*& reason)
        {
            const auto phase = op.phase.load();
            __try
            {
                if (phase == Phase::Resuming)
                {
                    unsigned state{};
                    if (op.game != game || !nametag::Read(game + 0x2DC, &state, sizeof(state)) ||
                        GetTickCount64() - op.started > 60000)
                    {
                        disabled = true;
                        reason = "packs-resume-timeout";
                        return Phase::TimedOut;
                    }
                    if (state == 2) op.began = true;
                    if (op.began && state == 3)
                    {
                        return FinishResume(op, ResumeSteps{base, game, op.client, op.manager,
                            Pointer(game + 0x6A8)}, reason);
                    }
                    return phase;
                }
                uintptr_t manager{};
                if (age >= kSelectionTimeoutMs)
                {
                    reason = phase == Phase::Written ? "packs-refresh-timeout" : "packs-selection-timeout";
                    return phase == Phase::Written ? Phase::TimedOut : Phase::Refused;
                }
                if (phase == Phase::Written && !gameplay) return phase;
                if (!CheckSelection<Access>(base, game, manager, reason)) return Phase::Refused;
                if (phase == Phase::Requested)
                {
                    op.game = game;
                    op.manager = manager;
                    reason = "packs-prepare-selection";
                    return Phase::Save;
                }
                if (phase != Phase::Written || op.game != game || op.manager != manager) return Phase::Refused;
                // A saved choice survives a deferred or refused refresh.
                // Never enter the loader while it or the renderer is busy.
                if (!GraphicsReady(game))
                {
                    reason = "packs-renderer-busy";
                    return Phase::Written;
                }
                const auto dispatched = Access::Dispatch(*this, base, op, reason);
                if (dispatched != Phase::Resuming) return dispatched;
                // Resume can enter state 2 synchronously and return to idle
                // before the next game update. State 3 alone proves nothing.
                unsigned state{};
                op.began = Pointer(game + 0x230) == manager &&
                    nametag::Read(game + 0x2DC, &state, sizeof(state)) && state == 2;
                op.atlasLoader = 0;
                op.started = GetTickCount64();
                reason = "packs-resume-queued";
                return Phase::Resuming;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                reason = "packs-native-fault";
                disabled = true;
                return Phase::Failed;
            }
        }
    };
}
