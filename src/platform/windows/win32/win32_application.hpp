#pragma once

#include <Windows.h>
#include "platform/windows/win32/win32_binary_stdio.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "platform/windows/runtime/runtime_render_diagnostics.hpp"
#include "platform/windows/runtime/runtime_player_profile.hpp"
#include "platform/windows/runtime/runtime_memory_diagnostics_provider.hpp"
#include "platform/windows/win32/win32_command_line_options.hpp"
#include "platform/windows/win32/win32_dpi_awareness_settings.hpp"
#include "platform/windows/win32/win32_window_mode_settings.hpp"

class CameraClearSettings;
class CameraComponent;
class Asset;
class Core;
class LogEntry;
class FontAsset;
class MeshComponent;
class PlatformInfo;
class RenderManager2D;
class RenderManager3D;
class RuntimeSceneCatalog;
class PlatformSettingsConfiguration;
class SceneAsset;
class float4;

namespace helengine::windows {
    class DirectX9Bootstrap;
    class Win32VulkanBootstrap;
    class DirectX11BackBufferCapture;
    class DirectX11Bootstrap;
    class DirectX11PipelineTrace;
    class DirectX11HostFingerprint;
    class DirectX11Presenter;
    class Win32ActivityTracker;
    class Win32ApplicationServices;
    class Win32AudioBackend;
    class Win32IdleFramePacer;
    class Win32InputBackend;
    class Win32OverlayHitTestController;
    class Win32RenderManager2D;
    class Win32RenderManager3D;
    class Win32Window;
    class Win32SecondaryWindow;

    /// Owns Windows host startup and the main message/render loop for the native player.
    class Win32Application {
#if __has_include("Core.hpp")
        /// Retains the user-authored catalog until the borrowing core is disposed.
        std::unique_ptr<::PlatformSettingsConfiguration> RuntimeSettings;
#endif
#if defined(HELENGINE_WINDOWS_HAS_APPLICATION_SERVICES)
        /// Owns platform backends after Core disposal and before renderer/window destruction.
        std::unique_ptr<Win32ApplicationServices> ApplicationServices;
#endif
    public:
        /// Creates the application runner with no initialized native resources.
        Win32Application();

        /// Releases native bootstrap objects after the application loop finishes.
        ~Win32Application();

        /// Boots the native Windows player chosen at build time.
        int Run();

    private:
        /// <summary>Drives the private renderer from a single inherited command stream without presenting it.</summary>
        void RunFrameHarness();

        /// Reads one already completed game frame without presenting it or advancing simulation.
        std::vector<uint8_t> ReadCurrentFrame(int& width, int& height) const;

        /// Keeps binary stdout independent of diagnostic output for inherited stdio sessions.
        Win32BinaryStdio BinaryStdio;
#if __has_include("Core.hpp") && __has_include("LogEntry.hpp")
        /// <summary>Nonzero only while the diagnostic sink is attached to this player's main thread.</summary>
        DWORD CoreMessageThread = 0;
        /// <summary>Forwards Core messages with completed presentation counters to the inherited diagnostic pipe.</summary>
        void ForwardCoreMessage(::LogEntry entry);
#endif
        /// Creates the main native window for the player host.
        void CreateMainWindow();

        /// Creates the selected renderer and presentation resources for the main window.
        void CreateGraphicsBootstrap();

        /// Initializes explicitly configured secondary views before the shared core starts.
        void CreateSecondaryWindows();

        /// Reapplies existing desktop and monitor-filling overlay bounds once after a display/DPI event batch.
        void RefreshDesktopMonitorBounds();

        /// Enumerates primary desktop coverage and validates automatic view limits and reserved tags before creation.
        void ConfigureDesktopMonitors(const Win32WindowModeSettings& windowModeSettings);

        /// Updates the shared core once, then draws and presents every live view.
        void RenderMultiWindowFrame(bool immediateFrame);

        /// Logs first-frame boundaries for every output without changing presentation or input policy.
        void TraceFirstMultiWindowFrame(const char* stage,const char* tag) const;

        /// Stops verbose boundary logging after the first complete multi-window frame.
        bool HasCompletedFirstMultiWindowFrame=false;

        /// Returns whether any live view has a nonzero client area.
        bool HasRenderableWindow() const;

        /// Remembers the native pointer view already recorded in the passive routing diagnostics.
        HWND LastLoggedPointerWindow = nullptr;

        /// Selects passive pointer coordinates independently of the keyboard-focused view before the shared update.
        void SelectMultiWindowInput();

