"""Check version mismatch reporting with a small x64 image fixture."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "diagnostics"))
from InspectBuildProfile import auto_req_evidence, inspect, pack_switcher_evidence


class BuildComparisonTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = Path(directory.name) / "fixture.exe"
        image = bytearray(0x600)
        image[:2] = b"MZ"
        struct.pack_into("<I", image, 0x3C, 0x80)
        image[0x80:0x84] = b"PE\0\0"
        struct.pack_into("<HHI", image, 0x84, 0x8664, 1, 0x6AFF85C6)
        struct.pack_into("<H", image, 0x94, 0xF0)
        struct.pack_into("<H", image, 0x98, 0x20B)
        struct.pack_into("<Q", image, 0xB0, 0x140000000)
        struct.pack_into("<I", image, 0xD0, 0x149C6000)
        # One matching data range lets us exercise a mixed comparison result.
        data = b"cubemap_background_screen\0"
        struct.pack_into("<8sIIII", image, 0x188, b".rdata", 0x400, 0x108AC500, 0x400, 0x200)
        image[0x274:0x274 + len(data)] = data
        self.path.write_bytes(image)

    def test_strict_check_stops_at_identity(self):
        result = inspect(self.path)
        self.assertFalse(result["identityMatches"])
        self.assertIsNone(result["build"])
        self.assertEqual(result["peTimestamp"], "0x6AFF85C6")
        self.assertEqual(result["sizeOfImage"], "0x149C6000")
        self.assertEqual(result["checks"], [])
        self.assertNotIn("autoReq", result)
        self.assertNotIn("packSwitcher", result)
        self.assertFalse(result["portedProfilesMatch"])

    def test_supported_identity_with_incomplete_profiles_fails(self):
        image = bytearray(self.path.read_bytes())
        struct.pack_into("<I", image, 0x88, 0x6B1C57C1)
        struct.pack_into("<I", image, 0xD0, 0x149EE000)
        self.path.write_bytes(image)
        result = inspect(self.path)
        self.assertEqual(result["build"], "1.26.7101.0")
        self.assertTrue(result["identityMatches"])
        self.assertFalse(result["portedProfilesMatch"])
        matches = {item["name"]: item["matches"] for item in result["checks"]}
        self.assertTrue(matches["Background name"])
        self.assertFalse(matches["FOV wrapper binding"])
        self.assertFalse(matches["Camera call destination"])
        self.assertFalse(result["autoReq"]["staticEvidenceMatches"])
        self.assertFalse(result["autoReq"]["liveBindingAvailable"])
        self.assertFalse(result["packSwitcher"]["staticEvidenceMatches"])

    def test_pack_evidence_rejects_missing_or_changed_instructions(self):
        # Independent samples from the retail image, including a branch target,
        # a separate output, and a wait that can skip the queue entirely.
        samples = {
            0x2DE2B91: bytes.fromhex("48 8b 03 48 8b 88 78 03 00 00 48 63 49 04 48 85 c9 78 cc"),
            0x2DE2BA4: bytes.fromhex("48 8b 90 10 03 00 00 4c 8b 80 18 03 00 00 49 29 d0 49 c1 e8 03 45 69 c8 39 8e e3 38"),
            0x2DE2BC0: bytes.fromhex("4c 8d 05 f9 dd 54 0d 44 39 c9 7d 14 48 8d 0c c9 4c 8d 04 ca eb 0a 4c 8d 05 e3 dd 54 0d"),
            0x103309C0: struct.pack("<4Q", 0, 0, 0, 15),
            0x101266A: bytes.fromhex("48 8b 7e 10 48 83 7e 18 10 72 03 48 8b 36"),
            0x101137D: bytes.fromhex("48 83 7f 40 00 74 38 48 83 c7 30 48 8d 4d 30 48 89 fa e8 cc 01 ff fe 90 "
                                     "48 8d 15 2b 2e 8b 0f 48 89 f1 e8 7c 14 ff fe"),
            0x108C41C7: b"subpack\0",
            0x2DE27F2: bytes.fromhex("4c 8b 7f 30 4c 8b 77 38"),
            0x2E8E84F: bytes.fromhex("49 8b 85 78 03 00 00 48 8b 48 08 48 8b 06 48 8b 80 78 03 00 00 48 3b 48 08 73 56"),
            0x66491B0: bytes.fromhex("80 be 8a 10 00 00 01 75 0c 48 8b 8e e0 14 00 00 e8 6b ed 12 00"),
            0x6779CE5: bytes.fromhex("48 8b 01 48 8b 40 18 ff 15 4e 60 57 0a 80 be 61 0d 00 00 01 75 69"),
            0x103EE318: struct.pack("<Q", 0x142DE2760),
            0x105769C0: struct.pack("<Q", 0x14692DA10),
            0x1A08AEC: bytes.fromhex("45 84 f6 0f 84 08 01 00 00"),
            0x2DE43B7: bytes.fromhex("4c 8d 85 b8 00 00 00 4c 8d 8d 10 01 00 00 48 89 f9 "
                                    "48 89 9d 98 01 00 00 48 89 da e8 69 48 c2 fe"),
            0x1219534: bytes.fromhex("48 8b 91 a8 06 00 00 b8 01 00 00 00 48 85 d2 0f 84 "
                                    "d3 00 00 00 48 83 7a 40 00 0f 85 c8 00 00 00"),
            0x1219595: bytes.fromhex("ba 06 00 00 00 e8 91 e3 95 00"),
            0x1218BA9: bytes.fromhex("e8 12 0d 0f 02"),
            0x3309972: bytes.fromhex("8b 81 fc 00 00 00 83 f8 01 83 d0 00 89 81 fc 00 00 00"),
            0x12A92D0: bytes.fromhex("41 b8 06 00 00 00 e8 25 d6 8c 00"),
            0x12A972E: bytes.fromhex("41 b8 07 00 00 00 e8 c7 d1 8c 00"),
            0x10347828: struct.pack("<Q", 0x1412474C0),
            0x105DBD88: struct.pack("<Q", 0x147984220),
            0x1034C560: struct.pack("<Q", 0x1412C4FE0),
            0x10865E83: b"onResumeWaitReloadTexturesAtlas\0",
            0x12CA0E9: bytes.fromhex("b8 01 00 00 00 48 83 c4 28 c3"),
            0x12CA265: bytes.fromhex("b8 01 00 00 00 48 83 c4 40 5f 5e 5d c3"),
            0x12CA38E: bytes.fromhex("b8 01 00 00 00 48 83 c4 68 c3"),
            0x12CA536: bytes.fromhex("b8 01 00 00 00 48 83 c4 28 c3"),
            0x12CA6F0: bytes.fromhex("b8 01 00 00 00 48 83 c4 40 5b 5f 5e 41 5e 5d c3"),
            0x12CA8B8: bytes.fromhex("b8 01 00 00 00 48 83 c4 48 5b 5f 5e 5d c3"),
        }

        def matches():
            result = pack_switcher_evidence(lambda address, size: samples.get(address), 0x140000000)
            self.assertFalse(result["staticEvidenceMatches"])
            return {int(c["rva"], 16) for c in result["checks"] if c["matches"]}

        self.assertEqual(matches(), set(samples))
        for site, original in list(samples.items()):
            for bad in (None, original[:-1], original[:-1] + bytes([original[-1] ^ 1])):
                samples[site] = bad
                self.assertEqual(matches(), set(samples) - {site})
            samples[site] = original

    def test_auto_req_evidence_detects_changed_binding_and_call(self):
        memory = {}
        constants = {"kSuccessMethodRva": 0x200, "kCancelMethodRva": 0x300, "kConnectedRva": 0x400,
                     "kConnectMethodRva": 0x500, "kLocalTableRva": 0x600, "kLocalMethodRva": 0x700,
                     "kHandlerTableRva": 0x800, "kHandlerMethodRva": 0x900,
                     "kHandlerReadyRva": 0xA00, "kHandlerEventRva": 0xB00,
                     "kWrapperTableRva": 0xC00, "kConnectorTableRva": 0xD00, "kDescriptorGetterRva": 0xE00,
                     "kTransportTableRva": 0x2000, "kSignalTableRva": 0x2100}
        arrays = {"kConnectedBytes": b"\x41\xc7\x06\x03\x00\x00\x00"}
        args = (0x140000000, 0x1000, constants, arrays)
        auto_req_evidence(lambda name, site, expected: memory.update({site: expected}), *args)
        self.assertEqual(memory[0x1AB0], struct.pack("<Q", 0x140000200))
        self.assertEqual(memory[0x270641B], bytes.fromhex("e8 b0 00 2b 06"))
        self.assertEqual(memory[0x608], struct.pack("<Q", 0x140000700))
        for site in (0x6646BA0, 0x1055CE20, 0x1081A888, 0x3A14C20, 0x7A1553B, 0x13922000, 0x103E4D08, 0x2BBBF30, 0xDD0, 0x10597968, 0x6F158D0,
                     0x400, 0x1AB0, 0x1018, 0x608, 0x810, 0x828, 0x878, 0x898, 0xC88, 0xD18, 0xD58, 0x10804A60,
                     0x2020, 0x2038, 0x2040, 0x2108,
                     0x11C8, 0x103473C0, 0x8B8, 0x103E5788, 0x103DD7E0, 0x103DE3F0,
                     0x103CB018, 0x103CB030, 0x10483C58, 0x10483CB0, 0x103E4F98, 0xC60,
                     0x105DF0AC, 0x10840359, 0x897F140, 0x10622A38, 0x103E4E38, 0xD30,
                     0x2706821, 0x27069B7, 0x276D4F1, 0x772E9FF, 0x772EA73, 0x2714CD9, 0x7A1658C,
                     0x10871CA1, 0xE390D3, 0x123C1E7, 0x126568E, 0x79F86EF, 0x2706443, 0x27064AE,
                     0x270641B, 0x103CBAA8, 0x1083F5AF, 0xFC8, 0xC78, 0x79F6D46, 0x79F7208, 0x105DF004,
                     0x79F79CE, 0x772DE5C, 0x772E18B, 0x7A0F896, 0x7A0FF8B, 0x2714CA1, 0x270645B,
                     0x2B977BC, 0x275F0DA, 0x2B977C1, 0x275F263, 0x1686249, 0x1241295, 0x772DD04,
                     0x27063BD, 0x1468, 0x103E4998, 0x60A014A, 0x787A10, 0x60A03C3, 0x1052B288, 0x6AF97A0):
            original = memory[site]
            memory[site] = bytes([original[0] ^ 1]) + original[1:]
            failures = []
            def compare(name, address, expected):
                if memory.get(address, b"")[:len(expected)] != expected:
                    failures.append(address)
            auto_req_evidence(compare, *args)
            self.assertEqual(set(failures), {site})
            memory[site] = original

    def test_reference_comparison_keeps_unknown_build_unsupported(self):
        result = inspect(self.path, compare_reference=True)
        matches = {item["name"]: item["matches"] for item in result["checks"]}
        self.assertTrue(matches["Background name"])
        self.assertFalse(matches["FPS call destination"])
        self.assertFalse(result["portedProfilesMatch"])


if __name__ == "__main__":
    unittest.main()
