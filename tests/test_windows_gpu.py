"""Validate D3D11 hardware measurements on the animated Demo Disc ray."""

import json
import os
from pathlib import Path
import sys
import unittest
from unittest.mock import Mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from windows_harness import Player
from windows_timeline import Timeline


class WindowsGpuTests(unittest.TestCase):
    """Check trace boundaries, live device results and compatibility with recorded virtual controls."""

    def test_invalid_requests_do_not_step(self):
        """Reject bad filenames, out-of-range counts and writes to recorded history before touching the device."""
        player = Mock(session=Path(__file__).parent.resolve())
        timeline = Timeline(player)
        for line in ["trace 0 run.json", "trace 10001 run.json", "trace 1 ../other.json", "trace 3 run.log"]:
            with self.assertRaises(ValueError):
                timeline.command(line)
        timeline.data = {"tick": 0, "branch": "main", "branches": {"main": [{}, {}]}}
        with self.assertRaisesRegex(ValueError, "fork"):
            timeline.command("gpu")
        player.command.assert_not_called()

    def verify_frame(self, frame):
        """Verify actual draw work and complete query structure without assuming a particular adapter."""
        self.assertTrue(frame["paused"])
        self.assertEqual(frame["scenes"], "skeletal_animation")
        self.assertEqual(len(frame["sha256"]), 64)
        gpu = frame["gpu"]
        self.assertEqual(gpu["api"], "D3D11")
        self.assertGreaterEqual(gpu["samples"], 1)
        regions = gpu["regions"]
        self.assertEqual([region["name"] for region in regions], ["update", "draw", "resolve", "finish"])
        for region in regions:
            for field in ["iaVertices", "iaPrimitives", "vsInvocations", "gsInvocations", "gsPrimitives",
                          "clipInvocations", "clipPrimitives", "psInvocations", "hsInvocations", "dsInvocations",
                          "csInvocations", "samplesPassed"]:
                self.assertIs(type(region[field]), int)
                self.assertGreaterEqual(region[field], 0)
            for view in region["endState"]["viewports"]:
                self.assertEqual(len(view), 6)
        draw = regions[1]
        for key in ["iaVertices", "iaPrimitives", "vsInvocations", "psInvocations", "samplesPassed"]:
            self.assertGreater(draw[key], 0)

    @unittest.skipUnless(os.environ.get("WINDOWS_TEST_GPU_BUILD") and os.environ.get("WINDOWS_TEST_LEASE"),
                         "Set WINDOWS_TEST_GPU_BUILD and WINDOWS_TEST_LEASE to exercise the GPU")
    def test_live_trace(self):
        """Compare changing and frozen poses, keeping device counters outside the deterministic replay check."""
        lease = Path(os.environ["WINDOWS_TEST_LEASE"])
        build = Path(os.environ["WINDOWS_TEST_GPU_BUILD"])
        with Timeline(Player(build, lease, "skeletal_animation")) as session:
            command = session.command
            with self.assertRaises(ValueError):
                command("gpu")
            start = command("record")
            measured = command("gpu")
            self.verify_frame(measured)
            self.assertEqual(measured["frame"], start["frame"] + 1)
            self.assertEqual(measured["tick"], 1)
            for name in ["moving", "frozen"]:
                if name == "frozen":
                    command("down space")
                before = command("state")
                result = command(f"trace 4 {name}.json")
                self.assertEqual(result["firstFrame"], before["frame"] + 1)
                self.assertEqual(result["frame"], before["frame"] + 4)
                self.assertEqual(result["sha256"], command("hash")["sha256"])
                payload = json.loads(Path(result["file"]).read_bytes())
                self.assertEqual(payload["format"], "helengine-windows-gpu/1")
                self.assertEqual(payload["package"], session.player.package)
                frames = payload["frames"]
                self.assertEqual(len(frames), 4)
                self.assertEqual(result["totals"]["draw"]["iaPrimitives"],
                                 sum(frame["gpu"]["regions"][1]["iaPrimitives"] for frame in frames))
                for index, frame in enumerate(frames, start=1):
                    self.verify_frame(frame)
                    self.assertEqual(frame["keys"], [32] if name == "frozen" else [])
                    self.assertEqual(frame["frame"], before["frame"] + index)
                    self.assertEqual(frame["tick"], before["tick"] + index)
                unique = len({frame["sha256"] for frame in frames})
                self.assertEqual(unique, 1 if name == "frozen" else 4)
                with self.assertRaises(FileExistsError):
                    command(f"trace 1 {name}.json")
                self.assertEqual(command("state")["frame"], result["frame"])
            command("up space")
            command("save route.json")
            replay = command("replay")
            self.assertEqual(replay["verifiedFrames"], 10)
            self.assertEqual(replay["sha256"], result["sha256"])
            print(session.session)


if __name__ == "__main__":
    unittest.main()
