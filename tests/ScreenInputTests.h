#pragma once

namespace
{
    struct ScreenFixture
    {
        std::array<unsigned char, autoreq::profile::kPresentOffset + 1> client{};
        std::array<unsigned char, screens::kGameStackOffset + sizeof(uintptr_t)> game{};
        std::array<unsigned char, screens::kStackCountOffset + sizeof(uint32_t)> local{}, global{};
        std::array<screens::SceneEntry, 4> entries{};
        std::array<unsigned char, 0x48> scene{};
        std::array<unsigned char, screens::kViewTransitionOffset + 1> view{};
        std::array<unsigned char, 0x10> tree{};
        std::array<unsigned char, 0x40> root{};
        std::array<char, 64> heapName{};
        unsigned char alive = 1;

        template<typename T, size_t N> static void Store(std::array<unsigned char, N>& data, size_t offset, T value)
        {
            Check(offset + sizeof(value) <= N, "screen fixture bounds");
            std::memcpy(data.data() + offset, &value, sizeof(value));
        }

        void SetName(const char* value, bool heap = false)
        {
            screens::Name name{};
            name.size = std::strlen(value);
            Check(name.size < heapName.size(), "screen name fixture bounds");
            if (heap || name.size > 15)
            {
                std::memcpy(heapName.data(), value, name.size + 1);
                const uintptr_t address = reinterpret_cast<uintptr_t>(heapName.data());
                std::memcpy(name.storage, &address, sizeof(address));
                name.capacity = 63;
            }
            else
            {
                std::memcpy(name.storage, value, name.size + 1);
                name.capacity = 15;
            }
            Store(root, screens::kRootNameOffset, name);
        }

        void SetStack(std::array<unsigned char, screens::kStackCountOffset + sizeof(uint32_t)>& stack, bool populated)
        {
            SetStack(stack, entries.data(), populated ? 1u : 0u, entries.size());
        }

        void SetStack(std::array<unsigned char, screens::kStackCountOffset + sizeof(uint32_t)>& stack, screens::SceneEntry* data,
            uint32_t count, size_t capacity)
        {
            screens::StackHeader header{};
            header.vtable = screens::moduleBase + screens::kStackVtableRva;
            header.alive = reinterpret_cast<uintptr_t>(&alive);
            header.control = reinterpret_cast<uintptr_t>(&alive); // Never dereferenced by the reader.
            header.begin = reinterpret_cast<uintptr_t>(data);
            header.end = header.begin + count * sizeof(screens::SceneEntry);
            header.capacity = header.begin + capacity * sizeof(screens::SceneEntry);
            Store(stack, 0, header);
            Store(stack, screens::kStackCountOffset, count);
        }

        ScreenFixture()
        {
            screens::moduleBase = 0x10000000;
            screens::profileValid = true; // Synthetic objects; Initialize is tested separately.
            Store(client, 0, screens::moduleBase + screens::kClientVtableRva);
            Store(game, 0, screens::moduleBase + screens::kGameVtableRva);
            Store(scene, 0, screens::moduleBase + screens::kSceneVtableRva);
            Store(client, screens::kClientStackOffset, reinterpret_cast<uintptr_t>(local.data()));
            Store(client, screens::kClientGameOffset, reinterpret_cast<uintptr_t>(game.data()));
            Store(game, screens::kGameStackOffset, reinterpret_cast<uintptr_t>(global.data()));
            Store(scene, screens::kSceneViewOffset, reinterpret_cast<uintptr_t>(view.data()));
            Store(view, screens::kViewTreeOffset, reinterpret_cast<uintptr_t>(tree.data()));
            Store(tree, screens::kTreeRootOffset, reinterpret_cast<uintptr_t>(root.data()));
            entries[0].scene = reinterpret_cast<uintptr_t>(scene.data());
            SetStack(local, true);
            SetStack(global, false);
            SetName("hud_screen");
            screens::client.store(reinterpret_cast<uintptr_t>(client.data()));
        }

        ~ScreenFixture()
        {
            alive = 0;
            Store(client, 0, uintptr_t{0});
            screens::client.store(0);
            screens::profileValid = false;
        }
    };

