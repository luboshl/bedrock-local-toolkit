"""Check version mismatch reporting with a small x64 image fixture."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "diagnostics"))
from InspectBuildProfile import inspect


class BuildComparisonTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = Path(directory.name) / "fixture.exe"
        image = bytearray(0x600)
        image[:2] = b"MZ"
        struct.pack_into("<I", image, 0x3C, 0x80)
        image[0x80:0x84] = b"PE\0\0"
        struct.pack_into("<HHI", image, 0x84, 0x8664, 1, 0x6AFA31EC)
        struct.pack_into("<H", image, 0x94, 0xF0)
        struct.pack_into("<H", image, 0x98, 0x20B)
        struct.pack_into("<Q", image, 0xB0, 0x140000000)
        struct.pack_into("<I", image, 0xD0, 0x1383E000)
        # One matching data range lets us exercise a mixed comparison result.
        data = b"cubemap_background_screen\0"
        struct.pack_into("<8sIIII", image, 0x188, b".rdata", 0x400, 0x10883E00, 0x400, 0x200)
        image[0x2F9:0x2F9 + len(data)] = data
        self.path.write_bytes(image)

    def test_strict_check_stops_at_identity(self):
        result = inspect(self.path)
        self.assertFalse(result["identityMatches"])
        self.assertIsNone(result["build"])
        self.assertEqual(result["peTimestamp"], "0x6AFA31EC")
        self.assertEqual(result["sizeOfImage"], "0x1383E000")
        self.assertEqual(result["checks"], [])
        self.assertFalse(result["portedProfilesMatch"])

    def test_reference_comparison_keeps_unknown_build_unsupported(self):
        result = inspect(self.path, compare_reference=True)
        matches = {item["name"]: item["matches"] for item in result["checks"]}
        self.assertTrue(matches["Background name"])
        self.assertFalse(matches["FPS call destination"])
        self.assertFalse(result["portedProfilesMatch"])


if __name__ == "__main__":
    unittest.main()
