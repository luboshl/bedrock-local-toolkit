#pragma once

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string_view>

namespace autoreq
{
    constexpr unsigned kMaxDelaySeconds = 30;

    struct Settings
    {
        bool enabled = false;
        unsigned delaySeconds = 2;
        bool detailedLogging = false;
        bool invalidDelay = false;
    };

    // Only canonical, single-destination game codes from https://support.playhive.com/commands/.
    // Never use a prefix, a user-supplied argument or the previous match as a fallback.
    inline std::string_view QueueCommand(std::string_view code)
    {
        static constexpr std::string_view commands[] = {
            "/q BED", "/q BED-DUOS", "/q BED-SQUADS", "/q BED-MEGA", "/q BED-DUELS", "/q BED-DUELS-DUOS",
            "/q DROP", "/q PARTY", "/q BRIDGE", "/q BRIDGE-DUOS", "/q BUILD", "/q BUILD-DUOS",
            "/q BUILDX", "/q BUILD-DUOSX", "/q BUILD-SPEED", "/q CTF", "/q DR", "/q GRAV",
            "/q GROUND", "/q HIDE", "/q MURDER", "/q SKY", "/q SKY-DUOS", "/q SKY-SQUADS",
            "/q SKY-MEGA", "/q SG", "/q SG-DUOS"
        };
        for (auto command : commands)
            if (command.substr(3) == code) return command;
        return {};
    }

    // No event text or identifiers may cross into the sink. Emit only literal
    // decisions, relative timing and codes looked up again in the fixed table.
    struct Trace
    {
        using Sink = void (*)(std::string_view) noexcept;
        Sink sink = nullptr;

        template<size_t N>
        void Note(const char (&decision)[N], uint64_t elapsedMs = 0, std::string_view command = {}) const
        {
            if (!sink) return;
            const auto code = command.size() > 3 ? QueueCommand(command.substr(3)) : std::string_view{};
            char line[192];
            const int length = std::snprintf(line, sizeof(line), "%s elapsed_ms=%llu code=%s\r\n",
                decision, static_cast<unsigned long long>(elapsedMs), code.empty() ? "-" : code.data() + 3);
            if (length > 0 && static_cast<size_t>(length) < sizeof(line)) sink({line, static_cast<size_t>(length)});
        }
    };

    enum class ReplySource { Offline, System, Output };

    // Only the server-name field may contain an instance number. The returned
    // view always points into the fixed command list, never the incoming text.
    inline std::string_view ConnectionCommand(std::string_view text, Trace trace = {},
        ReplySource source = ReplySource::Offline)
    {
        constexpr std::string_view prefix = "You are connected to server name ";
        const bool bounded = text.size() <= 64;
        const bool matched = bounded && text.substr(0, prefix.size()) == prefix;
        size_t digits = 0;
        std::string_view command;
        if (matched)
        {
            text.remove_prefix(prefix.size());
            const auto size = text.size();
            while (!text.empty() && text.back() >= '0' && text.back() <= '9') text.remove_suffix(1);
            digits = size - text.size();
            if (digits <= 10) command = QueueCommand(text);
        }
        if (trace.sink)
        {
            char line[192];
            const int length = std::snprintf(line, sizeof(line),
                "stage=parse source=%s prefix=%s digits=%zu code=%s decision=%s\r\n",
                source == ReplySource::System ? "system" : source == ReplySource::Output ? "output" : "offline",
                !bounded ? "unchecked" : matched ? "matched" : "missing", digits,
                command.empty() ? "-" : command.data() + 3, !bounded ? "too-long" : !matched ? "wrong-prefix" :
                digits > 10 ? "too-many-digits" : command.empty() ? "unknown-variant" : "candidate");
            if (length > 0 && static_cast<size_t>(length) < sizeof(line)) trace.sink({line, static_cast<size_t>(length)});
        }
        return command;
    }

    // These are decoded provenance checks, never native packet layouts.
    // Inspect the discriminator and metadata before exposing a body. The
    // authenticated receiver must independently exclude user-controlled text.
    enum class Origin { Unknown, RemoteSystem, Player, Local };
    enum class Shape { Unknown, MessageOnly, PlainTitle };
    struct ServerSource
    {
        Origin origin = Origin::Unknown;
        Shape shape = Shape::Unknown;
        uint8_t type = 0;
        bool senderOrPlatform = false, filtered = false, translated = false;

        bool Empty() const
        {
            return origin == Origin::Unknown && shape == Shape::Unknown && !type &&
                !senderOrPlatform && !filtered && !translated;
        }

