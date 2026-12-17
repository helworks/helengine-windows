"""Frame-indexed, verified replay for the private Windows player."""

import json
import operator
import re
import sys


FORMAT = "helengine-windows-timeline/1"
BRANCH = re.compile(r"[a-zA-Z0-9_-]{1,64}")
INPUT = re.compile(r"(?:down|up) [a-zA-Z0-9]{1,10}|pointer [0-9]{1,6} [0-9]{1,6} [01]"
                   r"|position [0-9]{1,9}(?: [-+0-9.eE]{1,25}){3}")
MAX_BYTES = 64 * 1024 * 1024


def observe(player, state):
    """Sample the paused render target and all observable state except process-local frame numbers."""
    image = player.command("hash")
    if not state["paused"] or image["frame"] != state["frame"]:
        raise RuntimeError("Player moved during observation.")
    observed = state.copy()
    del observed["frame"]
    observed["sha256"] = image["sha256"]
    return observed


def event_evidence(command, state):
    """Collect either the resulting virtual controls or the entity identity and edited position."""
    fields = ["index", "entities", "id", "position"] if command.startswith("position ") else ["keys", "pointer"]
    return {"command": command, **{key: state[key] for key in fields}}


def summarize_gpu(frames):
    """Sum comparable pipeline counters per named region without treating invocations as draw calls."""
    summary = {}
    counters = ["iaPrimitives", "vsInvocations", "psInvocations", "csInvocations", "samplesPassed"]
    for frame in frames:
        for region in frame["gpu"]["regions"]:
            totals = summary.setdefault(region["name"], dict.fromkeys(counters, 0))
            for name in counters:
                totals[name] += region[name]
    return summary


def canonical(value):
    """Compare JSON wire values without Python coercing booleans to integers."""
    return json.dumps(value, sort_keys=True, separators=(",", ":"), allow_nan=False)


def verify(actual, expected, tick):
    """Report the first divergent field including the expected and observed values."""
    if actual.keys() != expected.keys():
        raise ValueError(f"Replay diverged at tick {tick}, fields: {sorted(actual.keys() ^ expected.keys())}.")
    for key, value in actual.items():
        if canonical(value) != canonical(expected[key]):
            raise ValueError(f"Replay diverged at tick {tick}, {key}: expected {expected[key]!r}, got {value!r}.")


def validate(data, package, scene, *, compare_builds=False):
    """Only permit virtual input or entity edits, never executable paths or control commands."""
    if not isinstance(data, dict) or data.get("format") != FORMAT:
        raise ValueError("Unknown timeline format.")
    if (not isinstance(data.get("package"), str) or "scene" not in data
            or (not compare_builds and data["package"] != package) or data["scene"] != scene):
        raise ValueError("Timeline package or startup scene mismatch.")
    branches = data.get("branches")
    if not isinstance(branches, dict) or not isinstance(branches.get("main"), list) or not branches["main"]:
        raise ValueError("Missing main branch.")
    if not isinstance(branches["main"][0], dict) or "image" not in branches["main"][0]:
        raise ValueError("Missing initial frame.")
    for name, frames in branches.items():
        if not BRANCH.fullmatch(name) or not isinstance(frames, list) or not frames:
            raise ValueError("Invalid branch.")
        for frame in frames:
            if (not isinstance(frame, dict) or not isinstance(frame.get("image"), dict)
                    or not isinstance(frame.get("inputs"), list)):
                raise ValueError("Invalid frame in timeline.")
            for event in frame["inputs"]:
                if (not isinstance(event, dict) or not isinstance(event.get("command"), str)
                        or not INPUT.fullmatch(event["command"])):
                    raise ValueError("Invalid input in timeline.")
        if canonical(frames[0]["image"]) != canonical(branches["main"][0]["image"]):
            raise ValueError("Branches must share the same initial frame.")
    branch = data.get("branch")
    tick = data.get("tick")
    if (not isinstance(branch, str) or branch not in branches or type(tick) is not int
            or not 0 <= tick < len(branches[branch])):
        raise ValueError("Invalid saved cursor.")


