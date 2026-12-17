"""Run a trusted HelEngine Windows build on its own hidden desktop and control it over stdio."""

import argparse
from hashlib import sha256
import json
import math
import os
from pathlib import Path
from queue import Queue, Empty
import shutil
import struct
import subprocess
import sys
from threading import Thread, Timer
import uuid

from windows_timeline import Timeline

CAPABILITY = "HELENGINE_WINDOWS_HARNESS_V1"
KEYS = {"back": 8, "tab": 9, "enter": 13, "escape": 27, "space": 32,
        "left": 37, "up": 38, "right": 39, "down": 40}
KEYS.update({key.lower(): ord(key) for key in "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"})


def rpc(process, request_id, method, params):
    """Send one stdio MCP request and ignore unrelated notifications."""
    request = {"jsonrpc": "2.0", "id": request_id, "method": method, "params": params}
    process.stdin.write(json.dumps(request) + "\n")
    process.stdin.flush()
    for line in process.stdout:
        reply = json.loads(line)
        if reply.get("id") == request_id:
            if "error" in reply:
                raise RuntimeError(f"Sweet Storage {method} failed: {reply['error']}")
            return reply["result"]
    raise RuntimeError("Sweet Storage closed its MCP stream or timed out. Check the service and list leases before retrying.")