    void TestAutoReqOverview()
    {
        using namespace autoreq::overview;
        // Fabricated counters in the distinct English final spectator layouts.
        const std::string raw = u8"{\"buttons\":[{\"text\":\"\u00a7i\u00a7lEarn 25%% more XP with Hive+!\\n"
            u8"\u00a7r\u00a78View offer\"},{\"text\":\"\u00a72\u00a7lNew Game\"},{\"text\":\"\u00a78\u00a7lClose Overview\"},"
            u8"{\"text\":\"\u00a7c\u00a7lExit to Hub\"}],\"content\":\"\u00a7f\u00a7lYour game overview:\u00a7r\\n\\n"
            u8"\u00a7b   \u00a7l\u00bb \u00a7r\u00a7b10 Experience\\n   \u00a7l\u00bb \u00a7r\u00a7b1 Kills\\n"
            u8"   \u00a7l\u00bb \u00a7r\u00a7b0 Final Kills\\n   \u00a7l\u00bb \u00a7r\u00a7b1 Deaths\\n"
            u8"   \u00a7l\u00bb \u00a7r\u00a7b0 Mystery Chests\\n   \u00a7l\u00bb \u00a7r\u00a7b17 Ores Mined\\n\\n"
            u8"\u00a7fYou are now spectating the game.\",\"title\":\"\u00a75\u00a7lGame Overview\",\"type\":\"form\"}";
        Result offer{71}, rejected;
        Check(Parse(raw, offer) && offer.game == Game::SkyWars && offer.counters[5] == 17, "exact SkyWars overview");
        const auto stats = [&](std::initializer_list<const char*> lines)
        {
            std::string form = raw.substr(0, raw.find("10 Experience"));
            for (const auto line : lines)
            {
                form += line;
                form += u8"\\n   \u00a7l\u00bb \u00a7r\u00a7b";
            }
            return form;
        };
        const auto end = raw.substr(raw.find("17 Ores Mined") + std::strlen("17 Ores Mined"));
        const auto sg = stats({"5 Experience", "1 Kills", "1 Deaths"}) + "3 Crates Opened" + end;
        const auto bed = stats({"5 Experience", "1 Kills", "1 Assists", "3 Deaths", "0 Final Kills"}) +
            "2 Beds Destroyed" + end;
        Result survival{71}, beds{71};
        Check(Parse(sg, survival) && survival.game == Game::SurvivalGames && survival.counters[4] == 3,
            "Survival Games final death");
        Check(Parse(bed, beds) && beds.game == Game::BedWars && beds.counters[4] == 3 && beds.counters[6] == 2,
            "BedWars final death after respawns");
        auto changedGame = beds;
        changedGame.game = Game::SkyWars;
        Check(!(changedGame == beds), "identical ID and counters cannot migrate across games");
        for (auto bad : {stats({"0 Experience", "1 Kills", "2 Deaths"}) + "1 Crates Opened" + end,
            stats({"0 Experience", "1 Kills", "0 Deaths"}) + "0 Crates Opened" + end,
            stats({"5 Experience", "1 Kills", "1 Assists", "0 Deaths", "0 Final Kills"}) + "1 Beds Destroyed" + end,
            stats({"5 Experience", "1 Kills", "1 Assists", "2 Deaths", "0 Final Kills"}) + "1 Ores Mined" + end,
            stats({"5 Experience", "1 Kills", "1 Deaths", "1 Deaths"}) + "1 Crates Opened" + end})
            Check(!Parse(bad, rejected), "reject missing finality and mixed or repeated counters");
        for (auto form : {sg, bed})
        {
            form.replace(form.find("spectating"), 10, "playing");
            Check(!Parse(form, rejected), "counters do not grant eligibility without local spectator status");
        }
        const std::string podium = stats({"1 Experience", "0 Coins Earned", "0 Murders", "0 Deaths"}) +
            u8"0 Murderer Eliminations\\n\\n\u00a7fWe\\u0027ll find a new game shortly...\",\"title\":\""
            u8"\u00a75\u00a7lGame Over!\",\"type\":\"form\"}";
        alignas(8) std::array<unsigned char, 0x58> packet{};
        const auto advancing = [&](const std::string& form)
        {
            ScreenFixture::Store(packet, 0x38, reinterpret_cast<uintptr_t>(form.data()));
            ScreenFixture::Store(packet, 0x48, form.size());
            ScreenFixture::Store(packet, 0x50, form.capacity());
            return ServerAdvancing(reinterpret_cast<uintptr_t>(packet.data()));
        };
        Check(advancing(podium) && !Parse(podium, rejected) && !advancing(sg) && !advancing(bed) &&
            !advancing("") && !advancing(podium + " "), "server countdown is a veto only");
        for (size_t i = 0; i < raw.size(); ++i)
        {
            auto bad = raw;
            bad[i] = '\0';
            Check(!Parse(bad, rejected) && !Parse(std::string_view(raw).substr(0, i), rejected),
                "embedded NUL and every truncation fail closed");
        }
        for (auto edit : {std::pair{"1 Deaths", "0 Deaths"}, {"New Game", "New Game "},
            {"Close Overview", "New Game"}, {"25%%", "025%%"}, {"10 Experience", "1000000 Experience"},
            {"spectating", "playing"}, {"Game Overview", "Game Over"}, {"\"type\"", "\"type\":\"form\",\"type\""}})
        {
            auto bad = raw;
            bad.replace(bad.find(edit.first), std::strlen(edit.first), edit.second);
            Check(!Parse(bad, rejected), "unrecognized or ambiguous offer");
        }
        Check(!Parse(raw + " ", rejected), "no trailing content");

        ScreenFixture hud, crosshair, debug, toast, blocker, fixture;
        crosshair.SetName("hud_crosshair_screen");
        debug.SetName("debug_screen");
        toast.SetName("toast_screen");
        fixture.SetName("third_party_server_screen");
        const auto client = screens::client.load();
        const auto form = fixture.entries[0];
        const uintptr_t opaque = 1, background = screens::moduleBase + screens::kBackgroundVtableRva;
        std::array<screens::SceneEntry, 5> local{};
        std::array<screens::SceneEntry, 4> shared{};
        local[0].scene = reinterpret_cast<uintptr_t>(&opaque);
        local[1] = crosshair.entries[0];
        local[2] = hud.entries[0];
        local[3] = form;
        shared[0].scene = reinterpret_cast<uintptr_t>(&background);
        shared[1] = debug.entries[0];
        shared[2] = toast.entries[0];
        fixture.SetStack(fixture.local, local.data(), 3, local.size());
        fixture.SetStack(fixture.global, shared.data(), 3, shared.size());
        Presentation presentation;
        screens::SceneState observed;
        Check(presentation.Capture(client) &&
            presentation.Observe(client, observed) == Presentation::State::Gameplay,
            "capture the actual gameplay topology before the overview arrives");
        const auto baseline = presentation;
        fixture.SetStack(fixture.local, local.data(), 4, local.size());
        alignas(8) std::array<unsigned char, 0xDC0> block{};
        const auto owner = reinterpret_cast<uintptr_t>(block.data()), controller = owner + 16;
        uintptr_t sender = screens::moduleBase + 0x103EE650, model = screens::moduleBase + 0x1055CD70;
        ScreenFixture::Store(fixture.view, 0x40, controller);
        ScreenFixture::Store(fixture.view, 0x48, owner);
        ScreenFixture::Store(block, 0, screens::moduleBase + 0x10339A40);
        ScreenFixture::Store(block, 8, LONG{1});
        ScreenFixture::Store(block, 16, screens::moduleBase + 0x1055AF50);
        ScreenFixture::Store(block, 16 + 0xBF0, reinterpret_cast<uintptr_t>(&sender));
        ScreenFixture::Store(block, 16 + 0xDA0, reinterpret_cast<uintptr_t>(&model));
        ScreenFixture::Store(block, 16 + 0xD60, reinterpret_cast<uintptr_t>(raw.data()));
        ScreenFixture::Store(block, 16 + 0xD70, raw.size());
        ScreenFixture::Store(block, 16 + 0xD78, raw.capacity());
        ScreenFixture::Store(block, 16 + 0xD80, offer.id);
        block[16 + 0xD84] = block[16 + 0xD90] = 1;
        Screen screen;
        const auto valid = [&] { return screen.Read(client, offer, presentation); };
        Check(valid(), "live view owns a matching unhandled result");
        {
            Pin pin;
            Check(pin.Acquire(screen.owner) && block[8] == 2, "pin during native callback");
        }
        Check(block[8] == 1, "release the temporary owner");
        for (auto byte : {&block[0], &block[16], &block[16 + 0xD80], &block[16 + 0xD84],
            &block[16 + 0xD90], &block[16 + 0xD91], &block[16 + 0xC90], &block[16 + 0xD70],
            &fixture.view[0x48], &fixture.view[screens::kViewTransitionOffset]})
        {
            *byte ^= 1;
            Check(!valid(), "changed owner, identifier, response flag, close or transition");
            *byte ^= 1;
        }
        presentation = baseline;
        fixture.SetStack(fixture.local, local.data(), 3, local.size());
        hud.view[screens::kViewTransitionOffset] = 1;
        Check(presentation.Observe(client, observed, true) == Presentation::State::Covering &&
            !screen.Read(client, offer, presentation, true), "only wait while the identical HUD starts transitioning");
        fixture.SetStack(fixture.local, local.data(), 4, local.size());
        ScreenFixture::Store(fixture.local, screens::kStackCountOffset, uint32_t{3});
        block[16 + 0xD90] = 0;
        ScreenFixture::Store(fixture.view, screens::kViewTreeOffset, uintptr_t{0});
        Check(presentation.Observe(client, observed, true) == Presentation::State::Blocked &&
            !screen.Read(client, offer, presentation, true),
            "an incomplete tree cannot establish a pending form");
        ScreenFixture::Store(fixture.local, screens::kStackCountOffset, uint32_t{4});
        Check(presentation.Observe(client, observed, true) == Presentation::State::Blocked,
            "a published entry without a tree is never accepted");
        ScreenFixture::Store(fixture.local, screens::kStackCountOffset, uint32_t{3});
        ScreenFixture::Store(fixture.view, screens::kViewTreeOffset, reinterpret_cast<uintptr_t>(fixture.tree.data()));
        fixture.view[screens::kViewTransitionOffset] = 1;
        Check(presentation.Observe(client, observed, true) == Presentation::State::Blocked && !valid(),
            "the appended form itself must not be transitioning");
        fixture.view[screens::kViewTransitionOffset] = 0;
        Check(!valid() && screen.Read(client, offer, presentation, true) && screen.opening,
            "a pending push can be observed but cannot dispatch");
        block[16 + 0xD90] = 1;
        Check(!valid(), "initialization alone cannot settle the stack");
        ScreenFixture::Store(fixture.local, screens::kStackCountOffset, uint32_t{4});
        Check(!valid() && screen.Read(client, offer, presentation, true) && screen.opening,
            "the published overview waits until the same covered HUD settles");
        auto otherTree = hud.tree;
        ScreenFixture::Store(hud.view, screens::kViewTreeOffset, reinterpret_cast<uintptr_t>(otherTree.data()));
        Check(!screen.Read(client, offer, presentation, true), "a different HUD tree cannot inherit the transition");
        ScreenFixture::Store(hud.view, screens::kViewTreeOffset, reinterpret_cast<uintptr_t>(hud.tree.data()));
        hud.view[screens::kViewTransitionOffset] = 0;
        Check(valid() && !screen.opening, "the stack must publish the new count");
        for (const char* name : {"chat_screen", "inventory_screen", "pause_screen", "third_party_server_screen"})
        {
            blocker.SetName(name);
            local[3] = blocker.entries[0];
            local[4] = form;
            for (const auto count : {4u, 5u})
            {
                auto pending = baseline;
                fixture.SetStack(fixture.local, local.data(), 5, local.size());
                ScreenFixture::Store(fixture.local, screens::kStackCountOffset, count);
                Check(pending.Observe(client, observed, true) == Presentation::State::Blocked &&
                    !screen.Read(client, offer, pending, true) && !screen.Read(client, offer, pending),
                    "a server form over another local screen cannot arm or dispatch");
            }
            fixture.SetStack(fixture.local, local.data(), 4, local.size());
            local[3] = form;
            hud.SetName(name);
            Check(!valid(), "replacing gameplay in place invalidates a published offer");
            ScreenFixture::Store(fixture.local, screens::kStackCountOffset, uint32_t{3});
            Check(!screen.Read(client, offer, presentation, true), "blocked gameplay during a pending push");
            hud.SetName("hud_screen");
            local[3] = blocker.entries[0];
            auto early = baseline;
            if (std::string_view(name) != "third_party_server_screen")
                Check(early.Observe(client, observed, true) == Presentation::State::Blocked,
                    "a different screen during presentation cannot be ignored");
            local[3] = form;
        }
        fixture.SetStack(fixture.local, local.data(), 4, local.size());
        shared[3] = blocker.entries[0];
        fixture.SetStack(fixture.global, shared.data(), 4, shared.size());
        Check(!valid(), "shared blockers still veto a local overview");
        fixture.SetStack(fixture.global, shared.data(), 3, shared.size());
        Check(valid(), "restored gameplay fixture");
        fixture.SetStack(fixture.local, local.data(), 3, local.size());
        Check(presentation.Observe(client, observed) == Presentation::State::Blocked,
            "a dismissed form cannot resume its presentation grace");
        fixture.SetStack(fixture.local, local.data(), 4, local.size());
        fixture.SetName("chat_screen");
        Check(!valid(), "another screen cannot answer the offer");

        Session session{1, 2, 3, 4, 5, autoreq::Host::Europe};
        for (const auto& result : {survival, beds})
        {
            Round replay;
            replay.Start(session, 1, 2, 100);
            replay.phase = Phase::Pair;
            for (unsigned t = 100; t <= 5200; t += 100)
            {
                Check(replay.Continue(session, 1, t), "role or respawn pair remains tentative");
                replay.ExpireHint(t);
            }
            Check(replay.phase == Phase::Idle && !replay.generation, "unconfirmed pair expires within the round");
            replay.Start(session, 1, 2, 6000);
            replay.phase = Phase::Pair;
            replay.Start(session, 1, 2, 6000);
            Check(replay.phase == Phase::Subtitle, "second subtitle requires its own title");
            replay.phase = Phase::Pair;
            for (unsigned t = 6100; t <= 9000; t += 100)
                Check(replay.Continue(session, 1, t), "new pair remains current");
            Check(replay.Offer(result, 9000), "accept a single complete result after repeated announcements");
            auto duplicate = replay;
            Check(!duplicate.Offer(result, 9001) && !duplicate.Pending(), "reject a repeated form");
            replay.Start(session, 1, 2, 9001);
            replay.ExpireHint(15000);
            Check(replay.phase == Phase::Retired, "new subtitle cannot rearm or delay an existing offer");
        }
        Round round;
        round.Start(session, 1, 2, 100);
        Check(!round.Offer(offer, 3100), "subtitle alone cannot authorize an offer");
        round.Transition();
        round.Start(session, 1, 2, 100);
        round.phase = Phase::Pair;
        Check(!round.Offer(offer, 5101), "late form");
        round.Transition();
        round.Start(session, 1, 2, 100);
        round.phase = Phase::Pair;
        for (unsigned t = 200; t <= 3100; t += 100) Check(round.Continue(session, 1, t), "continuous observation");
        Check(round.Offer(offer, 3100) && !round.Due(controller, 3100), "delay starts on the confirmed offer");
        for (unsigned t = 3200; t < 5100; t += 100)
            Check(round.Continue(session, 1, t) && !round.Due(controller, t), "no premature answer");
        auto changed = session;
        changed.attempt++;
        auto copy = round;
        Check(!copy.Continue(changed, 1, 5100), "a new connection invalidates the response");
        copy = round;
        changed = session;
        changed.queueGuard++;
        Check(!copy.Continue(changed, 1, 5100), "replacing an idle queue owner also cancels");
        copy = round;
        Check(!copy.Continue(session, 2, 5100), "disable and re-enable cannot revive a pending response");
        const auto host = reinterpret_cast<HWND>(1);
        const auto previousHost = hiveevents::watched.exchange(host);
        copy = round;
        copy.revision = hiveevents::epoch.load();
        hiveevents::ObserveFocus({0, WA_INACTIVE, WM_ACTIVATE, reinterpret_cast<HWND>(2)});
        Check(copy.revision == hiveevents::epoch.load(), "ignore activation of an unrelated window");
        hiveevents::ObserveFocus({0, WA_INACTIVE, WM_ACTIVATE, host});
        hiveevents::ObserveFocus({0, WA_ACTIVE, WM_ACTIVATE, host});
        Check(!copy.Continue(session, hiveevents::epoch.load(), 5100) && !copy.Pending(),
            "deactivation and return between adjacent updates invalidate a due offer");
        hiveevents::watched.store(previousHost);
        copy = round;
        Check(!copy.Continue(session, 1, 5351), "late update misses the dispatch window");
        copy = round;
        Check(!copy.Due(controller + 8, 5100), "the form cannot migrate to a new controller");
        Check(round.Continue(session, 1, 5100) && round.Due(controller, 5100), "exact delay");
        round.Retire();
        round.Start(session, 1, 0, 5200);
        Check(!round.Pending() && !round.Offer(offer, 8200), "no retry until a new round");
        round.Transition();
        round.Start(session, 1, 0, 9000);
        Check(round.Pending() && round.generation == 3, "new dimension separates rounds");
    }


