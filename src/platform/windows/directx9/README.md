# Native Direct3D 9 renderer

This engine backend consumes generated Core cameras, ordered 3D/2D queues, indexed runtime models and shader material layouts. It contains no game code or host loop. The host owns `DirectX9Bootstrap`, `DirectX9RenderManager2D` and `DirectX9RenderManager3D` in that lifetime order; it registers the two managers with the same Core and registers the window through Core's existing API. Per frame: `Begin()`, `core.Draw()`, `End(present)`. `Begin()==false` means device loss, not a simulated frame. Resize the bootstrap outside a frame. Call `ReadBackbuffer` after `End(false)` into a matching `D3DPOOL_SYSTEMMEM` surface for private harness inspection.

Link `helengine_directx9` from this directory's CMakeLists. Supply `HELENGINE_CORE_CPP_ROOT` with the official generated Core directory. The native code follows the generated numeric policy and converts explicitly to IEEE32 at GPU boundaries. It needs only Windows SDK `d3d9` and `d3dcompiler`, with no D3DX dependency.

Models retain authored 16/32-bit topology and submeshes. One managed-pool, write-only vertex buffer is updated from each Core-evaluated skin pose, reusing CPU staging storage. No pose archive or triangle animation is created. These resources survive D3D9 resets; update throughput has not been measured. Skin channel mismatch returns false before the live buffer is touched. RGBA8 textures preserve source alpha while converting channel order to D3D9 BGRA storage. Opaque, straight alpha blend, depth and culling come from Core materials.

ShaderRuntimeMaterial uses its actual packaged SM3 vertex/pixel pair, selected by program name, target and variant. Per-stage bindings come from real CTAB metadata; the consumer removes the official shared binding-policy shifts. The Core 224-byte TransformBuffer retains column-major matrices and the same member offsets as DX11. Material constants and textures resolve by name with inherited instance values. Tint, unlit behavior and binary opacity remain in the authored shader; no b3/c3 equivalence or game-specific mask name is assumed. Generic RuntimeMaterial retains the engine's existing fixed pipeline. Program resources are released with their root material, and instances borrow that root pair.

The ordered HUD supports glyphs, textured quads with rotation, filled rounded panels and nested clips. Unsupported camera render targets, panel borders, live shader replacement, cube textures and unknown commands throw diagnostic errors. Packaged shaders must use the supported indexed position/normal/UV mesh ABI, float-register ranges and 2D combined samplers. Shadows, HDR, multiple windows and post-processing have not been implemented or verified by this change.

## Repeatable validation

Configure this folder with CMake and `-DHELENGINE_CORE_CPP_ROOT=<absolute-generated-core-path>`, using a leased Sweet Storage build folder. Run through `C:\dev\helprojs\Invoke-QuietTask.ps1` with `TEMP` and `TMP` set to that lease. Build with `--config Release --parallel 2 -- /nodeReuse:false` and one target at a time:

- `helengine_directx9`: compiles the actual renderer against official generated contracts.
- `check_directx9_cpu`: executes production column-major matrix packing, pixel transfer/row padding, rejected row sizes, pose channel compatibility and nested/disjoint clip tests.
- `check_directx9_shaders`: compiles actual VS/PS stages to Shader Model 3 without initializing the GPU.
- `check_directx9_gpu`: opt-in isolated GPU fixture; creates only its own hidden window and reads only its own backbuffer. Checks indexed coverage, UV selection, tint, alpha 127/128 cutoff, cutoff after tint, blend, changed vertex coverage and managed-buffer resize survival. Requires separately coordinated GPU authorization; excluded from default build.

2026-12-23: renderer compilation and CPU/shader targets passed against the read-only Windows generated Core from 2026-12-17. This establishes C++ contract compatibility, not final linking or gameplay execution with the current Core. GPU fixture compiled; sandbox execution failed at CreateDevice (0x8876086C). Automatic approval review rejected execution outside the sandbox because of the original ongoing window measurement. GPU execution remains pending; do not present it as a GPU pass. The current integrated player, actual skin updates/releases, frame pixels, input response and performance still need their own run.

Sources were checked against Core APIs, the existing native DX11 bridge, and the C# DX9 renderer. A bounded C# Busca scan found no native engine DX9 implementation; its broad checkout scan encountered four invalid-UTF8 third-party header files, so that broad inventory is incomplete.

2026-12-23 SM3 integration: the packaged program consumer compiled against current official generated Core contracts, and CPU matrix/pixel/clip/pose tests passed. The actual shared campaign HLSL compiled to VS3/PS3 and VS4/PS4 with matching logical transform/tint/mask buffer sizes. This does not establish GPU output or the complete scene's execution; those checks belong to the integrated current player. Begin/End/Present and the backbuffer readback protocol are unchanged.

### 2026-12-23 integrated renderer validation

The current player links the Core generated from C# and accepts the same scene and material definitions as the other Windows profiles. Use the Windows builder with `--graphics-profile directx9`. It selects shader model 3. The default profile remains Direct3D 11. Reuse the same source project for `directx11` and `vulkan`.

The `check_directx9_cpu`, `check_directx9_shaders` and `check_directx9_gpu` targets passed in a graphics session. The last one creates its own hidden windows and checks the 1280 × 720 target, five pixel samples and resource reuse after resizing. The ordinary player now presents the two-material unlit fixture. Its final 1280 × 720 backbuffer matches the Vulkan fixture byte for byte. The camera clear uses nearest UNORM8 conversion. In the standard shader, the W component of material flags selects unlit rendering. Only the four inactive standard shadow-cube inputs are skipped in this branch.

The isolated desktop used by the binary frame protocol still rejects D3D9 device creation with HRESULT 0x8876086C on the test machine. No fallback is automatic. The ordinary-window test uses the player's own capture option. It provides no evidence about input injection, animated actors, level materials or gameplay performance.
