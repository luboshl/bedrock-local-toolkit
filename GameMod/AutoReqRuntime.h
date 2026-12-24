#pragma once

#include <atomic>
#include <mutex>
#include "AutoReq.h"

namespace autoreq
{
    // Pass only the allowlist index across the identity boundary. Do not retain
    // server names, transport identifiers or a pointer to a previous session.
    enum class Host { Unknown, Global, NorthAmerica, Europe, Asia, Oceania, India };
    inline Host OfficialHost(std::string_view host)
    {
        static constexpr std::string_view names[] = {
            "nethernet.playhive.com", "na.nethernet.playhive.com", "eu.nethernet.playhive.com",
            "as.nethernet.playhive.com", "oc.nethernet.playhive.com", "in.nethernet.playhive.com"
        };
        unsigned index = 0;
        for (auto name : names)
        {
            ++index;
            if (host == name) return static_cast<Host>(index);
        }
        return Host::Unknown;
    }

    // Minecraft's resolver can return an HTTPS endpoint. This classifies a
    // signalling target only. It cannot certify who accepted the connection.
    inline Host SignallingHost(std::string_view endpoint)
    {
        constexpr std::string_view scheme = "https://";
        if (endpoint.substr(0, scheme.size()) != scheme) return Host::Unknown;
        endpoint.remove_prefix(scheme.size());
        constexpr std::string_view port = ":19132";
        if (endpoint.size() < port.size() || endpoint.substr(endpoint.size() - port.size()) != port)
            return Host::Unknown;
        endpoint.remove_suffix(port.size());
        return OfficialHost(endpoint);
    }

    struct ConnectionIdentity
    {
        uint64_t generation = 0;
        Host host = Host::Unknown;
        bool activeRemote = false, boundToCurrentPeer = false;

        bool Verified() const
        {
            return generation && host >= Host::Global && host <= Host::India && activeRemote && boundToCurrentPeer;
        }
    };

    // Only the two policy-owned literals can cross this boundary. The receiver
    // must recheck the same authenticated session and match on the owner thread.
    class Request
    {
        friend class Runtime;
        std::string_view command_;
        explicit Request(std::string_view command) : command_(command) {}

    public:
        std::string_view Command() const { return command_; }
    };

    // No implementation is installed until the live identity, event source,
    // lifetime and request owner have all been independently verified.
    struct HiveBinding
    {
        virtual ConnectionIdentity CurrentConnection(uintptr_t client) noexcept = 0;
        virtual bool Observe(uint64_t session, Frame& snapshot) noexcept = 0;
        virtual Submission Submit(uint64_t session, uint64_t match, Request request) noexcept = 0;
    };

    enum class RuntimeStatus { Inactive, Refused, NoBinding, Observing, Submitted };

    class Runtime
    {
        // Only the settings reader renews an explicit menu activation. No game
        // callback opens files, takes a settings lock or waits for the worker.
        std::atomic<unsigned> revision_{0}, delay_{0};
        std::atomic<uint64_t> refreshed_{0};
        std::mutex publisher_;
        bool closing_ = false;
        std::atomic_flag updating_ = ATOMIC_FLAG_INIT;
        unsigned activeRevision_ = 0;
        uintptr_t activeClient_ = 0;
        uint64_t activeSession_ = 0;
        Host activeHost_ = Host::Unknown;
        Controller controller_;
        HiveBinding* const binding_;
        const Trace trace_;

    public:
        explicit Runtime(HiveBinding* binding = nullptr, Trace trace = {}) : binding_(binding), trace_(trace)
        {
            controller_.SetTrace(trace);
        }

        unsigned Requested() const { return revision_.load(); }
        void Stop(bool closing = false)
        {
            std::lock_guard lock(publisher_);
            const bool active = revision_.exchange(0) != 0;
            if (closing && !closing_) trace_.Note("stage=runtime decision=detach");
            else if (active) trace_.Note("stage=runtime decision=cancel");
            closing_ |= closing;
        }

        void Enable(unsigned revision, Settings settings)
        {
            std::lock_guard lock(publisher_);
            revision_.store(0);
            if (closing_ || !revision || !settings.enabled || settings.delaySeconds > kMaxDelaySeconds) return;
            delay_.store(settings.delaySeconds);
            refreshed_.store(0);
            trace_.Note("stage=identity decision=requested");
            revision_.store(revision);
        }

