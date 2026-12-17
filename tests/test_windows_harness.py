"""Exercise the real player when a Demo Disc Windows package and a lease are supplied."""

from hashlib import sha256
from io import BytesIO
import json
import os
from pathlib import Path
from queue import Queue
import struct
import sys
import time
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from windows_harness import Player, read_replies
from windows_timeline import FORMAT, Timeline, validate, verify


class WindowsHarnessTests(unittest.TestCase):
    """Verify launch guards, stream framing and the native hidden-player loop."""

    def test_legacy_build_is_never_started(self):
        """An unknown player might ignore hidden launch options, so reject it before Popen."""
        with patch.object(Path, "read_bytes", return_value=b"MZlegacy"), patch("subprocess.Popen") as start:
            with self.assertRaisesRegex(ValueError, "Rebuild"):
                Player(Path(__file__).parent, Path.cwd())
            start.assert_not_called()

    def test_binary_frame_boundaries(self):
        """Newlines in BGRA bytes cannot consume the next JSON reply."""
        replies = Queue()
        read_replies(BytesIO(b'{"width":1,"height":1,"bytes":4}\n\n\x00\xff\n{"frame":8}\n'), replies)
        self.assertEqual(replies.get_nowait()["pixels"], b"\n\x00\xff\n")
        self.assertEqual(replies.get_nowait(), {"frame": 8})
        self.assertIsNone(replies.get_nowait())

    def test_invalid_frame(self):
        """Reject both bad dimensions and a stream closed inside the image."""
        for image in (b'{"width":1,"height":1,"bytes":3}\n123',
                      b'{"width":1,"height":1,"bytes":4}\n123'):
            replies = Queue()
            read_replies(BytesIO(image), replies)
            self.assertIsInstance(replies.get_nowait(), ValueError)

    def test_recording_is_data(self):
        """A recording cannot switch packages, select a new scene or run arbitrary player commands."""
        frame = {"image": {}, "inputs": [{"command": "down space"}]}
        data = {"format": FORMAT, "scene": "ray", "package": "build", "branches": {"main": [frame]},
                "branch": "main", "tick": 0}
        validate(data, "build", "ray")
        for change in [{"scene": "other"}, {"package": "other"}, {"tick": 1}, {"tick": True}, {"branch": []}]:
            with self.assertRaises(ValueError):
                validate({**data, **change}, "build", "ray")
        validate(data, "other", "ray", compare_builds=True)
        with self.assertRaises(ValueError):
            validate(data, "other", "different", compare_builds=True)
        for command in ["capture file.bmp", "resume", "down b\nstep", "save bad.json", "quit", None]:
            frame["inputs"] = [{"command": command}]
            with self.assertRaises(ValueError):
                validate(data, "build", "ray")
            with self.assertRaises(ValueError):
                validate(data, "other", "ray", compare_builds=True)

    def test_candidate_failure_keeps_cursor(self):
        """A divergent candidate is reaped without moving the old player or its timeline."""
        active = Mock()
        candidate = active.restart.return_value
        candidate.package = "same"
        candidate.__exit__ = Mock()
        timeline = Timeline(active)
        timeline.data = {"package": "same", "tick": 1, "branch": "main", "branches": {"main": [{}, {}]}}
        with patch("windows_timeline.replay", side_effect=ValueError("Replay diverged")):
            with self.assertRaisesRegex(ValueError, "diverged"):
                timeline.command("seek 0")
        candidate.__exit__.assert_called_once()
        self.assertIs(timeline.player, active)
        self.assertEqual(timeline.data["tick"], 1)

    def test_observation_types_and_fields(self):
        """Unknown fields and integer substitutions for nested booleans invalidate a checkpoint."""
        actual = {"pointer": [1, 2, False], "ready": True}
        verify(actual, {"ready": True, "pointer": [1, 2, False]}, 3)
        for changed in [{**actual, "pointer": [1, 2, 0]}, {**actual, "ready": 1}, {**actual, "extra": 1}, {}]:
            with self.assertRaisesRegex(ValueError, "tick 3"):
                verify(actual, changed, 3)

    @unittest.skipUnless(os.environ.get("WINDOWS_TEST_BUILD") and os.environ.get("WINDOWS_TEST_LEASE"),
                         "Set WINDOWS_TEST_BUILD and WINDOWS_TEST_LEASE for native validation")
    def test_timeline(self):
        """Save a held edge, rewind, diverge and check both branches from a separate session."""
        build = Path(os.environ["WINDOWS_TEST_BUILD"])
        lease = Path(os.environ["WINDOWS_TEST_LEASE"])
        scene = os.environ.get("WINDOWS_TEST_SCENE")
        with Timeline(Player(build, lease, scene)) as recording:
            command = recording.command
            initial = command("record")
            self.assertEqual(initial["tick"], 0)
            self.assertEqual(initial["sha256"], command("hash")["sha256"])
            self.assertEqual(len(command("pixel 10 20")["bgra"]), 4)
            for invalid in ["pixel -1 0", "resume", "step 0", "fork main", "seek 1", "load missing.bmp"]:
                with self.assertRaises(ValueError):
                    command(invalid)
            edge = command("step 2")
            command("down space")
            command("pointer 40 30 1")
            command("step 2")
            command("up space")
            command("pointer 40 30 0")
            frozen = command("until-change 4")
            self.assertFalse(frozen["changed"])
            self.assertEqual(frozen["advanced"], 4)
            self.assertEqual(frozen["sha256"], edge["sha256"])
            prior = recording.player
            restored = command("seek 2")
            self.assertEqual(prior.child.returncode, 0)
            self.assertEqual(restored["verifiedFrames"], 3)
            self.assertEqual(restored["keys"], [32])
            self.assertEqual(restored["pointer"], [40, 30, True])
            with self.assertRaisesRegex(ValueError, "fork"):
                command("step")
            command("fork reference")
            command("down b")
            changed = command("until-change 6")
            self.assertTrue(changed["changed"])
            self.assertEqual(changed["advanced"], 1)
            different = command("step 5")
            self.assertNotEqual(different["sha256"], frozen["sha256"])
            self.assertEqual(command("timeline")["tips"], {"main": 8, "reference": 8})
            checkpoint = Path(command("save trace.json")["file"])
            with self.assertRaises(FileExistsError):
                command("save trace.json")

        with Timeline(Player(build, lease, scene)) as fresh:
            command = fresh.command
            loaded = command(f"load {checkpoint}")
            self.assertEqual(loaded["sha256"], different["sha256"])
            self.assertEqual(loaded["keys"], [32, 66])
            self.assertEqual(loaded["verifiedFrames"], 9)
            replayed = command("replay main")
            self.assertEqual(replayed["sha256"], frozen["sha256"])
            self.assertEqual(replayed["keys"], [])
            self.assertEqual(replayed["pointer"], [40, 30, False])
            self.assertEqual(replayed["verifiedFrames"], 9)
            corrupt = json.loads(checkpoint.read_bytes())
            corrupt["branches"]["reference"][3]["image"]["sha256"] = "0" * 64
            (fresh.session / "corrupt.json").write_text(json.dumps(corrupt), encoding="utf-8")
            active = fresh.player
            with self.assertRaisesRegex(ValueError, "tick 3, sha256"):
                command("load corrupt.json")
            self.assertIs(active, fresh.player)
            self.assertEqual(command("hash")["sha256"], frozen["sha256"])
            self.assertEqual(command("step")["tick"], 9)

        comparison_build = Path(os.environ.get("WINDOWS_TEST_ENTITY_BUILD", build))
        with Timeline(Player(comparison_build, lease, scene)) as comparison:
            command = comparison.command
            baseline = json.loads(checkpoint.read_bytes())
            baseline["package"] = "f" * 64
            baseline["branches"]["reference"][0]["image"]["sha256"] = "0" * 64
            baseline["branches"]["main"][0]["image"]["sha256"] = "0" * 64
            (comparison.session / "different.json").write_text(json.dumps(baseline), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "package"):
                command("load different.json")
            self.assertEqual(command("state")["frame"], 0)
            report = command("rerun different.json")
            self.assertEqual(report["firstDifference"]["tick"], 0)
            self.assertIn("sha256", report["firstDifference"]["fields"])
            self.assertEqual(report["comparedFrames"], 9)
            self.assertEqual(report["verifiedInputs"], 3)
            self.assertEqual(report["keys"], [32, 66])
            self.assertEqual(report["pointer"], [40, 30, True])
            self.assertEqual(report["tick"], 8)
            with self.assertRaisesRegex(ValueError, "boot"):
                command("rerun different.json")

    @unittest.skipUnless(os.environ.get("WINDOWS_TEST_ENTITY_BUILD") and os.environ.get("WINDOWS_TEST_LEASE"),
                         "Set WINDOWS_TEST_ENTITY_BUILD and WINDOWS_TEST_LEASE for native entity validation")
    def test_entity(self):
        """Read and edit a real paused scene transform and verify the same edit on replay."""
        build = Path(os.environ["WINDOWS_TEST_ENTITY_BUILD"])
        lease = Path(os.environ["WINDOWS_TEST_LEASE"])
        with Timeline(Player(build, lease, os.environ.get("WINDOWS_TEST_SCENE"))) as session:
            command = session.command
            with self.assertRaises(ValueError):
                command("entity 0")
            root = command("record")
            before = command("entity 0")
            self.assertGreater(before["entities"], 0)
            for invalid in ["entity -1", f"entity {before['entities']}", "position 0 nan 0 0", "position 0 0 0"]:
                with self.assertRaises(ValueError):
                    command(invalid)
            changed = command("position 0 1.5 -2.5 3")
            self.assertEqual(changed["position"], [1.5, -2.5, 3])
            self.assertNotEqual(changed["position"], before["position"])
            self.assertEqual(changed["frame"], root["frame"])
            self.assertEqual(command("entity 0"), changed)
            self.assertEqual(command("replay")["verifiedFrames"], 1)
            restored = command("entity 0")
            self.assertEqual(restored["position"], changed["position"])
            self.assertEqual(restored["id"], changed["id"])

    @unittest.skipUnless(os.environ.get("WINDOWS_TEST_BUILD") and os.environ.get("WINDOWS_TEST_LEASE"),
                         "Set WINDOWS_TEST_BUILD and WINDOWS_TEST_LEASE for native validation")
    def test_demo_disc(self):
        """Control a packaged animated scene, including pause stability and an atomic readback."""
        build = Path(os.environ["WINDOWS_TEST_BUILD"])
        lease = Path(os.environ["WINDOWS_TEST_LEASE"])
        with Player(build, lease, os.environ.get("WINDOWS_TEST_SCENE")) as player:
            command = player.command
            start = command("state")
            self.assertTrue(start["paused"])
            self.assertEqual(start["frame"], 0)
            for invalid in ("step 0", "step 10001", "pointer -1 10 1", "down 999", "capture early.bmp"):
                with self.assertRaises(ValueError):
                    command(invalid)
            ready = command("ready")
            self.assertTrue(ready["ready"] and ready["rendered"] and ready["scenes"])
            first = command("step 2")
            self.assertEqual(first["frame"], ready["frame"] + 2)
            self.assertEqual(command("down space")["keys"], [32])
            self.assertEqual(command("pointer 20 10 1")["pointer"], [20, 10, True])
            self.assertEqual(command("step")["frame"], first["frame"] + 1)
            self.assertEqual(command("up space")["keys"], [])
            self.assertEqual(command("pointer 20 10 0")["pointer"], [20, 10, False])
            freeze = command("state")
            a = command("capture frozen.bmp")
            b = command("capture repeat.bmp")
            image = Path(a["file"]).read_bytes()
            self.assertEqual(image[:2], b"BM")
            self.assertEqual(struct.unpack_from("<ii", image, 18), (freeze["width"], -freeze["height"]))
            self.assertEqual(len(image), 54 + 4 * freeze["width"] * freeze["height"])
            self.assertGreater(len(set(memoryview(image)[54:].cast("I"))), 1)
            frozen_hash = sha256(image).hexdigest()
            self.assertEqual(frozen_hash, sha256(Path(b["file"]).read_bytes()).hexdigest())
            self.assertEqual(command("state"), freeze)
            with self.assertRaises(ValueError):
                command("capture ../escape.bmp")
            with self.assertRaises(FileExistsError):
                command("capture frozen.bmp")
            self.assertFalse(command("resume")["paused"])
            time.sleep(0.15)
            paused = command("pause")
            self.assertTrue(paused["paused"])
            self.assertGreater(paused["frame"], freeze["frame"])
            self.assertEqual(command("step 24")["frame"], paused["frame"] + 24)
            # Space freezes SkeletalRayComponent independently of the host clock.
            still = Path(command("capture advanced.bmp")["file"]).read_bytes()
            self.assertEqual(frozen_hash, sha256(still).hexdigest())
            command("down space")
            command("step")
            command("up space")
            command("step 24")
            moving = Path(command("capture moving.bmp")["file"]).read_bytes()
            self.assertNotEqual(frozen_hash, sha256(moving).hexdigest())
        self.assertEqual(player.child.returncode, 0)


if __name__ == "__main__":
    unittest.main()
