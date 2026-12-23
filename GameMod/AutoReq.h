#pragma once

#include <cstdint>
#include <string_view>

namespace autoreq
{
    constexpr unsigned kMaxDelaySeconds = 30;

    struct Settings
    {
        bool enabled = false;
        unsigned delaySeconds = 2;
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

    enum class Phase { Unknown, Lobby, Playing, Results, Left };
    enum class Outcome { Unknown, Win, Loss, Eliminated, FinalDeath, Placement };
    enum class Source { Untrusted, MatchUi, ConnectionReply };
    enum class ResultSource { Untrusted, PlayerResults, TeamResults };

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

        std::string_view Command() const
        {
            if (source == Source::MatchUi) return QueueCommand(text);
            // The caller must correlate the reply to this match and prove its
            // origin. Text alone cannot distinguish a reply from player chat.
            constexpr std::string_view prefix = "You are connected to server name ";
            if (source != Source::ConnectionReply || text.substr(0, prefix.size()) != prefix) return {};
            return QueueCommand(text.substr(prefix.size()));
        }
    };

    // The local observer must establish the destination independently of text.
    // Session and match are monotonically increasing generations, never addresses.
    struct Frame
    {
        uint64_t session = 0;
        uint64_t match = 0;
        bool verifiedHive = false;
        Phase phase = Phase::Unknown;
        bool controlsFree = false;
        bool queueAvailable = false;
        Mode mode;
        Result result;
    };

    enum class Arrival { None, SameMode, DifferentMode };

    struct Decision
    {
        std::string_view command;
        Arrival arrival = Arrival::None;
        uint64_t session = 0, match = 0;
    };

    // Offline policy only. Dropping a decision consumes its attempt without
    // implying that it was sent.
    class Controller
    {
        uint64_t session_ = 0, match_ = 0, finishedAt_ = 0;
        std::string_view command_, pending_, awaiting_;
        bool tracking_ = false, probeOffered_ = false, probeSent_ = false;
        bool finished_ = false, resultsSeen_ = false, issued_ = false;

        void Cancel()
        {
            tracking_ = false;
            command_ = awaiting_ = {};
        }

        bool IsCurrentMode(const Mode& mode) const
        {
            return mode.session == session_ && mode.match == match_ &&
                (mode.source == Source::MatchUi || (mode.source == Source::ConnectionReply && probeSent_));
        }

        bool DelayElapsed(const Settings& settings, uint64_t nowMs) const
        {
            return finished_ && nowMs >= finishedAt_ && nowMs - finishedAt_ >= settings.delaySeconds * 1000ULL;
        }

    public:
        // Supply a fresh observation on the control owner thread. The synchronous
        // submitter receives only our stored literal, never caller-provided bytes.
        template<typename Submit>
        bool TryDispatch(const Decision& decision, const Settings& settings, const Frame& current,
            uint64_t nowMs, Submit submit)
        {
            if (pending_.empty() || decision.command != pending_ ||
                decision.session != session_ || decision.match != match_) return false;
            const auto request = pending_;
            pending_ = {};
            if (!settings.enabled || settings.delaySeconds > kMaxDelaySeconds || !current.verifiedHive ||
                current.session != session_ || current.match != match_ ||
                current.phase != (issued_ ? Phase::Results : Phase::Playing))
            {
                Cancel();
                return false;
            }
            if (IsCurrentMode(current.mode))
            {
                const auto next = current.mode.Command();
                if (next.empty() || (issued_ && next != command_))
                {
                    Cancel();
                    return false;
                }
                // Remember the observed mode even if it is visible for only one
                // frame. A later conflicting variant must invalidate this match.
                if (!issued_)
                {
                    command_ = next;
                    return false;
                }
            }
            if (!current.controlsFree || (issued_ && (!current.queueAvailable || !DelayElapsed(settings, nowMs))))
                return false;
            const bool queue = issued_;
            if (!submit(request)) return false;
            // A local control may synchronously advance the screen or end the session.
            if (!tracking_ || queue != issued_ || decision.session != session_ || decision.match != match_) return true;
            if (issued_) awaiting_ = request;
            else probeSent_ = true;
            return true;
        }

        Decision Update(const Settings& settings, const Frame& frame, uint64_t nowMs)
        {
            pending_ = {};
            if (!settings.enabled || settings.delaySeconds > kMaxDelaySeconds || !frame.verifiedHive ||
                !frame.session || frame.phase == Phase::Unknown || frame.phase == Phase::Left)
            {
                Cancel();
                return {};
            }

            if (frame.session < session_) return {};
            if (frame.session != session_)
            {
                *this = {};
                session_ = frame.session;
            }
            if (frame.phase == Phase::Lobby)
            {
                // Only the transfer lobby before the destination match preserves arrival tracking.
                if (!issued_) awaiting_ = {};
                tracking_ = false;
                return {};
            }
            if (!frame.match)
            {
                Cancel();
                return {};
            }
            if (frame.match < match_) return {};
            if (frame.match > match_)
            {
                if (!issued_) awaiting_ = {};
                match_ = frame.match;
                tracking_ = frame.phase == Phase::Playing;
                probeOffered_ = probeSent_ = finished_ = resultsSeen_ = issued_ = false;
                command_ = {};
            }
            if (!tracking_ && awaiting_.empty()) return {};

            Decision result;
            const auto& mode = frame.mode;
            if (IsCurrentMode(mode))
            {
                const auto next = mode.Command();
                if (next.empty() || (!command_.empty() && next != command_))
                {
                    Cancel();
                    return {};
                }
                command_ = next;
            }
            // Only a new match can confirm arrival. Its mode can first appear
            // during the dispatch check for a now-redundant probe.
            if (!issued_ && !command_.empty() && !awaiting_.empty())
            {
                result.arrival = command_ == awaiting_ ? Arrival::SameMode : Arrival::DifferentMode;
                awaiting_ = {};
            }
            if (issued_ || !tracking_) return result;

            // A terminal message can precede the transition to the results UI.
            if (!finished_ && frame.result.session == session_ && frame.result.match == match_ &&
                (frame.result.source == ResultSource::PlayerResults || frame.result.source == ResultSource::TeamResults) &&
                frame.result.outcome != Outcome::Unknown)
            {
                finished_ = true;
                finishedAt_ = nowMs;
            }
            if (frame.phase == Phase::Playing)
            {
                if (resultsSeen_) Cancel();
                else if (command_.empty() && !probeOffered_ && frame.controlsFree)
                {
                    probeOffered_ = true;
                    pending_ = "/connection";
                }
            }
            else if (frame.phase == Phase::Results)
            {
                resultsSeen_ = true;
                if (!command_.empty() && frame.controlsFree && frame.queueAvailable && DelayElapsed(settings, nowMs))
                {
                    issued_ = true;
                    pending_ = command_;
                }
            }
            if (!pending_.empty()) return {pending_, result.arrival, session_, match_};
            return result;
        }
    };
}
