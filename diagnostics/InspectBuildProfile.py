"""Read-only comparison of the toolkit's static profiles with an installed PE.

Usage: python diagnostics/InspectBuildProfile.py "C:/XboxGames/Minecraft for Windows/Content/Minecraft.Windows.exe"
Uses only the Python standard library. Never opens a process or modifies files.
"""
import argparse
import json
from pathlib import Path
import re
import struct


REFERENCE_BUILD = "1.26.7101.0"
REFERENCE_IDENTITY = (0x8664, 0x6B1C57C1, 0x149EE000)


def auto_req_evidence(check, image_base, client_table, constants, arrays):
    """Compare lifecycle and request-path evidence. Never enable a live binding."""
    for key, expected in arrays.items():
        check("Auto RQ " + key, constants[key.removesuffix("Bytes") + "Rva"], expected)
    for slot, method in ((0xAB0, "kSuccessMethodRva"), (0x20, "kCancelMethodRva"),
                         (0x18, "kConnectMethodRva")):
        check("Auto RQ " + method, client_table + slot, struct.pack("<Q", image_base + constants[method]))
    check("Auto RQ local launcher", constants["kLocalTableRva"] + 8,
          struct.pack("<Q", image_base + constants["kLocalMethodRva"]))
    for slot, method in ((0x10, "kHandlerMethodRva"), (0x78, "kHandlerReadyRva"),
                         (0x98, "kHandlerEventRva")):
        check("Auto RQ " + method, constants["kHandlerTableRva"] + slot, struct.pack("<Q", image_base + constants[method]))
    for label, slot, method in (
            ("game getter", client_table + 0x1C8, 0x281020),
            ("queue owner getter", 0x10346FC0 + 0x400, 0x1246090),
            ("queue handler", constants["kHandlerTableRva"] + 0xB8, 0x7A11890),
            ("queue dispatcher", 0x103E5780 + 8, 0x2BBD5B0),
            ("queue owner", 0x103DD7E0, 0x2A6C280),
            ("queue model", 0x103DE3F0, 0x2A520F0),
            ("command provider", 0x103CB010 + 8, 0x27095F0),
            ("command service", 0x103CB030, 0x27548C0),
            ("level condition", 0x10483270 + 0x9E8, 0x2B49F30),
            ("level sender", 0x10483270 + 0xA40, 0x2B4A210),
            ("output dispatcher", 0x103E4E30 + 8, 0x2BBC1F0),
            ("output handler", constants["kHandlerTableRva"] + 0x530, 0x79F6A80),
            ("title dispatcher", 0x103E4F90 + 8, 0x2BBC4B0),
            ("title handler", constants["kHandlerTableRva"] + 0x460, 0x7A16500)):
        check("Auto RQ " + label, slot, struct.pack("<Q", image_base + method))
    queue_cases = (0x7A11D18, 0x7A11E2E, 0x7A11D0A) + (0x7A11B88,) * 6
    check("Auto RQ matchmaking transitions", 0x105DF0AC,
          struct.pack("<9i", *(case - 0x105DF0AC for case in queue_cases)))
    check("Auto RQ queue packet name", 0x10840359, b"ClientboundMatchmakingStatePacket\0")
    check("Auto RQ queue packet ID", 0x897F140, bytes.fromhex("b8 61 01 00 00 c3"))
    check("Auto RQ queue packet getters", 0x10622A38,
          struct.pack("<QQ", image_base + 0x897F140, image_base + 0x897F150))
    check("Auto RQ wrapper", constants["kWrapperTableRva"] + 0x88, struct.pack("<Q", image_base + 0x2AEE7E0))
    check("Auto RQ descriptor", constants["kConnectorTableRva"] + 0x18,
          struct.pack("<Q", image_base + constants["kDescriptorGetterRva"]))
    check("Auto RQ connect", constants["kConnectorTableRva"] + 0x58, struct.pack("<Q", image_base + 0x2B78B70))
    for slot, method in ((0x20, 0x299CA50), (0x38, 0x299F210), (0x40, 0x299F460)):
        check(f"Auto RQ transport slot {slot}", constants["kTransportTableRva"] + slot,
              struct.pack("<Q", image_base + method))
    check("Auto RQ HTTP signalling", constants["kSignalTableRva"] + 8, struct.pack("<Q", image_base + 0xE65E10))
    check("Auto RQ transport", constants["kHandlerTableRva"] + 0x28, struct.pack("<Q", image_base + 0x7A1F010))
    for name, rva in (("onConnectingResultSuccess", 0x1084CD6D), ("onConnectingResultCanceled", 0x10926ACE),
                      ("virtual ClientNetworkHandler::handle", 0x108FE9C4), ("<nethernet>{}", 0x10804A60),
                      ("{0:04x}-{1:04x}-{2:04x}-{3:04x}", 0x10809499),
                      ("{:08x}-{:04x}-{:04x}-{:04x}-{:08x}{:04x}", 0x10809470),
                      ("onStartLocalServer", 0x10871C7A), ("StartingLocalServer", 0x10871C8D),
                      ("onConnectingLocalServer", 0x10871CA1),
                      ("onDisconnected", 0x1091F845)):
        check("Auto RQ " + name, rva, name.encode() + b"\0")

    # These are investigation landmarks only. Both native UI paths converge
    # on the command processor. Neither returns its local invocation UUID.
    for name, site, target in (("transport URL candidates", 0xE390D3, 0x4589930),
                               ("join descriptor move", 0x123C1E7, 0x99EFE0),
                               ("resolver result copy", 0x126568E, 0x100F1F20),
                               ("join verifier factory", 0x126580A, 0x2AEC3A0),
                               ("join continuation", 0x1265C71, 0x123D5A0),
                               ("transfer destination", 0x7A0FF8B, 0xA475D0),
                               ("text factory", 0x2B977BC, 0x60A0120),
                               ("stack text construction", 0x275F0DA, 0x60A35B0),
                               ("system display", 0x79F79CE, 0x1C39A20),
                               ("local command display", 0x772DE5C, 0x1C39A20),
                               ("local origin display", 0x772E18B, 0x1C39A20),
                               ("UI command", 0x1686287, 0x772D4E0),
                               ("macro command", 0x2108C0F, 0x772D4E0),
                               ("invocation creation", 0x772DF97, 0x1DEECF0),
                               ("command context", 0x772E33E, 0x2714C80),
                               ("command processor", 0x2714CD3, 0x27062D0),
                               ("request payload", 0x270641B, 0x89B64D0),
                               ("request construction", 0x2706429, 0x89B2790),
                               ("request command cleanup", 0x27064AE, 0x100E0EC0),
                               ("local output", 0x2706821, 0x2715120),
                               ("local output fallback", 0x27069B7, 0x2715120),
                               ("output construction", 0x27152B5, 0x89AFDA0)):
        check("Auto RQ " + name, site, b"\xe8" + struct.pack("<i", target - site - 5))
    # The type-6 branch is distinct before display. The client handler
    # itself doesn't retain its second argument through the switch.
    for name, site, expected in (
            ("text dispatcher registration", 0x2B977C1, "48 8d 05 90 a6 d8 10 48 89 47 30"),
            ("stack text call", 0x275F263, "48 8b 41 10 48 83 c1 10 48 8b 80 c8 07 00 00 4c 8d 45 b0 48 89 f2"),
            ("command UI guard", 0x1686249, "48 8b 48 50 48 85 c9 74 08 f0 ff 41 08 48 8b 58 50 48 8b 48 48"),
            ("instance guard", 0x1241295, "48 8b 47 10 48 85 c0 74 51 f0 ff 40 08 48 8b 72 08 0f 10 47 08"),
            ("command input move", 0x772DD04, "0f 10 06 0f 10 4e 10 0f 29 8d 90 00 00 00 0f 29 85 80 00 00 00 48 c7 46 10 00 00 00 00"),
            ("request provider", 0x27063BD, "48 8b 4b 08 48 8b 01 48 8b 40 08 ff 15 72 99 5e 0e"),
            ("output origin type", 0x276D4F1, "0f b6 02 83 f8 05 74 08 85 c0 0f 85 bf 03 00 00"),
            ("command guard release", 0x772E9FF, "49 8b 7e 08 41 0f 11 06 48 85 ff 74 67 f0 ff 4f 08"),
            ("command status return", 0x772EA73, "89 f0 48 81 c4 80 01 00 00 5b 5f 5e 41 5c 41 5e 41 5f 5d c3"),
            ("command origin release", 0x2714CD9, "48 8b 4d d8 48 85 c9 74 11 48 8b 01 48 8b 00 ba 01 00 00 00 ff 15 4d b0 5d 0e"),
            ("title type", 0x7A1658C, "8b 46 30 8d 48 fa 83 f9 03 72 4b 83 c0 fe 83 f8 02 0f 87 d5 01 00 00 4c 8d 4e 38"),
            ("text variant", 0x79F6D46, "41 0f b6 80 e8 00 00 00 3c ff 0f 84 a9 10 00 00"),
            ("text type", 0x79F6D5C, "4d 8d a8 a0 00 00 00 41 80 b8 a0 00 00 00 01"),
            ("text translation", 0x79F6DC4, "c6 46 11 01 80 7e 30 00"),
            ("text metadata", 0x79F71A8, "4c 8d 76 58 48 8d 5e 38"),
            ("text dispatch", 0x79F7208, "41 0f b6 4d 00 48 83 f9 0b 0f 87 64 0a 00 00 "
             "48 8d 15 ce 7d be 08 48 63 0c 8a 48 01 d1 ff e1"),
            ("transfer reload", 0x7A0F896, "4c 89 c6 48 89 cb 41 80 78 52 00"),
            ("transfer address", 0x7A0FD16, "4c 8d 66 30"),
            ("transfer port", 0x7A0FF4C, "66 44 8b 6e 50"),
            ("owned origin move", 0x2714CA1, "49 8b 08 4c 89 45 f0 49 c7 00 00 00 00 00"),
            ("sender result", 0x270645B, "8b 05 4b 03 2d 11 89 06")):
        check("Auto RQ " + name, site, bytes.fromhex(expected))
    check("Auto RQ guarded client instance", client_table + 0x468, struct.pack("<Q", image_base + 0x1241270))
    check("Auto RQ text dispatcher", 0x103E4998, struct.pack("<Q", image_base + 0x2BBB620))
    check("Auto RQ system case", 0x105DEFEC + 6 * 4, struct.pack("<i", 0x79F795F - 0x105DEFEC))
    check("Auto RQ text handler", constants["kHandlerTableRva"] + 0x7C8, struct.pack("<Q", image_base + 0x79F6D20))
    check("Auto RQ transfer handler", constants["kHandlerTableRva"] + 0x478, struct.pack("<Q", image_base + 0x7A0F870))
    check("Auto RQ managed chat guard", 0x79F86EF, bytes.fromhex("c6 47 11 01 48 8d 77 50"))
    check("Auto RQ request handoff", 0x2706443, bytes.fromhex(
        "48 8b 08 4c 8b 41 10 48 8d 55 38 48 89 c1 4c 89 c0 ff 15 e6 98 5e 0e"))
    for name, constructor, table, getter, name_getter, packet_id, literal in (
            ("TextPacket", 0x60A014A, 0x10372B90, 0x787A10, 0x60A03C0, 9, 0x1083F3C0),
            ("TransferPacket", 0x60AB64E, 0x1052B280, 0x60ABB10, 0x60ABB20, 85, 0x1083FD8C),
            ("SetTitlePacket", 0x6BE9E5A, 0x10588350, 0x6AF97A0, 0x6AF97B0, 88, 0x108406C7),
            ("CommandRequestPacket", 0x89B27D1, 0x103CBB30, 0x89B29D0, 0x89B29E0, 77, 0x1083F5AF),
            ("CommandOutputPacket", 0x89AFDE3, 0x103CBAA0, 0x89B0150, 0x89B0160, 79, 0x1083F3CB)):
        check(name + " constructor", constructor, b"\x48\x8d\x05" + struct.pack("<i", table - constructor - 7))
        check(name + " getters", table + 8, struct.pack("<QQ", image_base + getter, image_base + name_getter))
        check(name + " ID", getter, b"\xb8" + struct.pack("<I", packet_id) + b"\xc3")
        check(name + " name reference", name_getter + 3, b"\x48\x8d\x0d" + struct.pack("<i", literal - name_getter - 10))
        check(name + " name", literal, name.encode() + b"\0")