        bool Valid() const
        {
            return origin == Origin::RemoteSystem &&
                ((shape == Shape::MessageOnly && type == 6) || (shape == Shape::PlainTitle && type == 2)) &&
                !senderOrPlatform && !filtered && !translated;
        }
    };

    struct ServerReply
    {
        uint64_t session = 0, match = 0, sequence = 0;
        ServerSource source;
        unsigned candidates = 0;
        std::string_view text;
    };

    enum class Phase { Unknown, Lobby, Playing, Results, Left };
    enum class Outcome { Unknown, Win, Loss, Eliminated, FinalDeath, Placement };
    enum class Source { Untrusted, MatchUi };
    enum class ResultSource { Untrusted, PlayerResults, TeamResults };

    // Decoded server-owned English lines only. The receiver must validate
    // the whole envelope before exposing even a normalized text view.
    struct TeamEvent
    {
        uint64_t session = 0, match = 0;
        ServerSource source;
        std::string_view text;
    };

    struct Result
    {
        uint64_t session = 0;
        uint64_t match = 0;
        Outcome outcome = Outcome::Unknown;
        ResultSource source = ResultSource::Untrusted;
    };

    struct Mode
    {
        uint64_t session = 0;
        uint64_t match = 0;
        Source source = Source::Untrusted;
        std::string_view text;
    };

    // Narrow, decoded values from the v1.26.71 CommandOriginData and
    // CommandOutput schemas. These are not native layouts or wire readers.
    // Accept only a Player invocation with no optional identity data.
    struct Invocation
    {
        uint64_t least = 0, most = 0;
        uint8_t origin = 0;
        uint32_t requestIdBytes = 0;
        bool hasPlayerId = false;

        bool Valid() const
        {
            return (least || most) && origin == 0 && !requestIdBytes && !hasPlayerId;
        }
        bool Empty() const { return !least && !most && !origin && !requestIdBytes && !hasPlayerId; }
    };

    struct Submission
    {
        bool accepted;
        Invocation invocation;

        // A text probe needs an exclusive receiver and its last sequence at
        // submission. A plain acknowledgement cannot authorize any reply.
        uint64_t serverFence = 0;
        Submission(bool sent, Invocation id = {}) : accepted(sent), invocation(id) {}

        static Submission ServerProbe(uint64_t fence)
        {
            Submission receipt(fence != 0);
            receipt.serverFence = fence;
            return receipt;
        }
    };

    struct CommandOutput
    {
        uint64_t session = 0, match = 0;
        Invocation invocation;
        int32_t outputType = 0;
        uint32_t successes = 0, messages = 0;
        bool successful = false;
        uint32_t parameters = 0, rawBytes = 0, dataSetBytes = 0;
        std::string_view messageId;

        std::string_view Command(const Invocation& expected, Trace trace = {}) const
        {
            // Require one unambiguous AllOutput message for this exact invocation.
            // The English message ID is an offline fixture, not a live Hive contract.
            if (!expected.Valid() || !invocation.Valid() || invocation.least != expected.least ||
                invocation.most != expected.most || outputType != 3 || successes != 1 || messages != 1 ||
                !successful || parameters || rawBytes || dataSetBytes) return {};
            return ConnectionCommand(messageId, trace, ReplySource::Output);
        }
    };

    // A server can start the next round itself while matchmaking still
    // appears idle. An advancing round overrides any visible replay offer.
    enum class ReplayState { Unknown, Unavailable, Offered, ServerAdvancing, ServerEligible };

    struct Replay
    {
        uint64_t session = 0, match = 0;
        ReplayState state = ReplayState::Unknown;
        std::string_view eligibleCode;
        ServerSource source;
    };

    // Offline fixture boundary. The installed build has no bound source for
    // authenticated Hive identity, match generations or attributable results.
    // Session and match are monotonic local generations, never addresses.
    struct Frame
    {
        uint64_t session = 0;
        uint64_t match = 0;
        bool verifiedHive = false;
        Phase phase = Phase::Unknown;
        bool controlsFree = false;
        Replay replay;
        Mode mode;
        Result result;
        std::optional<CommandOutput> output;
        // Absent means no new event in a continuous stream. A lost event or
        // failed read invalidates the entire snapshot. Only Idle (0) is benign.
        std::optional<uint8_t> matchmakingState;
        std::optional<ServerReply> reply;
        std::optional<TeamEvent> teamEvent;
        // A raw DeathInfo never sets Result. Positive respawn evidence
        // contradicts an earlier terminal event, including at the final check.
        bool respawning = false;
    };