def request_workspace():
    """Ask the local Sweet Storage launcher for one private lease and retain its expiry."""
    storage = Path(r"C:\dev\storage\server\bin\Release\net10.0-windows\Storage.exe")
    if not storage.is_file():
        raise RuntimeError(f"Sweet Storage missing at {storage}. Supply --workspace with an existing lease.")
    with subprocess.Popen([storage, "--mcp-stdio"], creationflags=subprocess.CREATE_NO_WINDOW,
                          env={**os.environ, "Logging__LogLevel__Default": "Warning"},
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding="utf-8") as process:
        deadline = Timer(45, process.kill)
        deadline.daemon = True
        deadline.start()
        try:
            rpc(process, 1, "initialize", {"protocolVersion": "2025-11-25", "capabilities": {},
                                           "clientInfo": {"name": "windows-harness", "version": "1"}})
            process.stdin.write('{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
            result = rpc(process, 2, "tools/call", {"name": "request_folder", "arguments": {
                "task": "windows-player", "owner": "helengine-windows/windows-harness"}})
            text = result["content"][0]["text"]
            if result.get("isError"):
                raise RuntimeError(f"Sweet Storage request_folder failed: {text}")
            return json.loads(text)
        finally:
            process.stdin.close()
            process.wait()
            deadline.cancel()


def resolve_player(build):
    """Reject unsupported players before starting any subprocess or requesting storage."""
    source = build.resolve(strict=True)
    if source.is_dir():
        source /= "helengine_windows.exe"
    if source.name.lower() != "helengine_windows.exe" or CAPABILITY.encode() not in source.read_bytes():
        raise ValueError("This player lacks the Windows frame harness. Rebuild with the current Windows host.")
    return source


def stage(source, workspace):
    """Copy the runtime into a fresh session without modifying the package."""
    root = workspace.resolve(strict=True)
    if not root.is_dir() or not root.is_relative_to(Path(r"C:\sweet-temp")) or len(root.parts) < 3:
        raise ValueError("Use the directory returned by Sweet Storage request_folder.")
    session = root / ("player-" + uuid.uuid4().hex)
    session.mkdir()
    player = session / source.name
    shutil.copyfile(source, player)
    for name in ("cooked", "runtime", "streamline"):
        directory = source.parent / name
        if directory.is_dir():
            shutil.copytree(directory, session / name)
    for library in source.parent.glob("*.dll"):
        shutil.copyfile(library, session / library.name)
    return player


def package_digest(player):
    """Bind recordings to staged executable, libraries and content before game startup writes files."""
    digest = sha256()
    for path in sorted(player.parent.rglob("*")):
        if path.is_file():
            digest.update(path.relative_to(player.parent).as_posix().encode("utf-8") + b"\0")
            with path.open("rb") as stream:
                content = sha256()
                while block := stream.read(1024 * 1024):
                    content.update(block)
                digest.update(content.digest())
    return digest.hexdigest()


def read_replies(stream, replies):
    """Keep binary payloads aligned with their JSON headers, also on short reads or exit."""
    try:
        while line := stream.readline(65536):
            reply = json.loads(line)
            size = reply.get("bytes", 0)
            if size:
                if not 0 < size <= 256 * 1024 * 1024 or size != 4 * reply["width"] * reply["height"]:
                    raise ValueError("Invalid back-buffer dimensions.")
                pixels = stream.read(size)
                if len(pixels) != size:
                    raise ValueError("Incomplete back-buffer readback.")
                reply["pixels"] = pixels
            replies.put(reply)
    except (ValueError, KeyError, OSError, TypeError) as error:
        replies.put(error)
    finally:
        replies.put(None)


def save_bmp(path, reply):
    """Save a top-down, uncompressed BGRA framebuffer and refuse to overwrite existing files."""
    pixels = reply.pop("pixels")
    with path.open("xb") as image:
        image.write(struct.pack("<2sIII", b"BM", 54 + len(pixels), 0, 54))
        image.write(struct.pack("<IiiHHIIiiII", 40, reply["width"], -reply["height"],
                                1, 32, 0, len(pixels), 0, 0, 0, 0))
        image.write(pixels)
    reply["file"] = str(path)


class Player:
    """One synchronous command session that owns and reaps only the player it started."""

    def __init__(self, build, workspace=None, scene=None, timeout=90):
        """Create fresh pipes, isolated logs and a fixed 60 Hz simulation clock."""
        source = resolve_player(build)
        self.source = source
        self.scene = scene
        self.lease = request_workspace() if workspace is None else {"path": str(workspace)}
        player = stage(source, Path(self.lease["path"]))
        self.package = package_digest(player)
        self.session = player.parent
        self.timeout = timeout
        self.replies = Queue()
        environment = {k: v for k, v in os.environ.items() if not k.upper().startswith("HELENGINE_")}
        environment.update(HELENGINE_BINARY_STDIO="1", HELENGINE_HIDE_CONSOLE="1", HELENGINE_MAX_FPS="60",
                           TEMP=str(self.session), TMP=str(self.session))
        environment[CAPABILITY] = "1"
        args = [player, "--window-mode", "normal", "--window-visibility", "hidden",
                "--idle-throttle", "off", "--fixed-delta", str(1 / 60)]
        if scene:
            args.extend(["--scene", scene])
        self.child = subprocess.Popen(args, cwd=self.session, env=environment,
                                      creationflags=subprocess.CREATE_NO_WINDOW,
                                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.reader = Thread(target=read_replies, args=(self.child.stdout, self.replies), daemon=True)
        self.diagnostics = Thread(target=self._drain_logs, daemon=True)
        self.reader.start()
        self.diagnostics.start()

    def restart(self):
        """Stage another independent player while preserving this one for transactional replay."""
        return Player(self.source, Path(self.lease["path"]), self.scene, self.timeout)

    def _drain_logs(self):
        """Keep diagnostic output from blocking the render thread."""
        with (self.session / "diagnostics.log").open("wb") as log:
            shutil.copyfileobj(self.child.stderr, log)

    def __enter__(self):
        """Expose this single player's controls to the caller."""
        return self

    def __exit__(self, exc_type, exc, traceback):
        """EOF releases a paused or running player, including after protocol errors."""
        try:
            self.child.stdin.close()
            self.child.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.child.kill()
            self.child.wait()
        finally:
            self.reader.join()
            self.diagnostics.join()
            self.child.stdout.close()
            self.child.stderr.close()
        if self.child.returncode and exc is None:
            raise RuntimeError(f"Player exited with {self.child.returncode}. See {self.session}")

    def command(self, line):
        """Apply one operation and return the exact state acknowledged by the player."""
        if not line.strip() or "\n" in line or "\r" in line:
            raise ValueError("Expected one non-empty command.")
        words = line.strip().split()
        action = words[0]
        if action == "capture" and len(words) > 1:
            path = Path(line.strip().split(maxsplit=1)[1])
            if not path.is_absolute():
                path = self.session / path
            path = path.resolve()
            if path.parent != self.session or path.suffix.lower() != ".bmp":
                raise ValueError("Use a BMP filename within the player session.")
            wire = "frame"
        elif action == "hash" and len(words) == 1:
            wire = "frame"
        elif action == "pixel" and len(words) == 3:
            x, y = map(int, words[1:])
            wire = "frame"
        elif action == "entity" and len(words) == 2:
            wire = f"entity {int(words[1])}"
        elif action == "position" and len(words) == 5:
            coordinates = list(map(float, words[2:]))
            if not all(math.isfinite(value) for value in coordinates):
                raise ValueError("Expected finite coordinates.")
            wire = f"position {int(words[1])} " + " ".join(map(str, coordinates))
        elif action in {"down", "up"} and len(words) == 2:
            key = KEYS.get(words[1].lower(), words[1])
            wire = f"{action} {int(key)}"
        elif action in {"pause", "resume", "state", "labels", "gpu"} and len(words) == 1:
            wire = action
        elif action in {"step", "ready"} and len(words) in {1, 2}:
            count = words[1] if len(words) == 2 else ("1" if action == "step" else "600")
            wire = f"{action} {count}"
        elif action == "pointer" and len(words) == 4:
            wire = " ".join(words)
        else:
            raise ValueError("Expected state, step [N], ready [N], pause, resume, down/up KEY, pointer X Y 0|1, "
                             "labels, entity INDEX, position INDEX X Y Z, gpu, trace N NAME.json, hash, pixel X Y or capture NAME.bmp.")
        if len(wire) > 120:
            raise ValueError("Command too long.")
        self.child.stdin.write((wire + "\n").encode("ascii"))
        self.child.stdin.flush()
        try:
            reply = self.replies.get(timeout=self.timeout)
        except Empty:
            raise TimeoutError(f"Player timed out on {wire}. See {self.session}") from None
        if reply is None:
            code = self.child.poll()
            raise RuntimeError(f"Player pipe closed (exit {code}). See {self.session}")
        if isinstance(reply, Exception):
            raise reply
        if "error" in reply:
            raise ValueError(f"{wire}: {reply['error']}")
        if action == "ready" and not (reply["ready"] and reply["rendered"]):
            raise TimeoutError(f"Scene or rendering still loading after {wire}. See {self.session}")
        if action == "capture":
            save_bmp(path, reply)
        elif action == "hash":
            reply["sha256"] = sha256(reply.pop("pixels")).hexdigest()
        elif action == "pixel":
            if not (0 <= x < reply["width"] and 0 <= y < reply["height"]):
                raise ValueError("Pixel outside the back buffer.")
            start = 4 * (y * reply["width"] + x)
            reply.update(x=x, y=y, bgra=list(reply.pop("pixels")[start:start + 4]))
        return reply


def main():
    """Read one command per line or a repeatable sequence of -c arguments."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="Windows package directory or helengine_windows.exe")
    parser.add_argument("--workspace", type=Path, help="reuse a Sweet Storage lease instead of requesting a new one")
    parser.add_argument("--scene", help="packaged scene ID")
    parser.add_argument("-c", "--command", action="append", help="repeat per command, defaults to stdin")
    args = parser.parse_args()
    try:
        with Timeline(Player(args.build, args.workspace, args.scene)) as player:
            print(json.dumps({"session": str(player.session), "lease": player.lease, **player.command("state")}), flush=True)
            for line in args.command or sys.stdin:
                if line.strip() == "quit":
                    break
                if line.strip():
                    print(json.dumps(player.command(line.strip())), flush=True)
    except (ValueError, OSError, RuntimeError) as error:
        parser.exit(1, f"windows_harness: {error}\n")


if __name__ == "__main__":
    main()