        /// Attaches to the parent console or creates one so host and engine logs have a stable output target.
        void InitializeConsole();

        /// Opens the per-run lifecycle log file beside the executable.
        void InitializeFileLog();

        /// Initializes the generated engine core when it is available in the current build.
        void InitializeEngineCore();

#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
        /// Installs the debug-build unhandled-exception hook used to record native crash stacks.
        void InstallDebugCrashHandler();

        /// Restores the previous unhandled-exception hook after the host exits normally.
        void UninstallDebugCrashHandler();

        /// Installs debug-build CRT and abort handlers used to record assertion and abort stacks.
        void InstallDebugAbortHandlers();

        /// Restores previous CRT and abort handlers after the host exits normally.
        void UninstallDebugAbortHandlers();

        /// Ensures DbgHelp symbol resolution is available for stack-frame logging.
        bool EnsureDebugSymbolsInitialized() const;

        /// Resolves and writes one stack frame into the lifecycle log.
        /// <param name="frameIndex">Zero-based frame index being written.</param>
        /// <param name="address">Instruction address for the frame.</param>
        void WriteResolvedStackFrame(std::uint32_t frameIndex, std::uint64_t address) const;

        /// Captures the current thread call stack and writes it into the lifecycle log.
        /// <param name="context">High-level context describing why the stack was captured.</param>
        /// <param name="framesToSkip">Number of leading frames to skip before logging.</param>
        void WriteCurrentThreadStackTrace(const char* context, std::uint32_t framesToSkip = 0) const;

        /// Writes one structured-exception summary and stack trace into the lifecycle log.
        /// <param name="context">High-level context describing why the stack was captured.</param>
        /// <param name="exceptionPointers">Structured-exception data captured by Windows.</param>
        void WriteStructuredExceptionStackTrace(const char* context, struct _EXCEPTION_POINTERS* exceptionPointers) const;

        /// Receives top-level Windows structured exceptions and forwards them into the lifecycle log.
        /// <param name="exceptionPointers">Structured-exception data captured by Windows.</param>
        /// <returns>Top-level filter action returned to Windows.</returns>
        static LONG WINAPI HandleUnhandledStructuredException(struct _EXCEPTION_POINTERS* exceptionPointers);

        /// Receives first-chance C++ exceptions at throw time and logs the throw-site stack before unwinding.
        /// <param name="exceptionPointers">Structured-exception data captured by Windows.</param>
        /// <returns>Always continues the normal search so C++ exception handling proceeds untouched.</returns>
        static LONG WINAPI HandleFirstChanceCxxException(struct _EXCEPTION_POINTERS* exceptionPointers);

        /// Receives `std::terminate` callbacks and writes a stack trace before chaining to the previous handler.
        static void HandleTerminate();

        /// Receives CRT invalid-parameter failures and writes the associated diagnostics before chaining.
        static void HandleInvalidParameter(
            const wchar_t* expression,
            const wchar_t* functionName,
            const wchar_t* fileName,
            unsigned int lineNumber,
            uintptr_t reserved);

        /// Receives pure-virtual-call failures and writes a stack trace before chaining.
        static void HandlePureVirtualCall();

        /// Receives `SIGABRT` notifications and writes a stack trace before re-raising the signal.
        static void HandleAbortSignal(int signalValue);

        /// Receives CRT debug-report text and mirrors it into the lifecycle log.
        static int __cdecl HandleDebugReport(int reportType, char* message, int* returnValue);
#endif

        /// Builds the runtime platform metadata stamped into the packaged player.
        PlatformInfo* BuildRuntimePlatformInfo();

        /// Loads the packaged startup scene from the built content root when one is present.
        void LoadPackagedStartupScene();

        /// Requires completed scene materialization before a presented frame can authorize host shortcuts.
        bool IsStartupSceneReady() const;
        /// Reports completion of the current renderer output while retaining the native host without generated-core support.
        bool IsRenderedOutputReady() const;

        /// Resolves the runtime player profile that controls initial window sizing.
        RuntimePlayerProfile ResolveRuntimePlayerProfile() const;

        /// Resolves the window-mode settings that control overlay behavior, converting an invalid combination (for
        /// example --hit-test-probe supplied without both --frames and an effective overlay window mode) into a
        /// Win32ExitRequest with exit code 2 instead of a generic startup failure.
        Win32WindowModeSettings ResolveWindowModeSettings(const RuntimePlayerProfile& profile) const;

