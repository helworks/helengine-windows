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
| `hash`, `pixel X Y` | Return the SHA-256 of the raw top-down BGRA bytes or one BGRA sample. Neither command writes a file. |
| `entity INDEX` | Read a paused, loaded entity's scene runtime ID, position, frame and entity count. Start at index 0. |
| `labels` | Read text components in registered entities of a paused, loaded scene. Each entry carries entity and component indices, runtime ID, entity hierarchy status and the current text. It describes engine state before any subsequent render. Replies must fit one 64 KiB protocol line. |
| `position INDEX X Y Z` | Edit the selected position through the engine setter while paused. The image updates on the next draw. |

The launcher copies the player and runtime assets into a new subfolder of the lease. The child receives anonymous stdio pipes and uses a hidden normal Win32 window on an inactive private desktop. It never presents the DX11 swap chain. Only the resolved back buffer is read. The harness bypasses native keyboard and cursor polling, audio playback and the debug REST listener. Ordinary launches keep their usual behavior. The launcher has no attach mode. Exit code 4 indicates that Windows could not establish the private desktop.

### Inspect the Direct3D 11 pipeline

Use a player built with the pipeline tracer. After `ready`, `gpu` advances one paused frame and returns the frame state, resolved BGRA SHA-256 and hardware counters. `trace N NAME.json` collects 1 to 10,000 consecutive measured frames in the active session and returns the path, frame range and totals by region. It refuses to overwrite an existing file.

```powershell
python -B tools/windows_harness.py $build --scene skeletal_animation `
    -c record -c gpu -c 'trace 4 moving.json' -c 'down space' `
    -c 'trace 4 frozen.json' -c 'up space' -c 'save route.json' -c replay
```

The `helengine-windows-gpu/1` trace contains the package digest, startup scene and ordered frames. Each frame includes held keys, virtual pointer, dimensions, scene state and image hash. During recording it also carries the timeline branch and tick. Each GPU record includes sample count, DXGI output format, D3D feature level and four regions in submission order.

| Region | Commands covered |
| --- | --- |
| `update` | Engine update and application service refresh |
| `draw` | Engine draw |
| `resolve` | Output resolution |
| `finish` | End of GPU render segment and temporal frame |

For each region the D3D11 immediate context reports input assembler vertices and primitives, vertex, hull, domain, geometry, pixel and compute shader invocations, geometry output primitives, clipper inputs and outputs, and samples passing depth and stencil. A background clear or resource copy can yield zero shader work. The counts do not identify individual draw calls or measure elapsed GPU time. `endState` describes the bindings at the end of the region. It includes primitive topology, vertex slot 0 stride and offset, color slot 0 and depth view formats (null if unbound), and viewports as X, Y, width, height, minimum depth and maximum depth.

The tracer creates pipeline statistics and occlusion queries only on measured steps. It requests completion and reads the internal frame before advancing again, which can slow execution. Timelines verify images and controls independently of device counters. Keep trace files separately. For native validation set `WINDOWS_TEST_GPU_BUILD` to the tracing package, `WINDOWS_TEST_LEASE` to a private Sweet Storage directory and run `python -B tests/test_windows_gpu.py -v`.

### Replay and branch a paused run

Use `record` as the first control after startup. For example, pause the Demo Disc ray with Space, return to its input boundary and show the reference pose with B on a second branch.

```powershell
python -B tools/windows_harness.py $build --scene skeletal_animation `
    -c record -c 'step 2' -c 'down space' -c 'pointer 40 30 1' `
    -c 'step 2' -c 'up space' -c 'pointer 40 30 0' -c 'until-change 4' `
    -c 'seek 2' -c 'fork reference' -c 'down b' -c 'step 6' `
    -c 'save trace.json' -c 'replay main' -c timeline
```

| Command | Behavior |
| --- | --- |
| `record` | Wait for readiness, then advance eight updates. This observed frame becomes tick 0 of `main`. |
| `step N` | Record every completed frame, including scenes, readiness, dimensions, held controls and the framebuffer digest. |
| `until-change [N]` | Stop at the first different image or after N frames (default 60). Returns `advanced` and `changed`. |
| `seek TICK [BRANCH]` | Reconstruct a recorded tick including the input changes at that boundary. The active branch is the default. |
| `fork NAME` | Copy history through the cursor and switch to a new branch. Required before editing an earlier tick. |
| `replay [BRANCH]` | Replay to a branch tip in a fresh process, checking every recorded tick and event in order. |
| `timeline` | List branch tips, the cursor, the active player directory and the staged package digest. |
| `save NAME.json` | Save all branches and the cursor under the original session directory. The reply contains the absolute path. |
| `load PATH.json` | Restore the saved cursor using the same scene and package. Relative paths use the original session directory. Use the absolute path for another invocation. |
| `rerun PATH.json` | At boot, apply the saved branch's keyboard and pointer inputs through its saved cursor. Allows another build of the same scene. Returns the first differing tick, changed fields, package digests and counts. |