    enum class Arrival { None, SameMode, DifferentMode };

    struct Decision
    {
        std::string_view command;
        Arrival arrival = Arrival::None;
        uint64_t session = 0, match = 0;
    };

    constexpr uint64_t kProbeTimeoutMs = 5000;
    constexpr uint64_t kDispatchWindowMs = 250;

    // Serialized on the owner thread. A cancellation retires the entire match.
    class Controller
    {
        uint64_t session_ = 0, match_ = 0, finishedAt_ = 0, lastAt_ = 0, probeAt_ = 0;
        std::string_view command_, pending_, awaiting_;
        Invocation probe_;
        uint64_t serverFence_ = 0;
        std::string_view team_, winner_;
        Result terminal_;
        bool tracking_ = false, probeOffered_ = false, resultsSeen_ = false, issued_ = false;
        bool replaySeen_ = false, dispatching_ = false;

        Trace trace_;

        void Cancel()
        {
            if (tracking_) trace_.Note("stage=match decision=cancel", 0, command_);
            tracking_ = false;
            command_ = pending_ = awaiting_ = {};
            probe_ = {};
            serverFence_ = 0;
            winner_ = team_ = {};
            terminal_ = {};
        }

        bool Eligible(const Settings& settings, const Frame& frame, uint64_t nowMs) const
        {
            return !dispatching_ && settings.enabled && settings.delaySeconds <= kMaxDelaySeconds &&
                frame.verifiedHive && frame.session && frame.match && frame.controlsFree &&
                (frame.phase == Phase::Playing || frame.phase == Phase::Results) &&
                (!frame.matchmakingState || *frame.matchmakingState == 0) && nowMs >= lastAt_;
        }

        bool ObserveTeam(const TeamEvent& event, Result& result)
        {
            if (event.session != session_ || event.match != match_ || !event.source.Valid() ||
                event.text.size() > 64 || result.source != ResultSource::Untrusted || result.match ||
                result.session || result.outcome != Outcome::Unknown) return false;
            constexpr std::string_view names[] = {"Yellow", "Lime", "Red", "Blue", "Gold", "Magenta",
                "Aqua", "Gray", "Purple", "Green", "Dark Gray", "Cyan"};
            constexpr std::string_view assignment = "You are on the ";
            auto text = event.text;
            const bool assigning = text.substr(0, assignment.size()) == assignment;
            if (assigning) text.remove_prefix(assignment.size());
            for (auto name : names)
            {
                if (text.substr(0, name.size()) != name) continue;
                const auto rest = text.substr(name.size());
                if (assigning)
                {
                    if (event.source.shape != Shape::MessageOnly || rest != " Team!" ||
                        resultsSeen_ || terminal_.match || (!team_.empty() && team_ != name)) return false;
                    team_ = name;
                    return true;
                }
                if (team_.empty() || (command_ != "/q SKY-DUOS" && command_ != "/q SKY-SQUADS" &&
                    command_ != "/q SKY-MEGA")) return false;
                Outcome outcome = Outcome::Unknown;
                if (rest == " Team has been ELIMINATED!" && event.source.shape == Shape::MessageOnly)
                    outcome = Outcome::Eliminated;
                else if (rest == " Team are the WINNERS!" || rest == " Team is the WINNER!")
                    outcome = Outcome::Win;
                else return false;
                if (outcome == Outcome::Win)
                {
                    if (!winner_.empty() && winner_ != name) return false;
                    winner_ = name;
                }
                else if (winner_ == name) return false;
                if (team_ == name) result = {session_, match_, outcome, ResultSource::TeamResults};
                return true; // Another team's notice cannot establish a local win or loss.
            }
            return false;
        }