        /// Resolves the opt-in DPI-awareness settings from the command line over the runtime profile, converting an
        /// invalid configuration into a Win32ExitRequest with exit code 2 instead of a generic startup failure, like
        /// ResolveWindowModeSettings.
        /// <param name="profile">Runtime player profile supplying the dpiAwareness field.</param>
        /// <returns>The validated effective DPI-awareness settings.</returns>
        Win32DpiAwarenessSettings ResolveDpiAwarenessSettings(const RuntimePlayerProfile& profile) const;

        /// Applies the DPI awareness to the process before the first monitor query or window: only when Per-Monitor v2
        /// is opted into, it sets the process context to DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 through
        /// SetProcessDpiAwarenessContext and logs the configuration; the unaware default makes no call and writes no
        /// log line, so today's startup is unchanged. Throws std::runtime_error naming the call and GetLastError() when
        /// the context cannot be set.
        /// <param name="dpiAwarenessSettings">Resolved DPI-awareness settings.</param>
        void ApplyDpiAwareness(const Win32DpiAwarenessSettings& dpiAwarenessSettings) const;

        /// Resolves the overlay window's screen rectangle from the primary monitor (the monitor containing the origin):
        /// its full bounds for overlayBounds=monitor, or the profile resolution at its top-left for
        /// overlayBounds=profile. Throws std::runtime_error when the primary monitor's information cannot be read.
        /// <param name="windowModeSettings">Resolved window-mode settings; only called in overlay mode.</param>
        /// <param name="profile">Runtime player profile supplying the resolution for overlayBounds=profile.</param>
        /// <returns>The overlay window's rectangle in screen coordinates.</returns>
        RECT ResolveOverlayRectangle(const Win32WindowModeSettings& windowModeSettings, const RuntimePlayerProfile& profile) const;

        /// Builds the runtime scene catalog consumed by scene-loading menu actions in packaged players.
        RuntimeSceneCatalog* BuildRuntimeSceneCatalog();

        /// Samples the current renderer cache counters exposed by the Windows bridge.
        RuntimeRenderCounters BuildRenderCounters() const;

        /// Writes one named scene diagnostics checkpoint into the Windows diagnostics log.
        void WriteSceneDiagnosticsCheckpoint(const char* label);

        /// Captures the current runtime memory snapshot using shared diagnostics when available.
        RuntimeMemorySnapshot CaptureRuntimeMemorySnapshot(std::string* detailMetrics = nullptr) const;

        /// Builds the currently tracked loaded scene id list from shared runtime state.
        std::string BuildTrackedLoadedSceneIds() const;

        /// Polls generated core scene-transition trace fields and emits checkpoints when they change.
        void PollSceneTransitionDiagnostics();

        /// Writes one bounded BEPU stack-boxes physics snapshot into the lifecycle log when that diagnostic scene is active.
        void LogBepuStackBoxesDebugSnapshot();

        /// Loads one packaged serialized asset from a build-relative path.
        Asset* LoadPackagedAsset(const std::string& relativePath);

        /// Resolves the current executable directory used as the packaged content root.
        std::filesystem::path ResolveApplicationDirectoryPath() const;

        /// Resolves the lifecycle log file path beside the executable.
        std::filesystem::path ResolveLogFilePath() const;

        /// Resolves the reduced-BEPU differential trace file path beside the executable.
        std::filesystem::path ResolveBepuDifferentialTraceFilePath() const;

        /// Runs one non-blocking message pump pass. After each dispatch it rethrows any exception a window message
        /// handler raised, so the failure reaches Run()'s fatal handler through ordinary C++ frames.
        bool PumpMessages();

        /// Renders and presents the current frame.
        void RenderFrame(DirectX11PipelineTrace* trace = nullptr);

        /// Writes the HIT_TEST line of a --hit-test-probe run after its last frame:
        /// `HIT_TEST x=<x> y=<y> alpha=<a> clickThrough=<on|off>`, where clickThrough is the state the alpha < 8
        /// threshold would select (probe runs never toggle the window style). When no readback completed during the
        /// run, it writes `alpha=pending` instead of guessing and throws Win32ExitRequest with exit code 3. Does
        /// nothing without --hit-test-probe.
        void WriteHitTestProbeResult();

        /// Runs the opt-in idle-throttled render loop until WM_QUIT: while the player is idle it sleeps in
        /// MsgWaitForMultipleObjectsEx until the next idle frame is due or a message arrives, and while it is active
        /// it renders immediately like the default loop.
        void RunIdleThrottledLoop();

