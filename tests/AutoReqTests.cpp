#include "../GameMod/AutoReqRuntime.h"
#include <cstdio>
#include <stdexcept>
#include <string>

namespace
{
    using namespace autoreq;
    constexpr Settings enabled{true, 2};
    constexpr Settings instant{true, 0};

    bool Accept(std::string_view) { return true; }

    void Check(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    Frame Playing(std::string_view code)
    {
        return {4, 7, true, Phase::Playing, true, {}, {4, 7, Source::MatchUi, code}};
    }

    Frame Results(Outcome outcome = Outcome::Win)
    {
        Frame frame{4, 7, true, Phase::Results, true, {4, 7, ReplayState::Offered}};
        frame.result = {4, 7, outcome, ResultSource::PlayerResults};
        return frame;
    }

    std::string traceText;
    void Capture(std::string_view line) noexcept { traceText.append(line); }

    void TestTrace()
    {
        const Trace trace{Capture};
        const auto candidate = ConnectionCommand("You are connected to server name SKY-DUOS123", trace);
        Check(candidate == "/q SKY-DUOS" && traceText ==
            "stage=parse source=offline prefix=matched digits=3 code=SKY-DUOS decision=candidate\r\n",
            "explain a complete variant without its instance");
        traceText.clear();
        for (auto line : {"private-name", "You are connected to server name private-name\n01234",
            "You are connected to server name SKY12345678901",
            "You are connected to server name private-name-that-is-too-long-for-the-parser"})
            Check(ConnectionCommand(line, trace).empty(), "reject malformed input");
        for (auto reason : {"wrong-prefix", "unknown-variant", "too-many-digits", "too-long"})
            Check(traceText.find(reason) != std::string::npos, "specific refusal");
        Check(traceText.find("private") == std::string::npos && traceText.find("123") == std::string::npos,
            "no raw fields in trace");
        traceText.clear();
        Controller controller;
        controller.SetTrace(trace);
        controller.Update(enabled, Playing("SKY"), 1);
        auto end = Results();
        controller.Update(enabled, end, 2);
        auto canceled = controller;
        end.replay.state = ReplayState::ServerAdvancing;
        canceled.Update(enabled, end, 3);
        end = Results();
        auto queue = controller.Update(enabled, end, 2002);
        Check(controller.TryDispatch(queue, enabled, end, 2003, Accept) &&
            traceText.find("stage=terminal decision=start-delay") != std::string::npos &&
            traceText.find("decision=server-advancing") != std::string::npos &&
            traceText.find("stage=queue decision=submitted elapsed_ms=2001 code=SKY") != std::string::npos,
            "trace follows state transitions and real delay");
    }

    void TestModes()
    {
        for (auto code : {"BED", "BED-DUOS", "BED-SQUADS", "BED-MEGA", "BED-DUELS", "BED-DUELS-DUOS",
            "DROP", "PARTY", "BRIDGE", "BRIDGE-DUOS", "BUILD", "BUILD-DUOS", "BUILDX", "BUILD-DUOSX",
            "BUILD-SPEED", "CTF", "DR", "GRAV", "GROUND", "HIDE", "MURDER", "SKY", "SKY-DUOS",
            "SKY-SQUADS", "SKY-MEGA", "SG", "SG-DUOS"})
        {
            const auto response = std::string("You are connected to server name ") + code;
            Check(ConnectionCommand(response) == QueueCommand(code) &&
                ConnectionCommand(response + "0123456789") == QueueCommand(code),
                "numbering preserves the entire allowlisted variant");
            Controller controller;
            Check(controller.Update(enabled, Playing(code), 0).command.empty(), "known mode needs no probe");
            Check(controller.Update({true, 0}, Results(), 1).command == std::string("/q ") + code,
                "zero delay preserves the exact game and variant");

            for (const bool overview : {false, true})
            for (const auto outcome : {Outcome::FinalDeath, Outcome::Eliminated})
            for (const auto settings : {instant, enabled})
            {
                Controller round;
                auto match = Playing(code);
                round.Update(settings, match, 1);
                match.mode = {}; // No variant is repeated at elimination.
                match.result = {4, 7, outcome, ResultSource::PlayerResults};
                auto decision = round.Update(settings, match, 100);
                const auto due = 100 + settings.delaySeconds * 1000;
                match.result = {};
                if (settings.delaySeconds)
                {
                    Check(decision.command.empty(), "honor positive delay at the event");
                    if (overview) match.phase = Phase::Results;
                    Check(round.Update(settings, match, due - 1).command.empty(),
                        "opening an overview never moves the delay");
                    decision = round.Update(settings, match, due);
                }
                Check(decision.command == QueueCommand(code), "terminal event queues with or without a form");
                auto interrupted = round;
                match.respawning = true;
                Check(!interrupted.TryDispatch(decision, settings, match, due, Accept),
                    "a fresh respawn vetoes even a due request");
                match.respawning = false;
                unsigned count = 0;
                Check(round.TryDispatch(decision, settings, match, due, [&](std::string_view command) {
                    ++count;
                    return command == QueueCommand(code);
                }), "submit the same exact game and variant");
                match.result = {4, 7, outcome, ResultSource::PlayerResults};
                if (overview) match.phase = Phase::Results;
                Check(round.Update(settings, match, due + 3000).command.empty() &&
                    !round.TryDispatch(decision, settings, match, due + 3000, Accept) && count == 1,
                    "a delayed menu or duplicate death cannot trigger another queue");
            }
        }
        for (auto bad : {"", "HUB", "HUB-BED", "REPLAY", "RANDOM", "RANDOM DUOS", "SKY-", "SKY-TRIOS",
            "SKY-KITS", "WARS", "BUILDX-DUOS", "SKY-DUOS123", "sky", "SKY\n/q BED", "SKY ", "/q SKY"})
        {
            Controller controller;
            Check(controller.Update(enabled, Playing(bad), 0).command.empty() &&
                controller.Update({true, 0}, Results(), 1).command.empty(), "invalid mode fails closed");
        }
        Check(QueueCommand(std::string_view("SKY\0BED", 7)).empty(), "embedded NUL is not a valid mode");
    }

    void TestOutcomes()
    {
        for (auto outcome : {Outcome::Win, Outcome::Loss, Outcome::Eliminated, Outcome::FinalDeath, Outcome::Placement})
        {
            Controller controller;
            auto frame = Playing("SKY-DUOS");
            frame.result = {4, 7, outcome, ResultSource::PlayerResults};
            Check(controller.Update(enabled, frame, 0).command.empty(), "delay starts on the verified result");
            frame.result = {};
            Check(controller.Update(enabled, frame, 1000).command.empty(), "honor the configured delay");
            frame.phase = Phase::Results;
            frame.replay = {4, 7, ReplayState::Offered};
            Check(controller.Update(enabled, frame, 1999).command.empty() &&
                controller.Update(enabled, frame, 2000).command == "/q SKY-DUOS",
                "a one-frame terminal result starts the delay even before the phase change");

            controller = {};
            controller.Update(enabled, Playing("SKY-DUOS"), 0);
            frame = Results(outcome);
            frame.replay = {};
            frame.result = {4, 7, outcome, ResultSource::TeamResults};
            Check(controller.Update(enabled, frame, 3000).command.empty() &&
                controller.Update(enabled, frame, 4999).command.empty(), "delay starts on first matching result");
            frame.result = {};
            const auto decision = controller.Update(enabled, frame, 5000);
            unsigned attempts = 0;
            Check(decision.command == "/q SKY-DUOS" && !controller.TryDispatch(decision, enabled, frame, 5001,
                [&](std::string_view) { ++attempts; return false; }) && attempts == 1 &&
                !controller.TryDispatch(decision, enabled, frame, 5002, Accept),
                "no replay UI required and an unconfirmed attempt consumes this match");
            Check(controller.Update(enabled, Results(outcome), 8000).command.empty() &&
                controller.Update(enabled, Playing("SKY-DUOS"), 8100).command.empty() &&
                controller.Update(enabled, Results(outcome), 12000).command.empty(),
                "late results and repeated frames cannot rearm the same match");
        }
    }

    constexpr Invocation probeId{11, 12};

    Frame UnknownMode()
    {
        auto frame = Playing("");
        frame.mode = {};
        return frame;
    }

    CommandOutput Reply()
    {
        return {4, 7, probeId, 3, 1, 1, true, 0, 0, 0, "You are connected to server name BRIDGE-DUOS"};
    }

    void TestDetection()
    {
        Controller controller;
        auto frame = UnknownMode();
        const auto decision = controller.Update(enabled, frame, 0);
        auto waiting = controller;
        const auto submit = [](std::string_view command) { return Submission(command == "/connection", probeId); };
        Check(decision.command == "/connection" && waiting.TryDispatch(decision, enabled, frame, 1, submit),
            "a fresh probe records only the command invocation UUID");
        auto reply = frame;
        reply.output = Reply();
        auto success = waiting;
        Check(success.Update(enabled, reply, 2).command.empty(), "a probe reply cannot request a replay");
        auto request = success.Update(instant, Results(), 3);
        auto fresh = Results();
        fresh.result = {};
        Check(request.command == "/q BRIDGE-DUOS" && success.TryDispatch(request, instant, fresh, 4, Accept),
            "a fresh dispatch snapshot does not repeat the transient reply or terminal event");
        auto reject = [&](Frame event, uint64_t now = 2)
        {
            auto invalid = waiting;
            Check(invalid.Update(enabled, event, now).command.empty() &&
                invalid.Update(enabled, reply, now + 1).command.empty() &&
                invalid.Update(instant, Results(), now + 2).command.empty(),
                "invalid evidence permanently cancels the match even if followed by a valid reply");
        };
        reject(reply, 0);
        reject(reply, 1 + kProbeTimeoutMs);
        reject(frame, 1 + kProbeTimeoutMs);
        reject(Results());
        auto other = reply;
        other.mode = Playing("SKY").mode;
        reject(other);
        for (auto text : {"SKY", "You are connected to server name SKY-TRIOS",
            "You are connected to server name SKY4-DUOS2", "You are connected to server name HUB-SKY9",
            "You are connected to server name SKY /q BED", "You are connected to server name SKY\n"})
        {
            other = reply;
            other.output->messageId = text;
            reject(other);
        }
        std::string oversized(65, 'A');
        other.output->messageId = oversized;
        reject(other);
        for (int reason = 0; reason < 16; ++reason)
        {
            auto bad = reply;
            auto& output = *bad.output;
            switch (reason)
            {
            case 0: --output.match; break;
            case 1: --output.session; break;
            case 2: ++output.invocation.least; break;
            case 3: ++output.invocation.most; break;
            case 4: output.invocation = {}; break;
            case 5: output.invocation.origin = 255; break;
            case 6: output.invocation.requestIdBytes = 1; break;
            case 7: output.invocation.hasPlayerId = true; break;
            case 8: output.outputType = 1; break;
            case 9: output.outputType = -1; break;
            case 10: output.successes = 0; break;
            case 11: output.messages = 2; break;
            case 12: output.successful = false; break;
            case 13: output.parameters = 1; break;
            case 14: output.rawBytes = 1; break;
            case 15: output.dataSetBytes = 1; break;
            }
            reject(bad);
        }
        auto repeated = waiting;
        repeated.Update(enabled, reply, 2);
        repeated.Update(enabled, reply, 3);
        Check(repeated.Update(instant, Results(), 4).command.empty(), "duplicate output invalidates the probe");
        auto unsolicited = controller;
        Check(!unsolicited.TryDispatch(decision, enabled, reply, 1, submit), "unsolicited output cannot trigger a probe");
        auto noOrigin = controller;
        Check(!noOrigin.TryDispatch(decision, enabled, frame, 1, Accept), "a plain success lacks a correlated UUID");
        auto expired = controller;
        Check(!expired.TryDispatch(decision, enabled, frame, kDispatchWindowMs + 1, submit),
            "a delayed dispatch cannot rearm a stale probe");
        auto reentered = controller;
        auto synchronous = [&](std::string_view)
        {
            reentered.Update(enabled, reply, 1);
            return Submission(true, probeId);
        };
        Check(!reentered.TryDispatch(decision, enabled, frame, 1, synchronous) &&
            reentered.Update(instant, Results(), 2).command.empty(), "a reentrant reply cannot authorize itself");
        Controller ambiguous;
        ambiguous.Update(enabled, Playing("SKY"), 1);
        ambiguous.Update(enabled, Playing("SKY-DUOS"), 2);
        Check(ambiguous.Update(instant, Results(), 3).command.empty(), "conflicting variants invalidate the round");
    }

    void TestServerEvidence()
    {
        for (auto host : {"nethernet.playhive.com", "na.nethernet.playhive.com", "eu.nethernet.playhive.com",
            "as.nethernet.playhive.com", "oc.nethernet.playhive.com", "in.nethernet.playhive.com"})
        {
            const auto url = std::string("https://") + host;
            Check(OfficialHost(host) != Host::Unknown && SignallingHost(url) == Host::Unknown &&
                SignallingHost(url + ":19132") == OfficialHost(host), "exact official host");
        }
        for (auto bad : {"http://nethernet.playhive.com", "https://user@nethernet.playhive.com",
            "https://nethernet.playhive.com@other", "https://nethernet.playhive.com.example:443",
            "https://nethernet.playhive.com:443:443", "https://nethernet.playhive.com/path",
            "https://nethernet.playhive.com:443", "https://nethernet.playhive.com:444",
            "https://nethernet.playhive.com:19132/", "https://nethernet.playhive.com:19132:19132",
            "https://nethernet.playhive.com@other:19132", "https://nethernet.playhive.com.example:19132", "https://nethernet.playhive.com#fragment"})
            Check(SignallingHost(bad) == Host::Unknown, "reject unverified authority or URL shape");
        for (auto host : {"playhive.com", "hive", "badnethernet.playhive.com", "other.nethernet.playhive.com",
            "eu.na.nethernet.playhive.com", "nethernet.playhive.com.", "nethernet.playhive.com.example",
            "nethernet.playhive.com:19132", "nethernet.playhive.com ", "nethernet.playhive.com\n"})
            Check(OfficialHost(host) == Host::Unknown, "no loose domain match");
        Check(OfficialHost(std::string_view("nethernet.playhive.com\0x", 24)) == Host::Unknown, "embedded NUL");
        for (auto bad : {"SKY1-DUOS", "HUB32", "HUB-SKY9", "SKY+1", "SKY-1", "SKY 1", "SKY9 ",
            "SKY\xD9\xA1", "SKY00000000000", "SKY2BED", "SKY123\n/q SKY", "SKY-DUOS1.1"})
            Check(ConnectionCommand(std::string("You are connected to server name ") + bad).empty(),
                "only a bounded trailing ASCII instance may follow an exact variant");

        constexpr ServerSource system{Origin::RemoteSystem, Shape::MessageOnly, 6};
        constexpr ServerSource title{Origin::RemoteSystem, Shape::PlainTitle, 2};
        auto playing = UnknownMode();
        Controller waiting;
        traceText.clear();
        waiting.SetTrace({Capture});
        const auto probe = waiting.Update(enabled, playing, 99);
        auto malformed = waiting;
        Check(!malformed.TryDispatch(probe, enabled, playing, 100, [](std::string_view)
        {
            auto receipt = Submission::ServerProbe(30);
            receipt.invocation.origin = 1;
            return receipt;
        }), "reject mixed receipt with malformed UUID metadata");
        Check(waiting.TryDispatch(probe, enabled, playing, 100, [](std::string_view command)
        {
            return Submission::ServerProbe(command == "/connection" ? 30 : 0);
        }), "exclusive probe with an event sequence fence");
        auto assigned = playing;
        assigned.teamEvent = TeamEvent{4, 7, system, "You are on the Blue Team!"};
        waiting.Update(enabled, assigned, 100);
        auto reply = playing;
        reply.reply = ServerReply{4, 7, 31, system, 1, "You are connected to server name SKY-DUOS42"};
        auto end = Results(Outcome::Eliminated);
        end.result = {};
        end.teamEvent = TeamEvent{4, 7, system, "Blue Team has been ELIMINATED!"};
        end.replay = {4, 7, ReplayState::ServerEligible, "SKY-DUOS", system};
        constexpr uint64_t deadline = 100 + kProbeTimeoutMs;
        auto good = waiting;
        good.Update(enabled, reply, deadline - 1);
        Check(good.Update(enabled, end, deadline).command.empty() &&
            good.Update(enabled, end, deadline + 1999).command.empty() &&
            good.Update(enabled, end, deadline + 2000).command == "/q SKY-DUOS",
            "a unique timely reply matures on the first results frame and duplicates do not restart delay");
        Check(traceText.find("decision=in-window elapsed_ms=4999") != std::string::npos &&
            traceText.find("source=system prefix=matched digits=2 code=SKY-DUOS") != std::string::npos &&
            traceText.find("decision=accepted elapsed_ms=4999") != std::string::npos &&
            traceText.find("DUOS42") == std::string::npos, "trace probe timing and redact the instance");
        auto early = waiting;
        early.Update(enabled, reply, 101);
        auto silent = end;
        silent.replay = {};
        Check(early.Update(enabled, silent, 102).command.empty() &&
            early.Update(enabled, silent, 2101).command.empty() &&
            early.Update(enabled, silent, 2102).command == "/q SKY-DUOS",
            "system reply and own team elimination need no replay offer or wait for the probe deadline");
        for (int reason = 0; reason < 5; ++reason)
        {
            auto interrupted = waiting;
            interrupted.Update(enabled, reply, 101);
            interrupted.Update(enabled, silent, 102);
            auto fresh = silent;
            fresh.teamEvent.reset();
            switch (reason)
            {
            case 0: fresh.replay.state = ReplayState::ServerAdvancing; break;
            case 1: fresh.replay = {4, 7, ReplayState::Unavailable}; break;
            case 2: fresh.phase = Phase::Left; break;
            case 3: fresh.reply = reply.reply; break;
            case 4: fresh.verifiedHive = false; break;
            }
            const auto due = interrupted.Update(enabled, silent, 2102);
            unsigned sent = 0;
            Check(!due.command.empty() && !interrupted.TryDispatch(due, enabled, fresh, 2103,
                [&](std::string_view) { ++sent; return true; }) && !sent &&
                interrupted.Update(enabled, silent, 2104).command.empty(),
                "last-moment veto, transfer, duplicate or departure cancels a combined team result");
        }
        auto conflict = waiting;
        conflict.Update(enabled, reply, 101);
        auto different = reply;
        different.reply->text = "You are connected to server name SKY1";
        ++different.reply->sequence;
        conflict.Update(enabled, different, 102);
        Check(conflict.Update(instant, silent, 103).command.empty(), "conflicting reply retires the match");
        for (int reason = 0; reason < 21; ++reason)
        {
            auto test = waiting;
            auto sample = reply;
            auto& event = *sample.reply;
            auto result = end;
            switch (reason)
            {
            case 0: event.source.origin = Origin::Player; break;
            case 1: event.source.origin = Origin::Unknown; break;
            case 2: event.source.origin = Origin::Local; break;
            case 3: event.source = title; break;
            case 4: event.source.type = 0; break;
            case 5: event.source.type = 1; break;
            case 6: event.source.senderOrPlatform = true; break;
            case 7: event.source.filtered = true; break;
            case 8: event.source.translated = true; break;
            case 9: --event.sequence; break;
            case 10: --event.session; break;
            case 11: --event.match; break;
            case 12: ++event.candidates; break;
            case 13: test.Update(enabled, reply, 101); break;
            case 14: result.teamEvent->text = "Blue team has been eliminated!"; break;
            case 15: result.replay.eligibleCode = "SKY"; break;
            case 16: result.replay.source.origin = Origin::Player; break;
            case 17: result.replay.state = ReplayState::Offered; result.replay.eligibleCode = {}; break;
            case 18: result.teamEvent->text = "You are respawning!"; break;
            case 19: result.teamEvent->source.origin = Origin::Player; break;
            case 20: break; // Deadline itself is too late.
            }
            traceText.clear();
            test.Update(enabled, sample, reason == 20 ? deadline : 102);
            if (reason <= 13 || reason == 20)
                Check(traceText.find("stage=parse") == std::string::npos, "reject before parsing untrusted text");
            Check(test.Update(instant, result, deadline + 1).command.empty() &&
                test.Update(instant, end, deadline + 2).command.empty(), "reject ambiguous server evidence");
        }
        for (auto text : {"Blue Team are the WINNERS!", "Blue Team is the WINNER!"})
        {
            Controller team;
            team.Update(instant, Playing("SKY-SQUADS"), 1);
            team.Update(instant, assigned, 2);
            auto another = playing;
            another.teamEvent = TeamEvent{4, 7, system, "Red Team has been ELIMINATED!"};
            Check(team.Update(instant, another, 3).command.empty(), "another team cannot start a delay");
            auto frame = Results();
            frame.result = {};
            frame.teamEvent = TeamEvent{4, 7, title, text};
            Check(team.Update(instant, frame, 4).command == "/q SKY-SQUADS", "exact own team winner");
        }
        for (int reason = 0; reason < 8; ++reason)
        {
            Controller team;
            team.Update(enabled, Playing("SKY-DUOS"), 1);
            team.Update(enabled, assigned, 2);
            auto theirs = Results();
            theirs.result = {};
            theirs.teamEvent = TeamEvent{4, 7, title, "Red Team is the WINNER!"};
            auto ours = end;
            if (!(reason & 4)) ours.teamEvent = TeamEvent{4, 7, title, "Blue Team is the WINNER!"};
            if (reason & 2)
            {
                ours.teamEvent.reset();
                ours.result = {4, 7, reason & 4 ? Outcome::Loss : Outcome::Win, ResultSource::TeamResults};
            }
            team.Update(enabled, reason & 1 ? theirs : ours, 3);
            team.Update(enabled, reason & 1 ? ours : theirs, 4);
            auto fresh = Results();
            fresh.result = {};
            Check((team.Update(enabled, fresh, 2004).command == "/q SKY-DUOS") == bool(reason & 4),
                "an opposing winner conflicts with a local win in either order, but permits a proven loss");
        }
        for (int reason = 0; reason < 6; ++reason)
        {
            Controller team;
            team.Update(instant, Playing(reason == 0 ? "SKY" : "SKY-DUOS"), 1);
            if (reason != 1) team.Update(instant, assigned, 2);
            auto frame = end;
            if (reason == 2) --frame.teamEvent->match;
            if (reason == 3) frame.teamEvent->text = "Red Team has been ELIMINATED!";
            if (reason == 4) frame.teamEvent->text = "Game OVER!";
            if (reason == 5) frame.teamEvent->text = "You died!";
            Check(team.Update(instant, frame, 3).command.empty(), "no unverified team outcome");
        }
    }

    void TestCancellation()
    {
        for (int reason = 0; reason < 29; ++reason)
        {
            Controller controller;
            controller.Update(enabled, Playing("SKY"), 0);
            controller.Update(enabled, Results(), 1);
            Frame frame = Results();
            Settings settings = enabled;
            switch (reason)
            {
            case 0: frame.verifiedHive = false; break;
            case 1: frame.phase = Phase::Left; break;
            case 2: frame.phase = Phase::Lobby; break;
            case 3: frame.phase = Phase::Unknown; break;
            case 4: ++frame.session; break;
            case 5: settings.enabled = false; break;
            case 6: settings.delaySeconds = 31; break;
            case 7: frame.match = 0; break;
            case 8: frame.controlsFree = false; break;
            case 9: frame.replay.state = ReplayState::Unavailable; break;
            case 10: frame.phase = static_cast<Phase>(123); break;
            case 11: frame.mode = {4, 7, static_cast<Source>(123), "SKY-DUOS"}; break;
            case 12: frame.result.outcome = static_cast<Outcome>(123); break;
            case 13: frame.result.outcome = Outcome::Loss; break;
            case 14: frame.result.source = static_cast<ResultSource>(123); break;
            case 15: frame.result.source = ResultSource::Untrusted; break;
            case 16: --frame.match; break;
            case 17: --frame.session; break;
            case 18: --frame.result.match; break;
            case 19: --frame.result.session; break;
            case 20: frame.mode = {4, 6, Source::MatchUi, "SKY"}; break;
            case 21: frame.mode = {4, 7, Source::Untrusted, "SKY"}; break;
            case 22: frame.output = Reply(); break;
            case 23: frame.result.outcome = Outcome::Unknown; break;
            case 24: --frame.replay.session; break;
            case 25: --frame.replay.match; break;
            case 26: frame.replay = {}; break;
            case 27: frame.replay.state = ReplayState::ServerAdvancing; break;
            case 28: frame.replay.state = static_cast<ReplayState>(123); break;
            }
            Check(controller.Update(settings, frame, 2001).command.empty() &&
                controller.Update(enabled, Results(), 4000).command.empty(), "cancel instead of sending a stale request");
        }
        for (unsigned state = 0; state <= 255; ++state)
        {
            Controller pending;
            pending.Update(enabled, Playing("SKY"), 0);
            pending.Update(enabled, Results(), 1);
            auto update = Results();
            update.matchmakingState = static_cast<uint8_t>(state);
            Check(pending.Update(enabled, update, 2).command.empty() &&
                (pending.Update(enabled, Results(), 2001).command == "/q SKY") == (state == 0),
                "only idle matchmaking can preserve a pending request, including unknown states");
        }
        Controller controller;
        auto frame = Playing("SKY");
        frame.verifiedHive = false;
        Check(controller.Update(enabled, frame, 0).command.empty() &&
            controller.Update({true, 0}, Results(), 1).command.empty(), "no action on an unverified server");
    }

    void TestDiscardedDecisions()
    {
        Controller controller;
        auto frame = Playing("SKY");
        frame.mode = {};
        const auto probe = controller.Update(enabled, frame, 0);
        frame.output = Reply();
        Check(probe.command == "/connection" && controller.Update(enabled, frame, 1).command.empty() &&
            !controller.TryDispatch(probe, enabled, frame, 1, Accept) && controller.Update(instant, Results(), 2).command.empty(),
            "a dropped probe cannot authorize a reply or be confirmed late");

        controller = {};
        controller.Update(enabled, Playing("SKY"), 0);
        const auto dropped = controller.Update({true, 0}, Results(), 1);
        Check(dropped.command == "/q SKY" && controller.Update({true, 0}, Results(), 2).command.empty() &&
            !controller.TryDispatch(dropped, instant, Results(), 2, Accept), "a discarded queue decision consumes the attempt");
        auto next = Playing("SKY");
        ++next.match;
        ++next.mode.match;
        Check(controller.Update(enabled, next, 3).arrival == Arrival::None,
            "entering a match manually after a dropped decision is not an arrival");
        auto end = Results();
        ++end.match;
        ++end.result.match;
        ++end.replay.match;
        const auto fresh = controller.Update({true, 0}, end, 4);
        auto stale = controller;
        Check(!stale.TryDispatch(dropped, instant, end, 4, Accept) &&
            !stale.TryDispatch(fresh, instant, end, 4, Accept) &&
            controller.TryDispatch(fresh, instant, end, 4, Accept) &&
            !controller.TryDispatch(fresh, instant, end, 4, Accept), "only the current decision may be submitted once");
    }

    void TestDispatchGate()
    {
        Controller ready;
        ready.Update(enabled, Playing("SKY-DUOS"), 0);
        ready.Update(enabled, Results(), 5);
        auto decision = ready.Update(enabled, Results(), 2005);
        Check(decision.command == "/q SKY-DUOS", "prepare a delayed replay");
        auto next = Playing("SKY-DUOS");
        ++next.match;
        ++next.mode.match;
        auto rejected = [&](Frame frame, Settings settings = enabled, uint64_t now = 2006)
        {
            auto controller = ready;
            bool called = false;
            auto submit = [&](std::string_view) { called = true; return true; };
            Check(!controller.TryDispatch(decision, settings, frame, now, submit) &&
                !controller.TryDispatch(decision, enabled, Results(), 3000, submit) && !called &&
                controller.Update(enabled, Results(), 3001).command.empty() &&
                controller.Update(enabled, next, 3002).arrival == Arrival::None,
                "an unsafe dispatch is consumed without submitting, retrying or claiming arrival");
        };
        rejected(Results(), {});
        rejected(Results(), {true, 3});
        rejected(Results(), {true, 31}, 40000);
        rejected(Results(), enabled, 4);
        rejected(Results(), enabled, 2006 + kDispatchWindowMs);
        auto conflict = Results(Outcome::Loss);
        rejected(conflict);
        conflict = Results();
        conflict.matchmakingState = uint8_t{8};
        rejected(conflict);
        conflict = Results();
        conflict.replay.state = ReplayState::ServerAdvancing;
        conflict.matchmakingState = uint8_t{0};
        rejected(conflict);
        conflict.replay = {4, 6, ReplayState::Offered};
        rejected(conflict);
        conflict.replay = {3, 7, ReplayState::Offered};
        rejected(conflict);
        rejected(Playing("SKY-DUOS"));
        auto frame = Results();
        ++frame.match;
        rejected(frame);
        frame = Results();
        ++frame.session;
        rejected(frame);
        frame = Results();
        frame.verifiedHive = false;
        rejected(frame);
        frame = Results();
        frame.replay.state = ReplayState::Unavailable;
        rejected(frame);
        frame = Results();
        frame.controlsFree = false;
        rejected(frame);
        frame = Results();
        frame.mode = {4, 7, Source::MatchUi, "SKY"};
        rejected(frame);
        frame.mode.text = "HUB-SKY9";
        rejected(frame);
        frame = Results();
        frame.phase = Phase::Left;
        rejected(frame);

        auto controller = ready;
        std::string copied(decision.command);
        decision.command = copied;
        int calls = 0;
        auto fail = [&](std::string_view literal)
        {
            ++calls;
            Check(literal == "/q SKY-DUOS" && literal.data() != copied.data() &&
                !controller.TryDispatch(decision, enabled, Results(), 2006, Accept),
                "the submitter gets the stored constant and cannot resubmit recursively");
            return false;
        };
        Check(!controller.TryDispatch(decision, enabled, Results(), 2006, fail) && calls == 1 &&
            !controller.TryDispatch(decision, enabled, Results(), 2007, Accept) &&
            controller.Update(enabled, next, 2008).arrival == Arrival::None,
            "a rejected local control action cannot confirm arrival");

        controller = {};
        auto probeFrame = Playing("");
        probeFrame.mode = {};
        const auto probe = controller.Update(enabled, probeFrame, 0);
        auto failed = controller;
        Check(!failed.TryDispatch(probe, enabled, probeFrame, 0, [](std::string_view) { return false; }),
            "the local control can reject a probe");
        probeFrame.output = Reply();
        failed.Update(enabled, probeFrame, 1);
        Check(failed.Update(instant, Results(), 2).command.empty(), "a failed probe authorizes no reply");
        Check(!controller.TryDispatch(probe, enabled, Playing("SKY"), 1, Accept),
            "avoid probing a mode already visible before dispatch");
        auto conflicting = controller;
        conflicting.Update(enabled, Playing("SKY-DUOS"), 2);
        Check(conflicting.Update(instant, Results(), 3).command.empty(),
            "a variant seen during the dispatch check still invalidates later conflicting evidence");
        const auto request = controller.Update(instant, Results(), 3);
        Check(request.command == "/q SKY", "a fresh UI observation can still identify the match");
        auto leave = [&](std::string_view)
        {
            controller.Update(instant, frame, 4);
            return true;
        };
        Check(!controller.TryDispatch(request, instant, Results(), 3, leave) &&
            controller.Update(instant, next, 5).arrival == Arrival::None,
            "synchronous departure during submission cannot revive arrival tracking");

        controller = ready;
        Check(controller.TryDispatch(decision, enabled, Results(), 2006, Accept), "queue before a new match");
        auto unidentified = next;
        unidentified.mode = {};
        const auto redundant = controller.Update(enabled, unidentified, 2007);
        Check(redundant.command == "/connection" && !controller.TryDispatch(redundant, enabled, next, 2008, Accept) &&
            controller.Update(enabled, unidentified, 2009).arrival == Arrival::SameMode &&
            controller.Update(enabled, unidentified, 2010).arrival == Arrival::None,
            "a one-frame observation during a redundant probe confirms arrival exactly once");
    }

    void TestModeAfterDispatch()
    {
        for (std::string_view code : {"SKY-DUOS", "SKY-TRIOS", "SKY"})
        {
            Controller controller;
            controller.Update(enabled, Playing("SKY"), 0);
            const auto request = controller.Update({true, 0}, Results(), 1);
            Check(request.command == "/q SKY" && controller.TryDispatch(request, instant, Results(), 1, Accept),
                "confirm source match request");

            auto end = Results();
            end.mode = {4, 7, Source::MatchUi, code};
            const auto observed = controller.Update({true, 0}, end, 2);
            end.mode.text = "SKY";
            const auto repeated = controller.Update({true, 0}, end, 3);
            Check(observed.command.empty() && observed.arrival == Arrival::None &&
                repeated.command.empty() && repeated.arrival == Arrival::None,
                "the source match cannot confirm arrival or issue a second request");

            auto next = Playing("SKY");
            ++next.match;
            ++next.mode.match;
            const auto expected = code == "SKY" ? Arrival::SameMode : Arrival::None;
            Check(controller.Update(enabled, next, 4).arrival == expected &&
                controller.Update(enabled, next, 5).arrival == Arrival::None,
                "a conflicting or invalid source mode cancels an otherwise valid arrival");
        }
    }

    void TestArrival()
    {
        for (bool same : {true, false})
        {
            Controller controller;
            controller.Update(enabled, Playing("SKY-DUOS"), 0);
            Check(controller.TryDispatch(controller.Update(instant, Results(), 1), instant, Results(), 1, Accept),
                "confirm queue dispatch");
            auto transfer = controller;
            auto lobby = Results();
            lobby.phase = Phase::Lobby;
            Check(transfer.Update(enabled, lobby, 2).arrival == Arrival::None, "lobby alone cannot confirm success");
            lobby = {4, 0, true, Phase::Lobby};
            Check(transfer.Update(enabled, lobby, 2).arrival == Arrival::None, "transfer can lose the source match ID");
            auto next = Playing(same ? "SKY-DUOS" : "SKY");
            ++next.match;
            ++next.mode.match;
            Check(controller.Update(enabled, next, 3).arrival == (same ? Arrival::SameMode : Arrival::DifferentMode) &&
                controller.Update(enabled, next, 4).arrival == Arrival::None, "confirm the new variant once");
            Check(transfer.Update(enabled, next, 5).arrival == Arrival::None, "a transition invalidates arrival");
            auto end = Results();
            ++end.match;
            ++end.result.match;
            ++end.replay.match;
            Check(controller.Update({true, 0}, end, 6).command == (same ? "/q SKY-DUOS" : "/q SKY"),
                "each new round needs its own detection");

            controller = {};
            controller.Update(enabled, Playing("SKY-DUOS"), 0);
            Check(controller.TryDispatch(controller.Update(instant, Results(), 1), instant, Results(), 1, Accept),
                "confirm prior queue");
            end.mode = next.mode;
            next.mode = {};
            next.controlsFree = false;
            Check(controller.Update(enabled, next, 2).arrival == Arrival::None &&
                controller.Update(instant, end, 3).arrival == Arrival::None &&
                controller.Update(instant, end, 4).command.empty(), "lost controls retire the destination match");

            controller = {};
            controller.Update(enabled, Playing("SKY-DUOS"), 0);
            Check(controller.TryDispatch(controller.Update(instant, Results(), 1), instant, Results(), 1, Accept),
                "confirm prior request");
            const auto missedPlay = controller.Update({true, 0}, end, 2);
            Check(missedPlay.arrival == (same ? Arrival::SameMode : Arrival::DifferentMode) &&
                missedPlay.command.empty(), "seeing only results can confirm arrival but cannot replay an unseen match");
        }
    }
}

int main(int argc, char** argv)
{
    if (argc == 3 && std::string_view(argv[1]) == "--explain-reply")
    {
        const auto candidate = autoreq::ConnectionCommand(argv[2], {Capture});
        std::fputs(traceText.c_str(), stdout);
        return candidate.empty() ? 1 : 0;
    }
    if (argc != 1) return 2;
    TestTrace();
    TestModes();
    TestDetection();
    TestServerEvidence();
    TestOutcomes();
    TestCancellation();
    TestDiscardedDecisions();
    TestDispatchGate();
    TestModeAfterDispatch();
    TestArrival();
    std::puts("Auto Req offline tests passed.");
    return 0;
}
