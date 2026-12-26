#pragma once

#include "AutoReq.h"
#include "AutoReqFormProfile.h"

namespace autoreq::overview
{
    constexpr uint64_t kPresentationMs = 100;

    // Match the complete compact wire representation, including all controls.
    // The only variable fields are unsigned counters. Never unescape a label,
    // search for a substring, or fall back to a button's screen position.
    struct Result
    {
        uint32_t id = 0;
        std::array<unsigned, 6> counters{};

        bool operator==(const Result& other) const { return id == other.id && counters == other.counters; }
    };

    inline bool Parse(std::string_view raw, Result& result)
    {
        auto take = [&](std::string_view literal)
        {
            if (raw.substr(0, literal.size()) != literal) return false;
            raw.remove_prefix(literal.size());
            return true;
        };
        auto number = [&](unsigned& value)
        {
            value = 0;
            size_t n = 0;
            while (!raw.empty() && raw.front() >= '0' && raw.front() <= '9')
            {
                if (++n > 6 || (n > 1 && !value)) return false;
                value = value * 10 + (raw.front() - '0');
                raw.remove_prefix(1);
            }
            return n != 0;
        };
        auto& c = result.counters;
        return take(R"({"buttons":[{"text":")") &&
            take(u8"\u00a7i\u00a7lEarn ") && number(c[0]) &&
            take(u8"%% more XP with Hive+!\\n\u00a7r\u00a78View offer") &&
            take(R"("},{"text":")") && take(u8"\u00a72\u00a7lNew Game") &&
            take(R"("},{"text":")") && take(u8"\u00a78\u00a7lClose Overview") &&
            take(R"("},{"text":")") && take(u8"\u00a7c\u00a7lExit to Hub") &&
            take(R"("}],"content":")") &&
            take(u8"\u00a7f\u00a7lYour game overview:\u00a7r\\n\\n\u00a7b") &&
            take(u8"   \u00a7l\u00bb \u00a7r\u00a7b") && number(c[1]) && take(" Experience\\n") &&
            take(u8"   \u00a7l\u00bb \u00a7r\u00a7b") && number(c[2]) && take(" Kills\\n") &&
            take(u8"   \u00a7l\u00bb \u00a7r\u00a7b") && number(c[3]) && take(" Final Kills\\n") &&
            take(u8"   \u00a7l\u00bb \u00a7r\u00a7b1 Deaths\\n") &&
            take(u8"   \u00a7l\u00bb \u00a7r\u00a7b") && number(c[4]) && take(" Mystery Chests\\n") &&
            take(u8"   \u00a7l\u00bb \u00a7r\u00a7b") && number(c[5]) &&
            take(u8" Ores Mined\\n\\n\u00a7fYou are now spectating the game.") &&
            take(R"(","title":")") && take(u8"\u00a75\u00a7lGame Overview") &&
            take(R"(","type":"form"})") && raw.empty();
    }

    inline bool ReadResult(uintptr_t owner, size_t idOffset, size_t textOffset, Result& result)
    {
        screens::Name text{};
        uintptr_t data = 0;
        char buffer[768];
        if (!profile::Field(owner, idOffset, result.id) || !profile::Field(owner, textOffset, text) ||
            text.size < 320 || text.size >= sizeof(buffer) || text.capacity < text.size) return false;
        std::memcpy(&data, text.storage, sizeof(data));
        return screens::Read(data, buffer, text.size + 1) && !buffer[text.size] && Parse({buffer, text.size}, result);
    }

    // Only equality tokens from an independently checked session survive the
    // callback. They are never dereferenced or used to recover an owner.
    struct Session
    {
        uintptr_t handler, guard, connection, registration;
        uint16_t attempt;
        Host host;
        uintptr_t queueOwner = 0, queueGuard = 0;

        bool operator==(const Session& b) const
        {
            return handler == b.handler && guard == b.guard && connection == b.connection &&
                registration == b.registration && attempt == b.attempt && host == b.host &&
                queueOwner == b.queueOwner && queueGuard == b.queueGuard;
        }
    };

    enum class Phase { Idle, Subtitle, Pair, Opening, Waiting, Retired };
    struct Round
    {
        Phase phase = Phase::Idle;
        Session session{};
        Result result{};
        unsigned revision = 0, delay = 0;
        uint64_t generation = 0, subtitle = 0, received = 0, last = 0;
        uintptr_t controller = 0;

        bool Pending() const { return phase != Phase::Idle && phase != Phase::Retired; }
        void Retire() { phase = Phase::Retired; result = {}; controller = 0; session = {}; }
        void Transition()
        {
            const auto next = generation + 1;
            *this = {};
            generation = next;
        }
        void Start(const Session& current, unsigned key, unsigned seconds, uint64_t now)
        {
            if (phase != Phase::Idle || !key || seconds > kMaxDelaySeconds) { Retire(); return; }
            phase = Phase::Subtitle;
            session = current;
            revision = key;
            delay = seconds;
            last = subtitle = now;
        }
        bool Continue(const Session& current, unsigned key, uint64_t now)
        {
            if (!Pending()) return false;
            if (!(current == session) || key != revision || now < last || now - last > kDispatchWindowMs ||
                (phase == Phase::Subtitle && now - subtitle > 250) ||
                (phase == Phase::Pair && now - subtitle > 5000) ||
                (phase == Phase::Opening && now - received > 500) ||
                (phase == Phase::Waiting && now - received > delay * 1000ULL + kDispatchWindowMs))
            {
                Retire();
                return false;
            }
            last = now;
            return true;
        }
        bool Offer(const Result& offer, uint64_t now)
        {
            if (phase != Phase::Pair || now - subtitle < 2500 || now - subtitle > 5000)
            {
                Retire();
                return false;
            }
            received = now;
            result = offer;
            phase = Phase::Opening;
            return true;
        }
        bool Due(uintptr_t active, uint64_t now)
        {
            if (!active || (phase != Phase::Opening && phase != Phase::Waiting) ||
                (controller && active != controller)) { Retire(); return false; }
            controller = active;
            phase = Phase::Waiting;
            return now - received >= delay * 1000ULL;
        }
    };

    struct Screen
    {
        uintptr_t controller = 0, owner = 0;

        // Minecraft appends the scene before publishing its new stack
        // count and initializing the form. Only observe that exact pending
        // push. Never select until the ordinary stable stack check passes.
        bool opening = false;
        enum class Check { Stack, Scene, Controller, Model, State, Template, Identity, Ready };
        Check check = Check::Stack;

        bool Read(uintptr_t client, const Result& expected, bool allowPush = false)
        {
            uintptr_t local = 0, shared = 0;
            screens::StackHeader stack{};
            screens::SceneEntry top{};
            screens::SceneState scene;
            uint32_t count = 0;
            uint8_t present = 0, closing = 1;
            uint16_t flags = 0;
            uintptr_t sender = 0, model = 0;
            Result current;
            using profile::Field;
            check = Check::Stack;
            if (!screens::Client(client, local, shared) ||
                screens::ReadStack(shared, true) != screens::State::Gameplay) return false;
            opening = !screens::Stack(local, stack, count);
            if (opening && (!allowPush || !screens::StackIdentity(local, stack) ||
                !Field(local, screens::kStackCountOffset, count) || count >= screens::kMaxScenes ||
                !stack.begin || (stack.begin & 7) || stack.end < stack.begin || stack.end > stack.capacity ||
                stack.capacity - stack.begin > screens::kMaxScenes * sizeof(top) ||
                stack.end - stack.begin != (count + 1) * sizeof(top))) return false;
            check = Check::Scene;
            if (!count || !screens::Read(stack.end - sizeof(top), top) ||
                !screens::Scene(top.scene, scene) || scene.transitioning ||
                std::string_view(scene.text.data()) != "third_party_server_screen") return false;
            check = Check::Controller;
            if (!Field(scene.view, 0x40, controller) || !Field(scene.view, 0x48, owner) ||
                !screens::Type(controller, 0x1055AF50) || owner != controller - 16 ||
                !screens::Type(owner, 0x10339A40)) return false;
            check = Check::Model;
            if (!Field(controller, 0xBF0, sender) || !screens::Type(sender, 0x103EE650) ||
                !Field(controller, 0xDA0, model) || !screens::Type(model, 0x1055CD70)) return false;
            check = Check::State;
            if (!Field(controller, 0xD84, present) || present != 1 ||
                !Field(controller, 0xD90, flags) || (flags != 1 && (!opening || flags)) ||
                !Field(controller, 0xC90, closing) || closing) return false;
            check = Check::Template;
            if (!ReadResult(controller, 0xD80, 0xD60, current)) return false;
            check = Check::Identity;
            if (!(current == expected)) return false;
            check = Check::Ready;
            return true;
        }

        // Independently check the mapping used by Minecraft's registered
        // handler. The const lookups cannot insert missing members.
        bool Mapped(uintptr_t base) const
        {
            const auto lookup = reinterpret_cast<uintptr_t(*)(uintptr_t, const char*)>(base + kLookupRva);
            const auto element = reinterpret_cast<uintptr_t(*)(uintptr_t, unsigned)>(base + kElementRva);
            uintptr_t model = 0, array = 0, begin = 0, end = 0;
            uint8_t type = 0;
            using profile::Field;
            if (!Field(controller, 0xDA0, model) || !screens::Type(model, 0x1055CD70)) return false;
            const auto buttons = lookup(model + 0x18, "buttons");
            if (!Field(buttons, 8, type) || type != 6 || !Field(buttons, 0, array) ||
                !Field(array, 0, begin) || !Field(array, 8, end) || !begin || end - begin != 4 * sizeof(uintptr_t))
                return false;
            constexpr char label[] = u8"\u00a72\u00a7lNew Game";
            for (unsigned i = 0; i < 4; ++i)
            {
                const auto button = element(buttons, i);
                if (!Field(button, 8, type) || type != 7) return false;
                const auto index = lookup(button, "option_index");
                uint64_t value = 0;
                if (!Field(index, 8, type) || type != 2 || !Field(index, 0, value) || value != i) return false;
                const auto text = lookup(button, "text");
                uintptr_t storage = 0, data = 0;
                char actual[sizeof(label)];
                if (!Field(text, 8, type) || type != 4 || !Field(text, 0, storage) || !Field(storage, 0, data) ||
                    !screens::Read(data, actual, sizeof(actual)) ||
                    (std::memcmp(label, actual, sizeof(actual)) == 0) != (i == 1)) return false;
            }
            return true;
        }
    };

    // The view holds a shared owner on the UI thread. Pin that same inline
    // control block for the synchronous selection, including reentrant close.
    struct Pin
    {
        uintptr_t owner = 0;
        Pin() = default;
        Pin(const Pin&) = delete;
        bool Acquire(uintptr_t address)
        {
            LONG count = 0;
            MEMORY_BASIC_INFORMATION memory{};
            if (owner || !address || (address & 7) || address > UINTPTR_MAX - 16 ||
                !VirtualQuery(reinterpret_cast<void*>(address), &memory, sizeof(memory)) ||
                memory.State != MEM_COMMIT || memory.Protect != PAGE_READWRITE ||
                address + 16 > reinterpret_cast<uintptr_t>(memory.BaseAddress) + memory.RegionSize ||
                !profile::Field(address, 8, count) || count <= 0 || count >= 1024 ||
                InterlockedCompareExchange(reinterpret_cast<LONG*>(address + 8), count + 1, count) != count)
                return false;
            owner = address;
            return true;
        }
        ~Pin()
        {
            if (owner && !InterlockedDecrement(reinterpret_cast<LONG*>(owner + 8)))
            {
                reinterpret_cast<void(*)(uintptr_t)>(screens::moduleBase + kDestroyControllerRva)(owner);
                if (!InterlockedDecrement(reinterpret_cast<LONG*>(owner + 12)))
                    reinterpret_cast<void(*)(uintptr_t)>(screens::moduleBase + kDeleteOwnerRva)(owner);
            }
        }
    };

    // Stack-scoped arguments for this controller's collection handler only.
    // Minecraft owns the conversion to option_index, response and dismissal.
    inline bool SelectNewGame(uintptr_t base, const Screen& screen)
    {
        struct Context
        {
            uintptr_t reserved = 0;
            uint64_t object[2]{};
            ~Context() { reinterpret_cast<void(*)(void*)>(screens::moduleBase + kDestroyRva)(object); }
        } context;
        auto* index = reinterpret_cast<void*(*)(void*, const char*)>(base + kMemberRva)(
            context.object, "#collection_index");
        if (!index) return false;
        reinterpret_cast<void*(*)(void*, int)>(base + kIntegerRva)(index, 1);
        const uintptr_t callback[] = {base + 0x1055CE10, screen.controller};
        const auto* argument = &context;
        const auto invoke = reinterpret_cast<int(*)(const uintptr_t*, const Context**)>(base + kSelectRva);
        uint8_t sent = 0, closing = 0;
        return invoke(callback, &argument) == 16 && profile::Field(screen.controller, 0xD91, sent) && sent == 1 &&
            profile::Field(screen.controller, 0xC90, closing) && closing == 1;
    }
}
