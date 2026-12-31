# Tab List on Bedrock 1.26.7101.0 x64

This is static evidence from the installed game assets and PE (timestamp `0x6B1C57C1`, image size `0x149EE000`). Addresses below are RVAs, with field and vtable offsets in hexadecimal. The [static inspector](README.md) checks the bytes and bindings in [TabListProfile.h](../GameMod/TabListProfile.h). Recheck the UI bindings and the entire chain when updating the profile.

## From the pause menu to the level

1. In the packaged `data/gui/dist/hbui/index-*.js`, the social world tab consumes `vanilla.worldPlayersListQuery`, including `playersInMyWorld` and `localPlayerID`. The heading uses `vanilla.levelInfo.worldName`.
2. The native query constructor at `EDFAF40` references the query name and calls the model factory `1849890` at `EDFB716`. The refresh handler at `EDFD1B0` references `WorldPlayersListQuery::_handlePlayersRefreshed`. It reads the model at query +560 and its +D0/+D8 vector of 1C8-byte records.
3. Model refresh at `18729C0` uses `2F06360` to compare UUIDs. The rebuild at `1874920` obtains the provider at +320 and its UUID vector through slot +08. Slot +10 resolves an entry by UUID. The model handles the local identity separately. The call at `1874CBC` passes the resolved entry to `9529440`, which copies the UTF-8 username at entry +18 to record +78.
4. The provider constructor installs table `103F1220` at `2F05643` and calls `2F060C0` at `2F059C8`. It takes the level from player +200 and calls slot +A18. That getter (`2B4A060`) checks the holder at level +4D8 and its +08 lifetime flag, then returns the player map at level +4E0. The direct +9F8 getter (`2B49F50`) returns the same map.
5. The provider caches the map at +58. Slot +18 (`2F066D0`) reads map +10 for the count and traverses the list from the sentinel at map +08. Nodes carry next/previous pointers at +00/+08 and a 16-byte UUID at +10. The +10 lookup (`2F064B0`) returns node +20. The entry repeats the UUID at +08.
6. The native player list update at `3F1EF40` constructs entries through `3B14C50`, publishes them via `6AA5F20` and removes them via `6AA62B0`. Membership follows this map even when other objects still hold a player's skin. The module reads only the resulting level data. It installs no event or network hooks.

## Identity, title and faces

The verified screen client supplies the level owner through client +1E0, then +E0 (`79727F0`). Its +30 lifetime flag must match the level's +08 flag and its +40 pointer must lead to the expected level table. The client's +90 slot (`797A8D0`) exposes the local entity handle at +278. The native lookup at `3F1F012` checks the entity generation and uses the registry at +30. Component type `0B845379` uses 128-element pages, a stride of `0x250` bytes and UUID halves at +B8/+C0. Compare with `1874340` and the UUID comparison at `3F1F29D`. The renderer uses this UUID only for the cyan local name.

The level data getter at `2B47810` checks level +80 and returns +90. The title field at data +2B0 is identified by the `LevelName` load at `20C6CF1` and destination at `20C6D22`. Readers include `18A4DB2` and `953CF6D`. An empty name omits the heading. A server may supply a map name instead of its public brand. This value cannot establish server identity.

The entry's shared skin at +A0/+A8 comes from `3B14E29`. The first image in the serialized skin starts at +80. The constructor at `3583870` initializes format 4, with width and height stores at `3583E6C` and `3583E85`. The comparison at `35893E9` uses the length at +A8 and pixel pointer at +A0. The serializer at `E2CA30` independently ties image +04/+08 and +20/+28 to `SkinImageWidth`, `SkinImageHeight` and `SkinData`. The reader accepts four bytes per pixel at 64×32, 64×64, 128×64 or 128×128. It samples the classic RGBA head front (8,8), compositing the hat (40,8) at the corresponding scale. Missing or unsupported images leave blank space. Custom geometry may use different texture coordinates.

## Runtime boundaries and verification

[TabListSource.h](../GameMod/TabListSource.h) copies bounded data through the existing checked in-process reader. It checks linked-list consistency, duplicate UUIDs, UTF-8 strings and lifetime flags. It compares two copies and rechecks the owner and full count after each traversal, including when only the first 64 players fit. A membership change or inconsistent copy triggers one immediate retry in the same world. The worker replaces the displayed frame only after a coherent result. An owner or screen change, lost eligibility or a second failure hides the panel. This limits races without taking a game lock. The sanity limit is 4,096 entries. The reader copies display data for up to 64 players. No session data is written to disk.

The worker samples at intervals of at least 33 ms while held. It regenerates the bitmap only on relevant changes. The existing DXGI callback checks the foreground game, screen state, activation key and Alt before compositing. Release requires no further roster sample. No additional key capture, packet observation or game object writes are involved.

The native tests use a synthetic map, entity registry and skin bytes. The [offline scenes](../tests/visual/README.md) use invented names and faces. Verify the actual local and multiplayer roster against the pause list, including local-player inclusion, server-specific names and title, skin rendering, live joins and leaves, input routing, frame pacing, resize, focus and detach in a separate authorized game session.