Recording keeps the player paused between commands. A key or pointer change at tick T is sampled by the next update. Entity edits are immediate and record the resulting entity identity and position. Entity indices follow the engine's current registration order. Recheck the runtime ID after scene changes. Entity commands require a rebuild of older v1 hosts.

Each restore stages a new player, scans the first 33 ready frames for the recorded starting image and state, then checks every tick through the requested cursor. The previous player remains paused until verification succeeds. A mismatch reports the first divergent tick and field. The Python `Timeline` API keeps the previous session available on failure. The CLI exits on errors. Successful restores return the new session path, native anchor frame and verified frame count. Native frame numbers can differ because of asynchronous startup. Captures follow the active player.

Checkpoints are input logs with observations, limited to 64 MiB. They reconstruct observable behavior by replay. They do not serialize heaps, threads, GPU resources, external I/O or hidden game state. Identical images can occur at different game times. A title with nondeterministic startup or external dependencies may diverge. Retain needed recordings before releasing storage. Replay stages another package copy per attempt, and each recorded frame incurs a GPU readback.

To compare builds, start the new package with `-c "rerun $trace"`, using the absolute checkpoint path for `$trace`. This compares ticks relative to each build's own readiness plus eight updates. Shader warm-up can shift the animation phase, so a reported difference alone cannot establish its cause. Use `-c "rerun --align $trace"` when the scene starts identically in both builds. This requires an exact match for the initial image and controls before the first recorded input. The new run becomes a separate recording. Use `save` to keep it. Scene mismatches and entity edits are rejected for cross-build comparison.

### Validate locally

Use a private directory from Sweet Storage `request_folder` for `$lease`. The test package must contain the animated Demo Disc scene. Set `WINDOWS_TEST_ENTITY_BUILD` only for a host built with the entity commands.

To build the scene with the portable editor, run these commands from a Visual Studio development shell with the Windows SDK available on PATH, INCLUDE and LIB. The working directories stay inside the lease.

```powershell
$env:TEMP = $env:TMP = $lease
$env:CMAKE_BUILD_PARALLEL_LEVEL = '2'
$build = Join-Path $lease 'demo'
& ..\helengine\scripts\build-platform.ps1 -Project C:\dev\helprojs\demodisc\project.heproj `
    -Platform windows -Configuration Release -Output $build -CacheRoot "$lease\cache" `
    -AdditionalArgs @('--scenes=skeletal_animation')
```

```powershell
$env:TEMP = $env:TMP = $env:WINDOWS_TEST_LEASE = $lease
$env:WINDOWS_TEST_BUILD = (Resolve-Path $build).Path
$env:WINDOWS_TEST_SCENE = 'skeletal_animation'
$env:WINDOWS_TEST_ENTITY_BUILD = $env:WINDOWS_TEST_BUILD
python -B tests/test_windows_harness.py -v
```

### Compare the Demo Disc Code builds

The Windows check uses the prepared `DemoDiscMainMenu;harness-code` subset. In the sibling PS1 repository, `tools/harness/ps1-code/menu-route/prepare.py` creates the two isolated project copies under `HELWORKS_SWEET_TEMP`. It checks the source inventory and the one-byte C# change from `CodeGain = 3u` to `CodeGain = 5u`. For a full rebuild, pass each private `game/project.heproj` to the Windows build command above with `-AdditionalArgs @('--scenes=DemoDiscMainMenu;harness-code')` and separate output folders.

Run the following from this repository with a private lease. Both packages need the `labels` command.

```powershell
$env:TEMP = $env:TMP = $env:WINDOWS_TEST_LEASE = $lease
$pair = (Resolve-Path '..\builds\windows-harness\code-menu').Path
$env:WINDOWS_TEST_CODE_A = "$pair\A"
$env:WINDOWS_TEST_CODE_B = "$pair\B"
python -B tests/test_windows_code.py -v
python -B tools/windows_harness.py "$pair\B" --scene DemoDiscMainMenu --workspace $lease `
    -c "rerun --align $pair\route.json" -c labels