def find_anchor(player, expected):
    """Match the initial observation after asynchronous warm-up without replaying any pending inputs."""
    state = player.command("ready")
    for offset in range(33):
        actual = observe(player, state)
        if canonical(actual) == canonical(expected):
            return state
        if offset == 32:
            raise ValueError("Cannot match the initial frame within 32 ticks of ready.")
        state = player.command("step")


def replay(player, frames, target):
    """Find the recorded anchor after asynchronous warm-up and verify every input edge and frame."""
    state = find_anchor(player, frames[0]["image"])
    anchor = state["frame"]
    for tick in range(target + 1):
        frame = frames[tick]
        if tick:
            state = player.command("step")
            if state["frame"] != anchor + tick:
                raise RuntimeError(f"Incorrect frame advance at tick {tick}.")
            verify(observe(player, state), frame["image"], tick)
        for event in frame["inputs"]:
            state = player.command(event["command"])
            verify(event_evidence(event["command"], state), event, tick)
    state = player.command("state")
    return {**state, "anchor": anchor, "verifiedFrames": target + 1}


class Timeline:
    """Own one active player, keeping the current one paused while a candidate replays."""

    def __init__(self, player):
        """Keep checkpoints beside the original diagnostics even across player restarts."""
        self.player = player
        self.session = player.session
        self.lease = player.lease
        self.data = None

    def __enter__(self):
        """Expose commands while retaining responsibility for the latest process."""
        return self

    def __exit__(self, *error):
        """Reap the current player even on failed replay or broken pipes."""
        self.player.__exit__(*error)

    def _record(self, anchor=None):
        """Establish tick zero from a clean startup with enough slack for shader warm-up."""
        state = self.player.command("state")
        if self.data is not None or state["frame"] != 0:
            raise ValueError("Start recording at boot, before ready or step.")
        if not state["paused"] or state["keys"] or state["pointer"] != [0, 0, False]:
            raise ValueError("Record requires paused startup with neutral controls.")
        if anchor is None:
            self.player.command("ready")
            state = self.player.command("step 8")
        else:
            state = find_anchor(self.player, anchor)
        frame = {"image": observe(self.player, state), "inputs": []}
        self.data = {"format": FORMAT, "package": self.player.package, "scene": self.player.scene,
                     "branch": "main", "tick": 0, "branches": {"main": [frame]}}
        return {**state, "sha256": frame["image"]["sha256"]}

    def _restore(self, data, branch, tick):
        """Commit only a fully verified replacement, so a mismatch leaves the old session usable."""
        frames = data["branches"].get(branch)
        if not frames or not 0 <= tick < len(frames):
            raise ValueError("Unknown branch or tick outside recorded range.")
        candidate = self.player.restart()
        try:
            if candidate.package != data["package"]:
                raise ValueError("Staged package changed during replay.")
            result = replay(candidate, frames, tick)
        except BaseException:
            candidate.__exit__(*sys.exc_info())
            raise
        previous = self.player
        self.player = candidate
        self.data = data
        data.update(branch=branch, tick=tick)
        previous.__exit__(None, None, None)
        return {**result, "session": str(candidate.session), "sha256": frames[tick]["image"]["sha256"]}

    def _checkpoint(self, action, filename):
        """Save without overwriting, or load a bounded recording from a previous invocation."""
        align = action == "rerun" and filename.startswith("--align ")
        if align:
            filename = filename.split(maxsplit=1)[1]
        path = (self.session / filename).resolve()
        if path.suffix.lower() != ".json":
            raise ValueError("Expected a JSON checkpoint.")
        if action == "save":
            if not self.data or path.parent != self.session:
                raise ValueError("Save an active recording within the original session.")
            content = json.dumps(self.data, separators=(",", ":")).encode("utf-8")
            if len(content) > MAX_BYTES:
                raise ValueError("Timeline exceeds 64 MiB.")
            with path.open("xb") as stream:
                stream.write(content)
            return {"file": str(path), "bytes": len(content)}
        with path.open("rb") as stream:
            content = stream.read(MAX_BYTES + 1)
        if len(content) > MAX_BYTES:
            raise ValueError("Timeline exceeds 64 MiB.")
        data = json.loads(content)
        validate(data, self.player.package, self.player.scene, compare_builds=action == "rerun")
        if action == "rerun":
            return self._rerun(data, align)
        return self._restore(data, data["branch"], data["tick"])

    def _rerun(self, baseline, align):
        """Drive a new build with the saved keyboard and pointer inputs and measure visible differences."""
        frames = baseline["branches"][baseline["branch"]][:baseline["tick"] + 1]
        if any(event["command"].startswith("position ") for frame in frames for event in frame["inputs"]):
            raise ValueError("Rerun accepts only keyboard and pointer events. Entity indices can change across builds.")
        anchor = self._record(frames[0]["image"] if align else None)
        recorded = self.data["branches"]["main"]
        first = None
        different = events = 0
        for tick, frame in enumerate(frames):
            if tick:
                self._edit("step", recorded)
            actual = recorded[tick]["image"]
            expected = frame["image"]
            if canonical(actual) != canonical(expected):
                different += 1
                if first is None:
                    fields = [key for key in sorted(actual.keys() | expected.keys())
                              if key not in actual or key not in expected or canonical(actual[key]) != canonical(expected[key])]
                    first = {"tick": tick, "fields": fields,
                             "expected": expected.get("sha256"), "actual": actual["sha256"]}
            for event in frame["inputs"]:
                state = self._edit(event["command"], recorded)
                verify(event_evidence(event["command"], state), event, tick)
                events += 1
        return {**self.player.command("state"), "baselineBranch": baseline["branch"],
                "baselinePackage": baseline["package"], "package": self.player.package,
                "comparedFrames": len(frames), "differentFrames": different, "firstDifference": first,
                "verifiedInputs": events, "aligned": align, "anchor": anchor["frame"]}

    def _edit(self, line, frames):
        """Append an input boundary or observe every completed step at the branch tip."""
        if self.data["tick"] != len(frames) - 1:
            raise ValueError("Use fork NAME before changing recorded history.")
        if INPUT.fullmatch(line):
            state = self.player.command(line)
            frames[-1]["inputs"].append(event_evidence(line, state))
            return state
        if not re.fullmatch(r"(step|until-change)(?: [0-9]{1,5})?", line):
            raise ValueError("During recording use step, until-change, down/up, pointer, position, fork, seek, replay, save, load or timeline.")
        watch = line.startswith("until-change")
        count = int(line.split()[1]) if " " in line else (60 if watch else 1)
        if not 1 <= count <= 10000:
            raise ValueError("Step count must be 1 to 10000.")
        initial = frames[-1]["image"]["sha256"]
        for advanced in range(1, count + 1):
            state = self.player.command("step")
            frame = {"image": observe(self.player, state), "inputs": []}
            frames.append(frame)
            self.data["tick"] += 1
            if watch and frame["image"]["sha256"] != initial:
                break
        if watch:
            state.update(changed=frame["image"]["sha256"] != initial, advanced=advanced)
        return {**state, "sha256": frame["image"]["sha256"]}

    def _gpu(self):
        """Advance one paused frame and pair its device counters with the resolved image."""
        if self.data:
            frames = self.data["branches"][self.data["branch"]]
            if self.data["tick"] != len(frames) - 1:
                raise ValueError("Use fork NAME before changing recorded history.")
        state = self.player.command("gpu")
        counters = state.pop("gpu")
        image = observe(self.player, state)
        if self.data:
            # Device-dependent counters belong in the trace, not the portable replay comparison.
            frames.append({"image": image, "inputs": []})
            self.data["tick"] += 1
        return {**state, "sha256": image["sha256"], "gpu": counters}

    def _trace(self, count, filename):
        """Collect consecutive measured frames into a self-contained JSON trace in the active session."""
        path = (self.player.session / filename).resolve()
        if path.parent != self.player.session or path.suffix.lower() != ".json":
            raise ValueError("Use a JSON trace filename in the active player session.")
        if not 1 <= count <= 10000:
            raise ValueError("Trace length must be 1 to 10000 frames.")
        if path.exists():
            raise FileExistsError(path)
        frames = []
        for _ in range(count):
            measured = self.command("gpu")
            if frames and measured["frame"] != frames[-1]["frame"] + 1:
                raise RuntimeError("Frame gap in D3D11 trace.")
            frames.append(measured)
        payload = {"format": "helengine-windows-gpu/1", "package": self.player.package,
                   "scene": self.player.scene, "frames": frames}
        with path.open("x", encoding="utf-8") as output:
            json.dump(payload, output, separators=(",", ":"), allow_nan=False)
        return {"file": str(path), "count": count, "firstFrame": frames[0]["frame"], "totals": summarize_gpu(frames),
                "frame": frames[-1]["frame"], "sha256": frames[-1]["sha256"]}

    def _until_label(self, words):
        """Stop on a unique enabled label with an integer suffix, preserving every recorded step."""
        comparisons = {name: getattr(operator, name) for name in ("eq", "ne", "lt", "le", "gt", "ge")}
        if (len(words) < 5 or words[1] not in comparisons or not re.fullmatch(r"-?[0-9]{1,20}", words[2])
                or not re.fullmatch(r"[0-9]{1,4}", words[3]) or not 1 <= int(words[3]) <= 5000):
            raise ValueError("Use until eq|ne|lt|le|gt|ge VALUE 1..5000 LABEL PREFIX.")
        name = " ".join(words[4:])
        if len(name) > 128:
            raise ValueError("Expected at most 128 characters in the label prefix.")
        match_number = re.compile(re.escape(name) + r"\s+(-?[0-9]{1,20})")
        test = comparisons[words[1]]
        target, limit = int(words[2]), int(words[3])
        state = self.player.command("state")
        if not state["paused"]:
            raise ValueError("Pause before setting a label condition.")
        for advanced in range(limit + 1):
            value = None
            if state["ready"] and state["rendered"]:
                reply = self.player.command("labels")
                if reply["frame"] != state["frame"]:
                    raise RuntimeError("Player advanced while reading labels.")
                values = [int(m[1]) for label in reply["labels"] if label["enabled"]
                          and (m := match_number.fullmatch(label["text"] or ""))]
                if len(values) > 1:
                    raise ValueError("Ambiguous numeric label.")
                if values:
                    value = values[0]
            hit = value is not None and test(value, target)
            if hit or advanced == limit:
                return {"frame": state["frame"], "advanced": advanced, "label": name, "value": value, "hit": hit}
            previous = state["frame"]
            state = self.command("step")
            if not state["paused"] or state["frame"] != previous + 1:
                raise RuntimeError("Lost frame boundary.")

    def command(self, line):
        """Route normal controls unchanged until recording starts or a checkpoint is loaded."""
        if "\r" in line or "\n" in line or not line.strip():
            raise ValueError("Expected one command.")
        words = line.split()
        action = words[0]
        if line == "record":
            result = self._record()
        elif action == "until":
            result = self._until_label(words)
        elif line == "gpu":
            result = self._gpu()
        elif action == "trace" and len(words) >= 3:
            result = self._trace(int(words[1]), line.split(maxsplit=2)[2])
        elif action in {"save", "load", "rerun"} and len(words) >= 2:
            result = self._checkpoint(action, line.split(maxsplit=1)[1])
        elif not self.data or action in {"state", "hash", "pixel", "capture", "pause", "entity", "labels"}:
            result = self.player.command(line)
        else:
            branches = self.data["branches"]
            frames = branches[self.data["branch"]]
            if line == "timeline":
                result = {"tips": {name: len(items) - 1 for name, items in branches.items()},
                          "package": self.data["package"], "session": str(self.player.session)}
            elif action == "fork" and len(words) == 2:
                name = words[1]
                if not BRANCH.fullmatch(name) or name in branches:
                    raise ValueError("Expected a new branch name using letters, digits, - or _.")
                # Only the tip can receive new input. Earlier observations are immutable.
                prefix = frames[:self.data["tick"] + 1]
                prefix[-1] = {**prefix[-1], "inputs": prefix[-1]["inputs"].copy()}
                branches[name] = prefix
                result = {"parent": self.data["branch"]}
                self.data["branch"] = name
            elif action == "seek" and len(words) in {2, 3}:
                branch = words[2] if len(words) == 3 else self.data["branch"]
                result = self._restore(self.data, branch, int(words[1]))
            elif action == "replay" and len(words) in {1, 2}:
                branch = words[1] if len(words) == 2 else self.data["branch"]
                result = self._restore(self.data, branch, len(branches.get(branch, [])) - 1)
            else:
                result = self._edit(" ".join(words), frames)
        if self.data:
            result.update(branch=self.data["branch"], tick=self.data["tick"])
        return result
