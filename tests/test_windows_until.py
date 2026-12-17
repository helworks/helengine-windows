"""Exercise numeric HUD breakpoints in the console and in real Code recordings."""
import os
from pathlib import Path
import sys
import unittest
from unittest.mock import Mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from windows_harness import Player
from windows_timeline import Timeline


class WindowsUntilTests(unittest.TestCase):
    """Reject ambiguous observations, holes in the clock and uncontrolled advancement."""

    def test_invalid(self):
        """Malformed conditions must not issue even a state request."""
        player = Mock()
        for line in ["until", "until eq 1 0 result", "until eq 1 5001 x",
                     "until exec 2 1 y", "until eq -2 3", "until lt NaN 10 x"]:
            with self.assertRaises(ValueError):
                Timeline(player).command(line)
        player.command.assert_not_called()

    def test_ambiguous(self):
        """Ignore disabled duplicates, refuse multiple matches and detect skipped frames."""
        player = Mock()
        session = Timeline(player)
        state = dict(frame=10, paused=True, ready=True, rendered=True)
        label = dict(enabled=True, text="COUNT 0")
        player.command.side_effect = [state, dict(frame=10, labels=[label, label])]
        with self.assertRaisesRegex(ValueError, "Ambiguous"):
            session.command("until eq 0 4 COUNT")
        player.command.side_effect = [state, dict(frame=10, labels=[label, dict(label,enabled=False)])]
        self.assertEqual(session.command("until eq 0 4 COUNT")["advanced"], 0)
        player.command.side_effect = [state, dict(frame=10, labels=[]), dict(state,frame=12)]
        with self.assertRaisesRegex(RuntimeError, "boundary"):
            session.command("until eq 0 4 COUNT")
        player.command.side_effect = [dict(state,paused=False)]
        with self.assertRaisesRegex(ValueError, "Pause"):
            session.command("until eq 0 4 COUNT")

    @unittest.skipUnless(all(os.environ.get(key) for key in (
        "WINDOWS_TEST_CODE_A", "WINDOWS_TEST_CODE_B", "WINDOWS_TEST_LEASE")), "needs both Demo Disc builds")
    def test_code(self):
        """Watch active HUD counters across scene load, then check a replay of every sampled step."""
        for slot, wanted in [("A", 136), ("B", 226)]:
            build = Path(os.environ["WINDOWS_TEST_CODE_"+slot])
            lease = Path(os.environ["WINDOWS_TEST_LEASE"])
            with self.subTest(slot=slot), Timeline(Player(build, lease, "DemoDiscMainMenu")) as session:
                session.command("record")
                session.command("step 5")
                for _ in range(2):
                    for command in ["down enter","step 2","up enter","step 5"]:
                        session.command(command)
                result = session.command("until ge 45 120 GAME UPDATES")
                self.assertEqual(result["value"], 45)
                current = session.command(f"until eq {wanted} 1 RESULT")
                self.assertTrue(current["hit"])
                self.assertEqual(current["advanced"], 0)
                miss = session.command("until eq 0 2 GAME UPDATES")
                self.assertFalse(miss["hit"])
                self.assertEqual(miss["value"], 47)
                self.assertEqual(miss["tick"], result["tick"]+2)
                tip = session.command("hash")["sha256"]
                replayed = session.command("replay main")
                self.assertEqual(replayed["tick"], miss["tick"])
                self.assertEqual(session.command("hash")["sha256"], tip)
                print(slot, current, miss, tip)


if __name__ == "__main__":
    unittest.main()