    void TestAutoReqSavedOptIn()
    {
        TemporaryToolkitConfig temp;
        temp.Set(L"AutoReq", L"Enabled", L"true");
        temp.Set(L"AutoReq", L"RequeueDelaySeconds", L"2");
        hiveevents::SavedOptIn check;
        check.baseline = hiveevents::FileGeneration::Sample(temp.Path());
        auto validate = [&](uint64_t ticket, unsigned seconds)
        {
            const auto deadline = GetTickCount64() + autoreq::kDispatchWindowMs;
            Check(!check.Take(ticket, seconds, deadline), "the first due frame never relies on cached settings");
            check.Service(temp.Path());
            auto permission = check.Take(ticket, seconds, deadline);
            Check(permission.has_value(), "the worker completed its read");
            return bool(*permission);
        };
        Check(validate(1, 2), "confirm a saved opt-in with a matching delay");
        temp.Set(L"AutoReq", L"Enabled", L"false");
        Check(hiveevents::Active(73) && !validate(2, 2), "disable between poll and dispatch vetoes selection");
        temp.Set(L"AutoReq", L"Enabled", L"true");
        check.baseline = hiveevents::FileGeneration::Sample(temp.Path());
        Check(!validate(3, 1), "changed delay cannot authorize an old offer");
        Check(!check.Take(4, 2, GetTickCount64() + 250), "request a fresh file for the next offer");
        check.Service(temp.Path());
        check.Cancel();
        temp.Set(L"AutoReq", L"RequeueDelaySeconds", L"0");
        check.baseline = hiveevents::FileGeneration::Sample(temp.Path());
        Check(!check.Take(5, 0, GetTickCount64() + 250), "cancellation releases the INI and discards permission");
        check.Service(temp.Path());
        check.deadline.store(GetTickCount64() - 1);
        check.Service(temp.Path());
        Check(!check.file, "the reader releases unclaimed expired permissions without another game update");
        auto stale = check.Take(5, 0, GetTickCount64() + 250);
        Check(stale && !*stale, "an expired worker result cannot authorize selection");
        temp.Set(L"AutoReq", L"Enabled", L"true");
        check.baseline = hiveevents::FileGeneration::Sample(temp.Path());
        const auto writer = CreateFileW(temp.path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(writer != INVALID_HANDLE_VALUE && !validate(6, 0), "refuse an INI open for editing");
        CloseHandle(writer);

        TemporaryToolkitConfig rapid;
        const auto write = [&](bool enabled)
        {
            std::ofstream file(rapid.Path(), std::ios::binary | std::ios::trunc);
            file << "[AutoReq]\r\nEnabled=" << (enabled ? "true " : "false") << "\r\nRequeueDelaySeconds=2\r\n";
            file.close();
            Check(bool(file), "write same-size INI");
        };
        write(true);
        const auto stamp = std::filesystem::last_write_time(rapid.Path());
        const auto refresh = [&] { hiveevents::Refresh(73, {true, 2, false}, GetTickCount64(), true, rapid.Path()); };
        refresh();
        const auto version = hiveevents::epoch.load();
        const auto authorize = [&](uint64_t ticket)
        {
            auto& permission = hiveevents::saved;
            const auto deadline = GetTickCount64() + autoreq::kDispatchWindowMs;
            Check(!permission.Take(ticket, 2, deadline), "wait for the worker generation check");
            permission.Service(rapid.Path());
            auto answer = permission.Take(ticket, 2, deadline);
            Check(answer.has_value(), "completed dispatch check");
            return bool(*answer);
        };
        Check(authorize(11), "original generation accepted");
        write(false);
        write(true);
        Check(!authorize(12) && hiveevents::epoch.load() == version,
            "two immediate saves before any poll revoke the original dispatch permission");
        std::filesystem::last_write_time(rapid.Path(), stamp);
        Check(!authorize(13), "restoring size, contents and timestamp cannot revive a previous offer");
        const auto until = GetTickCount64() + autoreq::kDispatchWindowMs;
        auto& pending = hiveevents::saved;
        Check(!pending.Take(16, 2, until), "request pending before a general refresh");
        pending.BeforePoll();
        refresh();
        pending.Service(rapid.Path());
        Check(!pending.request.load() && !pending.file, "general refresh cannot bless an old request with a new generation");
        Check(hiveevents::epoch.load() != version && authorize(14), "a new offer requires a new epoch");
        Check(!pending.Take(17, 2, until), "request a handle before an unrelated settings poll");
        pending.Service(rapid.Path());
        Check(bool(pending.file), "a ready result pins the saved generation");
        pending.BeforePoll();
        Check(!pending.file && pending.request.load() == 17 && pending.deadline.load() == until,
            "release the handle through unrelated polling without extending permission");
        refresh();
        pending.Service(rapid.Path());
        Check(bool(pending.file), "unchanged settings can complete a fresh read before the original deadline");
        pending.Cancel();
        hiveevents::saved.baseline.reset();
        Check(!authorize(15), "unavailable file generation fails closed");
    }

    void TestAutoReqDetachInput()
    {
        ScreenFixture fixture;
        fixture.SetName("third_party_server_screen");
        const auto previous = g_zoomConfig;
        const auto oldReady = hiveevents::ready.exchange(true);
        const auto oldDetach = std::exchange(g_pendingDetach, false);
        TemporaryToolkitConfig config;
        config.Set(L"Shortcuts", L"SafeDetach", L"F11");
        Check(LoadZoomConfigFromPath(config.Path()) && g_liveDetachKey.load() == VK_F11,
            "publish the configured detach key at startup");
        auto press = [](int vk, bool system)
        {
            KBDLLHOOKSTRUCT input{};
            input.vkCode = vk;
            const auto down = ZoomKeyboardHookProc(HC_ACTION, system ? WM_SYSKEYDOWN : WM_KEYDOWN,
                reinterpret_cast<LPARAM>(&input));
            const auto up = ZoomKeyboardHookProc(HC_ACTION, system ? WM_SYSKEYUP : WM_KEYUP,
                reinterpret_cast<LPARAM>(&input));
            Check(!down && !up && input.vkCode == DWORD(vk) && !g_pendingDetach && !ShortcutNeedsRelease(vk),
                "a complete form press passes through and cannot queue a later gameplay detach");
        };
        for (const int key : {VK_F11, VK_F10})
        {
            auto next = g_zoomConfig;
            next.exitKey = key;
            ApplyLiveZoomConfig(next);
            Check(g_liveDetachKey.load() == key, "held-key checks follow a live detach rebind");
            autoreq::overview::Round offer;
            offer.phase = autoreq::overview::Phase::Waiting;
            offer.revision = hiveevents::epoch.load();
            offer.last = offer.received = 100;
            offer.delay = 2;
            press(key == VK_F10 ? VK_F11 : VK_F10, key != VK_F10);
            Check(offer.Continue({}, hiveevents::epoch.load(), 115), "the previous binding is not a cancel key");
            press(key, key == VK_F10);
            Check(!offer.Continue({}, hiveevents::epoch.load(), 130) && !offer.Pending() &&
                g_workerState == WorkerActive, "a complete press between updates cancels without unloading");
        }
        ApplyLiveZoomConfig(previous);
        g_pendingDetach = oldDetach;
        hiveevents::ready.store(oldReady);
    }

    void TestAutoReqBlockedReader()
    {
        TemporaryToolkitConfig config;
        config.Set(L"AutoReq", L"Enabled", L"true");
        auto& saved = hiveevents::saved;
        saved.baseline = hiveevents::FileGeneration::Sample(config.Path());
        static HANDLE entered, release;
        static DWORD owner;
        entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        Check(entered && release, "create a controlled settings read");
        auto tick = [](const std::wstring& path)
        {
            hiveevents::saved.Service(path, [](HANDLE file)
            {
                owner = GetCurrentThreadId();
                SetEvent(entered);
                WaitForSingleObject(release, 3000);
                return hiveevents::SavedOptIn::ReadSaved(file);
            });
        };
        for (const bool cancel : {true, false})
        {
            ResetEvent(entered);
            ResetEvent(release);
            fpscounter::Counter reader;
            const uint64_t ticket = cancel ? 21 : 22;
            const auto until = GetTickCount64() + autoreq::kDispatchWindowMs;
            Check(!saved.Take(ticket, 2, until) && reader.Start(nullptr, config.Path(), nullptr, nullptr, tick),
                "start a settings reader with a pending offer");
            const bool reading = WaitForSingleObject(entered, 2000) == WAIT_OBJECT_0 && owner != GetCurrentThreadId();
            const bool nonblocking = !saved.Take(ticket, 2, until);
            if (cancel)
            {
                const auto oldReady = hiveevents::ready.exchange(true);
                const auto version = hiveevents::epoch.load();
                KBDLLHOOKSTRUCT key{};
                key.vkCode = g_zoomConfig.exitKey;
                ZoomKeyboardHookProc(HC_ACTION, WM_KEYDOWN, reinterpret_cast<LPARAM>(&key));
                ZoomKeyboardHookProc(HC_ACTION, WM_KEYUP, reinterpret_cast<LPARAM>(&key));
                hiveevents::ready.store(oldReady);
                Check(!saved.request.load() && version != hiveevents::epoch.load(),
                    "the keyboard hook cancels while the reader is still blocked");
            }
            reader.BeginShutdown();
            bool independent = false;
            hiveevents::Drain([] { return true; }, [&](auto) { independent = !reader.FinishShutdown(); }, [] {});
            // The deadline is inclusive. A relative sleep can wake on that same clock tick.
            if (!cancel)
            {
                for (auto now = GetTickCount64(); now <= until; now = GetTickCount64())
                    Sleep(static_cast<DWORD>(until - now + 1));
            }
            SetEvent(release);
            while (!reader.FinishShutdown()) Sleep(1);
            Check(reading, "the settings read started on a separate thread");
            Check(nonblocking, "a blocked settings read leaves the offer pending");
            Check(independent, "independent shutdown proceeds but unload waits for the reader");
            Check(!saved.file, cancel ? "a canceled read releases the file" : "a late read releases the file");
            if (!cancel)
            {
                auto result = saved.Take(ticket, 2, GetTickCount64() + 250);
                Check(result && !*result, "a late completion cannot restart the dispatch deadline");
            }
        }
        CloseHandle(entered);
        CloseHandle(release);
        saved.Cancel();
        saved.baseline.reset();
    }

    void TestAutoReqRollback()
    {
        using namespace hiveevents;
        constexpr auto count = std::size(routes);
        const auto first = std::min_element(std::begin(routes), std::end(routes),
            [](const Route& a, const Route& b) { return a.entry < b.entry; })->entry;
        constexpr size_t size = 0x3000;
        auto* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, size,
            MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        Check(memory && MH_Initialize() == MH_OK, "allocate synthetic receive sites");
        std::memset(memory, 0x90, size);
        DWORD previous = 0;
        Check(VirtualProtect(memory, size, PAGE_EXECUTE_READ, &previous), "protect synthetic sites");
        const auto base = reinterpret_cast<uintptr_t>(memory) - first;
        auto original = [&](size_t i)
        {
            const auto offset = routes[i].entry - first;
            return offset + 26 <= size && std::all_of(memory + offset, memory + offset + 26,
                [](unsigned char byte) { return byte == 0x90; });
        };
        auto restore = [&] { return Restore(nullptr, 0, original); };
        const auto host = reinterpret_cast<HWND>(1);
        const auto requestInstall = [host]
        {
            refreshed.store(GetTickCount64());
            requested.store(host);
        };
        requestInstall();
        size_t checks = 0;
        Maintain([&](HWND)
        {
            return InstallRoutes(base, [&](size_t i)
            {
                if (++checks == 2 * count)
                {
                    Check(hooks[0].enabled && hooks[count - 2].enabled, "failure follows several enables");
                    return false;
                }
                return original(i);
            });
        }, restore);
        Check(checks == 2 * count && !ready.load() && !attempted && !requested.load(),
            "late route failure rolls back immediately and requires a fresh request");
        for (size_t i = 0; i < count; ++i)
            Check(original(i) && !hooks[i].target, "all synthetic sites restored after failure");
        requestInstall();
        auto interrupted = [&](HWND)
        {
            Check(InstallRoutes(base, original), "prepare a rollback with an active callback");
            callbacks.fetch_add(1);
            return false;
        };
        Maintain(interrupted, restore);
        Check(attempted && !ready.load(), "retain a blocked rollback for the next pass");
        for (size_t i = 0; i < count; ++i)
            Check(original(i) && !hooks[i].enabled && hooks[i].target && hooks[i].original,
                "restore entry bytes while a callback still owns its trampoline and original");
        callbacks.fetch_sub(1);
        Maintain(interrupted, restore);
        Check(!attempted && !requested.load() && original(0), "retry rollback in-session before any reinstall");
        requestInstall();
        Maintain([&](HWND) { return InstallRoutes(base, original); }, restore);
        Check(ready.load(), "fresh eligibility can install again without detaching");
        // Model a foreign change by invalidating our recorded first patch.
        hooks[0].patch[1] ^= 1;
        bool independent = false, retried = false;
        Drain(restore, [&](auto wait)
        {
            independent = true;
            Check(attempted && hooks[0].enabled && !ready.load(), "unsafe route stays owned and inactive");
            for (size_t i = 1; i < count; ++i)
                Check(original(i) && !hooks[i].target, "a blocked first route does not strand later routes");
            hooks[0].patch[1] ^= 1;
            callbacks.fetch_add(1);
            wait();
            Check(original(0) && !hooks[0].enabled && hooks[0].original,
                "retry disable during independent teardown while the original is held");
            callbacks.fetch_sub(1);
            wait();
            Check(!attempted && !hooks[0].target && !hooks[0].original,
                "finish cleanup during independent teardown as soon as callbacks drain");
        }, [&]
        {
            Check(independent, "independent shutdown precedes blocked retry");
            retried = true;
        });
        Check(retried && !attempted && !hooks[0].target && original(0) && MH_Uninitialize() == MH_OK,
            "cleanup completes only after ownership returns");
        VirtualFree(memory, 0, MEM_RELEASE);
    }

    void TestAutoReqUpdate()
    {
        TestAutoReqOverview();
        using Status = autoreq::RuntimeStatus;
        using namespace autoreq;
        {
            const auto priorWorker = InterlockedExchange(&g_workerState, WorkerActive);
            const auto priorRevision = g_settingsRevision.exchange(73);
            const auto priorLogging = g_autoReqLogging.exchange(true);
            TemporaryToolkitConfig config;
            config.Set(L"AutoReq", L"Enabled", L"true");
            const auto now = GetTickCount64();
            hiveevents::started.store(now);
            hiveevents::refreshed.store(now);
            hiveevents::revision.store(73);
            Check(hiveevents::Active(73) && !hiveevents::Active(72), "only the activated revision can observe");
            hiveevents::refreshed.store(now - 1001);
            Check(!hiveevents::Active(73), "expired settings stop observation");
            hiveevents::refreshed.store(now);
            g_autoReqLogging.store(false);
            hiveevents::Refresh(73, {true, 2, false}, now, true, config.Path());
            Check(hiveevents::Active(73), "a saved opt-in works without diagnostics");
            TestAutoReqSavedOptIn();
            TestAutoReqDetachInput();
            TestAutoReqBlockedReader();
            TestAutoReqRollback();
            const auto version = hiveevents::epoch.load();
            hiveevents::Refresh(73, {}, now, false, config.Path());
            Check(!hiveevents::Active(73) && version != hiveevents::epoch.load(), "disable revokes pending work");
            hiveevents::Refresh(73, {true, 2, false}, now, false, config.Path());
            g_autoReqLogging.store(true);
            InterlockedExchange(&g_workerState, WorkerClosing);
            Check(!hiveevents::Active(73), "no sampling after detach starts");

            static unsigned calls;
            calls = 0;
            auto& hook = hiveevents::hooks[0];
            hook.original = [](uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d)
            {
                ++calls;
                Check(a == 1 && b == 2 && c == 3 && d == 4 && hiveevents::callbacks.load() == 1,
                    "original dispatcher gets unchanged arguments under the callback count");
                Check(!hiveevents::Restore(nullptr, 0), "removal waits through the original return");
            };
            hiveevents::attempted = true;
            hiveevents::Receive<0>(1, 2, 3, 4);
            Check(calls == 1 && !hiveevents::callbacks.load(), "exactly one forward and balanced callback count");
            std::array<unsigned char, 5> foreign{0xE9, 1, 2, 3, 4};
            hook.target = foreign.data();
            hook.verified = hook.enabled = true;
            Check(!hiveevents::Restore(nullptr, 0) && hook.target == foreign.data() && hook.enabled &&
                foreign[0] == 0xE9, "retain hook and never overwrite a foreign patch");
            hook = {};
            hiveevents::attempted = false;
            hiveevents::revision.store(0);
            hiveevents::refreshed.store(0);
            hiveevents::started.store(0);
            g_autoReqLogging.store(priorLogging);
            g_settingsRevision.store(priorRevision);
            InterlockedExchange(&g_workerState, priorWorker);
        }
        ScreenFixture fixture;
        const auto client = reinterpret_cast<uintptr_t>(fixture.client.data());
        const auto game = reinterpret_cast<uintptr_t>(fixture.game.data());
        bool local = false;
        auto owner = [&](uintptr_t address) { return AutoReqClientEligible(address, game, local); };
        ScreenFixture::Store(fixture.client, 0x98, screens::moduleBase + autoreq::profile::kLocalTableRva);
        auto& present = fixture.client[autoreq::profile::kPresentOffset];
        auto& marker = fixture.client[autoreq::profile::kLocalOffset];
        present = 1;
        auto state = [&](uint32_t value)
        {
            ScreenFixture::Store(fixture.client, autoreq::profile::kStateOffset, value);
        };
        for (auto value : {0u, 1u, 2u, 4u, 256u, UINT32_MAX})
        {
            state(value);
            Check(!owner(client), "unknown or transitional connection state cannot authorize observation");
        }
        state(3);
        Check(owner(client) && !local && !AutoReqClientEligible(client, game + 8, local) &&
            !autoreq::profile::Matches(screens::moduleBase), "only paired objects pass, synthetic code fails the profile");
        for (unsigned value = 0; value <= 255; ++value)
        {
            present = static_cast<uint8_t>(value);
            Check(owner(client) == (value == 1) && !local, "only an engaged record can pass");
            present = 1;
            marker = static_cast<uint8_t>(value);
            Check(owner(client) == (value == 0) && local == (value == 1),
                "local and malformed flags veto the check with distinct reasons");
            marker = 0;
        }
        fixture.client[0x98] ^= 1;
        Check(!owner(client), "a mismatched local launcher interface invalidates the record");
        fixture.client[0x98] ^= 1;
        auto& bypass = fixture.client[autoreq::profile::kStateOffset + 4];
        bypass = 1;
        Check(!owner(client), "a bypassed lifecycle notification invalidates the sample");
        bypass = 0;
        fixture.SetName("chat_screen");
        Check(!owner(client), "chat vetoes a connected client");
        fixture.SetName("hud_screen");

        {
            using autoreq::profile::Evidence;
            std::array<unsigned char, 0x110> instance{};
            std::array<unsigned char, 0x61> handlerOwner{};
            std::array<unsigned char, 0x431> handler{};
            std::array<unsigned char, 17> lifetime{};
            auto check = [&] { return autoreq::profile::Inspect(client, game); };
            const auto pointer = [](auto& object) { return reinterpret_cast<uintptr_t>(object.data()); };
            Check(check() == Evidence::MissingHandler, "the lifecycle alone supplies no handler");
            ScreenFixture::Store(fixture.client, 0x1E0, pointer(instance));
            ScreenFixture::Store(instance, 0xE0, pointer(handlerOwner));
            ScreenFixture::Store(handlerOwner, 0x50, pointer(handler));
            ScreenFixture::Store(handler, 0, screens::moduleBase + autoreq::profile::kHandlerTableRva);
            ScreenFixture::Store(handler, 8, pointer(lifetime) + 16);
            ScreenFixture::Store(handler, 16, pointer(lifetime));
            ScreenFixture::Store(handler, 0x60, client);
            lifetime[16] = handler[0x430] = 1;
            Check(check() == Evidence::MissingPeer, "owned handler is insufficient");
            handler[0x3C8] = 3;
            handler[0x330] = 1;
            Check(check() == Evidence::MissingPeer, "empty peer cannot match");
            ScreenFixture::Store(handler, 0x320, uint64_t{0x0123456789ABCDEF});
            Check(check() == Evidence::MissingConnector, "peer has no network registration");
            std::array<unsigned char, 0x208> network{};
            std::array<unsigned char, 0x98> wrapper{};
            std::array<unsigned char, 0x298> connector{};
            std::array<unsigned char, 8> registration{};
            ScreenFixture::Store(handlerOwner, 0, pointer(network));
            ScreenFixture::Store(instance, 0x108, pointer(network));
            ScreenFixture::Store(network, 0, screens::moduleBase + autoreq::profile::kNetworkTableRva);
            ScreenFixture::Store(network, 0x20, screens::moduleBase + autoreq::profile::kNetworkSubTableRva);
            ScreenFixture::Store(network, 0x200, pointer(registration));
            ScreenFixture::Store(registration, 0, pointer(handler));
            ScreenFixture::Store(network, 0x120, pointer(wrapper));
            ScreenFixture::Store(wrapper, 0, screens::moduleBase + autoreq::profile::kWrapperTableRva);
            ScreenFixture::Store(wrapper, 0x68, pointer(lifetime) + 16);
            ScreenFixture::Store(wrapper, 0x70, pointer(lifetime));
            ScreenFixture::Store(wrapper, 0x90, pointer(connector));
            ScreenFixture::Store(connector, 0, screens::moduleBase + autoreq::profile::kConnectorTableRva);
            ScreenFixture::Store(connector, 0x68, pointer(lifetime) + 16);
            ScreenFixture::Store(connector, 0x70, pointer(lifetime));
            connector[0x250] = 2;
            Check(check() == Evidence::HostUnverified, "active remote peer does not identify The Hive");
            connector[0x238] = 1;
            connector[0x23A] = 0x7f; // Unrelated bytes after the 16-bit selector.
            char url[] = "https://eu.nethernet.playhive.com:19132";
            ScreenFixture::Store(connector, 0x278, reinterpret_cast<uintptr_t>(url));
            ScreenFixture::Store(connector, 0x288, sizeof(url) - 1);
            ScreenFixture::Store(connector, 0x290, size_t{47});
            const auto detailed = [&] { return autoreq::profile::Inspect(client, game, true); };
            Check(check() == Evidence::HostUnverified && detailed() == Evidence::MissingSignal,
                "explicit signalling check cannot prove the accepted peer");
            std::array<unsigned char, 0x2E8> transport{};
            std::array<unsigned char, 0x1A0> shared{};
            std::array<unsigned char, 0x90> manager{};
            std::array<unsigned char, 0x20> head{};
            std::array<unsigned char, 0x48> node{};
            std::array<unsigned char, 0x80> session{};
            std::array<unsigned char, 8> list{};
            ScreenFixture::Store(connector, 0xE8, pointer(transport));
            ScreenFixture::Store(transport, 0, screens::moduleBase + autoreq::profile::kTransportTableRva);
            ScreenFixture::Store(transport, 0x2D8, pointer(shared) + 16);
            ScreenFixture::Store(transport, 0x2E0, pointer(shared));
            shared[8] = 1;
            ScreenFixture::Store(shared, 16, screens::moduleBase + autoreq::profile::kSignalTableRva);
            Check(detailed() == Evidence::SignalMismatch, "missing active signalling URL");
            std::memcpy(&shared[0x180], &connector[0x278], 32);
            Check(detailed() == Evidence::PeerMismatch, "a URL cannot prove the typed peer");
            std::memcpy(&shared[0x168], &handler[0x320], 8);
            shared[0x178] = 1;
            Check(detailed() == Evidence::SessionUnverified, "typed peer alone cannot prove transport state");
            ScreenFixture::Store(transport, 0x40, pointer(manager));
            ScreenFixture::Store(manager, 0x80, pointer(head));
            manager[0x88] = 1;
            head[0x19] = 1;
            ScreenFixture::Store(head, 8, pointer(node));
            ScreenFixture::Store(node, 8, pointer(head));
            std::memcpy(&node[0x20], &handler[0x320], 8);
            node[0x30] = 1;
            ScreenFixture::Store(node, 0x38, pointer(list));
            ScreenFixture::Store(node, 0x40, pointer(list) + 8);
            ScreenFixture::Store(list, 0, pointer(session));
            ScreenFixture::Store(session, 0, screens::moduleBase + autoreq::profile::kSessionTableRva);
            ScreenFixture::Store(session, 8, pointer(lifetime) + 16);
            ScreenFixture::Store(session, 16, pointer(lifetime));
            ScreenFixture::Store(session, 0x78, pointer(manager));
            session[0x70] = 2;
            Check(detailed() == Evidence::SessionMatched, "matching registered peer and singleton session");
            using namespace autoreq::profile;
            Readiness result;
            const auto inspectOwner = [&] { return Inspect(client, game, true, &result); };
            Check(inspectOwner() == Evidence::SessionMatched && result.queue == QueueState::Unknown &&
                result.request == RequestState::Unknown, "no queue or command owner inferred from host");

            std::array<unsigned char, 0x1A4> model{};
            std::array<unsigned char, 0x10> service{}, provider{};
            std::array<unsigned char, 0x239> level{};
            std::array<unsigned char, 17> levelLifetime{};
            levelLifetime[16] = 1;
            const auto guard = [&](auto& object, size_t offset, auto& control)
            {
                ScreenFixture::Store(object, offset, pointer(control) + 16);
                ScreenFixture::Store(object, offset + 8, pointer(control));
            };
            ScreenFixture::Store(fixture.game, kQueueOwnerOffset, pointer(model));
            ScreenFixture::Store(model, 0, screens::moduleBase + kQueueOwnerTableRva);
            ScreenFixture::Store(model, kQueueOffset, screens::moduleBase + kQueueTableRva);
            guard(model, 8, lifetime);
            guard(model, kQueueOffset + 8, lifetime);
            Check(inspectOwner() == Evidence::SessionMatched && result.queue == QueueState::Clear &&
                result.request == RequestState::Unknown, "idle is not sufficient for a request");
            {
                using namespace autoreq::events;
                Delivery delivery{screens::moduleBase + 0x2B932ED, 0, pointer(handler) + 0x320, pointer(handler), 0};
                unsigned reads = 0;
                Identity source;
                const auto observe = [&]
                {
                    return Observe(client, game, delivery, source, [&] { ++reads; return Signal::Dimension; });
                };
                Check(observe() == Signal::Dimension && reads == 1, "current remote peer and receive call");
                delivery.caller = screens::moduleBase + 0x275F279;
                Check(observe() == Signal::Rejected, "local handler call cannot expose an event");
                delivery.caller = screens::moduleBase + 0x2B932ED;
                delivery.handler++;
                Check(observe() == Signal::Rejected, "mismatched handler");
                delivery.handler--;
                std::array<unsigned char, 0xB0> other{};
                std::memcpy(other.data(), &handler[0x320], other.size());
                delivery.peer = pointer(other);
                other[0] ^= 1;
                Check(observe() == Signal::Rejected, "foreign peer");
                other[0] ^= 1;
                other[0xA8] = 1;
                Check(observe() == Signal::Rejected, "local transport");
                other[0xA8] = 3;
                marker = 1;
                Check(observe() == Signal::Rejected, "local world");
                marker = 0;
                url[8] = 'x';
                Check(observe() == Signal::Rejected && reads == 1, "unverified host never exposes payload");
                url[8] = 'e';
                Check(Observe(client, game, delivery, source, [&] { session[0x70] = 3; return Signal::Death; }) ==
                    Signal::Rejected, "discard an event when the session changes mid-read");
                session[0x70] = 2;

                Check(Observe(client, game, delivery, source, [&]
                {
                    model[kQueueOffset + 0x18] = 1;
                    return Signal::Form;
                }) == Signal::Rejected, "drop the offer when matchmaking starts during the callback");
                model[kQueueOffset + 0x18] = 0;

                std::array<unsigned char, 0x34> packet{};
                auto object = pointer(packet);
                delivery.shared = reinterpret_cast<uintptr_t>(&object);
                uintptr_t table = screens::moduleBase + routes[1].table;
                delivery.dispatcher = reinterpret_cast<uintptr_t>(&table);
                Route type = routes[1];
                type.dispatcher = delivery.dispatcher - screens::moduleBase;
                ScreenFixture::Store(packet, 0, screens::moduleBase + type.packet);
                ScreenFixture::Store(packet, 0x20, delivery.dispatcher);
                packet[0x30] = 2;
                Check(Decode(type, delivery) == Signal::Adventure, "only the game type scalar is needed");
                packet[0x30] = 6;
                Check(Decode(type, delivery) == Signal::Spectator, "spectator is a mode, not a result");
                ScreenFixture::Store(packet, 0, screens::moduleBase + 0x10372B90);
                Check(Decode(type, delivery) == Signal::Rejected, "a relayed Text packet cannot stand in for a state change");
                ScreenFixture::Store(packet, 0, screens::moduleBase + type.packet);
                packet[0x20] ^= 1;
                Check(Decode(type, delivery) == Signal::Rejected, "dispatcher back-reference required");
                delivery.shared = 0;
                Check(Decode(type, delivery) == Signal::Rejected, "missing owner");
            }
            guard(fixture.client, 8, lifetime);
            guard(instance, 8, lifetime);
            ScreenFixture::Store(instance, 0xD8, uintptr_t{1});
            Check(inspectOwner() == Evidence::SessionMatched && result.request == RequestState::Unknown,
                "an unreadable service cannot satisfy the owner check");
            ScreenFixture::Store(instance, 0xD8, pointer(service));
            ScreenFixture::Store(service, 0, screens::moduleBase + kServiceTableRva);
            ScreenFixture::Store(handler, 0xB0, pointer(service));
            Check(inspectOwner() == Evidence::SessionMatched && result.request == RequestState::Service,
                "service without the same provider");
            ScreenFixture::Store(instance, 0xD0, pointer(provider));
            ScreenFixture::Store(service, 8, pointer(provider));
            ScreenFixture::Store(provider, 0, screens::moduleBase + kProviderTableRva);
            ScreenFixture::Store(provider, 8, pointer(instance));
            Check(inspectOwner() == Evidence::SessionMatched && result.request == RequestState::Provider,
                "provider without a verified level");
            handlerOwner[0x28] = 1;
            guard(handlerOwner, 0x30, levelLifetime);
            ScreenFixture::Store(handlerOwner, 0x40, pointer(level));
            guard(handler, 0xB8, levelLifetime);
            ScreenFixture::Store(handler, 0xC8, pointer(level));
            ScreenFixture::Store(level, 0, screens::moduleBase + kLevelTableRva);
            guard(level, 8, levelLifetime);
            level[0x238] = 1;
            Check(inspectOwner() == Evidence::SessionMatched && result.request == RequestState::Level,
                "current level without a guarded sender");
            {
                const bool enabled = std::exchange(g_zoomConfig.autoReq.enabled, false);
                const bool logging = g_autoReqLogging.exchange(false);
                const auto verified = [&](const RosterHiveCheck& check) {
                    return check.Verified(pointer(level), pointer(levelLifetime) + 16);
                };
                const RosterHiveCheck current(client, true);
                Check(verified(current) && !verified(RosterHiveCheck(client, false)),
                    "the title needs the supported profile, independently of Auto RQ, logging and command ownership");
                Check(!current.Verified(pointer(level) + 8, pointer(levelLifetime) + 16) &&
                    !current.Verified(pointer(level), pointer(lifetime) + 16),
                    "only the sampled level and its exact lifetime can receive the title");
                for (auto byte : {&handler[0xC8], &handler[0xB8], &handler[0x320], &shared[0x168],
                    &registration[0], &session[0x70], &fixture.client[kStateOffset + 8], &marker})
                {
                    *byte ^= 1;
                    const RosterHiveCheck changed(client, true);
                    Check(!verified(current), "peer, level or transfer changes invalidate a pending Hive title");
                    *byte ^= 1;
                    Check(!verified(changed), "restoring the connection cannot validate an earlier sample");
                }
                url[8] = 'x';
                Check(!verified(current) && !verified(RosterHiveCheck(client, true)),
                    "an unrecognized signalling host leaves the map title intact");
                url[8] = 'e';
                Check(verified(RosterHiveCheck(client, true)), "a fresh coherent sample recovers the Hive title");
                g_autoReqLogging.store(logging);
                g_zoomConfig.autoReq.enabled = enabled;
            }
            guard(level, 0x28, lifetime);
            ScreenFixture::Store(level, 0x38, uintptr_t{1}); // Opaque sender slot, never followed.
            Check(inspectOwner() == Evidence::SessionMatched && result.request == RequestState::Sender,
                "observed guarded sender slot");
            Check(result.PrerequisitesMatch(Evidence::SessionMatched) &&
                !result.PrerequisitesMatch(Evidence::HostUnverified) &&
                !result.PrerequisitesMatch(Evidence::PeerMismatch) &&
                !result.PrerequisitesMatch(Evidence::SessionUnverified),
                "matching owner and queue cannot compensate for unverified identity");
            Check(Inspect(client, game, false, &result) == Evidence::HostUnverified &&
                result.queue == QueueState::Unknown && result.request == RequestState::Unknown,
                "basic diagnostics never read or retain queue or command evidence");
            for (auto byte : {&instance[8], &service[0], &service[8], &provider[0], &provider[8],
                &handler[0xB0], &handler[0xB8], &handler[0xC8],
                &handlerOwner[0x28], &handlerOwner[0x30], &level[0], &level[8], &levelLifetime[16],
                &level[0x238], &level[0x28], &level[0x38]})
            {
                *byte ^= 1;
                Check(inspectOwner() == Evidence::SessionMatched && !result.PrerequisitesMatch(Evidence::SessionMatched),
                    "reject a broken command ownership chain");
                *byte ^= 1;
            }
            guard(handlerOwner, 0x30, lifetime);
            Check(inspectOwner() == Evidence::SessionMatched && result.request == RequestState::Provider,
                "a different live level guard fails the owner comparison");
            guard(handlerOwner, 0x30, levelLifetime);
            for (auto byte : {&model[0], &model[8], &model[kQueueOffset], &model[kQueueOffset + 8], &model[0x1A1]})
            {
                *byte ^= 1;
                Check(inspectOwner() == Evidence::SessionMatched && result.queue == QueueState::Unknown &&
                    result.request == RequestState::Unknown, "reject a stale or malformed matchmaking model");
                *byte ^= 1;
            }
            QueueSample idle, changed;
            Check(idle.Read(game), "idle matchmaking sample");
            for (unsigned value : {1u, 2u, 3u, 8u, 256u, UINT_MAX})
            {
                ScreenFixture::Store(model, 0x1A0, value);
                const auto expected = value == 1 ? QueueState::Active :
                    value == 2 ? QueueState::Advancing : QueueState::Unknown;
                Check(inspectOwner() == Evidence::SessionMatched && result.queue == expected &&
                    !result.PrerequisitesMatch(Evidence::SessionMatched) &&
                    result.request == RequestState::Unknown, "busy or unknown queue vetoes further observation");
                Check(!changed.Read(game) || !idle.Same(changed), "queue changed during a sample");
            }
            ScreenFixture::Store(model, 0x1A0, 0u);
            marker = 1;
            Check(inspectOwner() != Evidence::SessionMatched && result.queue == QueueState::Unknown &&
                result.request == RequestState::Unknown, "do not query a local service");
            marker = 0;
            for (auto byte : {&transport[0], &transport[0x2D8], &shared[0x168], &shared[0x178],
                &manager[0x88], &head[0x19], &node[0x19], &node[0x20], &node[0x30], &node[0x40],
                &session[0], &session[8], &session[0x70], &session[0x78]})
            {
                *byte ^= 8;
                Check(inspectOwner() != Evidence::SessionMatched && result.queue == QueueState::Unknown &&
                    result.request == RequestState::Unknown, "reject changed owner, peer or ambiguous session");
                *byte ^= 8;
            }
            for (auto byte : {&connector[0x238], &connector[0x288], &connector[0x290], &registration[0], &lifetime[16]})
            {
                *byte ^= 0x20;
                Check(detailed() != Evidence::SessionMatched, "reject malformed endpoint or stale registration");
                *byte ^= 0x20;
            }
            url[sizeof(url) - 1] = 'x';
            Check(detailed() == Evidence::HostUnverified, "missing terminator");
            url[sizeof(url) - 1] = 0;
            handler[0x330] = 2;
            ScreenFixture::Store(handler, 0x328, uint64_t{0x9876543210ABCDEF});
            Check(check() == Evidence::HostUnverified, "second form also needs independent host proof");
            for (auto byte : {&handler[0], &handler[8], &handler[16], &handler[0x60], &lifetime[16],
                &handler[0x430], &handlerOwner[0x48], &handlerOwner[8], &handlerOwner[0x60], &handler[0x3C8],
                &handler[0x330], &marker, &network[0], &network[0x20], &instance[0x108], &registration[0],
                &wrapper[0], &wrapper[0x68], &wrapper[0x70], &connector[0], &connector[0x68],
                &connector[0x70], &connector[0x250]})
            {
                *byte ^= 1;
                Check(check() != Evidence::HostUnverified, "reject unowned, stale, malformed or local evidence");
                *byte ^= 1;
            }
            ScreenFixture::Store(fixture.client, 0x1E0, uintptr_t{0});
        }

        constexpr autoreq::Settings enabled{true, 0};
        uint64_t now = 100;
        auto clock = [&] { return now; };
        Runtime unbound;
        unbound.Refresh(1, enabled, now);
        Check(unbound.Update(1, client, owner, clock) == Status::Inactive, "INI reload alone never activates a check");
        unbound.Enable(1, enabled);
        Check(unbound.Update(1, client, owner, clock) == Status::Inactive, "wait for stable settings readback");
        unbound.Refresh(1, enabled, now);
        Check(unbound.Update(1, client, owner, clock) == Status::NoBinding && !unbound.Requested(),
            "a connected client never proves Hive identity or causes repeated sampling");

        struct TestBinding final : HiveBinding
        {
            uint64_t session = 10;
            Frame frame{10, 5, false, Phase::Playing, true};
            unsigned observations = 0, submissions = 0;
            std::string_view command;
            std::function<void()> beforeRead, onSessionCheck;
            Host host = OfficialHost("eu.nethernet.playhive.com");
            bool active = true, bound = true;
            ConnectionIdentity CurrentConnection(uintptr_t) noexcept override
            {
                if (onSessionCheck) onSessionCheck();
                return {session, host, active, bound};
            }
            bool Observe(uint64_t current, Frame& snapshot) noexcept override
            {
                ++observations;
                if (beforeRead) beforeRead();
                snapshot = frame;
                return current == session;
            }
            Submission Submit(uint64_t current, uint64_t match, Request request) noexcept override
            {
                ++submissions;
                command = request.Command();
                return {current == session && frame.match == match, {123, 456}};
            }
        } binding;
        Runtime runtime(&binding);
        auto update = [&] { return runtime.Update(1, client, owner, clock); };
        runtime.Enable(1, enabled);
        runtime.Refresh(1, enabled, now);
        Check(update() == Status::Submitted && binding.command == "/connection", "submit a single fixed probe");
        binding.frame.output = CommandOutput{10, 5, {123, 456}, 3, 1, 1, true, 0, 0, 0,
            "You are connected to server name SKY-DUOS"};
        ++now;
        Check(update() == Status::Observing, "one correlated output supplies the exact variant");
        binding.frame.output.reset();
        binding.frame.phase = Phase::Results;
        binding.frame.replay = {10, 5, ReplayState::Offered};
        binding.frame.result = {10, 5, Outcome::Win, ResultSource::TeamResults};
        ++now;
        Check(update() == Status::Submitted && binding.command == "/q SKY-DUOS" &&
            update() == Status::Observing && binding.submissions == 2, "one exact queue through the same owner path");

        for (int reason = 0; reason < 15; ++reason)
        {
            TestBinding test;
            Runtime attempt(&test);
            attempt.Enable(1, enabled);
            attempt.Refresh(1, enabled, now - 1);
            unsigned finalChecks = 0;
            test.onSessionCheck = [&]
            {
                // First check validates the second snapshot, next one runs
                // in the submission callback after TryDispatch's time check.
                if (test.observations != 2) return;
                if (++finalChecks == 1 && reason == 10) now += 10;
                if (finalChecks != 2) return;
                if (reason == 9) now += kDispatchWindowMs + 1;
                if (reason == 10) --now;
            };
            test.beforeRead = [&]
            {
                if (test.observations != 2) return;
                switch (reason)
                {
                case 0: ++test.session; break;
                case 1: ++test.frame.match; break;
                case 2: state(0); break;
                case 3: attempt.Stop(true); break;
                case 4: attempt.Refresh(1, {}, 0); break;
                case 5: attempt.Enable(2, enabled); break;
                case 6: now += 1001; break;
                case 7: attempt.Update(1, client, owner, clock); break;
                case 8: test.frame.mode = {10, 5, Source::MatchUi, "SKY"}; break;
                case 11: test.host = Host::Asia; break;
                case 12: test.host = Host::Unknown; break;
                case 13: test.active = false; break;
                case 14: test.bound = false; break;
                }
            };
            const auto outcome = attempt.Update(1, client, owner, clock);
            Check(!test.submissions && outcome == (reason == 8 ? Status::Observing : Status::Refused),
                "recheck the binding, client state, lease, duplicate entry and redundant probe before submission");
            state(3);
            if (reason == 3)
            {
                attempt.Enable(2, enabled);
                attempt.Refresh(2, enabled, now);
                Check(!attempt.Requested(), "late menu and settings work cannot reverse F10");
            }
        }
        TestBinding countdown;
        Runtime automatic(&countdown);
        automatic.Enable(1, enabled);
        automatic.Refresh(1, enabled, now);
        countdown.frame.mode = {10, 5, Source::MatchUi, "SKY"};
        Check(automatic.Update(1, client, owner, clock) == Status::Observing, "known mode bypasses the probe");
        countdown.frame.phase = Phase::Results;
        countdown.frame.result = {10, 5, Outcome::Loss, ResultSource::PlayerResults};
        countdown.frame.replay = {10, 5, ReplayState::Offered};
        countdown.frame.matchmakingState = uint8_t{0};
        countdown.beforeRead = [&]
        {
            if (countdown.observations == 3) countdown.frame.replay.state = ReplayState::ServerAdvancing;
        };
        Check(automatic.Update(1, client, owner, clock) == Status::Refused && countdown.observations == 3 &&
            !countdown.submissions && !automatic.Requested(), "a server countdown at the final read vetoes replay");

        TestBinding missing;
        missing.session = 0;
        Runtime denied(&missing);
        denied.Enable(3, enabled);
        denied.Refresh(3, enabled, now);
        Check(denied.Update(3, client, owner, clock) == Status::Refused && !missing.observations &&
            !missing.submissions, "no gameplay observations before verified session identity");
    }

    void TestMenuScreenRecovery()
    {
        using namespace menupresent;
        using screens::State;
        ScreenFixture fixture;
        const auto previousFrame = lastFrame.exchange(100);
        const auto previousOpacity = menuOpacity.load();
        const auto previousSize = g_menuSize;
        auto available = [](ULONGLONG now, bool ready = true) {
            return MenuHostAvailable(true, screens::ReadState(), ready, now);
        };
        for (const char* name : {"pause_screen", "chat_screen", "inventory_screen"})
        {
            fixture.SetName("hud_screen");
            ClearMenuFrame();
            g_menuOpen.store(true);
            g_menuSize = {960, 540};
            const auto& controls = Controls(Page::Zoom);
            g_menuNavigation = {Page::Zoom, int(std::find(controls.begin(), controls.end(), MenuSensitivity30) - controls.begin())};
            g_menuHasSelection = g_menuKeyboardSelection = g_menuEditing = true;
            g_menuEditValue = L"-1.";
            const float scroll = static_cast<float>(Layout(960, 540, g_menuNavigation).maxScroll);
            SetMenuScroll(scroll);
            CommitMenuPage({MenuView(), scroll, 0});
            menuOpacity.store(1);
            const auto bitmap = PrepareFixtureBitmap();
            Check(BeginForegroundFrame().bitmap == bitmap, "verified gameplay presents the menu");
            PresentFixtureBitmap();
            Check(bitmap->blur == 0 && !presentedMenu.HasPassive() && !MenuCapturesInput() &&
                MenuHidesCrosshair(), "focus loss before worker suspension cannot uncover the crosshair");
            const auto session = g_menuSession;
            KBDLLHOOKSTRUCT held{};
            held.vkCode = g_zoomConfig.menuKey;
            Check(CaptureMenuKey(held, true, false, true) && CaptureMenuKey(held, true, false, true) &&
                g_menuKeysPending.size() == 1, "the menu captures a gameplay press and its repeat only once");
            QueueMenuMouse({MenuMouseEvent::Wheel, 250, 250, WHEEL_DELTA, presentedMenu.Read()});

            fixture.SetName(name);
            fixture.view[screens::kViewTransitionOffset] = 1;
            Check(!BeginForegroundFrame().bitmap && !MenuSuppressesNativeWheel() && !MenuHidesCrosshair() &&
                !CaptureMenuKey(held, true, false, true) && !g_menuKeysCaptured[held.vkCode] &&
                !CaptureMenuKey(held, false, true, true), "transition passes input and skips drawing before suspension");
            Check(!available(100) && g_menuOpen && g_menuSuspended && !drawing &&
                !presentedMenu.Read().geometry && g_menuKeysPending.empty() && !g_menuMouseCount,
                "entering a screen retires geometry and pending actions without cancelling the edit");
            fixture.view[screens::kViewTransitionOffset] = 0;
            Check(!CaptureMenuKey(held, true, false, true) && !CaptureMenuKey(held, false, true, true) &&
                g_menuKeysPending.empty(), "the screen receives fresh menu key presses and releases");
            Check(!available(200) && !available(8000, false) && !MenuHostAvailable(false, State::Uncertain, false, 9000) &&
                !available(16000) && !available(20000) && g_menuOpen && g_menuSuspended &&
                !drawing && !MenuSuppressesNativeWheel() && !screens::AllowsShortcuts(),
                "a stable screen keeps the menu suspended across long pauses and focus switches");
            fixture.view[screens::kViewTransitionOffset] = 1;
            Check(!available(20100) && g_menuSuspended, "closing screen cannot resume the menu");
            ++lastFrame; // The closing screen presents after the last uncertain worker sample.
            fixture.view[screens::kViewTransitionOffset] = 0;
            fixture.SetName("hud_screen");
            Check(!available(20200) && !drawing && !CaptureMenuKey(held, true, false, true) &&
                !CaptureMenuKey(held, false, true, true),
                "a frame from the closing screen cannot restore drawing or key capture");
            const auto late = resumeFrame.Pending();
            fixture.view[screens::kViewTransitionOffset] = 1;
            Check(!available(20210), "renewed uncertainty cancels the gameplay frame request");
            fixture.view[screens::kViewTransitionOffset] = 0;
            Check(!available(20220), "returning to gameplay requests another frame");
            resumeFrame.Complete(late, true, S_OK, true);
            Check(!available(20230), "a late completion cannot satisfy the new request");
            const auto request = resumeFrame.Pending();
            resumeFrame.Complete(request, false, S_OK, true);
            resumeFrame.Complete(request, true, E_FAIL, true);
            resumeFrame.Complete(request, true, DXGI_STATUS_OCCLUDED, true);
            resumeFrame.Complete(request, true, S_OK, false);
            Check(!available(20240) && !drawing, "only successful foreground gameplay frames count");
            ++lastFrame;
            resumeFrame.Complete(request, true, S_OK, true);
            Check(available(20300), "verified gameplay with a fresh frame permits resumption");
            BeginMenuDrawing(nullptr);
            Check(g_menuSession != session && drawing && !g_menuSuspended &&
                g_menuNavigation.page == Page::Zoom && g_menuNavigation.Selected() == MenuSensitivity30 &&
                g_menuHasSelection && g_menuKeyboardSelection && g_menuScroll == scroll &&
                g_menuEditing && MenuView().values[MenuSensitivity30] == L"-1._",
                "resumption preserves the scrolled page, keyboard selection and unfinished value");
            KBDLLHOOKSTRUCT pendingEdit{};
            pendingEdit.vkCode = '5';
            Check(!CaptureMenuKey(pendingEdit, true, false, true) && !CaptureMenuKey(pendingEdit, false, true, true) &&
                g_menuKeysPending.empty(), "the previous geometry cannot receive editing input before a fresh commit");
            PrepareFixtureBitmap();
            PresentFixtureBitmap();
            ApplyMenuKey('5', true);
            Check(g_menuEditValue == L"-1.5", "typing continues the resumed edit");
            ApplyMenuKey(VK_ESCAPE, true);
            Check(!g_menuEditing && g_menuOpen, "Escape cancels the edit first");
            ApplyMenuKey(std::string_view(name) == "pause_screen" ? VK_ESCAPE : g_zoomConfig.menuKey, true);
            Check(!g_menuOpen && !g_menuSuspended && !MenuHidesCrosshair(),
                "explicit close after resumption releases the crosshair");
        }
        g_menuOpen.store(true);
        g_menuEditing = true;
        fixture.SetName("unknown_screen");
        Check(!available(100) && !available(1599) && g_menuSuspended, "unknown screens stay hidden during recovery");
        fixture.alive = 0;
        Check(!available(1600) && !g_menuOpen && !g_menuEditing && !g_menuSuspended,
            "uncertainty across unknown and unreadable screens expires at 1500 ms");
        lastFrame.store(previousFrame);
        menuOpacity.store(previousOpacity);
        g_menuSize = previousSize;
        g_menuNavigation.Show(Page::Home);
        g_menuHasSelection = g_menuKeyboardSelection = false;
        g_menuEditValue.clear();
        SetMenuScroll(0);
    }

    void TestNativeScreenStacks()
    {
        ScreenFixture fixture, crosshair, debug, toast, menu;
        crosshair.SetName("hud_crosshair_screen");
        debug.SetName("debug_screen");
        toast.SetName("toast_screen");
        const uintptr_t background = screens::moduleBase + screens::kBackgroundVtableRva;
        const uintptr_t opaque = 1; // Below the HUD; never used to authorize gameplay.
        fixture.entries[0].scene = reinterpret_cast<uintptr_t>(&opaque);
        fixture.entries[1].scene = reinterpret_cast<uintptr_t>(crosshair.scene.data());
        fixture.entries[2].scene = reinterpret_cast<uintptr_t>(fixture.scene.data());
        fixture.entries[3].scene = reinterpret_cast<uintptr_t>(menu.scene.data());
        std::array<screens::SceneEntry, 4> shared{};
        shared[0].scene = reinterpret_cast<uintptr_t>(&background);
        shared[1].scene = reinterpret_cast<uintptr_t>(debug.scene.data());
        shared[2].scene = reinterpret_cast<uintptr_t>(toast.scene.data());
        shared[3].scene = reinterpret_cast<uintptr_t>(menu.scene.data());
        fixture.SetStack(fixture.local, fixture.entries.data(), 3, 4);
        fixture.SetStack(fixture.global, shared.data(), 3, 4);
        screens::client.store(reinterpret_cast<uintptr_t>(fixture.client.data()));
        Check(screens::AllowsShortcuts(),
            "live gameplay topology: HUD/crosshair and shared cubemap/debug/toast with zero transition flags");

        // The match and foreground are synthetic. Read both native stacks again
        // at submission so an intervening UI change overrides the original HUD.
        autoreq::Controller pending;
        const autoreq::Settings enabled{true, 0};
        autoreq::Frame frame{1, 1, true, autoreq::Phase::Playing, true, {}, {1, 1, autoreq::Source::MatchUi, "SKY"}};
        pending.Update(enabled, frame, 0);
        frame.phase = autoreq::Phase::Results;
        frame.replay = {1, 1, autoreq::ReplayState::Offered};
        frame.result = {1, 1, autoreq::Outcome::Win, autoreq::ResultSource::PlayerResults};
        const auto request = pending.Update(enabled, frame, 1);
        auto checkReplay = [&](bool allowed)
        {
            auto controller = pending;
            frame.controlsFree = !g_menuOpen.load() && screens::AllowsShortcuts();
            bool submitted = false;
            auto submit = [&](std::string_view command) { submitted = true; return command == "/q SKY"; };
            Check(controller.TryDispatch(request, enabled, frame, 2, submit) == allowed && submitted == allowed,
                "replay submission requires fresh gameplay on both stacks and a closed Client Menu");
        };
        checkReplay(true);
        Check(!MenuSuppressesNativeWheel(), "a closed menu leaves the gameplay wheel alone");
        g_menuOpen.store(true);
        checkReplay(false);
        Check(!menupresent::drawing && MenuSuppressesNativeWheel() && !MenuCapturesInput(),
            "suspension blocks delayed gameplay wheel consumption without capturing background input");
        menupresent::presentedMenu.SetPassive(std::make_shared<MenuPixels>(), 1);
        Check(MenuHidesCrosshair() && !MenuCapturesInput() && !ModuleShortcutsAllowed(nullptr),
            "a passive menu with no blur hides the crosshair without enabling input");
        KBDLLHOOKSTRUCT foreignKey{};
        foreignKey.vkCode = g_zoomConfig.menuKey;
        Check(!CaptureMenuKey(foreignKey, true, false, false) && !CaptureMenuKey(foreignKey, false, true, false),
            "the configured shortcut remains available to other applications");
        menu.SetName("pause_screen");
        fixture.SetStack(fixture.global, shared.data(), 4, 4);
        Check(!MenuHidesCrosshair(), "a native Minecraft screen takes precedence over a stale overlay");
        HideMenuOverlay();
        Check(!menupresent::presentedMenu.HasPassive(), "retiring the popup clears passive drawing");
        Check(!MenuSuppressesNativeWheel(), "a suspended menu cannot suppress wheel input over a game screen");
        fixture.SetStack(fixture.global, shared.data(), 3, 4);
        g_menuOpen.store(false);
        Check(!MenuSuppressesNativeWheel(), "closing after focus loss releases the hotbar");
        const APP_LOCAL_DEVICE_ID a{{1}}, b{{2}}, c{{3}};
        g_menuWheelReading.Reset();
        g_menuWheelReading.Observe(b, 77, true);
        g_menuWheelReading.Observe(a, 101, true);
        g_menuWheelReading.Observe(b, 77, false);
        Check(MenuSuppressesNativeWheel(), "a newer reading on another mouse cannot hide a replay");
        g_menuWheelReading.Observe(c, 101, false);
        Check(!MenuSuppressesNativeWheel(), "the same timestamp on an unrelated device passes through");
        g_menuWheelReading.Observe(a, 101, false);
        Check(MenuSuppressesNativeWheel(), "a replay after recapture cannot scroll the hotbar");
        fixture.SetStack(fixture.global, shared.data(), 4, 4);
        Check(!MenuSuppressesNativeWheel(), "a replay never suppresses native screen input");
        fixture.SetStack(fixture.global, shared.data(), 3, 4);
        g_menuWheelReading.Observe({}, 101, false);
        Check(!MenuSuppressesNativeWheel(), "a missing device cannot identify a replay");
        g_menuWheelReading.Observe(a, 0, false);
        Check(!MenuSuppressesNativeWheel(), "a missing timestamp cannot identify a replay");
        g_menuWheelReading.Observe(b, 77, false);
        std::thread dispatch([&]
        {
            Check(!g_menuWheelReading.Repeated(), "the current reading belongs to the calling thread");
            g_menuWheelReading.Observe(b, 78, false);
            Check(!g_menuWheelReading.Repeated(), "a new reading on the second mouse passes through");
        });
        dispatch.join();
        Check(!MenuSuppressesNativeWheel(), "retirement invalidates stale samples across dispatch threads");
        g_menuWheelReading.Observe(a, 101, false);
        Check(MenuSuppressesNativeWheel(), "retiring a second mouse leaves the first replay protected");
        g_menuWheelReading.Observe(a, 102, false);
        Check(!MenuSuppressesNativeWheel() && !g_menuWheelReading.Pending(),
            "the first new gameplay reading is immediately available");
        g_menuWheelReading.Observe(b, 80, true);
        g_menuWheelReading.Reset();
        g_menuWheelReading.Observe(b, 80, false);
        Check(!MenuSuppressesNativeWheel(), "no retained device identity survives a reset");
        for (BYTE id = 1; id <= 40; ++id) g_menuWheelReading.Observe({{id}}, id, true);
        g_menuWheelReading.Observe(a, 1, false);
        Check(!MenuSuppressesNativeWheel(), "an evicted mouse passes through");
        g_menuWheelReading.Observe({{40}}, 40, false);
        Check(MenuSuppressesNativeWheel(), "a recent mouse stays protected after device churn");
        g_menuWheelReading.Reset();

        g_zoomConfig = {};
        for (const int key : {g_zoomConfig.zoomKey, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10})
        {
            ObserveShortcut(key, false, screens::AllowsShortcuts());
            ObserveShortcut(key, true, screens::AllowsShortcuts());
            Check(!ShortcutNeedsRelease(key), "all module shortcuts accept a fresh press in the native HUD topology");
        }
        Check(ShouldHideZoomKeyFromGame(screens::AllowsShortcuts()), "native gameplay captures Zoom input");
        for (const char* name : {"chat_screen", "pause_screen", "inventory_screen", "sign_screen",
            "anvil_screen", "server_form.third_party_server_screen", "unknown_screen"})
        {
            menu.SetName(name);
            fixture.SetStack(fixture.local, fixture.entries.data(), 4, 4);
            const bool allowed = screens::AllowsShortcuts();
            const std::string_view scene(name);
            const auto expected = scene == "chat_screen" || scene == "pause_screen" || scene == "inventory_screen"
                ? screens::State::MinecraftScreen : screens::State::Uncertain;
            Check(!allowed && screens::ReadState() == expected, "classify the player screen without enabling shortcuts");
            checkReplay(false);
            ObserveShortcut(g_zoomConfig.zoomKey, true, allowed);
            Check(ShortcutNeedsRelease(g_zoomConfig.zoomKey) && !ShouldHideZoomKeyFromGame(allowed),
                "native chat topology passes its letter and latches the held Zoom shortcut");
            fixture.SetStack(fixture.local, fixture.entries.data(), 3, 4);
            Check(screens::AllowsShortcuts() && ShortcutNeedsRelease(g_zoomConfig.zoomKey),
                "closing native chat requires a release before Zoom can resume");
            ObserveShortcut(g_zoomConfig.zoomKey, false, true);
            fixture.SetStack(fixture.global, shared.data(), 4, 4);
            Check(!screens::AllowsShortcuts() && screens::ReadState() == expected,
                "classify a shared screen above native overlays without enabling shortcuts");
            checkReplay(false);
            fixture.view[screens::kViewTransitionOffset] = 1;
            Check(screens::ReadState() == screens::State::Uncertain, "a shared screen cannot mask player uncertainty");
            fixture.view[screens::kViewTransitionOffset] = 0;
            fixture.SetStack(fixture.global, shared.data(), 3, 4);
        }
        for (ScreenFixture* layer : {&fixture, &debug, &toast})
        {
            layer->view[screens::kViewTransitionOffset] = 1;
            Check(!screens::AllowsShortcuts(), "transitioning HUD/debug/toast denies shortcuts");
            checkReplay(false);
            layer->view[screens::kViewTransitionOffset] = 0;
        }
        menu.SetName("chat_screen");
        menu.view[screens::kViewTransitionOffset] = 1;
        fixture.SetStack(fixture.local, fixture.entries.data(), 4, 4);
        Check(screens::ReadState() == screens::State::Uncertain, "closing chat is never skipped to expose the HUD underneath");
        menu.view[screens::kViewTransitionOffset] = 0;
        toast.view[screens::kViewTransitionOffset] = 1;
        Check(screens::ReadState() == screens::State::Uncertain, "a player screen cannot mask shared uncertainty");
        toast.view[screens::kViewTransitionOffset] = 0;
        fixture.SetStack(fixture.local, fixture.entries.data(), 3, 4);
        shared[0].scene = reinterpret_cast<uintptr_t>(&opaque);
        Check(!screens::AllowsShortcuts(), "unknown shared bottom scene cannot substitute for the native cubemap");
        shared[0].scene = reinterpret_cast<uintptr_t>(&background);
        shared[1].scene = reinterpret_cast<uintptr_t>(&background);
        Check(!screens::AllowsShortcuts(), "cubemap above the shared bottom is refused");
        shared[1].scene = reinterpret_cast<uintptr_t>(debug.scene.data());
        fixture.entries[2].scene = reinterpret_cast<uintptr_t>(&background);
        Check(!screens::AllowsShortcuts(), "cubemap cannot authorize a player stack");
        fixture.SetStack(fixture.local, false);
        Check(!screens::AllowsShortcuts(), "native shared overlays alone never establish gameplay");
    }

    void TestScreenInput()
    {
        TestNativeScreenStacks();
        TestMenuScreenRecovery();
        Check(!screens::Initialize(0, false) && !screens::AllowsShortcuts(), "unverified screen profile denied");
        // Execute the exact profile byte and vtable checks against synthetic PE
        // memory. MEM_PRIVATE must never substitute for the original image.
        auto* privateCode = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        Check(privateCode != nullptr, "screen profile allocation");
        std::memcpy(privateCode, screens::kTransitionBytes, sizeof(screens::kTransitionBytes));
        DWORD previous = 0;
        Check(VirtualProtect(privateCode, 4096, PAGE_EXECUTE_READ, &previous), "screen profile protection");
        Check(!screens::Code(reinterpret_cast<uintptr_t>(privateCode), 0, screens::kTransitionBytes),
            "matching private executable bytes cannot authorize a profile");
        VirtualFree(privateCode, 0, MEM_RELEASE);

        ScreenFixture fixture;
        for (const char* name : {"hud_screen", "f1_screen", "f3_screen", "zoom_screen"})
        {
            fixture.SetName(name);
            Check(screens::AllowsShortcuts(), "gameplay allowlist accepts exact native names");
            fixture.SetName(name, true);
            Check(screens::AllowsShortcuts(), "heap string gameplay name");
        }
        g_zoomConfig = {};
        for (const char* name : {"chat_screen", "pause_screen", "inventory_screen", "sign_screen",
            "anvil_screen", "start_screen", "hud_screen_extra", "unknown_screen"})
        {
            fixture.SetName(name);
            const bool allowed = screens::AllowsShortcuts();
            Check(!allowed, "text input, menu and unknown screens deny shortcuts");
            RAWINPUT input{};
            input.header.dwType = RIM_TYPEKEYBOARD;
            input.data.keyboard.VKey = static_cast<USHORT>(g_zoomConfig.zoomKey);
            input.data.keyboard.MakeCode = 46;
            input.data.keyboard.Message = WM_KEYDOWN;
            RAWINPUT copy = input;
            FilterRawInputZoomKey(input, allowed);
            Check(std::memcmp(&input, &copy, sizeof(input)) == 0, "chat character survives Raw Input unchanged");
            std::array<GameInputKeyState, 2> keys{};
            keys[0].virtualKey = static_cast<uint8_t>(g_zoomConfig.zoomKey);
            keys[1].virtualKey = 'A';
            const auto originalKeys = keys;
            Check(FilterZoomKey(keys.data(), 2, 2, allowed) == 2 &&
                std::memcmp(keys.data(), originalKeys.data(), sizeof(keys)) == 0,
                "chat character survives both GameInput keyboard paths unchanged");
            Check(!ShouldHideZoomKeyFromGame(allowed), "WinAPI and window-message key filters pass chat input");
            MSG wheel{};
            wheel.message = WM_MOUSEWHEEL;
            wheel.wParam = MAKEWPARAM(0, WHEEL_DELTA);
            Check(!FilterZoomWheelMessage(wheel, allowed, WM_MOUSEWHEEL) && wheel.message == WM_MOUSEWHEEL,
                "non-gameplay screen retains wheel events");
        }
        fixture.SetName("hud_screen");
        Check(screens::AllowsShortcuts(), "chat close returns to gameplay");
        for (const int key : {g_zoomConfig.zoomKey, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10})
        {
            ObserveShortcut(key, true, false);
            Check(ShortcutNeedsRelease(key), "shortcut held on a text screen is latched");
            ObserveShortcut(key, true, true);
            Check(ShortcutNeedsRelease(key), "closing chat while held does not activate a shortcut");
            ObserveShortcut(key, false, true);
            Check(!ShortcutNeedsRelease(key), "release clears the latch");
            ObserveShortcut(key, true, true);
            Check(!ShortcutNeedsRelease(key), "fresh gameplay press is allowed");
        }
        RAWINPUT input{};
        input.header.dwType = RIM_TYPEKEYBOARD;
        input.data.keyboard.VKey = static_cast<USHORT>(g_zoomConfig.zoomKey);
        FilterRawInputZoomKey(input, screens::AllowsShortcuts());
        Check(input.data.keyboard.VKey == 0 && input.data.keyboard.Flags == RI_KEY_BREAK,
            "gameplay Zoom key remains captured through Raw Input");
        std::array<GameInputKeyState, 2> keys{};
        keys[0].virtualKey = static_cast<uint8_t>(g_zoomConfig.zoomKey);
        keys[1].virtualKey = 'A';
        Check(FilterZoomKey(keys.data(), 2, 2, screens::AllowsShortcuts()) == 1 && keys[0].virtualKey == 'A',
            "gameplay Zoom key is removed while other GameInput keys survive");
        Check(ShouldHideZoomKeyFromGame(screens::AllowsShortcuts()), "gameplay WinAPI/message key capture");
        ObserveShortcut(g_zoomConfig.zoomKey, true, false);
        Check(!ShouldHideZoomKeyFromGame(screens::AllowsShortcuts()), "held chat key is also passed after chat closes");
        ObserveShortcut(g_zoomConfig.zoomKey, false, true);

        {
            ScreenFixture menu;
            menu.SetName("pause_screen");
            menu.SetStack(fixture.global, true);
            screens::client.store(reinterpret_cast<uintptr_t>(fixture.client.data()));
            Check(!screens::AllowsShortcuts(), "shared game menu denies shortcuts above a local HUD");
            fixture.SetStack(fixture.global, false);
            menu.SetName("toast_screen");
            menu.view[screens::kViewTransitionOffset] = 0;
            fixture.entries[1].scene = reinterpret_cast<uintptr_t>(menu.scene.data());
            ScreenFixture::Store(fixture.local, offsetof(screens::StackHeader, end),
                reinterpret_cast<uintptr_t>(fixture.entries.data()) + 2 * sizeof(screens::SceneEntry));
            ScreenFixture::Store(fixture.local, screens::kStackCountOffset, uint32_t{2});
            Check(screens::AllowsShortcuts(), "native non-interactive toast above HUD does not block gameplay");
            menu.SetName("chat_screen");
            Check(!screens::AllowsShortcuts(), "unknown layer above HUD still denies shortcuts");
        }
        screens::profileValid = true;
        screens::client.store(reinterpret_cast<uintptr_t>(fixture.client.data()));
        fixture.SetStack(fixture.local, true);
        fixture.SetStack(fixture.global, false);
        fixture.SetName("hud_screen");
        fixture.alive = 0;
        Check(!screens::AllowsShortcuts(), "destroyed stack denies shortcuts");
        fixture.alive = 1;
        ScreenFixture::Store(fixture.local, screens::kStackCountOffset, uint32_t{2});
        Check(!screens::AllowsShortcuts(), "inconsistent active count denies shortcuts");
        fixture.SetStack(fixture.local, true);
        ScreenFixture::Store(fixture.scene, 0, uintptr_t{1});
        Check(!screens::AllowsShortcuts(), "unknown scene type denies shortcuts");
        ScreenFixture::Store(fixture.scene, 0, screens::moduleBase + screens::kSceneVtableRva);
        ScreenFixture::Store(fixture.view, screens::kViewTreeOffset, uintptr_t{1});
        Check(!screens::AllowsShortcuts(), "unreadable tree denies shortcuts");
        ScreenFixture::Store(fixture.view, screens::kViewTreeOffset, reinterpret_cast<uintptr_t>(fixture.tree.data()));
        screens::Name bad{};
        bad.capacity = 15;
        bad.size = 64;
        ScreenFixture::Store(fixture.root, screens::kRootNameOffset, bad);
        Check(!screens::AllowsShortcuts(), "malformed name denies shortcuts");
        fixture.SetName("toast_screen");
        fixture.view[screens::kViewTransitionOffset] = 0;
        Check(!screens::AllowsShortcuts(), "non-interactive layer alone cannot establish gameplay");
        Check(screens::ReadStack(reinterpret_cast<uintptr_t>(fixture.local.data()), true) == screens::State::Gameplay,
            "known non-interactive shared layer may be skipped");
        fixture.SetName("chat_screen");
        Check(screens::ReadStack(reinterpret_cast<uintptr_t>(fixture.local.data()), true) == screens::State::MinecraftScreen,
            "non-gameplay names never authorize shortcuts");
        fixture.SetName("hud_screen");
        fixture.view[screens::kViewTransitionOffset] = 0;
        fixture.SetStack(fixture.local, false);
        Check(!screens::AllowsShortcuts(), "empty player stack denies shortcuts");
        fixture.SetStack(fixture.local, true);
        screens::client.store(0);
        Check(!screens::AllowsShortcuts(), "undiscovered client denies shortcuts");
        screens::client.store(reinterpret_cast<uintptr_t>(fixture.client.data()));
        screens::Discovery discovery;
        discovery.state = screens::Discovery::State::Verifying;
        discovery.candidate = reinterpret_cast<uintptr_t>(fixture.client.data());
        discovery.finished = GetTickCount64() - 100;
        discovery.Advance(0, 0);
        Check(discovery.state == screens::Discovery::State::Ready && screens::AllowsShortcuts(),
            "discovery revalidates the unique candidate before publishing");
        ScreenFixture::Store(fixture.local, screens::kStackCountOffset, uint32_t{2});
        discovery.Advance(0, 0);
        Check(discovery.state == screens::Discovery::State::Ready && !screens::AllowsShortcuts(),
            "transient stack mutation blocks input without losing the verified client");
        fixture.SetStack(fixture.local, true);
        Check(screens::AllowsShortcuts(), "stable HUD resumes without another heap scan");
        discovery.state = screens::Discovery::State::Running;
        discovery.started = GetTickCount64() - 15'001;
        discovery.Advance(0, 0);
        Check(discovery.state == screens::Discovery::State::Refused && !screens::AllowsShortcuts(),
            "incomplete discovery cannot publish a client");

        auto complete = [&](screens::Discovery& scan)
        {
            scan.state = screens::Discovery::State::Idle;
            const ULONGLONG deadline = GetTickCount64() + 10'000;
            do
            {
                Check(GetTickCount64() < deadline, "bounded screen discovery completes promptly");
                scan.Advance(reinterpret_cast<uintptr_t>(g_fovScan.buffer.data()), g_fovScan.buffer.size());
                Sleep(1);
            } while (scan.state == screens::Discovery::State::Running ||
                scan.state == screens::Discovery::State::Verifying);
        };
        complete(discovery);
        Check(discovery.state == screens::Discovery::State::Ready &&
            screens::client.load() == reinterpret_cast<uintptr_t>(fixture.client.data()),
            "full scan publishes only one verified client and ignores its scratch snapshot");
        {
            ScreenFixture second;
            complete(discovery);
            Check(discovery.state == screens::Discovery::State::Refused && !screens::AllowsShortcuts(),
                "multiple valid clients refuse shortcuts");
        }
        screens::profileValid = true;
        ScreenFixture::Store(fixture.client, 0, uintptr_t{0});
        complete(discovery);
        Check(discovery.state == screens::Discovery::State::Refused && !screens::AllowsShortcuts(),
            "missing client refuses shortcuts");
        std::puts("Screen input tests passed: live HUD/background/debug/toast topology, native allowlist, player/shared menus and transitions, Raw Input/GameInput passthrough, release latches, malformed state, unique/multiple/missing/timeout discovery.");
    }
}