        void Refresh(unsigned revision, Settings settings, uint64_t now)
        {
            std::lock_guard lock(publisher_);
            if (!revision || revision != Requested()) return;
            if (!settings.enabled || settings.delaySeconds != delay_.load() || !now)
            {
                if (revision_.compare_exchange_strong(revision, 0)) trace_.Note("stage=identity decision=settings-changed");
            }
            else refreshed_.store(now);
        }

        // Called inside the existing counted game-update callback. The binding
        // must outlive the callback drain. Absence permits one diagnostic only.
        template<typename Owner, typename Clock>
        RuntimeStatus Update(unsigned revision, uintptr_t client, Owner owner, Clock clock)
        {
            if (!Requested()) return RuntimeStatus::Inactive;
            if (updating_.test_and_set())
            {
                revision_.store(0);
                return RuntimeStatus::Refused;
            }
            struct Guard
            {
                std::atomic_flag& flag;
                ~Guard() { flag.clear(); }
            } guard{updating_};
            const auto finish = [&](RuntimeStatus status)
            {
                revision_.compare_exchange_strong(revision, 0);
                controller_.Invalidate();
                return status;
            };
            const auto eligible = [&]
            {
                const auto refreshed = refreshed_.load();
                return revision && revision == Requested() && refreshed && clock() - refreshed <= 1000 &&
                    client && owner(client) && revision == Requested();
            };
            if (revision != Requested()) return RuntimeStatus::Inactive;
            if (!refreshed_.load()) return RuntimeStatus::Inactive;
            if (!eligible()) return finish(RuntimeStatus::Refused);
            if (!binding_) return finish(RuntimeStatus::NoBinding);

            const auto identity = binding_->CurrentConnection(client);
            if (!identity.Verified())
            {
                trace_.Note("stage=identity decision=unverified");
                return finish(RuntimeStatus::Refused);
            }
            const auto session = identity.generation;
            if (activeRevision_ != revision)
            {
                controller_.Invalidate();
                activeRevision_ = revision;
                activeClient_ = client;
                activeSession_ = session;
                activeHost_ = identity.host;
                trace_.Note("stage=identity decision=verified");
            }
            if (client != activeClient_ || session != activeSession_ || identity.host != activeHost_)
            {
                trace_.Note("stage=identity decision=session-changed");
                return finish(RuntimeStatus::Refused);
            }
            const auto current = [&]
            {
                if (!eligible()) return false;
                const auto check = binding_->CurrentConnection(client);
                return check.Verified() && check.generation == session && check.host == activeHost_ && eligible();
            };
            const auto observe = [&](Frame& frame)
            {
                if (!current() || !binding_->Observe(session, frame) || !current() ||
                    frame.session != session || !frame.match || !frame.controlsFree) return false;
                frame.verifiedHive = true;
                return true;
            };
            Frame frame;
            if (!observe(frame)) return finish(RuntimeStatus::Refused);
            const Settings settings{true, delay_.load()};
            const auto decidedAt = clock();
            const auto decision = controller_.Update(settings, frame, decidedAt);
            if (decision.command.empty())
                return controller_.Tracking() && current() ? RuntimeStatus::Observing : finish(RuntimeStatus::Refused);
            Frame fresh;
            if (!observe(fresh) || fresh.match != decision.match) return finish(RuntimeStatus::Refused);
            const auto checkedAt = clock();
            const bool sent = controller_.TryDispatch(decision, settings, fresh, checkedAt,
                [&](std::string_view command) -> Submission
                {
                    if (!current()) return false;
                    const auto now = clock();
                    if (now < checkedAt || now - decidedAt > kDispatchWindowMs ||
                        now - refreshed_.load() > 1000 || revision != Requested())
                        return false;
                    trace_.Note("stage=dispatch decision=handoff", now - decidedAt, command);
                    auto receipt = binding_->Submit(session, decision.match, Request(command));
                    return current() ? receipt : Submission(false);
                });
            if (sent) return RuntimeStatus::Submitted;
            // A fresh MatchUi observation can make a probe redundant before
            // submission. The controller retains that verified mode.
            if (controller_.Tracking() && current()) return RuntimeStatus::Observing;
            return finish(RuntimeStatus::Refused);
        }
    };
}