        /// Returns whether the engine needs full-rate frames right now: physics will step this update, a looping audio
        /// voice is playing, or a scene transition or scene operation is pending.
        bool IsEngineKeepAwake() const;

        /// Writes one lifecycle message to the host console.
        void WriteLifecycleLog(const char* message) const;

        /// Updates and emits periodic frame statistics for the host loop.
        void UpdateFrameStatistics();

        /// Emits profiler plots from the core-owned snapshot without inventing unavailable runtime metrics.
        void EmitWindowsTracyProfilerPlots() const;

#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
        /// Stores one sampled summary of the Win32 process heaps.
        struct DebugWin32HeapSummary {
            /// Stores how many process heaps were enumerated successfully during the sample.
            std::uint64_t HeapCount = 0;

            /// Stores how many heaps could not be locked or walked during the sample.
            std::uint64_t FailedHeapCount = 0;

            /// Stores the number of busy heap blocks across all sampled heaps.
            std::uint64_t BusyBlockCount = 0;

            /// Stores the total busy block payload bytes across all sampled heaps.
            std::uint64_t BusyBytes = 0;

            /// Stores the total committed heap-region bytes across all sampled heaps.
            std::uint64_t RegionCommittedBytes = 0;

            /// Stores the total reserved heap-region bytes across all sampled heaps.
            std::uint64_t RegionReservedBytes = 0;

            /// Stores the total uncommitted heap-region bytes across all sampled heaps.
            std::uint64_t RegionUncommittedBytes = 0;
        };

        /// Stores one busy block sampled from a Win32 process heap.
        struct DebugWin32HeapBusyBlock {
            /// Stores the raw block address returned by the heap walker.
            std::uintptr_t Address = 0;

            /// Stores the busy block payload size in bytes.
            std::uint64_t Size = 0;
        };

        /// Stores one full sampled snapshot for a single Win32 process heap.
        struct DebugWin32HeapSnapshot {
            /// Stores the raw heap handle value used to identify the heap between samples.
            std::uintptr_t HeapHandleValue = 0;

            /// Stores the number of busy blocks discovered in this heap sample.
            std::uint64_t BusyBlockCount = 0;

            /// Stores the total busy payload bytes discovered in this heap sample.
            std::uint64_t BusyBytes = 0;

            /// Stores the committed heap-region bytes discovered in this heap sample.
            std::uint64_t RegionCommittedBytes = 0;

            /// Stores the reserved heap-region bytes discovered in this heap sample.
            std::uint64_t RegionReservedBytes = 0;

            /// Stores the uncommitted heap-region bytes discovered in this heap sample.
            std::uint64_t RegionUncommittedBytes = 0;

            /// Stores how many busy blocks were captured into the fixed sample buffer.
            std::uint32_t BusyBlockSampleCount = 0;

            /// Stores how many busy blocks were omitted because the fixed sample buffer filled up.
            std::uint32_t BusyBlockOverflowCount = 0;

            /// Stores every busy block discovered while walking the heap until the fixed sample buffer fills.
            std::array<DebugWin32HeapBusyBlock, 256> BusyBlocks;
        };

        /// Captures the CRT debug heap state used as the steady-state allocation baseline.
        void CaptureDebugAllocationBaseline();

        /// Logs the live CRT debug heap delta relative to the captured steady-state baseline.
        void LogDebugAllocationDelta();

        /// Captures the current Win32 process-heap summary used by debug allocation diagnostics.
        DebugWin32HeapSummary CaptureDebugWin32HeapSummary() const;

        /// Captures the current Win32 process-heap snapshots used for block-level attribution.
        std::uint32_t CaptureDebugWin32HeapSnapshots(std::array<DebugWin32HeapSnapshot, 32>& snapshots) const;

        /// Writes one allocation-diagnostics line without mirroring it into structured runtime diagnostics.
        void WriteDebugAllocationLog(const char* message) const;

        /// Appends capped block-level Win32 heap delta attribution to the supplied diagnostics builder.
        void AppendDebugWin32HeapBlockDelta(
            char* buffer,
            std::size_t bufferSize,
            std::size_t& writtenLength,
            const std::array<DebugWin32HeapSnapshot, 32>& currentHeapSnapshots,
            std::uint32_t currentHeapSnapshotCount) const;
#endif

        /// Stores the window-mode settings resolved once in CreateMainWindow; they select the window style, the
        /// composition swap chain and the fingerprint's windowMode field.
        std::unique_ptr<Win32WindowModeSettings> WindowModeSettings;

