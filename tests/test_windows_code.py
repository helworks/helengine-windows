"""Run the Demo Disc menu-to-Code path in two isolated Windows builds."""

import json
import os
from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from windows_harness import Player
from windows_timeline import Timeline


def read_code(labels):
    """Extract the scene's own update counter, compiled constants and displayed result."""
    patterns = {"updates": r"GAME UPDATES (\d+)", "gain": r"REV 1  GAIN (\d+)", "result": r"RESULT (\d+)"}
    observations = {}
    for name, pattern in patterns.items():
        matches = [match[1] for label in labels if label["enabled"]
                   and (match := re.fullmatch(pattern, label["text"] or ""))]
        if len(matches) != 1:
            raise ValueError(f"Expected one active {name} label, found {len(matches)}.")
        observations[name] = int(matches[0])
    return observations


class WindowsCodeTests(unittest.TestCase):
    """Check both the HUD parser and a real menu-route replay when the two packages are available."""

    def test_label_identity(self):
        """Disabled labels cannot substitute for an active value or create false duplicates."""
        labels = [{"enabled": True, "text": value} for value in ["GAME UPDATES 45", "REV 1  GAIN 3", "RESULT 136"]]
        labels.append({"enabled": False, "text": "RESULT 999"})
        self.assertEqual(read_code(labels), {"updates": 45, "gain": 3, "result": 136})
        labels[-1]["enabled"] = True
        with self.assertRaises(ValueError):
            read_code(labels)
        with self.assertRaises(ValueError):
            read_code(labels[:2])

    def observe_code(self, session, gain):
        """Align on the displayed game update after the asynchronous menu transition."""
        for _ in range(120):
            state = session.command("state")
            if state["ready"] and state["rendered"] and "harness-code" in state["scenes"]:
                break
            session.command("step")
        else:
            self.fail(f"Did not enter the Code scene: {state}")
        observation = read_code(session.command("labels")["labels"])
        remaining = 45 - observation["updates"]
        self.assertGreaterEqual(remaining, 0)
        if remaining:
            session.command(f"step {remaining}")
        labels = session.command("labels")
        final = read_code(labels["labels"])
        self.assertEqual(final, {"updates": 45, "gain": gain, "result": 45 * gain + 1})
        image = session.command("hash")
        self.assertEqual(labels["frame"], image["frame"])
        return {"observed": final, "labels": labels, "image": image, "package": session.player.package}

    @unittest.skipUnless(all(os.environ.get(key) for key in
                             ["WINDOWS_TEST_CODE_A", "WINDOWS_TEST_CODE_B", "WINDOWS_TEST_LEASE"]),
                         "Set both WINDOWS_TEST_CODE_A/B packages and WINDOWS_TEST_LEASE")
    def test_menu_code(self):
        """Use two Enter presses from the prepared menu, then run the same saved input on B."""
        lease = Path(os.environ["WINDOWS_TEST_LEASE"])
        with Timeline(Player(Path(os.environ["WINDOWS_TEST_CODE_A"]), lease, "DemoDiscMainMenu")) as first:
            start = first.command("record")
            self.assertIn("DemoDiscMainMenu", start["scenes"])
            first.command("step 5")
            for _ in range(2):
                first.command("down enter")
                first.command("step 2")
                first.command("up enter")
                first.command("step 5")
            a = self.observe_code(first, 3)
            route = first.command("save route.json")["file"]
        with Timeline(Player(Path(os.environ["WINDOWS_TEST_CODE_A"]), lease, "DemoDiscMainMenu")) as control:
            repeated = control.command(f"rerun --align {route}")
            self.assertEqual(repeated["verifiedInputs"], 4)
            self.assertEqual(repeated["differentFrames"], 0)
            same = self.observe_code(control, 3)
            self.assertEqual(same["image"]["sha256"], a["image"]["sha256"])
            self.assertEqual(same["image"]["tick"], a["image"]["tick"])
        with Timeline(Player(Path(os.environ["WINDOWS_TEST_CODE_B"]), lease, "DemoDiscMainMenu")) as second:
            with self.assertRaisesRegex(ValueError, "package"):
                second.command(f"load {route}")
            rerun = second.command(f"rerun --align {route}")
            self.assertEqual(rerun["verifiedInputs"], 4)
            self.assertEqual(rerun["keys"], [])
            b = self.observe_code(second, 5)
            self.assertNotEqual(a["package"], b["package"])
            self.assertNotEqual(a["image"]["sha256"], b["image"]["sha256"])
            self.assertEqual(a["image"]["tick"], b["image"]["tick"])
            self.assertEqual(rerun["comparedFrames"], a["image"]["tick"] + 1)
            self.assertGreater(rerun["firstDifference"]["tick"], 12)
            receipt = first.session / "code-results.json"
            with receipt.open("x", encoding="utf-8") as stream:
                json.dump({"A": a, "control": same, "B": b, "repeat": repeated, "rerun": rerun}, stream, indent=2)
            print(receipt)


if __name__ == "__main__":
    unittest.main()
