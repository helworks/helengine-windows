# Conditional stops on Windows

The harness accepts `until OP VALUE LIMIT LABEL` on a paused player. It checks
the current frame first, then advances one frame at a time until the comparison
matches or the frame budget runs out. This also works during a recording.
Every completed step goes through the usual timeline, hash and branch checks.
The replay follows the steps recorded on that run.

- Use `eq`, `ne`, `lt`, `le`, `gt` or `ge` and a signed decimal integer.
- Use a limit of 1 to 5,000 frames.
- The label prefix is literal and case sensitive. The active text must end in a
  space and an integer. Duplicate enabled matches stop the command with an error.
- A missing label during a scene transition consumes the remaining budget one
  step at a time. The final `value` is null if the label is still absent.
- `hit` indicates a match. `advanced` counts completed steps. A condition
  already satisfied reports zero steps. If the cursor is behind a recorded
  branch tip, fork before advancing.

From the Windows repository, with the prepared Code A menu package, run

```powershell
python -B tools/windows_harness.py ../builds/windows-harness/code-menu/A --scene DemoDiscMainMenu `
  -c record -c 'step 5' `
  -c 'down enter' -c 'step 2' -c 'up enter' -c 'step 5' `
  -c 'down enter' -c 'step 2' -c 'up enter' -c 'step 5' `
  -c 'until ge 45 120 GAME UPDATES' -c 'until eq 136 1 RESULT' -c labels
```

The number in GAME UPDATES belongs to the scene. A timeline tick counts steps
from the recording anchor. The player frame counts from process startup. A
condition samples the engine text components at frame boundaries and may miss
values that exist only within one update.
