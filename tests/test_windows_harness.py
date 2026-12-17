"""Exercise the real player when a Demo Disc Windows package and a lease are supplied."""

from hashlib import sha256
from io import BytesIO
import os
from pathlib import Path
from queue import Queue
import struct
import sys
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from windows_harness import Player, read_replies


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