def inspect(path, compare_reference=False):
    data = Path(path).read_bytes()
    if data[:2] != b"MZ":
        raise ValueError("Invalid DOS signature")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("Invalid PE signature")
    machine, count, timestamp = struct.unpack_from("<HHI", data, pe + 4)
    optional = pe + 24
    image_size = struct.unpack_from("<I", data, optional + 56)[0]
    if machine != 0x8664 or struct.unpack_from("<H", data, optional)[0] != 0x20B:
        raise ValueError("Expected an x64 PE32+ image")
    identity_matches = (machine, timestamp, image_size) == REFERENCE_IDENTITY
    result = {"build": REFERENCE_BUILD if identity_matches else None,
              "referenceBuild": REFERENCE_BUILD, "identityMatches": identity_matches,
              "peTimestamp": f"0x{timestamp:08X}", "sizeOfImage": f"0x{image_size:08X}",
              "checks": [], "portedProfilesMatch": False}
    if not identity_matches and not compare_reference:
        result["scope"] = "Unsupported PE identity. Static profile checks were skipped."
        return result
    image_base = struct.unpack_from("<Q", data, optional + 24)[0]
    table = optional + struct.unpack_from("<H", data, pe + 20)[0]
    sections = [struct.unpack_from("<8sIIIIIIHHI", data, table + i * 40)
                for i in range(count)]

    def read(rva, size):
        for _, virtual_size, start, raw_size, raw, *_ in sections:
            if start <= rva and rva + size <= start + min(virtual_size, raw_size):
                chunk = data[raw + rva - start:raw + rva - start + size]
                if len(chunk) == size:
                    return chunk
        return None

    root = Path(__file__).resolve().parents[1]
    checks = result["checks"]

    def check(name, rva, expected):
        checks.append({"name": name, "rva": hex(rva), "size": len(expected),
                       "matches": read(rva, len(expected)) == expected})

    def source(name):
        text = (root / "GameMod" / name).read_text()
        constants = {key: int(value, 16) for key, value in re.findall(
            r"constexpr uintptr_t (k\w+) = (0x[0-9A-Fa-f]+);", text)}
        for key, base, sign, offset in re.findall(
                r"constexpr uintptr_t (k\w+) = (k\w+) ([+-]) (\d+);", text):
            constants[key] = constants[base] + int(sign + offset)
        arrays = {key: bytes(int(value.strip(), 0) for value in body.split(",") if value.strip())
                  for key, body in re.findall(
                      r"constexpr (?:unsigned char|std::array<unsigned char, \d+>) (\w+)(?:\[\])?\s*=?\s*\{(.*?)\};",
                      text, re.S)}
        return constants, arrays

    # The live search still needs unique named objects. Here we can independently
    # check that the discovery vtables point at the expected native methods.
    fov, _ = source("FovDiscovery.h")
    nametag, _ = source("Nametag.h")
    for label, table, method in (("Options", fov["kOptionsVtableRva"], 0x38EB650),
                                  ("FOV wrapper", fov["kValueVtableRva"], 0x1740CE0),
                                  ("Perspective wrapper", nametag["kEnumVtableRva"], 0x1741140)):
        check(f"{label} binding", table, struct.pack("<Q", image_base + method))

    constants, arrays = source("ScreenInputProfile.h")
    for key, expected in arrays.items():
        check(key, constants[key.removesuffix("Bytes") + "Rva"], expected)
    for owner, slot, method in (("Client", 0x660, "ClientStack"), ("Game", 0x3C8, "GameStack"),
                                ("Stack", 0x1A8, "TopScene"), ("Scene", 0x1D0, "SceneName"),
                                ("Scene", 0x288, "Transition"), ("Background", 0x1B8, "BackgroundName"),
                                ("Background", 0x118, "False"), ("Background", 0x230, "False"),
                                ("Background", 0x288, "False")):
        check(f"{owner} slot {slot:#x}", constants[f"k{owner}VtableRva"] + slot,
              struct.pack("<Q", image_base + constants[f"k{method}Rva"]))
    check("Background name", constants["kBackgroundNameStringRva"], b"cubemap_background_screen\0")
    if identity_matches:
        start = len(checks)
        auto_req_evidence(check, image_base, constants["kClientVtableRva"], *source("AutoReqProfile.h"))
        result["autoReq"] = {
            "staticEvidenceMatches": all(item["matches"] for item in checks[start:]),
            "liveBindingAvailable": False,
            "missing": ["verified server-only event source",
                        "match result and transition source", "owned request binding"],
        }
    def code_contexts(header, feature, matcher):
        constants, arrays = source(header)
        source_text = (root / "GameMod" / header).read_text()
        pattern = (rf"{matcher}\((?:base, )?(0x[0-9A-Fa-f]+|k\w+)"
                   r"(?: - (?:sizeof\((\w+)\)|(\d+)))?, (\w+)\)")
        for address, size_of, offset, name in re.findall(pattern, source_text):
            rva = int(address, 16) if address.startswith("0x") else constants[address]
            if offset:
                rva -= int(offset)
            elif size_of:
                rva -= len(arrays[size_of])
            check(f"{feature} {name}", rva, arrays[name])
        return constants, arrays

    constants, arrays = code_contexts("CameraRotationProfile.h", "Camera smoothing", "check")
    check("Camera smoothing call", constants["kCallRva"], arrays["kCall"])
    site = constants["kCallRva"]
    check("Camera call destination", site, b"\xe8" + struct.pack("<i", constants["kTargetRva"] - site - 5))
    code_contexts("ClientMenuProfile.h", "Client Menu", "Matches")
    check("Client Menu crosshair vtable slot", 0x1078C570, struct.pack("<Q", image_base + 0xE66EE90))
    check("Client Menu crosshair texture", 0x108701BB, b"textures/ui/cross_hair\0")
    constants, arrays = source("FpsProfile.h")
    check("FPS update entry", constants["kMinecraftGameUpdateRva"], arrays["kMinecraftGameUpdateEntry"])
    caller = constants["kUpdateCallerRva"]
    check("FPS caller", caller, arrays["kUpdateCaller"])
    check("FPS call destination", caller + 3,
          b"\xe8" + struct.pack("<i", constants["kMinecraftGameUpdateRva"] - (caller + 8)))
    constants, arrays = source("FullBrightProfile.h")
    for label in ("Producer", "Consumer"):
        check("Full Bright " + label, constants[f"k{label}Rva"], arrays[f"k{label}Bytes"])
    check("Full Bright patch", constants["kPatchRva"], arrays["kOriginal"])
    check("Mouse wheel consumer", 0xB4CDA0, bytes.fromhex("55 56 57 48 83 ec 60 48 8d 6c 24 60 0f 29 75 f0"))
    check("Mouse event consumer", 0xF4A630, bytes.fromhex("41 57 41 56 41 55 41 54 56 57 55 53 48 83 ec 48"))
    check("Mouse event data parameter", 0xF4A64B, bytes.fromhex("44 8b b4 24 c8 00 00 00"))
    check("Mouse event flag parameter", 0xF4A66E, bytes.fromhex("0f b6 84 24 d0 00 00 00"))
    check("Wheel delta", 0x8E5C11, bytes.fromhex("8b 9d 20 01 00 00 48 8b 85 e8 00 00 00 2b 58 40 66 85 db"))
    for site, target in ((0x8E5C8E, 0xB4CDA0), (0x8E5CCF, 0xF4A630)):
        check("Mouse call", site, b"\xe8" + struct.pack("<i", target - site - 5))
    from InspectAlwaysDay import profile
    function, expected, callers, extra, _ = profile()
    check("Always day function", function, expected)
    check("Always day cycle constant", 0x10384090, struct.pack("<f", 24000.0))
    check("Always day phase constant", 0x10460318, struct.pack("<f", -0.25))
    check("Always day cloud uniform name", 0x1086F664, b"CloudColor\0")
    constants, arrays = source("AlwaysDayProfile.h")
    for label in ("Stars", "Cloud", "Celestial"):
        check(f"Always day {label} patch", constants[f"k{label}PatchRva"], arrays[f"k{label}Original"])
    for context, ret, expected in callers:
        check("Always day caller", context, expected)
        checks.append({"name": "Always day return boundary", "rva": hex(ret),
                       "matches": read(ret - 6, 2) == b"\xff\x15" or read(ret - 5, 1) == b"\xe8"})
    for name, rva, expected in extra:
        check("Always day " + name, rva, expected)
    constants, arrays = source("NametagHudProfile.h")
    pairs = {"kGateOriginal": "kGateRva", "kLoopExitOriginal": "kLoopExitRva",
             "kProducerFrame": "kProducerFrameRva", "kLocalPlayer": "kLocalPlayerRva",
             "kGateContext": "kGateContextRva", "kLoopExitContext": "kLoopExitContextRva",
             "kOtherLabels": "kOtherLabelsContextRva", "kCleanupContext": "kCleanupContextRva",
             "kGetterContext": "kGetterContextRva", "kNamesSource": "kNamesSourceRva",
             "kNamesMaskOriginal": "kNamesMaskRva", "kMetadataFrame": "kMetadataFrameRva",
             "kNamesMaskContext": "kNamesMaskContextRva",
             "kNamesGetter": "kNamesGetterRva",
             "kSplitNamesGetter": "kSplitNamesGetterRva"}
    for name, key in pairs.items():
        check("Nametag " + name, constants[key], arrays[name])
    for name in ("Getter", "NamesGetter", "SplitNamesGetter"):
        check("Nametag " + name + " binding", constants[f"k{name}SlotRva"],
              struct.pack("<Q", image_base + constants[f"k{name}Rva"]))
    constants, arrays = source("NametagProfile.h")
    for label, key in (("own gate context", "kOwnContext"),
                       ("depth argument context", "kDepthContext"),
                       ("depth actor source", "kDepthActorSource"),
                       ("depth consumer call", "kDepthCallContext"),
                       ("material selector", "kMaterialSelector"),
                       ("name cache gate", "kRefreshGate"),
                       ("live name source", "kRefreshSource"),
                       ("cached name source", "kRefreshCache"),
                       ("name cache keep path", "kRefreshSkip"),
                       ("name cache refresh path", "kRefreshCleanup"),
                       ("native name filter selection", "kRefreshFilter")):
        check("Nametag " + label, constants[key + "Rva"], arrays[key])
    result["portedProfilesMatch"] = identity_matches and all(item["matches"] for item in checks)
    if identity_matches:
        result["unportedFeatures"] = []
    result["scope"] = "Static instructions and bindings at reference addresses only."
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image")
    parser.add_argument("--compare-reference", action="store_true",
                        help="Also compare the reference addresses on an unrecognized x64 image. "
                             "An unrecognized image always exits with status 1.")
    args = parser.parse_args()
    try:
        result = inspect(args.image, args.compare_reference)
    except (OSError, ValueError, struct.error) as error:
        parser.exit(2, f"Could not inspect image: {error}\n")
    print(json.dumps(result, indent=2))
    raise SystemExit(0 if result["portedProfilesMatch"] else 1)
