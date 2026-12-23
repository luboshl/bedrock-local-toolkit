#include "../GameMod/AutoReq.h"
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
        return {4, 7, true, Phase::Playing, true, false, {4, 7, Source::MatchUi, code}};
    }

    Frame Results(Outcome outcome = Outcome::Win)
    {
        Frame frame{4, 7, true, Phase::Results, true, true};
        frame.result = {4, 7, outcome, ResultSource::PlayerResults};
        return frame;
    }

    void TestModes()
    {
        for (auto code : {"BED", "BED-DUOS", "BED-SQUADS", "BED-MEGA", "BED-DUELS", "BED-DUELS-DUOS",
            "DROP", "PARTY", "BRIDGE", "BRIDGE-DUOS", "BUILD", "BUILD-DUOS", "BUILDX", "BUILD-DUOSX",
            "BUILD-SPEED", "CTF", "DR", "GRAV", "GROUND", "HIDE", "MURDER", "SKY", "SKY-DUOS",
            "SKY-SQUADS", "SKY-MEGA", "SG", "SG-DUOS"})
        {
            Controller controller;
            Check(controller.Update(enabled, Playing(code), 0).command.empty(), "known mode needs no probe");
            Check(controller.Update({true, 0}, Results(), 1).command == std::string("/q ") + code,
                "zero delay preserves the exact game and variant");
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
            frame.queueAvailable = true;
            Check(controller.Update({true, 0}, frame, 0).command.empty(), "still playing never triggers replay");
            frame.result = {};
            Check(controller.Update(enabled, frame, 1000).command.empty(), "wait for the results UI");
            frame.phase = Phase::Results;
            Check(controller.Update(enabled, frame, 1999).command.empty() &&
                controller.Update(enabled, frame, 2000).command == "/q SKY-DUOS",
                "a one-frame terminal result starts the delay even before the phase change");

            controller = {};
            controller.Update(enabled, Playing("SKY-DUOS"), 0);
            frame = Results(Outcome::Unknown);
            Check(controller.Update(enabled, frame, 10).command.empty(), "results need a confirmed outcome");
            frame.result = {3, 7, outcome, ResultSource::PlayerResults};
            controller.Update(enabled, frame, 20);
            frame.result = {4, 6, outcome, ResultSource::TeamResults};
            controller.Update(enabled, frame, 30);
            frame.result = {4, 7, outcome, ResultSource::Untrusted};
            Check(controller.Update(enabled, frame, 40).command.empty(), "a matching chat result cannot arm replay");
            frame.result = {4, 7, outcome, ResultSource::TeamResults};
            Check(controller.Update(enabled, frame, 3000).command.empty() &&
                controller.Update(enabled, frame, 4999).command.empty(), "delay starts on first matching result");
            frame.result = {};
            frame.controlsFree = false;
            Check(controller.Update(enabled, frame, 5000).command.empty(), "never interfere with chat or menus");
            frame.controlsFree = true;
            frame.queueAvailable = false;
            Check(controller.Update(enabled, frame, 5010).command.empty(), "wait for the actual replay control");
            frame.queueAvailable = true;
            Check(controller.Update(enabled, frame, 5020).command == "/q SKY-DUOS", "one replay request");
            Check(controller.Update(enabled, Results(outcome), 8000).command.empty() &&
                controller.Update(enabled, Playing("SKY-DUOS"), 8100).command.empty() &&
                controller.Update(enabled, Results(outcome), 12000).command.empty(),
                "late results and repeated frames cannot rearm the same match");
        }
    }

    void TestDetection()
    {
        Controller controller;
        auto frame = Playing("SKY");
        frame.mode.source = Source::Untrusted;
        frame.controlsFree = false;
        Check(controller.Update(enabled, frame, 0).command.empty(), "do not probe while typing");
        frame.controlsFree = true;
        frame.mode.source = Source::ConnectionReply;
        frame.mode.text = "You are connected to server name SKY";
        const auto probeDecision = controller.Update(enabled, frame, 10);
        Check(probeDecision.command == "/connection" && controller.TryDispatch(probeDecision, enabled, frame, 10, Accept),
            "unsolicited reply is not evidence");
        frame.mode.source = Source::Untrusted;
        Check(controller.Update(enabled, frame, 20).command.empty(), "ordinary chat cannot supply the mode");
        frame.mode.source = Source::ConnectionReply;
        frame.mode.match = 6;
        Check(controller.Update(enabled, frame, 25).command.empty(), "a previous match reply is not evidence");
        frame.mode.match = 7;
        frame.mode.text = "You are connected to server name BRIDGE-DUOS";
        Check(controller.Update(enabled, frame, 30).command.empty() &&
            controller.Update({true, 0}, Results(), 40).command == "/q BRIDGE-DUOS",
            "accept a correlated reply only once the local probe was requested");
        for (auto text : {"SKY", "You are connected to server name SKY-TRIOS",
            "You are connected to server name SKY42", "You are connected to server name SKY /q BED"})
        {
            Controller invalid;
            auto probe = Playing("");
            probe.mode = {};
            const auto request = invalid.Update(enabled, probe, 0);
            Check(request.command == "/connection" && invalid.TryDispatch(request, enabled, probe, 0, Accept),
                "query an unknown game once");
            probe.mode = {4, 7, Source::ConnectionReply, text};
            Check(invalid.Update(enabled, probe, 1).command.empty() &&
                invalid.Update({true, 0}, Results(), 2).command.empty(), "never guess a reply format or suffix");
        }
        Controller ambiguous;
        ambiguous.Update(enabled, Playing("SKY"), 1);
        ambiguous.Update(enabled, Playing("SKY-DUOS"), 2);
        Check(ambiguous.Update({true, 0}, Results(), 3).command.empty(), "conflicting variants invalidate the round");
    }

    void TestCancellation()
    {
        for (int reason = 0; reason < 8; ++reason)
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
            }
            Check(controller.Update(settings, frame, 2001).command.empty() &&
                controller.Update(enabled, Results(), 4000).command.empty(), "cancel instead of sending a stale request");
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
        frame.mode = {4, 7, Source::ConnectionReply, "You are connected to server name SKY"};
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
        const auto fresh = controller.Update({true, 0}, end, 4);
        Check(!controller.TryDispatch(dropped, instant, end, 4, Accept) &&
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
        frame.queueAvailable = false;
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
        probeFrame.mode = {4, 7, Source::ConnectionReply, "You are connected to server name SKY"};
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
        Check(controller.TryDispatch(request, instant, Results(), 3, leave) &&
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
            auto lobby = Results();
            lobby.phase = Phase::Lobby;
            Check(controller.Update(enabled, lobby, 2).arrival == Arrival::None, "lobby alone cannot confirm success");
            lobby = {4, 0, true, Phase::Lobby};
            Check(controller.Update(enabled, lobby, 2).arrival == Arrival::None, "transfer can lose the source match ID");
            auto next = Playing(same ? "SKY-DUOS" : "SKY");
            ++next.match;
            ++next.mode.match;
            Check(controller.Update(enabled, next, 3).arrival == (same ? Arrival::SameMode : Arrival::DifferentMode) &&
                controller.Update(enabled, next, 4).arrival == Arrival::None, "confirm the new variant once");
            Check(controller.Update(enabled, Results(), 5).command.empty(), "ignore prior match results");
            auto end = Results();
            ++end.match;
            ++end.result.match;
            Check(controller.Update({true, 0}, end, 6).command == (same ? "/q SKY-DUOS" : "/q SKY"),
                "each new round needs its own detection");

            controller = {};
            controller.Update(enabled, Playing("SKY-DUOS"), 0);
            Check(controller.TryDispatch(controller.Update(instant, Results(), 1), instant, Results(), 1, Accept),
                "confirm prior queue");
            end.mode = next.mode;
            next.mode = {};
            next.controlsFree = false;
            Check(controller.Update(enabled, next, 2).arrival == Arrival::None, "wait for verified mode evidence");
            auto departed = controller;
            const auto departure = departed.Update(enabled, lobby, 3);
            const auto delayed = departed.Update({true, 0}, end, 4);
            Check(departure.arrival == Arrival::None && departure.command.empty() &&
                delayed.arrival == Arrival::None && delayed.command.empty(),
                "returning to the lobby cancels arrival even if the destination mode appears in delayed results");

            const auto late = controller.Update({true, 0}, end, 3);
            Check(late.arrival == (same ? Arrival::SameMode : Arrival::DifferentMode) &&
                late.command == (same ? "/q SKY-DUOS" : "/q SKY") &&
                controller.Update({true, 0}, end, 4).arrival == Arrival::None,
                "a mode first seen in Results confirms arrival once, even alongside a fresh request");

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

int main()
{
    TestModes();
    TestDetection();
    TestOutcomes();
    TestCancellation();
    TestDiscardedDecisions();
    TestDispatchGate();
    TestModeAfterDispatch();
    TestArrival();
    std::puts("Auto Req offline tests passed.");
}
