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
    };

    // Offline policy only. The caller must consume a decision synchronously or
    // discard it. No command is retried and no input or network access occurs here.
    class Controller
    {
        uint64_t session_ = 0, match_ = 0, finishedAt_ = 0;
        std::string_view command_, awaiting_;
        bool tracking_ = false, queried_ = false, finished_ = false, issued_ = false;

        void Cancel()
        {
            tracking_ = false;
            command_ = awaiting_ = {};
        }

    public:
        Decision Update(const Settings& settings, const Frame& frame, uint64_t nowMs)
        {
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
                // A lobby can follow an accepted request, but cannot originate one.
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
                queried_ = finished_ = issued_ = false;
                command_ = {};
            }
            if (!tracking_ || issued_) return {};

            Decision result;
            const auto& mode = frame.mode;
            if (mode.session == session_ && mode.match == match_ &&
                (mode.source == Source::MatchUi || (mode.source == Source::ConnectionReply && queried_)))
            {
                const auto next = mode.Command();
                if (next.empty() || (!command_.empty() && next != command_))
                {
                    Cancel();
                    return {};
                }
                command_ = next;
            }

            if (frame.phase == Phase::Playing)
            {
                if (finished_) Cancel();
                else if (command_.empty() && !queried_ && frame.controlsFree)
                {
                    queried_ = true;
                    result.command = "/connection";
                }
                else if (!command_.empty() && !awaiting_.empty())
                {
                    result.arrival = command_ == awaiting_ ? Arrival::SameMode : Arrival::DifferentMode;
                    awaiting_ = {};
                }
                return result;
            }

            if (frame.phase != Phase::Results) return {};
            if (!finished_ && frame.result.session == session_ && frame.result.match == match_ &&
                (frame.result.source == ResultSource::PlayerResults || frame.result.source == ResultSource::TeamResults) &&
                frame.result.outcome != Outcome::Unknown)
            {
                finished_ = true;
                finishedAt_ = nowMs;
            }
            if (!finished_ || command_.empty() || !frame.controlsFree || !frame.queueAvailable ||
                nowMs < finishedAt_ || nowMs - finishedAt_ < settings.delaySeconds * 1000ULL)
                return {};

            issued_ = true;
            awaiting_ = command_;
            result.command = command_;
            return result;
        }
    };
}
