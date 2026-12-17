# HelEngine Windows Host

This repository contains the Windows platform host and builder integration for HelEngine.

## Build

```powershell
dotnet run --project ..\helengine\tools\build-waiter\helengine.buildwaiter.csproj -- `
  --output ..\helprojs\city\windows-build `
  --require helengine_windows.exe `
  -- powershell -NoProfile -ExecutionPolicy Bypass -File ..\helengine\scripts\build-platform.ps1 `
  -Project ..\helprojs\city\project.heproj `
  -Platform windows `
  -Output ..\helprojs\city\windows-build
```

The Build Waiter returns successfully only after `helengine_windows.exe` is fresh and non-empty.

## Run In Emulator

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\launch_in_emulator.ps1 `
  -ArtifactPath ..\helprojs\city\windows-build\helengine_windows.exe
```

## Windows frame harness

Use Python 3.10+ and a trusted DirectX 11 Windows package built with this host. The CLI checks the executable for the v1 capability before launch. Older packages need a rebuild. The check identifies compatible builds and provides no security guarantees for untrusted binaries or game scripts.

From this repository, run the staged Demo Disc example or replace `$build` with another package directory or its `helengine_windows.exe`. The launcher requests a new lease via the local Sweet Storage MCP and prints its path and expiration. To reuse an existing lease, pass `--workspace $lease` with the absolute folder path.

```powershell
$build = '..\builds\windows-harness\demodisc'
python -B tools/windows_harness.py $build --scene skeletal_animation `
    -c ready -c 'step 2' -c 'capture first.bmp' -c 'step 24' -c 'capture next.bmp'
```

Omit `--scene` to use the packaged startup scene. Omit the `-c` arguments for an interactive or piped session. The first JSON line reports the private session path and paused initial state at frame 0. Each command returns one JSON line. Send `quit` or close stdin to finish. Keep any needed BMPs and logs before releasing the lease.

| Command | Behavior |
| --- | --- |
| `state` | Return frame number, pause status, back-buffer size, loaded scene IDs, loading and rendering flags, held keys and pointer. |
| `ready [N]` | Step a paused player until the scene and graphics pipelines are ready. Fail after N frames, default 600. Shader warmup can vary across runs. |
| `step [N]` | Advance a paused player by 1–10,000 frames, default 1. Each engine update uses a fixed 1/60 second. |
| `resume`, `pause` | Run continuously at up to 60 fps or stop at an update boundary. |
| `down space`, `up space` | Hold or release a virtual key. Use letters, digits, arrows, back, tab, enter, escape, space or numeric engine key codes above 9. Step between press and release. |
| `pointer 80 60 1` | Set virtual client X and Y plus the left button (1 pressed, 0 released). |
| `capture view.bmp` | Save the last completed internal frame inside the session without advancing time. Existing files are preserved. |

The launcher copies the player and runtime assets into a new subfolder of the lease. The child receives anonymous stdio pipes and uses a hidden normal Win32 window on an inactive private desktop. It never presents the DX11 swap chain. Only the resolved back buffer is read. The harness bypasses native keyboard and cursor polling, audio playback and the debug REST listener. Ordinary launches keep their usual behavior. The launcher has no attach mode. Exit code 4 indicates that Windows could not establish the private desktop.

Run the protocol tests with `python -B tests/test_windows_harness.py -v`. To include the native test, use the lease path from the first JSON line as `$lease` and set the following variables. The test verifies that Space toggles the Demo Disc skeletal animation independently of the host clock.

```powershell
$env:WINDOWS_TEST_BUILD = $build
$env:WINDOWS_TEST_LEASE = $lease
$env:WINDOWS_TEST_SCENE = 'skeletal_animation'
python -B tests/test_windows_harness.py -v
```

## Multiple Windows (stage 3c)

Repeat `--window tag,mode,left,top,width,height` to add views of the running scene. Modes are `normal`, `overlay` and `desktop`; normal and overlay positions follow the selected DPI context; desktop bounds are physical screen pixels. Each view shares the simulation and GPU assets, and owns its presentation surface.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\launch_in_emulator.ps1 `
  -ArtifactPath C:\dev\helworks\builds\multiple-windows\regression-integrated\player\helengine_windows.exe `
  -ArgumentList @('--scene', 'axis_test', `
    '--window', 'preview,normal,700,40,640,360', `
    '--window', 'glass,overlay,0,0,640,360')
```

Closing a secondary view leaves the player running. Closing the primary view ends the process. See the [stage 3c design and validation](docs/superpowers/specs/2026-10-06-multiple-windows-design.md) for configuration limits, captures, and the shared-scene scope.

## Camera Routing

Cameras can select a view using `OutputWindowTag`: empty renders in every view, main selects the primary, and a secondary tag such as glass selects that named view. Combine this with existing layer masks to show wallpaper and overlay UI from separate cameras in one scene and simulation.

Pointer routing uses the selected input view's camera assignments. Camera-bound UI viewports, anchors and reference-canvas scaling follow that camera's window size and react independently to resizing. Shared cameras and screen-bound viewports use the primary size. See the [camera routing design and validation](docs/superpowers/specs/2026-10-11-window-camera-routing-design.md) for authoring and lifecycle rules.

## Desktop Background (stage 3d)

Use `--window-mode desktop` to cover every startup monitor behind desktop icons. Add `--window wallpaper,desktop,left,top,width,height` for an explicit wallpaper view alongside ordinary or overlay windows. Desktop views are opaque, ignore input, and open without activation.

See the [stage 3d design and validation](docs/superpowers/specs/2026-10-11-desktop-background-design.md) for Explorer compatibility, DPI policy, diagnostics, and the current DemoDisc asset-migration limitation.

## More Docs

- [Docker Build Notes](docs/Docker.md)
- [Platform Notes](docs/PlatformNotes.md)
- [Windows Profiler Capture](docs/WindowsProfilerCapture.md)