        bool Observe(const Frame& frame, uint64_t nowMs)
        {
            if (serverFence_ && nowMs - probeAt_ >= kProbeTimeoutMs)
            {
                trace_.Note("stage=probe decision=timeout", nowMs - probeAt_);
                return false;
            }
            const auto& replay = frame.replay;
            if (replay.state == ReplayState::ServerAdvancing)
            {
                trace_.Note("stage=queue decision=server-advancing");
                return false;
            }
            if (replay.state != ReplayState::ServerEligible &&
                (!replay.source.Empty() || !replay.eligibleCode.empty())) return false;
            if (frame.phase == Phase::Results)
            {
                const bool server = replay.state == ReplayState::ServerEligible;
                // No replay indication is required. An explicit veto, a
                // withdrawn offer or a failed snapshot still cancels work.
                const bool silent = replay.state == ReplayState::Unknown && !replay.session && !replay.match;
                if (!silent && (replay.session != session_ || replay.match != match_ ||
                    (!server && replay.state != ReplayState::Unavailable && replay.state != ReplayState::Offered)))
                    return false;
                if (server && (!replay.source.Valid() || command_.empty() ||
                    QueueCommand(replay.eligibleCode) != command_))
                {
                    trace_.Note("stage=queue decision=eligibility-unverified");
                    return false;
                }
                if (replay.state == ReplayState::Unavailable || (replaySeen_ && silent))
                {
                    trace_.Note("stage=queue decision=eligibility-lost");
                    return false;
                }
                resultsSeen_ = true;
                replaySeen_ = server || replay.state == ReplayState::Offered;
            }
            else if (resultsSeen_ || replay.session || replay.match || replay.state != ReplayState::Unknown)
                return false;

            const auto& mode = frame.mode;
            if (mode.source == Source::MatchUi)
            {
                if (mode.session != session_ || mode.match != match_ || mode.text.size() > 32) return false;
                const auto next = QueueCommand(mode.text);
                if (next.empty() || (!command_.empty() && next != command_)) return false;
                command_ = next;
            }
            else if (mode.source != Source::Untrusted || mode.session || mode.match || !mode.text.empty())
                return false;

            if (probe_.Valid() && (nowMs - probeAt_ >= kProbeTimeoutMs || frame.phase != Phase::Playing))
                return false;
            if (frame.reply)
            {
                const auto& reply = *frame.reply;
                if (!reply.source.Valid() || reply.source.shape != Shape::MessageOnly)
                {
                    trace_.Note("stage=reply decision=unverified-source");
                    return false;
                }
                if (!serverFence_ || reply.sequence <= serverFence_ || reply.session != session_ || reply.match != match_)
                {
                    trace_.Note("stage=reply decision=uncorrelated");
                    return false;
                }
                if (reply.candidates != 1)
                {
                    trace_.Note("stage=reply decision=ambiguous", nowMs - probeAt_);
                    return false;
                }
                trace_.Note("stage=reply decision=in-window", nowMs - probeAt_);
                const auto next = ConnectionCommand(reply.text, trace_, ReplySource::System);
                if (next.empty() || (!command_.empty() && next != command_)) return false;
                command_ = next;
                // Close the fence now. A second reply before submission
                // is unsolicited and cancels this match, even if identical.
                serverFence_ = 0;
                trace_.Note("stage=probe decision=accepted", nowMs - probeAt_, command_);
            }
            if (serverFence_ && frame.phase != Phase::Playing) return false;
            if (frame.output)
            {
                const auto& output = *frame.output;
                if (output.session != session_ || output.match != match_) return false;
                const auto next = output.Command(probe_, trace_);
                if (next.empty() || (!command_.empty() && next != command_)) return false;
                probe_ = {};
                command_ = next;
            }

            auto result = frame.result;
            if (frame.teamEvent && !ObserveTeam(*frame.teamEvent, result)) return false;
            if (frame.respawning && (terminal_.match || result.source != ResultSource::Untrusted)) return false;
            if (result.source != ResultSource::Untrusted)
            {
                if ((result.source != ResultSource::PlayerResults && result.source != ResultSource::TeamResults) || serverFence_ ||
                    result.session != session_ || result.match != match_ ||
                    result.outcome < Outcome::Win || result.outcome > Outcome::Placement || probe_.Valid())
                    return false;
                if (terminal_.match)
                {
                    if (terminal_.source != result.source || terminal_.outcome != result.outcome) return false;
                }
                else
                {
                    terminal_ = result;
                    finishedAt_ = nowMs;
                    trace_.Note("stage=terminal decision=start-delay", 0, command_);
                }
            }
            else if (result.session || result.match || result.outcome != Outcome::Unknown) return false;
            if (terminal_.match && !winner_.empty() &&
                ((terminal_.outcome == Outcome::Win) != (winner_ == team_))) return false;
            lastAt_ = nowMs;
            return !terminal_.match || nowMs - finishedAt_ <= kMaxDelaySeconds * 1000ULL + kProbeTimeoutMs;
        }

        bool Ready(const Settings& settings, const Frame& frame, uint64_t nowMs) const
        {
            // A verified, attributable final death or elimination is itself
            // terminal. No result form, title pair or replay offer is needed.
            const bool eliminated = terminal_.outcome == Outcome::FinalDeath || terminal_.outcome == Outcome::Eliminated;
            return terminal_.match && !command_.empty() && (eliminated || frame.phase == Phase::Results) &&
                nowMs - finishedAt_ >= settings.delaySeconds * 1000ULL;
        }