```

The test records two virtual Enter presses on A, runs a fresh A control and replays on B. It checks all control frames, requires four input edges, checks the game update and compares the two final framebuffer hashes. At update 45 the text components should report 136 on A and 226 on B. The test prints the path of `code-results.json` beside the recording. These observations cover the engine's registered label strings and internal image hashes. They do not measure GPU presentation latency.

The local pair used the editor's generated Release Core, startup manifests and cooked scene data. Only the Harness module needed another C# conversion. Re-running the published C++ generator on the build graph's `code-projects/Harness/Harness.csproj` reproduced the four original Harness sources byte for byte on A. The B conversion changed one byte in the generated gain constant. Each native build used a fresh source tree with the corresponding complete module output and a separate CMake build directory. A different scene, engine, profile or module dependency can require regenerating the graph. Never edit generated files to simulate the source change.

For the narrow constant-only iteration, retain the editor publication (`$publish`), its restore artifacts (`$env:ArtifactsPath`), the complete `build-graph` directory (`$graph`) and the private project it references. Run this from that private project's root first with the original source, then after applying the authored C# change there. Select a new output directory each time. These arguments apply to the tested Windows Release profile with 32-bit arithmetic and storage.

```powershell
$module = Join-Path $lease ("Harness-" + [guid]::NewGuid().ToString('N'))
& "$publish\codegen\codegen.exe" --cpp --project "$graph\code-projects\Harness\Harness.csproj" `
    --output $module --platform windows --language cpp --endianness little `
    --feature-catalog "$env:HELENGINE_SOURCE_ROOT\engine\helengine.editor\codegen\features\helengine-feature-catalog.json" `
    --set runtime-specialization=windows-loose-files --set include-project-defined-preprocessor-symbols=true `
    --set 'additional-preprocessor-symbols=DESKTOP_PLATFORM,HELENGINE_ENV_RELEASE,HELENGINE_RUNTIME_SUPPORTS_RENDER_MANAGER_2D_TEXTURE_RELEASE_FLUSH,HELENGINE_CODEGEN_DISABLE_MENU_REFLECTION' `
    --set 'codegen-enabled-features=host_file_system;runtime_profiler' `
    --set codegen-use-exceptions=true --set codegen-use-rtti=true `
    --set real-storage-bits=32 --set real-arithmetic-bits=32 --set write-conversion-report=true
```

Check `HarnessSceneComponent.cpp`, `HarnessSceneComponent.hpp`, `HarnessState.cpp` and `HarnessState.hpp` against `$graph\generated-core` before using this shortcut. If the A control differs, use the full editor builds. Stage those four compiler outputs as a unit in each fresh generated-core and cooked code tree. Build the `helengine_windows` target with `HELENGINE_CORE_CPP_ROOT` set to that staged generated-core, `HELENGINE_CODE_ROOT` to its package code directory and `HELENGINE_WINDOWS_NATIVE_PROFILE=Release`. The complete runtime package also needs the matching cooked content and Streamline files.

### Keep the engine object between C# edits

For local iteration, configure a dedicated Ninja directory once. Set `$core` and `$package` to the private, staged generated-core and package paths described above. CMake reads the generator's ordered list of C++ includes. It groups the selected files into one translation unit and the rest into another. The generator's original file stays intact. Without the option, the host continues to compile the original unity file.

```powershell
$native = Join-Path $lease 'iteration'
$group = 'HarnessSceneComponent.cpp;HarnessState.cpp;GeneratedRuntimeHarnessSceneComponentDeserializer.cpp;RoundedRectComponent.cpp'
cmake -S . -B $native -G Ninja -DCMAKE_BUILD_TYPE=Release -DHELENGINE_WINDOWS_NATIVE_PROFILE=Release `
    "-DHELENGINE_CORE_CPP_ROOT=$core" "-DHELENGINE_CODE_ROOT=$package\code" `
    "-DHELENGINE_WINDOWS_ITERATION_SOURCES=$group"
cmake --build $native --target helengine_windows --parallel 2
```

After each module conversion use the same build directory. `copy_if_different` preserves timestamps for unchanged headers. Keep the corresponding cooked files in sync when assembling the runtime package.

```powershell
$sources = (Get-ChildItem "$module\Harness*" -File).FullName
cmake -E copy_if_different $sources $core
cmake --build $native --target helengine_windows --parallel 2
```

This grouping includes the component deserializer that uses the edited header and the rounded rectangle implementation required by the component's dynamic cast. Different scenes can require different groups. The option accepts paths relative to the generated root in a simple include-only unity file. Unknown names and unsupported directives fail configuration. Clear `HELENGINE_WINDOWS_ITERATION_SOURCES` to restore the original build. Check the compiler log for `unity_gameplay` and run the menu probe after changes. Header dependencies shared between groups may require recompiling both.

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