        /// Stores the main native window instance.
        std::unique_ptr<Win32Window> MainWindow;

#if defined(HELENGINE_WINDOWS_DIRECTX9)
        /// The hardware D3D9 device must outlive all generated render managers.
        std::unique_ptr<DirectX9Bootstrap> Bootstrap;
#elif defined(HELENGINE_WINDOWS_VULKAN)
        /// Owns the Win32 surface and the portable low-level Vulkan renderer.
        std::unique_ptr<Win32VulkanBootstrap> Bootstrap;
#else
        /// Stores the DirectX11 device and swap-chain bootstrap.
        std::unique_ptr<DirectX11Bootstrap> Bootstrap;

        /// Owns secondary views, which share Bootstrap's device and outlive no core or graphics resources.
        std::vector<std::unique_ptr<Win32SecondaryWindow>> SecondaryWindows;

        /// Counts primary presentations independently of the finite multi-window host-frame limit.
        int MultiWindowPrimaryFrames = 0;
#endif

        /// Stores startup monitor coverage for primary desktop mode, with the primary display first.
        std::vector<RECT> DesktopMonitorRectangles;

#if defined(HELENGINE_WINDOWS_DIRECTX11)
        /// Keeps the multi-window lifecycle active after the last secondary view closes.
        bool MultipleWindowsEnabled = false;

        /// Stores the clear/present helper for the bootstrap resources.
        std::unique_ptr<DirectX11Presenter> Presenter;

        /// Stores the back-buffer capture used by --capture to save the final frame; null when --capture was not supplied.
        std::unique_ptr<DirectX11BackBufferCapture> BackBufferCapture;

        /// Stores the host fingerprint that --frames runs log as one HOST_FINGERPRINT line before quitting; null when
        /// --frames was not supplied.
        std::unique_ptr<DirectX11HostFingerprint> HostFingerprint;

        /// Stores the controller that samples the drawn alpha under the cursor (or the --hit-test-probe point) each
        /// frame and toggles the overlay window's click-through from it; only created in overlay mode, null otherwise.
        /// Declared after Bootstrap so it is destroyed before the device it samples.
        std::unique_ptr<Win32OverlayHitTestController> OverlayHitTestController;
#endif

        /// Stores the process exit code requested by the Windows message loop.
        int ExitCode;

        /// Stores the generated engine core instance when the host is built with generated core support.
        Core* EngineCore;

#if defined(HELENGINE_WINDOWS_DIRECTX11)
        /// Stores the generated 3D render manager used by the engine core.
        Win32RenderManager3D* EngineRenderManager3D;

        /// Stores the generated 2D render manager used by the engine core.
        Win32RenderManager2D* EngineRenderManager2D;
#else
        /// Native managers implement the common generated Core render interfaces.
        ::RenderManager3D* EngineRenderManager3D;
        ::RenderManager2D* EngineRenderManager2D;
#endif

        /// Stores the generated audio backend used by the engine core.
        Win32AudioBackend* EngineAudioBackend;

        /// Stores the generated input backend used by the engine core.
        Win32InputBackend* EngineInputBackend;

        /// Tracks whether the generated engine core finished initialization.
        bool EngineInitialized;

        /// Tracks when the current FPS sampling window started.
        std::chrono::steady_clock::time_point FrameStatisticStartTime;

        /// Counts frames presented since the last FPS log flush.
        std::uint32_t FramesSinceLastStatisticLog;

        /// Streams lifecycle logs into a file beside the executable for crash debugging.
        mutable std::ofstream LifecycleLogFile;

        /// Streams structured reduced-BEPU differential trace lines into a dedicated package-local file.
        mutable std::ofstream BepuDifferentialTraceFile;

        /// Stores the last observed core-owned scene transition stage.
        std::string LastObservedCoreSceneTransitionStage;

        /// Stores the last observed scene-manager trace stage.
        std::string LastObservedSceneManagerTraceStage;

        /// Stores the last observed scene-manager scene id.
        std::string LastObservedSceneManagerSceneId;

        /// Stores the last observed scene-manager loaded-scene count.
        int LastObservedLoadedSceneCount;

        /// Stores the last observed scene-manager pending-operation count.
        int LastObservedPendingOperationCount;

        /// Stores the last observed scene-load-service trace stage.
        std::string LastObservedSceneLoadStage;

        /// Stores the last observed scene-load-service component type.
        std::string LastObservedSceneLoadComponentTypeId;