    public:
        void SetTrace(Trace trace) { trace_ = trace; }

        // Retire the current match without allowing a settings change to
        // reset its generation or create a second queue attempt.
        void Invalidate() { Cancel(); }
        bool Tracking() const { return tracking_; }

        // Recheck the snapshot at the control owner. Consume the attempt before
        // calling out. A synchronous reentry invalidates all pending state.
        template<typename Submit>
        bool TryDispatch(const Decision& decision, const Settings& settings, const Frame& current,
            uint64_t nowMs, Submit submit)
        {
            if (dispatching_) { Cancel(); return false; }
            if (pending_.empty()) return false;
            const auto request = pending_;
            pending_ = {};
            if (decision.command != request || decision.session != session_ || decision.match != match_ ||
                !Eligible(settings, current, nowMs) || current.session != session_ || current.match != match_ ||
                nowMs - lastAt_ > kDispatchWindowMs || !Observe(current, nowMs) ||
                (issued_ ? !Ready(settings, current, nowMs) : current.phase != Phase::Playing || terminal_.match))
            {
                trace_.Note("stage=dispatch decision=recheck-failed");
                Cancel();
                return false;
            }
            if (!issued_ && !command_.empty()) return false; // The probe just became redundant.
            dispatching_ = true;
            Submission receipt(false);
            if (issued_) trace_.Note("stage=queue decision=consumed", nowMs - finishedAt_, request);
            try { receipt = submit(request); }
            catch (...) { Cancel(); }
            dispatching_ = false;
            if (!tracking_ || !receipt.accepted ||
                (!issued_ && (receipt.serverFence ? !receipt.invocation.Empty() : !receipt.invocation.Valid())))
            {
                trace_.Note("stage=dispatch decision=unconfirmed");
                Cancel();
                return false;
            }
            if (issued_)
            {
                trace_.Note("stage=queue decision=submitted", nowMs - finishedAt_, request);
                awaiting_ = request;
            }
            else
            {
                probe_ = receipt.invocation;
                serverFence_ = receipt.serverFence;
                probeAt_ = nowMs;
                trace_.Note("stage=probe decision=submitted timeout_ms=5000");
            }
            return true;
        }

        Decision Update(const Settings& settings, const Frame& frame, uint64_t nowMs)
        {
            if (!pending_.empty()) Cancel();
            if (!Eligible(settings, frame, nowMs) || frame.session < session_ ||
                (frame.session == session_ && frame.match < match_))
            {
                if (tracking_)
                {
                    if (frame.matchmakingState && *frame.matchmakingState)
                        trace_.Note("stage=queue decision=matchmaking-active");
                    else if (!frame.controlsFree) trace_.Note("stage=queue decision=controls-lost");
                    else if (!settings.enabled) trace_.Note("stage=queue decision=disabled");
                    else trace_.Note("stage=queue decision=session-or-phase-invalid");
                }
                Cancel();
                if (!dispatching_ && (frame.session > session_ ||
                    (frame.session == session_ && frame.match > match_)))
                {
                    session_ = frame.session;
                    match_ = frame.match;
                }
                return {};
            }
            if (frame.session != session_ || frame.match != match_)
            {
                const auto previous = frame.session == session_ && issued_ ? awaiting_ : std::string_view{};
                const auto trace = trace_;
                *this = {};
                trace_ = trace;
                session_ = frame.session;
                match_ = frame.match;
                tracking_ = frame.phase == Phase::Playing;
                awaiting_ = previous;
            }
            if (!tracking_ && awaiting_.empty()) return {};
            if (!Observe(frame, nowMs))
            {
                Cancel();
                return {};
            }

            Decision result;
            if (!issued_ && !command_.empty() && !awaiting_.empty())
            {
                result.arrival = command_ == awaiting_ ? Arrival::SameMode : Arrival::DifferentMode;
                awaiting_ = {};
            }
            if (issued_ || !tracking_) return result;
            if (frame.phase == Phase::Playing && command_.empty() && !probeOffered_ && !terminal_.match)
            {
                probeOffered_ = true;
                pending_ = "/connection";
                trace_.Note("stage=probe decision=ready");
            }
            else if (Ready(settings, frame, nowMs))
            {
                issued_ = true;
                pending_ = command_;
                trace_.Note("stage=queue decision=ready", nowMs - finishedAt_, command_);
            }
            if (!pending_.empty()) return {pending_, result.arrival, session_, match_};
            return result;
        }
    };
}
