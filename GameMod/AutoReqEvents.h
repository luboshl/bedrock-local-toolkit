#pragma once

#include "AutoReqOverview.h"

namespace autoreq::events
{
    // Private to Auto RQ. No packet or string is exposed to another feature.
    enum class Kind { Dimension, GameType, Objective, Title, Respawn, Death, Transfer, Form };
    struct Route
    {
        Kind kind;
        uintptr_t dispatcher, table, entry, slot, handler, packet, getter;
        unsigned char id;
    };
    constexpr Route routes[] = {
        {Kind::Dimension, 0x13922000, 0x103E4D00, 0x2BBBF30, 0x5D0, 0x3F1EEB0, 0x10597960, 0x6F158D0, 61},
        {Kind::GameType, 0x13922008, 0x103E4D10, 0x2BBBF50, 0x768, 0x79FF410, 0x10588110, 0x6AE22F0, 62},
        {Kind::Objective, 0x13922170, 0x103E4FE0, 0x2BBC550, 0x430, 0x7A18EA0, 0x1033B5F0, 0x1F566F0, 107},
        {Kind::Title, 0x13922148, 0x103E4F90, 0x2BBC4B0, 0x460, 0x7A16500, 0x10588350, 0x6AF97A0, 88},
        {Kind::Respawn, 0x13921EA0, 0x103E4A40, 0x2BBB770, 0x3A0, 0x79FA8C0, 0x1058DF10, 0x6CC8600, 45},
        {Kind::Death, 0x13922368, 0x103E53D0, 0x2BBCD90, 0x230, 0x7A1EAB0, 0x10450AA0, 0x436A7E0, 189},
        {Kind::Transfer, 0x13922138, 0x103E4F70, 0x2BBC470, 0x478, 0x7A0F870, 0x1052B280, 0x60ABB10, 85},
        {Kind::Form, 0x139221D0, 0x103E50A0, 0x2BBC730, 0x420, 0x7A15410, 0x103E6FF0, 0x136A5B0, 100},
    };

    inline bool Matches(uintptr_t base, const Route& route)
    {
        unsigned char code[] = {0x4C,0x89,0xC1,0x4D,0x8B,0x01,0x48,0x8B,0x01,0x48,0x8B,0x80,
            0,0,0,0,0x4C,0x8B,0x0D,0,0,0,0,0x49,0xFF,0xE1};
        const auto displacement = static_cast<uint32_t>(0x10CEFD40 - route.entry - 23);
        std::memcpy(code + 12, &route.slot, 4);
        std::memcpy(code + 19, &displacement, 4);
        const unsigned char id[] = {0xB8,route.id,0,0,0,0xC3};
        return screens::Type(base + route.dispatcher, route.table) &&
            screens::Slot(base, route.table, 8, route.entry) &&
            screens::Slot(base, profile::kHandlerTableRva, route.slot, route.handler) &&
            screens::Slot(base, route.packet, 8, route.getter) &&
            screens::Code(base, route.getter, id) && screens::Code(base, route.entry, code);
    }

    struct Delivery
    {
        uintptr_t caller, dispatcher, peer, handler, shared;

        bool From(const profile::Handler& active) const
        {
            uint32_t transport = 0;
            uint8_t tag = 0;
            uint64_t id = 0;
            return caller == screens::moduleBase + 0x2B932ED && handler && handler == active.handler &&
                profile::Field(peer, 0xA8, transport) && transport == 3 &&
                profile::Field(peer, 0x10, tag) && tag == 1 && tag == active.kind &&
                profile::Field(peer, 0, id) && id && id == active.first;
        }
    };

    enum class Signal
    {
        Rejected, Dimension, Survival, Creative, Adventure, Spectator, OtherType,
        Objective, Title, Subtitle, Respawn, Death, Transfer, Form, Ignored
    };

    // The receive call passes the shared owner by reference. Inspect its
    // pointee synchronously and never retain it or acquire a game reference.
    inline Signal Decode(const Route& route, const Delivery& delivery)
    {
        uintptr_t packet = 0, dispatcher = 0;
        if (delivery.dispatcher != screens::moduleBase + route.dispatcher ||
            !screens::Type(delivery.dispatcher, route.table) ||
            !screens::Read(delivery.shared, packet) || !screens::Type(packet, route.packet) ||
            !profile::Field(packet, 0x20, dispatcher) || dispatcher != delivery.dispatcher)
            return Signal::Rejected;
        uint32_t value = 0;
        switch (route.kind)
        {
        case Kind::Dimension: return Signal::Dimension;
        case Kind::GameType:
            if (!profile::Field(packet, 0x30, value)) return Signal::Rejected;
            switch (value)
            {
            case 0: return Signal::Survival;
            case 1: return Signal::Creative;
            case 2: return Signal::Adventure;
            case 6: return Signal::Spectator;
            default: return Signal::OtherType;
            }
        case Kind::Objective: return Signal::Objective;
        case Kind::Title:
            if (!profile::Field(packet, 0x30, value)) return Signal::Rejected;
            return value == 2 ? Signal::Title : value == 3 ? Signal::Subtitle : Signal::Ignored;
        case Kind::Respawn: return Signal::Respawn;
        case Kind::Death: return Signal::Death;
        case Kind::Transfer: return Signal::Transfer;
        case Kind::Form: return Signal::Form;
        }
        return Signal::Rejected;
    }

    struct Identity
    {
        autoreq::profile::Connection connection;
        autoreq::profile::Handler handler;
        autoreq::profile::QueueSample queue;

        bool Read(uintptr_t client, uintptr_t game)
        {
            using namespace autoreq::profile;
            return Connected(client, game, connection) && !connection.local &&
                Sample(client, handler, true) == Evidence::SessionMatched;
        }

        autoreq::overview::Session Token() const
        {
            return {handler.handler, handler.sessionGuard, handler.session, handler.registration,
                connection.attempt, handler.signalling, queue.ownerGuard, queue.guard};
        }

        bool Same(uintptr_t client, uintptr_t game) const
        {
            Identity after;
            return after.Read(client, game) && handler.Same(after.handler) &&
                connection.attempt == after.connection.attempt &&
                after.queue.Read(game) && queue.Same(after.queue);
        }
    };

    template<typename Read>
    Signal Observe(uintptr_t client, uintptr_t game, const Delivery& delivery, Identity& source, Read read)
    {
        if (!source.Read(client, game) || !delivery.From(source.handler) || !source.queue.Read(game))
            return Signal::Rejected;
        const auto signal = read();
        return source.Same(client, game) && delivery.From(source.handler) ? signal : Signal::Rejected;
    }
}