        /// Stores the last observed root-entity index reported by the scene-load service.
        int LastObservedSceneLoadRootEntityIndex;

        /// Stores the last observed entity depth reported by the scene-load service.
        int LastObservedSceneLoadEntityDepth;

        /// Counts frames since the most recent observed scene-transition trace change.
        std::uint32_t FramesSinceSceneTraceChange;

        /// Tracks whether one steady-state checkpoint should be emitted after the current scene transition settles.
        bool PendingSteadyStateCheckpoint;

        /// Stores how many bounded BEPU snapshot-hook status lines have already been written for the current run.
        std::uint32_t BepuDebugSnapshotStatusLogCount;

        /// Stores the opt-in regression command-line options parsed once at startup; empty when the player runs without arguments.
        Win32CommandLineOptions CommandLineOptions;

        /// Monotonic start of this player instance, including engine and first scene initialization.
        const std::chrono::steady_clock::time_point PlayerMeasurementStart = std::chrono::steady_clock::now();
        /// Successful primary-window presents seen in a bounded --frames run.
        int SuccessfulPresents = 0;
        /// Successful presents containing an initialized scene and rendered output.
        int ReadyPresents = 0;
        /// Nanoseconds since creation of this instance immediately after the first successful Present.
        std::int64_t FirstPresentNs = 0;
        /// Nanoseconds since creation immediately after the latest successful Present.
        std::int64_t LastPresentNs = 0;
        /// Time of the first successfully presented scene with actual drawing.
        std::int64_t FirstDrawnPresentNs = 0;
        /// Time of the last successfully presented scene with actual drawing.
        std::int64_t LastDrawnPresentNs = 0;
        /// Largest interval between successful primary-window presents, including loading.
        std::int64_t LongestPresentGapNs = 0;
        /// Counts frames that reached Presenter->RenderFrame() while --frames is active, used to honor the frame limit and pick the capture frame; never advanced without --frames.
        int RenderedFrameCount;
        /// Raw stage timestamps and counters in the order expected by the native harness.
        using StageRow = std::array<long long, 10>;
        /// An empty buffer means no opt-in trace. The application owns the lifetime of all rows.
        std::vector<StageRow> StageRows;

        /// Tracks display/DPI events for every window, independently of whether idle frame pacing is enabled.
        std::unique_ptr<Win32ActivityTracker> ActivityTracker;

        /// Stores the idle frame pacer that drives RunIdleThrottledLoop; null unless the idle throttle is enabled, which
        /// keeps Run() on the default loop.
        std::unique_ptr<Win32IdleFramePacer> IdleFramePacer;

        /// Stores whether the frame about to be rendered runs in idle mode; only RunIdleThrottledLoop sets it, so it
        /// stays false in the default loop.
        bool CurrentFrameIsIdle;

        /// Counts the frames of a --frames run that were rendered in idle mode; only advanced inside the frame-limit
        /// block of RenderFrame, so a no-argument run never touches it.
        int IdleFrameCount;

        /// Counts the frames of a --frames run that were rendered in active mode (every frame when the idle throttle is
        /// disabled); only advanced inside the frame-limit block of RenderFrame, so a no-argument run never touches it.
        int ActiveFrameCount;

#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS) && __has_include("IRuntimeDiagnosticsProvider.hpp") && __has_include("RuntimeMemoryDiagnosticsSnapshot.hpp")
        /// Stores the debug-build Windows runtime diagnostics provider exposed to the shared core service.
        std::unique_ptr<RuntimeMemoryDiagnosticsProvider> RuntimeDiagnosticsProvider;
#endif

#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
        /// Stores whether one steady-state CRT allocation baseline has already been captured for the current run.
        bool DebugAllocationBaselineCaptured;

        /// Stores the captured steady-state CRT allocation baseline.
        _CrtMemState DebugAllocationBaselineState;

        /// Stores the captured steady-state Win32 heap baseline.
        DebugWin32HeapSummary DebugWin32HeapBaseline;

        /// Stores the captured steady-state Win32 heap snapshots used for block-level attribution.
        std::array<DebugWin32HeapSnapshot, 32> DebugWin32HeapBaselineSnapshots;

        /// Stores how many baseline heap snapshots were captured into the fixed baseline array.
        std::uint32_t DebugWin32HeapBaselineSnapshotCount;

        /// Stores the raw allocation diagnostics log stream used to avoid iostream allocations while sampling.
        mutable FILE* DebugAllocationLogFile;
#endif
    };
}

