#if defined(HELENGINE_WINDOWS_HAS_APPLICATION_SERVICES)
#include "platform/windows/services/win32_application_services.hpp"
#endif
#include "platform/windows/services/win32_ui_text_utils.hpp"
#include "platform/windows/win32/win32_frame_rate_limit.hpp"
#include "platform/windows/win32/win32_frame_stage_timings.hpp"
#include "platform/windows/win32/win32_presentation_health.hpp"
#if defined(HELENGINE_WINDOWS_DIRECTX11)
#include "platform/windows/win32/win32_secondary_window.hpp"
#include "platform/windows/win32/win32_debug_rest.hpp"
#endif
#include "platform/windows/win32/win32_frame_harness.hpp"
#if defined(HELENGINE_WINDOWS_DIRECTX11)
#include "platform/windows/directx11/directx11_pipeline_trace.hpp"
#endif
#include "platform/windows/win32/win32_application.hpp"
#include "platform/windows/win32/win32_desktop_host.hpp"

#include <Windows.h>
#include <DbgHelp.h>
#include <Psapi.h>

#ifdef DrawText
#undef DrawText
#endif

#include <array>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <csignal>
#include <crtdbg.h>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <malloc.h>
#include <memory>
#include <mutex>
#include <new>
#include <sstream>
#include <stdexcept>

#if defined(HELENGINE_WINDOWS_DIRECTX11)
#include "platform/windows/directx11/directx11_back_buffer_capture.hpp"
#include "platform/windows/directx11/directx11_bootstrap.hpp"
#include "platform/windows/directx11/directx11_host_fingerprint.hpp"
#include "platform/windows/directx11/directx11_presenter.hpp"
#endif
#include "platform/windows/runtime/runtime_memory_snapshot.hpp"
#include "platform/windows/runtime/runtime_memory_diagnostics_provider.hpp"
#include "platform/windows/runtime/runtime_player_profile_configuration_error.hpp"
#include "platform/windows/runtime/runtime_player_profile_loader.hpp"
#include "platform/windows/runtime/runtime_render_diagnostics.hpp"
#include "platform/windows/runtime/windows_tracy_profiler.hpp"
#if __has_include("IAudioBackend.hpp")
#include "platform/windows/win32/win32_audio_backend.hpp"
#endif
#include "platform/windows/win32/win32_activity_tracker.hpp"
#include "platform/windows/win32/win32_exit_request.hpp"
#include "platform/windows/win32/win32_idle_frame_pacer.hpp"
#include "platform/windows/win32/win32_idle_throttle_settings.hpp"
#include "platform/windows/win32/win32_input_bridge.hpp"
#include "platform/windows/win32/win32_pointer_window_routing.hpp"
#if defined(HELENGINE_WINDOWS_DIRECTX9)
#include "platform/windows/directx9/directx9_bootstrap.hpp"
#include "platform/windows/directx9/directx9_render_manager2d.hpp"
#include "platform/windows/directx9/directx9_render_manager3d.hpp"
#elif defined(HELENGINE_WINDOWS_VULKAN)
#include "platform/windows/vulkan/win32_vulkan_bootstrap.hpp"
#include "vulkan_frame_trace_scope.hpp"
#include "vulkan_render_manager_2d.hpp"
#include "vulkan_render_manager_3d.hpp"
#else
#include "platform/windows/win32/win32_overlay_hit_test_controller.hpp"
#include "platform/windows/win32/win32_render_bridge.hpp"
#endif
#include "platform/windows/win32/bmp_image_writer.hpp"
#include <cstring>
#include "platform/windows/win32/win32_window.hpp"
#include "platform/windows/win32/win32_window_mode_settings.hpp"

#if __has_include("runtime/runtime_player_settings_manifest.hpp")
#include "runtime/runtime_player_settings_manifest.hpp"
#endif

#if __has_include("Core.hpp")
#include "Asset.hpp"
#include "AssetSerializer.hpp"
#if __has_include("BepuPhysicsWorld3D.hpp")
#include "BepuPhysicsWorld3D.hpp"
#endif
#include "Core.hpp"
#include "CoreInitializationOptions.hpp"
#include "HostFileSystemContentStreamSource.hpp"
#include "ObjectManager.hpp"
#include "Logger.hpp"
#if __has_include("LogEntry.hpp")
#include "LogEntry.hpp"
#endif
#include "PlatformInfo.hpp"
#include "RenderManager2D.hpp"
#include "RenderManager3D.hpp"
#include "PlatformSettingsConfiguration.hpp"
#include "RuntimeSceneLoadService.hpp"
#include "SceneAsset.hpp"
#include "SceneManager.hpp"
#include "RuntimeSceneCatalog.hpp"
#include "RuntimeSceneCatalogEntry.hpp"
#if __has_include("RuntimeProfilerMetricsSnapshot.hpp")
#include "RuntimeProfilerMetricsSnapshot.hpp"
#define HELENGINE_WINDOWS_HAS_RUNTIME_PROFILER_METRICS 1
#endif
#include "runtime/runtime_startup_manifest.hpp"
#include "runtime/runtime_scene_catalog_manifest.hpp"
#include "runtime/array.hpp"
#include "runtime/native_exceptions.hpp"
#include "system/io/file.hpp"
#if __has_include("RuntimeMemoryDiagnosticsSnapshot.hpp")
#include "RuntimeMemoryDiagnosticsSnapshot.hpp"
#endif
#if __has_include("RuntimeDiagnosticsMetric.hpp")
#include "RuntimeDiagnosticsMetric.hpp"
#endif
#if __has_include("RuntimeDiagnosticsService.hpp")
#include "RuntimeDiagnosticsService.hpp"
#endif
#if __has_include("FontAssetBinarySerializer.hpp")
#include "FontAssetBinarySerializer.hpp"
#endif
#if __has_include("FontAsset.hpp")
#include "FontAsset.hpp"
#endif
#if __has_include("FPSComponent.hpp")
#include "FPSComponent.hpp"
#endif
#if __has_include("SceneEntityAsset.hpp")
#include "SceneEntityAsset.hpp"
#endif
#if __has_include("SceneComponentAssetRecord.hpp")
#include "SceneComponentAssetRecord.hpp"
#endif
#if __has_include("RuntimeSceneAssetReferenceResolver.hpp")
#include "RuntimeSceneAssetReferenceResolver.hpp"
#endif
#if __has_include("Physics3DRuntimeComponentRegistration.hpp")
#include "Physics3DRuntimeComponentRegistration.hpp"
#define HELENGINE_WINDOWS_HAS_PHYSICS3D_RUNTIME 1
#endif
#if __has_include("GeneratedRuntimeModuleRegistration.hpp")
#include "GeneratedRuntimeModuleRegistration.hpp"
#define HELENGINE_WINDOWS_HAS_GENERATED_RUNTIME_MODULE_REGISTRATION 1
#endif
#endif

namespace helengine::windows {
    namespace {
#if !defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
        constexpr bool EnableFrameStatisticLifecycleLogging = false;
        constexpr bool EnableFrameStatisticRuntimeSampling = false;
        constexpr bool EnableSceneDiagnosticsCheckpointLogging = false;
#endif
#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
        /// Maximum number of frames emitted for one debug stack trace.
        constexpr USHORT StackTraceFrameCapacity = 62;

        /// Controls whether debug allocation logs capture per-block Win32 heap attribution or only summary deltas.
        constexpr bool EnableDebugHeapBlockAttribution = false;

        /// Controls whether periodic frame-statistic logs are mirrored through the general lifecycle logging path.
        constexpr bool EnableFrameStatisticLifecycleLogging = false;

        /// Controls whether periodic frame-statistic logs capture runtime memory and render counters.
        constexpr bool EnableFrameStatisticRuntimeSampling = false;

        /// Controls whether the debug host captures and logs in-process CRT and Win32 heap deltas.
        constexpr bool EnableDebugAllocationTracking = false;

        /// Controls whether the debug host emits scene-transition diagnostics checkpoints.
        constexpr bool EnableSceneDiagnosticsCheckpointLogging = true;

        /// Controls whether debug allocation tracking samples Win32 process heaps in addition to CRT checkpoints.
        constexpr bool EnableDebugWin32HeapSampling = false;

        /// Controls whether CRT normal-block allocations are aggregated by live call stack deltas.
        constexpr bool EnableDebugAllocationCallsiteTracking = true;

        /// Maximum number of frames retained for one tracked allocation call stack.
        constexpr USHORT DebugAllocationTrackedFrameCapacity = 20;

        /// Fixed-capacity request table size used for live CRT allocation tracking.
        constexpr std::size_t DebugAllocationTrackedRequestCapacity = 524288;

        /// Fixed-capacity stack table size used for live CRT allocation tracking.
        constexpr std::size_t DebugAllocationTrackedStackCapacity = 32768;

        /// One open-addressing request entry keyed by CRT allocation request number.
        struct DebugTrackedAllocationRequest {
            long RequestNumber;
            std::uint32_t StackIndex;
            std::uint64_t Size;
            std::uint8_t State;
        };

        /// One aggregated live-allocation stack bucket.
        struct DebugTrackedAllocationStack {
            std::uint64_t Hash;
            std::uint64_t LiveBytes;
            std::uint64_t BaselineLiveBytes;
            std::uint32_t LiveAllocations;
            std::uint32_t BaselineLiveAllocations;
            USHORT FrameCount;
            bool Occupied;
            void* Frames[DebugAllocationTrackedFrameCapacity];
        };

        /// Stores the currently running application instance used by the debug crash handler.
        Win32Application* ActiveCrashLoggingApplication = nullptr;

        /// Stores the previously registered top-level structured-exception filter.
        LPTOP_LEVEL_EXCEPTION_FILTER PreviousUnhandledExceptionFilter = nullptr;

        /// Stores the registered first-chance vectored exception handler used to log C++ throw sites.
        void* FirstChanceCxxExceptionHandlerHandle = nullptr;

        /// Counts first-chance C++ exceptions already logged so the lifecycle log stays bounded.
        int FirstChanceCxxExceptionLogCount = 0;

        /// Maximum number of first-chance C++ exception stacks recorded per process run.
        constexpr int FirstChanceCxxExceptionLogCapacity = 8;

        /// Structured-exception code raised by MSVC C++ `throw` statements.
        constexpr DWORD MsvcCxxExceptionCode = 0xE06D7363u;

        /// Tracks one-time DbgHelp initialization for the current process.
        std::once_flag DebugSymbolInitializationFlag;

        /// Tracks whether the DbgHelp symbol engine initialized successfully.
        bool DebugSymbolsInitialized = false;

        /// Tracks whether the live CRT request tracker has been initialized successfully.
        bool DebugAllocationCallsiteTrackerInitialized = false;

        /// Tracks whether the CRT allocation hook has already been installed.
        bool DebugAllocationCallsiteHookInstalled = false;

        /// Tracks whether the request tracker overflowed and dropped entries.
        bool DebugAllocationCallsiteTrackerOverflowed = false;

        /// Temporarily suppresses allocation-hook bookkeeping while diagnostics formatting runs.
        bool DebugAllocationCallsiteTrackingSuspended = false;

        /// Routes resolved allocation-attribution stack frames into the allocation log while attribution is being emitted.
        bool DebugAllocationStackFrameLoggingActive = false;

        /// Writes CRT memory-dump report text directly to the allocation log without allocating formatting buffers.
        bool DebugAllocationRawReportLoggingActive = false;

        /// Heap used to allocate fixed-capacity tracking tables without recursing through the CRT debug heap.
        HANDLE DebugAllocationCallsiteTrackerHeap = nullptr;

        /// Fixed-capacity table of live CRT requests keyed by request number.
        DebugTrackedAllocationRequest* DebugTrackedAllocationRequests = nullptr;

        /// Fixed-capacity table of aggregated call stacks keyed by stack hash.
        DebugTrackedAllocationStack* DebugTrackedAllocationStacks = nullptr;

        /// Prevents recursive allocation-hook tracking on the current thread.
        thread_local bool DebugAllocationCallsiteTrackingReentry = false;

        /// Stores the previously registered terminate handler.
        std::terminate_handler PreviousTerminateHandler = nullptr;

        /// Stores the previously registered invalid-parameter handler.
        _invalid_parameter_handler PreviousInvalidParameterHandler = nullptr;

        /// Stores the previously registered pure-virtual-call handler.
        _purecall_handler PreviousPureCallHandler = nullptr;

        /// Stores the previously registered `SIGABRT` handler.
        void (*PreviousAbortSignalHandler)(int) = nullptr;

#endif

#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS) && __has_include("RuntimeMemoryDiagnosticsSnapshot.hpp") && __has_include("RuntimeDiagnosticsMetric.hpp")
        /// Releases one shared runtime diagnostics snapshot together with the nested metric and scene-id lists it owns.
        void DeleteRuntimeMemoryDiagnosticsSnapshot(RuntimeMemoryDiagnosticsSnapshot* snapshot) {
            if (snapshot == nullptr) {
                return;
            }

            List<RuntimeDiagnosticsMetric*>* detailMetrics = snapshot->get_DetailMetrics();
            if (detailMetrics != nullptr) {
                delete detailMetrics;
                snapshot->set_DetailMetrics(nullptr);
            }

            List<HeCppString>* trackedSceneIds = snapshot->get_TrackedSceneIds();
            if (trackedSceneIds != nullptr) {
                delete trackedSceneIds;
                snapshot->set_TrackedSceneIds(nullptr);
            }

            delete snapshot;
        }
#endif

#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
        /// Resolves one fixed-capacity request slot for the supplied CRT allocation request number.
        DebugTrackedAllocationRequest* FindTrackedAllocationRequestSlot(long requestNumber, bool createIfMissing) {
            if (requestNumber <= 0 || DebugTrackedAllocationRequests == nullptr) {
                return nullptr;
            }

            std::size_t initialIndex = static_cast<std::size_t>(requestNumber) & (DebugAllocationTrackedRequestCapacity - 1);
            DebugTrackedAllocationRequest* firstTombstone = nullptr;
            for (std::size_t probeOffset = 0; probeOffset < DebugAllocationTrackedRequestCapacity; probeOffset++) {
                DebugTrackedAllocationRequest* entry = &DebugTrackedAllocationRequests[(initialIndex + probeOffset) & (DebugAllocationTrackedRequestCapacity - 1)];
                if ((entry->State == 1 || entry->State == 3) && entry->RequestNumber == requestNumber) {
                    return entry;
                }

                if (entry->State == 2 && firstTombstone == nullptr) {
                    firstTombstone = entry;
                }

                if (entry->State == 0) {
                    return createIfMissing ? (firstTombstone != nullptr ? firstTombstone : entry) : nullptr;
                }
            }

            return createIfMissing ? firstTombstone : nullptr;
        }

        /// Computes one stable hash for a captured stack-trace prefix.
        std::uint64_t HashTrackedAllocationFrames(const void* const* frames, USHORT frameCount) {
            std::uint64_t hash = 1469598103934665603ull;
            for (USHORT frameIndex = 0; frameIndex < frameCount; frameIndex++) {
                hash ^= static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(frames[frameIndex]));
                hash *= 1099511628211ull;
            }

            return hash;
        }

        /// Resolves one aggregated live-stack slot for the supplied captured frames.
        std::uint32_t FindOrCreateTrackedAllocationStack(const void* const* frames, USHORT frameCount) {
            if (DebugTrackedAllocationStacks == nullptr || frameCount == 0) {
                return UINT32_MAX;
            }

            std::uint64_t hash = HashTrackedAllocationFrames(frames, frameCount);
            std::size_t initialIndex = static_cast<std::size_t>(hash) & (DebugAllocationTrackedStackCapacity - 1);
            for (std::size_t probeOffset = 0; probeOffset < DebugAllocationTrackedStackCapacity; probeOffset++) {
                std::uint32_t index = static_cast<std::uint32_t>((initialIndex + probeOffset) & (DebugAllocationTrackedStackCapacity - 1));
                DebugTrackedAllocationStack* entry = &DebugTrackedAllocationStacks[index];
                if (entry->Occupied) {
                    if (entry->Hash != hash || entry->FrameCount != frameCount) {
                        continue;
                    }

                    bool allFramesMatch = true;
                    for (USHORT frameIndex = 0; frameIndex < frameCount; frameIndex++) {
                        if (entry->Frames[frameIndex] != frames[frameIndex]) {
                            allFramesMatch = false;
                            break;
                        }
                    }

                    if (allFramesMatch) {
                        return index;
                    }

                    continue;
                }

                entry->Occupied = true;
                entry->Hash = hash;
                entry->LiveBytes = 0;
                entry->BaselineLiveBytes = 0;
                entry->LiveAllocations = 0;
                entry->BaselineLiveAllocations = 0;
                entry->FrameCount = frameCount;
                for (USHORT frameIndex = 0; frameIndex < frameCount; frameIndex++) {
                    entry->Frames[frameIndex] = const_cast<void*>(frames[frameIndex]);
                }
                return index;
            }

            return UINT32_MAX;
        }

        /// Records one CRT normal-block allocation into the fixed-capacity live request tracker.
        void TrackDebugAllocationCallsite(long requestNumber, size_t size) {
            if (size == 0 || requestNumber <= 0) {
                return;
            }

            std::array<void*, DebugAllocationTrackedFrameCapacity> frames {};
            USHORT frameCount = CaptureStackBackTrace(0, DebugAllocationTrackedFrameCapacity, frames.data(), nullptr);
            if (frameCount == 0) {
                return;
            }

            std::uint32_t stackIndex = FindOrCreateTrackedAllocationStack(frames.data(), frameCount);
            DebugTrackedAllocationRequest* requestEntry = FindTrackedAllocationRequestSlot(requestNumber, true);
            if (stackIndex == UINT32_MAX || requestEntry == nullptr) {
                DebugAllocationCallsiteTrackerOverflowed = true;
                return;
            }

            if ((requestEntry->State == 1 || requestEntry->State == 3) && requestEntry->StackIndex < DebugAllocationTrackedStackCapacity) {
                DebugTrackedAllocationStack* previousStack = &DebugTrackedAllocationStacks[requestEntry->StackIndex];
                if (previousStack->LiveBytes >= requestEntry->Size) {
                    previousStack->LiveBytes -= requestEntry->Size;
                } else {
                    previousStack->LiveBytes = 0;
                }
                if (previousStack->LiveAllocations > 0) {
                    previousStack->LiveAllocations--;
                }
            }

            requestEntry->RequestNumber = requestNumber;
            requestEntry->StackIndex = stackIndex;
            requestEntry->Size = static_cast<std::uint64_t>(size);
            requestEntry->State = 1;

            DebugTrackedAllocationStack* stackEntry = &DebugTrackedAllocationStacks[stackIndex];
            stackEntry->LiveBytes += static_cast<std::uint64_t>(size);
            stackEntry->LiveAllocations++;
        }

        /// Removes one CRT normal-block allocation from the live request tracker.
        void UntrackDebugAllocationCallsite(long requestNumber) {
            DebugTrackedAllocationRequest* requestEntry = FindTrackedAllocationRequestSlot(requestNumber, false);
            if (requestEntry == nullptr ||
                (requestEntry->State != 1 && requestEntry->State != 3) ||
                requestEntry->StackIndex >= DebugAllocationTrackedStackCapacity) {
                return;
            }

            DebugTrackedAllocationStack* stackEntry = &DebugTrackedAllocationStacks[requestEntry->StackIndex];
            if (stackEntry->LiveBytes >= requestEntry->Size) {
                stackEntry->LiveBytes -= requestEntry->Size;
            } else {
                stackEntry->LiveBytes = 0;
            }
            if (stackEntry->LiveAllocations > 0) {
                stackEntry->LiveAllocations--;
            }

            requestEntry->RequestNumber = 0;
            requestEntry->StackIndex = 0;
            requestEntry->Size = 0;
            requestEntry->State = 2;
        }

        /// Resolves the allocation request number stored in the CRT debug block that owns the supplied user pointer.
        long ResolveDebugAllocationRequestNumber(void* userData, int blockType) {
            if (userData == nullptr) {
                return 0;
            }

            size_t blockSize = _msize_dbg(userData, blockType);
            long resolvedRequestNumber = 0;
            if (_CrtIsMemoryBlock(userData, blockSize, &resolvedRequestNumber, nullptr, nullptr) == FALSE) {
                return 0;
            }

            return resolvedRequestNumber;
        }

        /// CRT debug allocation hook that attributes live normal-block deltas to call stacks.
        int __cdecl DebugTrackedAllocationHook(
            int allocType,
            void* userData,
            size_t size,
            int blockType,
            long requestNumber,
            const unsigned char* filename,
            int lineNumber) {
            (void)filename;
            (void)lineNumber;

            if (!EnableDebugAllocationTracking ||
                !EnableDebugAllocationCallsiteTracking ||
                DebugAllocationCallsiteTrackingSuspended ||
                DebugAllocationCallsiteTrackingReentry ||
                blockType != _NORMAL_BLOCK ||
                !DebugAllocationCallsiteTrackerInitialized) {
                return TRUE;
            }

            DebugAllocationCallsiteTrackingReentry = true;
            if (allocType == _HOOK_ALLOC || allocType == _HOOK_REALLOC) {
                if (allocType == _HOOK_REALLOC) {
                    long existingRequestNumber = ResolveDebugAllocationRequestNumber(userData, blockType);
                    UntrackDebugAllocationCallsite(existingRequestNumber);
                }
                TrackDebugAllocationCallsite(requestNumber, size);
            } else if (allocType == _HOOK_FREE) {
                long existingRequestNumber = ResolveDebugAllocationRequestNumber(userData, blockType);
                UntrackDebugAllocationCallsite(existingRequestNumber);
            }
            DebugAllocationCallsiteTrackingReentry = false;
            return TRUE;
        }

        /// Allocates fixed-capacity tracking tables and installs the CRT debug allocation hook on first use.
        void EnsureDebugAllocationCallsiteTrackerInitialized() {
            if (!EnableDebugAllocationTracking ||
                !EnableDebugAllocationCallsiteTracking ||
                DebugAllocationCallsiteTrackerInitialized) {
                return;
            }

            DebugAllocationCallsiteTrackerHeap = GetProcessHeap();
            if (DebugAllocationCallsiteTrackerHeap == nullptr) {
                DebugAllocationCallsiteTrackerOverflowed = true;
                return;
            }

            DebugTrackedAllocationRequests = static_cast<DebugTrackedAllocationRequest*>(HeapAlloc(
                DebugAllocationCallsiteTrackerHeap,
                HEAP_ZERO_MEMORY,
                sizeof(DebugTrackedAllocationRequest) * DebugAllocationTrackedRequestCapacity));
            DebugTrackedAllocationStacks = static_cast<DebugTrackedAllocationStack*>(HeapAlloc(
                DebugAllocationCallsiteTrackerHeap,
                HEAP_ZERO_MEMORY,
                sizeof(DebugTrackedAllocationStack) * DebugAllocationTrackedStackCapacity));
            if (DebugTrackedAllocationRequests == nullptr || DebugTrackedAllocationStacks == nullptr) {
                DebugAllocationCallsiteTrackerOverflowed = true;
                return;
            }

            _CrtSetAllocHook(DebugTrackedAllocationHook);
            DebugAllocationCallsiteHookInstalled = true;
            DebugAllocationCallsiteTrackerInitialized = true;
        }
#endif
    }

    /// Creates the application runner with no initialized native resources.
    Win32Application::Win32Application()
        : ExitCode(0),
          EngineCore(nullptr),
          EngineRenderManager3D(nullptr),
          EngineRenderManager2D(nullptr),
          EngineAudioBackend(nullptr),
          EngineInputBackend(nullptr),
          EngineInitialized(false),
          FrameStatisticStartTime(std::chrono::steady_clock::now()),
          FramesSinceLastStatisticLog(0),
          LastObservedLoadedSceneCount(-1),
          LastObservedPendingOperationCount(-1),
          LastObservedSceneLoadRootEntityIndex(-1),
          LastObservedSceneLoadEntityDepth(-1),
          FramesSinceSceneTraceChange(0),
          PendingSteadyStateCheckpoint(false),
          BepuDebugSnapshotStatusLogCount(0),
          CommandLineOptions(),
          RenderedFrameCount(0),
          ActivityTracker(),
          IdleFramePacer(),
          CurrentFrameIsIdle(false),
          IdleFrameCount(0),
          ActiveFrameCount(0)
#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
          , DebugAllocationBaselineCaptured(false),
          DebugAllocationBaselineState(),
          DebugWin32HeapBaseline(),
          DebugWin32HeapBaselineSnapshots(),
          DebugWin32HeapBaselineSnapshotCount(0),
          DebugAllocationLogFile(nullptr)
#endif
    {
    }

    /// Releases native bootstrap objects after the application loop finishes.
    Win32Application::~Win32Application() {
        ShutdownWindowsTracyProfiler();
#if __has_include("Core.hpp") && __has_include("LogEntry.hpp")
        if (CoreMessageThread != 0) {
            Logger::MessageLogged -= ::Event::Bind(this, &Win32Application::ForwardCoreMessage);
            CoreMessageThread = 0;
        }
#endif
#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
        if (DebugAllocationLogFile != nullptr) {
            std::fclose(DebugAllocationLogFile);
            DebugAllocationLogFile = nullptr;
        }
#endif
#if __has_include("Core.hpp")
        if (EngineCore != nullptr) {
            EngineCore->Dispose();
        }
        delete EngineCore;
#if defined(HELENGINE_WINDOWS_HAS_APPLICATION_SERVICES)
        ApplicationServices.reset();
#endif
        delete EngineAudioBackend;
        delete EngineInputBackend;
        delete EngineRenderManager3D;
        if (RuntimeSettings) RuntimeSettings->Dispose();
        delete EngineRenderManager2D;
#endif
        // The tracker is destroyed before MainWindow (reverse declaration order), and the window's destructor still
        // receives messages from DestroyWindow, so the window must stop referencing the tracker first.
        if (ActivityTracker) {
            MainWindow->SetActivityTracker(nullptr);
        }
#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
        // Core disposal may fail after Run has returned. Keep diagnostics alive until owned engine teardown ends,
        // then detach before member destruction can close the lifecycle log used by the callbacks.
        if (ActiveCrashLoggingApplication == this) {
            UninstallDebugAbortHandlers();
            UninstallDebugCrashHandler();
        }
#endif
    }

    /// Boots the Win32 window and native renderer selected by the project's graphics profile.
    int Win32Application::Run() {
        try {
            InitializeConsole();
            RuntimeRenderDiagnostics::Initialize(ResolveApplicationDirectoryPath());
            RuntimeRenderDiagnostics::Reset();
            InitializeFileLog();
            try {
                CommandLineOptions = Win32CommandLineOptions::ParseProcessCommandLine();
            } catch (const std::invalid_argument& error) {
                WriteLifecycleLog(error.what());
                return 2;
            }
            if (CommandLineOptions.HasIgnoredArguments()) {
                std::string ignoredArgumentsMessage = "Ignoring command-line arguments: " + CommandLineOptions.GetIgnoredArguments();
                WriteLifecycleLog(ignoredArgumentsMessage.c_str());
            }
#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
            InstallDebugCrashHandler();
            InstallDebugAbortHandlers();
#endif
            WriteLifecycleLog("Host startup began.");
            CreateMainWindow();
            CreateGraphicsBootstrap();
#if defined(HELENGINE_WINDOWS_DIRECTX11)
            CreateSecondaryWindows();
            InitializeWindowsTracyProfiler(Bootstrap->GetDevice(), Bootstrap->GetDeviceContext());
#endif
#if __has_include("Core.hpp") && __has_include("LogEntry.hpp")
            wchar_t binary[2] {};
            if ((Win32FrameHarness::Enabled() || CommandLineOptions.HasFrameLimit()) &&
                GetEnvironmentVariableW(L"HELENGINE_BINARY_STDIO", binary, 2) == 1 && binary[0] == L'1') {
                CoreMessageThread = GetCurrentThreadId();
                Logger::MessageLogged += ::Event::Bind(this, &Win32Application::ForwardCoreMessage);
            }
#endif
            InitializeEngineCore();
#if defined(HELENGINE_WINDOWS_DIRECTX11)
            if (!Win32FrameHarness::Enabled()) { Win32DebugRest::Start(); }
#endif
            WriteLifecycleLog("Entering render loop.");

            if (Win32FrameHarness::Enabled()) {
                RunFrameHarness();
            } else if (IdleFramePacer) {
                RunIdleThrottledLoop();
            } else {
                while (PumpMessages()) {
                    RenderFrame();
                }
            }
        } catch (Exception* exception) {
            std::ostringstream messageBuilder;
            messageBuilder << "Fatal host/engine exception: " << (exception != nullptr ? exception->what() : "null");
            std::string message = messageBuilder.str();
            WriteLifecycleLog(message.c_str());
            WriteSceneDiagnosticsCheckpoint("fatal_exception");
#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
            WriteCurrentThreadStackTrace("Fatal host/engine stack trace.", 1);
#endif
            delete exception;
            return EXIT_FAILURE;
        } catch (const Win32ExitRequest& request) {
            WriteLifecycleLog(request.what());
            return request.GetExitCode();
        } catch (const std::exception& exception) {
            std::ostringstream messageBuilder;
            messageBuilder << "Fatal host/engine exception: " << exception.what();
            std::string message = messageBuilder.str();
            WriteLifecycleLog(message.c_str());
            WriteSceneDiagnosticsCheckpoint("fatal_exception");
#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
            WriteCurrentThreadStackTrace("Fatal host/engine stack trace.", 1);
#endif
            return EXIT_FAILURE;
        }

        std::ostringstream messageBuilder;
        messageBuilder << "Host shutdown requested with exit code " << ExitCode << '.';
        std::string message = messageBuilder.str();
        WriteLifecycleLog(message.c_str());
        return ExitCode;
    }

#if __has_include("Core.hpp") && __has_include("LogEntry.hpp")
    /// <summary>Pairs a main-thread Core message with the last completed presentation without touching the command pipe.</summary>
    void Win32Application::ForwardCoreMessage(::LogEntry entry) {
        if (GetCurrentThreadId() != CoreMessageThread) { return; }
        const auto& value = entry.get_Message();
        std::string message;
        if (value.size() != 0) { message.assign(value.data(), value.size()); }
        for (char& ch : message) {
            if (ch == '\r' || ch == '\n' || ch == '\t' || ch == '\0') { ch = ' '; }
        }
        std::ostringstream line;
        line << "HELENGINE_CORE_LOG_V1 " << RenderedFrameCount << ' ' << SuccessfulPresents << ' ' << ReadyPresents
            << ' ' << FirstPresentNs << ' ' << LastPresentNs << ' ' << FirstDrawnPresentNs << ' ' << LastDrawnPresentNs
            << ' ' << LongestPresentGapNs << '\t' << message << '\n';
        std::cerr << line.str();
    }
#endif

    /// Attaches to the parent console or creates one so host and engine logs have a stable output target.
    void Win32Application::InitializeConsole() {
        if (Win32FrameHarness::Enabled()) {
            SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        }
        if (BinaryStdio.Initialize()) { std::ios::sync_with_stdio(true); return; }
        if (Win32FrameHarness::Enabled()) { throw std::runtime_error("Frame harness requires binary stdio pipes."); }
        // Desktop hosts opt out before AllocConsole so no terminal flashes during launch or recovery.
        wchar_t hideConsole[2] {};
        if (GetEnvironmentVariableW(L"HELENGINE_HIDE_CONSOLE", hideConsole, 2) == 1 && hideConsole[0] == L'1') {
            const auto directory = ResolveApplicationDirectoryPath();
            FILE* stream = nullptr;
            if (_wfreopen_s(&stream, (directory / L"helengine_windows.stdout.log").c_str(), L"w", stdout) != 0) {
                throw std::runtime_error("Cannot open hidden-console stdout log.");
            }
            if (_wfreopen_s(&stream, (directory / L"helengine_windows.stderr.log").c_str(), L"w", stderr) != 0) {
                throw std::runtime_error("Cannot open hidden-console stderr log.");
            }
            std::ios::sync_with_stdio(true);
            return;
        }
        if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
            AllocConsole();
        }

        FILE* stream = nullptr;
        freopen_s(&stream, "CONOUT$", "w", stdout);
        freopen_s(&stream, "CONOUT$", "w", stderr);
        std::ios::sync_with_stdio(true);
    }

    /// Opens the lifecycle log file beside the executable for crash diagnostics.
    void Win32Application::InitializeFileLog() {
        std::filesystem::path logPath = ResolveLogFilePath();
        std::filesystem::create_directories(logPath.parent_path());
        LifecycleLogFile.open(logPath, std::ios::out | std::ios::trunc);
        if (LifecycleLogFile.is_open()) {
            LifecycleLogFile << "[Host] Lifecycle log opened at " << logPath.string() << '\n';
            LifecycleLogFile.flush();
        }

        std::filesystem::path differentialTracePath = ResolveBepuDifferentialTraceFilePath();
        std::filesystem::create_directories(differentialTracePath.parent_path());
        BepuDifferentialTraceFile.open(differentialTracePath, std::ios::out | std::ios::trunc);
        if (BepuDifferentialTraceFile.is_open()) {
            BepuDifferentialTraceFile.flush();
        }
    }

    /// Creates the main native window for the player host.
    void Win32Application::CreateMainWindow() {
        RuntimePlayerProfile profile = ResolveRuntimePlayerProfile();
        Win32WindowModeSettings windowModeSettings = ResolveWindowModeSettings(profile);
#if !defined(HELENGINE_WINDOWS_DIRECTX11)
        if (windowModeSettings.GetWindowMode() != Win32WindowMode::Normal || !CommandLineOptions.GetAdditionalWindows().empty()
            || CommandLineOptions.HasHitTestProbe() || CommandLineOptions.GetSampleCount() != 1) {
            throw std::invalid_argument("This renderer supports a single normal game window with one sample per pixel.");
        }
#endif
        if (Win32FrameHarness::Enabled() && (CommandLineOptions.ShouldShowWindow() ||
            windowModeSettings.GetWindowMode() != Win32WindowMode::Normal || !CommandLineOptions.GetAdditionalWindows().empty() ||
            CommandLineOptions.HasFrameLimit() || !CommandLineOptions.HasFixedDelta() ||
            !CommandLineOptions.HasIdleThrottle() || CommandLineOptions.GetIdleThrottleEnabled())) {
            throw std::invalid_argument("Frame harness requires a single hidden normal window, fixed delta and idle throttle off.");
        }
        Win32DpiAwarenessSettings dpiAwarenessSettings = ResolveDpiAwarenessSettings(profile);
        ApplyDpiAwareness(dpiAwarenessSettings);
        Win32IdleThrottleSettings idleThrottleSettings = Win32IdleThrottleSettings::Resolve(profile, CommandLineOptions);
        WindowModeSettings = std::make_unique<Win32WindowModeSettings>(windowModeSettings);
        ConfigureDesktopMonitors(windowModeSettings);
        if (windowModeSettings.GetWindowMode() == Win32WindowMode::Overlay) {
            RECT overlayRectangle = ResolveOverlayRectangle(windowModeSettings, profile);
            int overlayWidth = overlayRectangle.right - overlayRectangle.left;
            int overlayHeight = overlayRectangle.bottom - overlayRectangle.top;
            MainWindow = std::make_unique<Win32Window>(
                L"HelEngine Windows Host",
                overlayRectangle.left,
                overlayRectangle.top,
                overlayWidth,
                overlayHeight,
                Win32WindowStyle::Overlay());
            std::ostringstream overlayBoundsBuilder;
            overlayBoundsBuilder << "Overlay window bounds: left=" << overlayRectangle.left
                << " top=" << overlayRectangle.top
                << " size=" << overlayWidth << "x" << overlayHeight << '.';
            std::string overlayBoundsMessage = overlayBoundsBuilder.str();
            WriteLifecycleLog(overlayBoundsMessage.c_str());
        } else if ((windowModeSettings.GetWindowMode() == Win32WindowMode::Desktop || windowModeSettings.GetWindowMode() == Win32WindowMode::Shell)) {
            const RECT& bounds = DesktopMonitorRectangles.front();
            MainWindow = std::make_unique<Win32Window>(L"HelEngine Desktop", bounds.left, bounds.top,
                bounds.right - bounds.left, bounds.bottom - bounds.top, windowModeSettings.GetWindowMode() == Win32WindowMode::Shell ? Win32WindowStyle::Shell() : Win32WindowStyle::Desktop());
            WriteLifecycleLog(windowModeSettings.GetWindowMode() == Win32WindowMode::Shell
                ? "Shell mode configured: independent opaque background with direct input; no Explorer attachment."
                : "Desktop mode configured: opaque wallpaper behind icons; monitor coverage fixed at startup.");
        } else {
            MainWindow = std::make_unique<Win32Window>(L"HelEngine Windows Host", CW_USEDEFAULT, CW_USEDEFAULT, profile.ResolutionWidth, profile.ResolutionHeight, Win32WindowStyle::Normal());
        }
        // Display/DPI notifications must remain active even when idle frame pacing is disabled.
        ActivityTracker = std::make_unique<Win32ActivityTracker>();
        MainWindow->SetActivityTracker(ActivityTracker.get());
        if (idleThrottleSettings.IsEnabled()) {
            IdleFramePacer = std::make_unique<Win32IdleFramePacer>(idleThrottleSettings);
            std::string idleThrottleMessage = "Idle throttle configured: " + idleThrottleSettings.Describe();
            WriteLifecycleLog(idleThrottleMessage.c_str());
        }
        if (windowModeSettings.GetWindowMode() == Win32WindowMode::Overlay) {
            std::string windowModeMessage = "Window mode configured: " + windowModeSettings.Describe();
            WriteLifecycleLog(windowModeMessage.c_str());
        }
        MainWindow->SetDpiAwareness(dpiAwarenessSettings.GetDpiAwareness());
        MainWindow->Create();
        if (CommandLineOptions.ShouldShowWindow()) {
            MainWindow->Show();
        }
        // ShowWindow and SetWindowPos send messages synchronously; a handler failure there surfaces now, before the
        // graphics device and the engine start.
        MainWindow->RethrowPendingException();
        // The overlay is sized by its resolved bounds, not the profile resolution, so it reports its real client size;
        // the normal-mode line keeps today's text.
        if (windowModeSettings.GetWindowMode() == Win32WindowMode::Overlay) {
            std::ostringstream messageBuilder;
            messageBuilder << "Main window configured to overlay client size "
                << MainWindow->GetClientWidth()
                << "x"
                << MainWindow->GetClientHeight()
                << '.';
            std::string message = messageBuilder.str();
            WriteLifecycleLog(message.c_str());
        } else if ((windowModeSettings.GetWindowMode() == Win32WindowMode::Desktop || windowModeSettings.GetWindowMode() == Win32WindowMode::Shell)) {
            std::string message = "Desktop client size: " + std::to_string(MainWindow->GetClientWidth())
                + "x" + std::to_string(MainWindow->GetClientHeight()) + ".";
            WriteLifecycleLog(message.c_str());
        } else {
            std::ostringstream messageBuilder;
            messageBuilder << "Main window configured to default client size "
                << profile.ResolutionWidth
                << "x"
                << profile.ResolutionHeight
                << '.';
            std::string message = messageBuilder.str();
            WriteLifecycleLog(message.c_str());
        }
        WriteLifecycleLog(CommandLineOptions.ShouldShowWindow() ? "Main window loaded and shown." : "Main window initialized hidden.");
    }

    /// Creates presentation resources for the build-selected graphics API.
    void Win32Application::CreateGraphicsBootstrap() {
#if defined(HELENGINE_WINDOWS_DIRECTX9)
        if (Win32FrameHarness::UseDx9HiddenWindow()) {
            WriteLifecycleLog("Frame harness desktop=normal-hidden renderer=directx9.");
        }
        Bootstrap = std::make_unique<DirectX9Bootstrap>(MainWindow->GetHandle(), MainWindow->GetClientWidth(), MainWindow->GetClientHeight());
        WriteLifecycleLog("DirectX 9.0c bootstrap initialized.");
#elif defined(HELENGINE_WINDOWS_VULKAN)
        wchar_t benchmark[2] {};
        const bool uncapped = GetEnvironmentVariableW(L"HELENGINE_BENCHMARK_UNCAPPED", benchmark, 2) == 1 && benchmark[0] == L'1';
        Bootstrap = std::make_unique<Win32VulkanBootstrap>(
            MainWindow->GetHandle(), MainWindow->GetClientWidth(), MainWindow->GetClientHeight(),
            (ResolveApplicationDirectoryPath() / "shaders").string(), Win32FrameHarness::Enabled(), uncapped);
        WriteLifecycleLog((std::string("Vulkan bootstrap initialized on ") + Bootstrap->GetDeviceName()).c_str());
#else
        Bootstrap = std::make_unique<DirectX11Bootstrap>(
            MainWindow->GetHandle(),
            MainWindow->GetClientWidth(),
            MainWindow->GetClientHeight(),
            WindowModeSettings->GetWindowMode() == Win32WindowMode::Overlay,
            WindowModeSettings->GetWindowMode() == Win32WindowMode::Desktop, CommandLineOptions.GetSampleCount());
        Presenter = std::make_unique<DirectX11Presenter>(*Bootstrap);
        if (CommandLineOptions.HasCapturePath()) {
            BackBufferCapture = std::make_unique<DirectX11BackBufferCapture>(*Bootstrap);
        }
        if (CommandLineOptions.HasFrameLimit()) {
            HostFingerprint = std::make_unique<DirectX11HostFingerprint>(*Bootstrap, MainWindow->GetHandle());
        }
        if (WindowModeSettings->GetWindowMode() == Win32WindowMode::Overlay) {
            OverlayHitTestController = std::make_unique<Win32OverlayHitTestController>(*Bootstrap, MainWindow->GetHandle(), CommandLineOptions);
        }
        WriteLifecycleLog("DirectX 11 bootstrap initialized.");
#endif
    }

    /// Only an explicit capture or private harness inspection reads a game buffer back to the CPU.
    std::vector<uint8_t> Win32Application::ReadCurrentFrame(int& width, int& height) const {
#if defined(HELENGINE_WINDOWS_DIRECTX9)
        width = Bootstrap->GetWidth();
        height = Bootstrap->GetHeight();
        std::vector<uint8_t> result(static_cast<size_t>(width) * height * 4);
        Microsoft::WRL::ComPtr<IDirect3DSurface9> system;
        DirectX9Bootstrap::Check(Bootstrap->GetDevice()->CreateOffscreenPlainSurface(
            width, height, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, system.GetAddressOf(), nullptr), "CreateOffscreenPlainSurface");
        Bootstrap->ReadBackbuffer(system.Get());
        D3DLOCKED_RECT mapped {};
        DirectX9Bootstrap::Check(system->LockRect(&mapped, nullptr, D3DLOCK_READONLY), "LockRect(backbuffer)");
        for (int y = 0; y < height; ++y) {
            auto* row = result.data() + static_cast<size_t>(y) * width * 4;
            std::memcpy(row, static_cast<const uint8_t*>(mapped.pBits) + static_cast<ptrdiff_t>(y) * mapped.Pitch, width * 4);
            for (int x = 0; x < width; ++x) { row[x * 4 + 3] = 255; }
        }
        DirectX9Bootstrap::Check(system->UnlockRect(), "UnlockRect(backbuffer)");
        return result;
#elif defined(HELENGINE_WINDOWS_VULKAN)
        return Bootstrap->ReadBgra(width, height);
#else
        return DirectX11BackBufferCapture(*Bootstrap).ReadBgra(width, height);
#endif
    }

    /// Initializes the generated engine core when it is available in the current build.
    void Win32Application::InitializeEngineCore() {
#if __has_include("Core.hpp")
        CoreInitializationOptions* options = new CoreInitializationOptions();
#if defined(TRACY_ENABLE) && __has_include("IRuntimeCpuProfileSink.hpp")
        options->CpuProfileSink = GetWindowsCpuProfileSink();
#endif
        options->ContentStreamSource = new HostFileSystemContentStreamSource(ResolveApplicationDirectoryPath().string());
        options->UpdateOrderLayers = 4;
        options->RenderOrderLayers3D = 4;
        options->UpdateListInitialCapacity = 64;
        options->RenderList2DInitialCapacity = 64;
        options->RenderList3DInitialCapacity = 64;
        options->SceneCatalog = BuildRuntimeSceneCatalog();
        options->SceneLoadingBudgetMilliseconds = he_get_runtime_scene_loading_budget_milliseconds();
#if defined(HELENGINE_WINDOWS_PHYSICS_FIXED_STEP_HERTZ)
        options->PhysicsFixedStepSeconds = 1.0 / static_cast<double>(HELENGINE_WINDOWS_PHYSICS_FIXED_STEP_HERTZ);
#endif
#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS) && __has_include("IRuntimeDiagnosticsProvider.hpp") && __has_include("RuntimeMemoryDiagnosticsSnapshot.hpp")
        RuntimeDiagnosticsProvider = std::make_unique<RuntimeMemoryDiagnosticsProvider>();
        options->set_RuntimeDiagnosticsProvider(RuntimeDiagnosticsProvider.get());
#endif
        EngineCore = new Core(options);
        RuntimeSettings.reset(he_create_runtime_platform_settings());
        options->set_PlatformSettingsConfiguration(RuntimeSettings.get());

#if defined(HELENGINE_WINDOWS_DIRECTX9)
        auto* overlay = new DirectX9RenderManager2D(*Bootstrap);
        EngineRenderManager2D = overlay;
        EngineRenderManager3D = new DirectX9RenderManager3D(*Bootstrap, *overlay);
        EngineRenderManager3D->set_ShadowsEnabled(he_get_runtime_shadows_enabled());
#elif defined(HELENGINE_WINDOWS_VULKAN)
        auto* overlay = new vulkan::VulkanRenderManager2D(Bootstrap->GetRenderer());
        EngineRenderManager2D = overlay;
        auto* scene = new vulkan::VulkanRenderManager3D(Bootstrap->GetRenderer(), *overlay);
        EngineRenderManager3D = scene;
        scene->ConfigureMeshBatching(vulkan::VulkanMeshBatchingSettings::FromBuild());
        scene->SetReadbackEnabled(false);
        scene->set_ShadowsEnabled(he_get_runtime_shadows_enabled());
#else
        EngineRenderManager2D = new Win32RenderManager2D(*Bootstrap);
        EngineRenderManager3D = new Win32RenderManager3D(*Bootstrap, *EngineRenderManager2D);
        EngineRenderManager3D->set_ShadowsEnabled(he_get_runtime_shadows_enabled());
        Win32RenderAlphaMode renderAlphaMode = WindowModeSettings->GetWindowMode() == Win32WindowMode::Overlay ? Win32RenderAlphaMode::Premultiplied : Win32RenderAlphaMode::Straight;
        EngineRenderManager2D->ConfigureAlphaMode(renderAlphaMode);
        EngineRenderManager3D->ConfigureAlphaMode(renderAlphaMode, WindowModeSettings->GetOverlayBackground());
#endif
        EngineAudioBackend = new Win32AudioBackend();
        EngineInputBackend = new Win32InputBackend(MainWindow.get());
#if defined(HELENGINE_WINDOWS_HAS_APPLICATION_SERVICES)
        const std::string documentRoot=Win32ApplicationServices::ReadDocumentRoot();
        if(!documentRoot.empty()) {
            ApplicationServices=std::make_unique<Win32ApplicationServices>(MainWindow->GetHandle(),*EngineRenderManager2D,*EngineRenderManager3D,documentRoot);
            ApplicationServices->Configure(*options);
        }
#endif

        EngineRenderManager3D->AddWindow(
#if defined(HELENGINE_WINDOWS_VULKAN)
            1, // The native Vulkan bridge reserves output id 1 for the primary window.
#else
            reinterpret_cast<intptr_t>(MainWindow->GetHandle()),
#endif
            MainWindow->GetClientWidth(),
            MainWindow->GetClientHeight());

#if defined(HELENGINE_WINDOWS_DIRECTX11)
        for (const auto& view : SecondaryWindows) {
            EngineRenderManager3D->AddWindow(reinterpret_cast<intptr_t>(view->GetRegisteredHandle()),
                view->GetWindow().GetClientWidth(), view->GetWindow().GetClientHeight());
            EngineRenderManager3D->SetWindowTag(reinterpret_cast<intptr_t>(view->GetRegisteredHandle()), view->GetTag());
        }
#endif

        PlatformInfo* platformInfo = BuildRuntimePlatformInfo();
        EngineCore->Initialize(EngineRenderManager3D, EngineRenderManager2D, EngineInputBackend, platformInfo, options);
        EngineCore->SetAudioBackend(EngineAudioBackend);
#if defined(HELENGINE_WINDOWS_HAS_GENERATED_RUNTIME_MODULE_REGISTRATION)
        RegisterGeneratedRuntimeModules(EngineCore);
        WriteLifecycleLog("Generated runtime modules registered.");
#endif
#if defined(HELENGINE_WINDOWS_HAS_PHYSICS3D_RUNTIME)
#if defined(HELENGINE_WINDOWS_PHYSICS_VELOCITY_ITERATIONS) && defined(HELENGINE_WINDOWS_PHYSICS_SUBSTEPS)
        Physics3DRuntimeComponentRegistration::RegisterWithSolveSchedule(
            EngineCore,
            HELENGINE_WINDOWS_PHYSICS_VELOCITY_ITERATIONS,
            HELENGINE_WINDOWS_PHYSICS_SUBSTEPS);
#elif !defined(HELENGINE_WINDOWS_HAS_GENERATED_RUNTIME_MODULE_REGISTRATION)
        Physics3DRuntimeComponentRegistration::Register(EngineCore);
#endif
        WriteLifecycleLog("3D physics runtime registered.");
#endif
#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
        EnsureDebugAllocationCallsiteTrackerInitialized();
#endif
        WriteSceneDiagnosticsCheckpoint("after_core_initialize");
        std::chrono::steady_clock::time_point sceneLoadStart = std::chrono::steady_clock::now();
        try {
            WriteLifecycleLog("Loading packaged startup scene.");
            LoadPackagedStartupScene();
            WriteLifecycleLog("Packaged startup scene load completed.");
        } catch (const std::exception& exception) {
            std::ostringstream messageBuilder;
            messageBuilder << "Packaged startup scene load failed: " << exception.what();
            std::string message = messageBuilder.str();
            WriteLifecycleLog(message.c_str());
#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
            WriteCurrentThreadStackTrace("Packaged startup scene failure stack trace.", 1);
#endif
            throw;
        }
        std::chrono::steady_clock::time_point sceneLoadEnd = std::chrono::steady_clock::now();
        std::chrono::duration<double, std::milli> sceneLoadElapsed = sceneLoadEnd - sceneLoadStart;
        EngineInitialized = true;
        Logger::WriteLine("Core initialized.");
        {
            std::ostringstream messageBuilder;
            messageBuilder << std::fixed << std::setprecision(2)
                << "Packaged startup scene loaded in "
                << sceneLoadElapsed.count()
                << " ms.";
            std::string message = messageBuilder.str();
            WriteLifecycleLog(message.c_str());
        }
        WriteLifecycleLog("Engine core initialized.");
        WriteSceneDiagnosticsCheckpoint("after_startup_scene_load");
        PendingSteadyStateCheckpoint = true;
        FramesSinceSceneTraceChange = 0;
#else
        WriteLifecycleLog("Generated engine core is not included in this build.");
#endif
    }

#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
    /// Installs the debug-build unhandled-exception hook used to record native crash stacks.
    void Win32Application::InstallDebugCrashHandler() {
        ActiveCrashLoggingApplication = this;
        PreviousUnhandledExceptionFilter = SetUnhandledExceptionFilter(&Win32Application::HandleUnhandledStructuredException);
        FirstChanceCxxExceptionLogCount = 0;
        FirstChanceCxxExceptionHandlerHandle = AddVectoredExceptionHandler(0, &Win32Application::HandleFirstChanceCxxException);
    }

    /// Restores the previous unhandled-exception hook after owned engine teardown, before logging members are destroyed.
    void Win32Application::UninstallDebugCrashHandler() {
        if (ActiveCrashLoggingApplication != this) {
            return;
        }

        if (FirstChanceCxxExceptionHandlerHandle != nullptr) {
            RemoveVectoredExceptionHandler(FirstChanceCxxExceptionHandlerHandle);
            FirstChanceCxxExceptionHandlerHandle = nullptr;
        }

        SetUnhandledExceptionFilter(PreviousUnhandledExceptionFilter);
        PreviousUnhandledExceptionFilter = nullptr;
        ActiveCrashLoggingApplication = nullptr;
    }

    /// Installs debug-build CRT and abort handlers used to record assertion and abort stacks.
    void Win32Application::InstallDebugAbortHandlers() {
        PreviousTerminateHandler = std::set_terminate(&Win32Application::HandleTerminate);
        PreviousInvalidParameterHandler = _set_invalid_parameter_handler(&Win32Application::HandleInvalidParameter);
        PreviousPureCallHandler = _set_purecall_handler(&Win32Application::HandlePureVirtualCall);
        PreviousAbortSignalHandler = std::signal(SIGABRT, &Win32Application::HandleAbortSignal);
#if defined(_DEBUG)
        _CrtSetReportHook2(_CRT_RPTHOOK_INSTALL, &Win32Application::HandleDebugReport);
#endif
    }

    /// Restores previous CRT and abort handlers after owned engine teardown while their saved callbacks remain valid.
    void Win32Application::UninstallDebugAbortHandlers() {
#if defined(_DEBUG)
        _CrtSetReportHook2(_CRT_RPTHOOK_REMOVE, &Win32Application::HandleDebugReport);
#endif
        _set_purecall_handler(PreviousPureCallHandler);
        _set_invalid_parameter_handler(PreviousInvalidParameterHandler);
        std::set_terminate(PreviousTerminateHandler);
        std::signal(SIGABRT, PreviousAbortSignalHandler);
        PreviousPureCallHandler = nullptr;
        PreviousInvalidParameterHandler = nullptr;
        PreviousTerminateHandler = nullptr;
        PreviousAbortSignalHandler = nullptr;
    }

    /// Ensures DbgHelp symbol resolution is available for stack-frame logging.
    bool Win32Application::EnsureDebugSymbolsInitialized() const {
        HANDLE processHandle = GetCurrentProcess();
        std::call_once(DebugSymbolInitializationFlag, [processHandle]() {
            SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
            DebugSymbolsInitialized = SymInitialize(processHandle, nullptr, TRUE) == TRUE;
        });

        if (!DebugSymbolsInitialized) {
            std::ostringstream messageBuilder;
            messageBuilder << "DbgHelp symbol initialization failed with error " << GetLastError() << '.';
            WriteLifecycleLog(messageBuilder.str().c_str());
        }

        return DebugSymbolsInitialized;
    }

    /// Resolves and writes one stack frame into the lifecycle log.
    void Win32Application::WriteResolvedStackFrame(std::uint32_t frameIndex, std::uint64_t address) const {
        HANDLE processHandle = GetCurrentProcess();

        std::array<std::uint8_t, sizeof(SYMBOL_INFO) + MAX_SYM_NAME> symbolStorage {};
        SYMBOL_INFO* symbol = reinterpret_cast<SYMBOL_INFO*>(symbolStorage.data());
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = MAX_SYM_NAME;

        DWORD64 displacement = 0;
        IMAGEHLP_LINE64 lineInfo {};
        lineInfo.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
        DWORD lineDisplacement = 0;

        bool resolvedSymbol = SymFromAddr(processHandle, static_cast<DWORD64>(address), &displacement, symbol) == TRUE;
        bool resolvedLine = SymGetLineFromAddr64(processHandle, static_cast<DWORD64>(address), &lineDisplacement, &lineInfo) == TRUE;

        std::ostringstream messageBuilder;
        messageBuilder << "Stack[" << frameIndex << "] 0x" << std::hex << std::uppercase << address << std::dec;
        if (resolvedSymbol) {
            messageBuilder << " " << symbol->Name;
            if (displacement != 0) {
                messageBuilder << " +0x" << std::hex << std::uppercase << displacement << std::dec;
            }
        }

        if (resolvedLine) {
            messageBuilder << " (" << lineInfo.FileName << ":" << lineInfo.LineNumber << ")";
        }

        std::string message = messageBuilder.str();
        if (DebugAllocationStackFrameLoggingActive) {
            WriteDebugAllocationLog(message.c_str());
        } else {
            WriteLifecycleLog(message.c_str());
        }
    }

    /// Captures the current thread call stack and writes it into the lifecycle log.
    void Win32Application::WriteCurrentThreadStackTrace(const char* context, std::uint32_t framesToSkip) const {
        WriteLifecycleLog(context != nullptr ? context : "Current thread stack trace.");
        if (!EnsureDebugSymbolsInitialized()) {
            return;
        }

        std::array<void*, StackTraceFrameCapacity> frames {};
        USHORT frameCount = CaptureStackBackTrace(
            static_cast<DWORD>(framesToSkip + 1),
            StackTraceFrameCapacity,
            frames.data(),
            nullptr);
        if (frameCount == 0) {
            WriteLifecycleLog("Stack trace capture returned no frames.");
            return;
        }

        for (USHORT frameIndex = 0; frameIndex < frameCount; frameIndex++) {
            WriteResolvedStackFrame(frameIndex, reinterpret_cast<std::uint64_t>(frames[frameIndex]));
        }
    }

    /// Writes one structured-exception summary and stack trace into the lifecycle log.
    void Win32Application::WriteStructuredExceptionStackTrace(const char* context, EXCEPTION_POINTERS* exceptionPointers) const {
        WriteLifecycleLog(context != nullptr ? context : "Unhandled structured exception.");

        if (exceptionPointers == nullptr || exceptionPointers->ExceptionRecord == nullptr) {
            WriteLifecycleLog("Structured exception details were unavailable.");
            WriteCurrentThreadStackTrace("Fallback current-thread stack trace.", 1);
            return;
        }

        std::ostringstream summaryBuilder;
        summaryBuilder
            << "Structured exception code=0x"
            << std::hex
            << std::uppercase
            << exceptionPointers->ExceptionRecord->ExceptionCode
            << " address=0x"
            << reinterpret_cast<std::uint64_t>(exceptionPointers->ExceptionRecord->ExceptionAddress)
            << std::dec;
        WriteLifecycleLog(summaryBuilder.str().c_str());

        if (!EnsureDebugSymbolsInitialized()) {
            return;
        }

        if (exceptionPointers->ContextRecord == nullptr) {
            WriteLifecycleLog("Structured exception context was unavailable.");
            WriteCurrentThreadStackTrace("Fallback current-thread stack trace.", 1);
            return;
        }

        HANDLE processHandle = GetCurrentProcess();
        HANDLE threadHandle = GetCurrentThread();
        CONTEXT contextRecord = *exceptionPointers->ContextRecord;
        STACKFRAME64 stackFrame {};
        DWORD machineType = 0;

#if defined(_M_X64)
        machineType = IMAGE_FILE_MACHINE_AMD64;
        stackFrame.AddrPC.Offset = contextRecord.Rip;
        stackFrame.AddrFrame.Offset = contextRecord.Rbp;
        stackFrame.AddrStack.Offset = contextRecord.Rsp;
#elif defined(_M_IX86)
        machineType = IMAGE_FILE_MACHINE_I386;
        stackFrame.AddrPC.Offset = contextRecord.Eip;
        stackFrame.AddrFrame.Offset = contextRecord.Ebp;
        stackFrame.AddrStack.Offset = contextRecord.Esp;
#elif defined(_M_ARM64)
        machineType = IMAGE_FILE_MACHINE_ARM64;
        stackFrame.AddrPC.Offset = contextRecord.Pc;
        stackFrame.AddrFrame.Offset = contextRecord.Fp;
        stackFrame.AddrStack.Offset = contextRecord.Sp;
#else
        WriteLifecycleLog("Structured exception stack walking is unsupported for this architecture.");
        WriteCurrentThreadStackTrace("Fallback current-thread stack trace.", 1);
        return;
#endif

        stackFrame.AddrPC.Mode = AddrModeFlat;
        stackFrame.AddrFrame.Mode = AddrModeFlat;
        stackFrame.AddrStack.Mode = AddrModeFlat;

        bool wroteAnyFrame = false;
        for (std::uint32_t frameIndex = 0; frameIndex < StackTraceFrameCapacity; frameIndex++) {
            BOOL advanced = StackWalk64(
                machineType,
                processHandle,
                threadHandle,
                &stackFrame,
                &contextRecord,
                nullptr,
                SymFunctionTableAccess64,
                SymGetModuleBase64,
                nullptr);
            if (advanced == FALSE || stackFrame.AddrPC.Offset == 0) {
                break;
            }

            wroteAnyFrame = true;
            WriteResolvedStackFrame(frameIndex, static_cast<std::uint64_t>(stackFrame.AddrPC.Offset));
        }

        if (!wroteAnyFrame) {
            WriteLifecycleLog("Structured exception stack walk returned no frames.");
        }
    }

    /// Receives top-level Windows structured exceptions and forwards them into the lifecycle log.
    LONG WINAPI Win32Application::HandleUnhandledStructuredException(EXCEPTION_POINTERS* exceptionPointers) {
        if (ActiveCrashLoggingApplication != nullptr) {
            ActiveCrashLoggingApplication->WriteStructuredExceptionStackTrace(
                "Unhandled structured exception captured by Windows host.",
                exceptionPointers);
        }

        if (PreviousUnhandledExceptionFilter != nullptr) {
            return PreviousUnhandledExceptionFilter(exceptionPointers);
        }

        return EXCEPTION_EXECUTE_HANDLER;
    }

    /// Receives first-chance C++ exceptions and access violations, logging the faulting stack before unwinding.
    LONG WINAPI Win32Application::HandleFirstChanceCxxException(EXCEPTION_POINTERS* exceptionPointers) {
        if (exceptionPointers == nullptr || exceptionPointers->ExceptionRecord == nullptr) {
            return EXCEPTION_CONTINUE_SEARCH;
        }

        const DWORD exceptionCode = exceptionPointers->ExceptionRecord->ExceptionCode;
        if (exceptionCode != MsvcCxxExceptionCode && exceptionCode != EXCEPTION_ACCESS_VIOLATION) {
            return EXCEPTION_CONTINUE_SEARCH;
        }

        if (ActiveCrashLoggingApplication == nullptr || FirstChanceCxxExceptionLogCount >= FirstChanceCxxExceptionLogCapacity) {
            return EXCEPTION_CONTINUE_SEARCH;
        }

        FirstChanceCxxExceptionLogCount++;
        ActiveCrashLoggingApplication->WriteStructuredExceptionStackTrace(
            exceptionCode == EXCEPTION_ACCESS_VIOLATION
                ? "First-chance access violation (faulting stack)."
                : "First-chance C++ exception thrown (throw-site stack).",
            exceptionPointers);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    /// Receives `std::terminate` callbacks and writes a stack trace before chaining to the previous handler.
    void Win32Application::HandleTerminate() {
        if (ActiveCrashLoggingApplication != nullptr) {
            ActiveCrashLoggingApplication->WriteLifecycleLog("std::terminate was invoked.");
            ActiveCrashLoggingApplication->WriteCurrentThreadStackTrace("Terminate stack trace.", 1);
        }

        std::terminate_handler previousHandler = PreviousTerminateHandler;
        PreviousTerminateHandler = nullptr;
        if (previousHandler != nullptr) {
            previousHandler();
            return;
        }

        std::abort();
    }

    /// Receives CRT invalid-parameter failures and writes the associated diagnostics before chaining.
    void Win32Application::HandleInvalidParameter(
        const wchar_t* expression,
        const wchar_t* functionName,
        const wchar_t* fileName,
        unsigned int lineNumber,
        uintptr_t reserved) {
        (void)reserved;

        if (ActiveCrashLoggingApplication != nullptr) {
            std::ostringstream messageBuilder;
            messageBuilder << "CRT invalid parameter";
            if (expression != nullptr) {
                std::wstring expressionText(expression);
                messageBuilder << " expression=\"" << std::string(expressionText.begin(), expressionText.end()) << "\"";
            }
            if (functionName != nullptr) {
                std::wstring functionNameText(functionName);
                messageBuilder << " function=\"" << std::string(functionNameText.begin(), functionNameText.end()) << "\"";
            }
            if (fileName != nullptr) {
                std::wstring fileNameText(fileName);
                messageBuilder << " file=\"" << std::string(fileNameText.begin(), fileNameText.end()) << "\"";
            }
            if (lineNumber != 0) {
                messageBuilder << " line=" << lineNumber;
            }
            ActiveCrashLoggingApplication->WriteLifecycleLog(messageBuilder.str().c_str());
            ActiveCrashLoggingApplication->WriteCurrentThreadStackTrace("Invalid-parameter stack trace.", 1);
        }

        _invalid_parameter_handler previousHandler = PreviousInvalidParameterHandler;
        PreviousInvalidParameterHandler = nullptr;
        if (previousHandler != nullptr) {
            previousHandler(expression, functionName, fileName, lineNumber, reserved);
            return;
        }

        _invoke_watson(expression, functionName, fileName, lineNumber, reserved);
    }

    /// Receives pure-virtual-call failures and writes a stack trace before chaining.
    void Win32Application::HandlePureVirtualCall() {
        if (ActiveCrashLoggingApplication != nullptr) {
            ActiveCrashLoggingApplication->WriteLifecycleLog("Pure virtual function call detected.");
            ActiveCrashLoggingApplication->WriteCurrentThreadStackTrace("Pure-virtual-call stack trace.", 1);
        }

        _purecall_handler previousHandler = PreviousPureCallHandler;
        PreviousPureCallHandler = nullptr;
        if (previousHandler != nullptr) {
            previousHandler();
            return;
        }

        std::abort();
    }

    /// Receives `SIGABRT` notifications and writes a stack trace before re-raising the signal.
    void Win32Application::HandleAbortSignal(int signalValue) {
        if (ActiveCrashLoggingApplication != nullptr) {
            std::ostringstream messageBuilder;
            messageBuilder << "SIGABRT received with signal value " << signalValue << '.';
            ActiveCrashLoggingApplication->WriteLifecycleLog(messageBuilder.str().c_str());
            ActiveCrashLoggingApplication->WriteCurrentThreadStackTrace("SIGABRT stack trace.", 1);
        }

        void (*previousHandler)(int) = PreviousAbortSignalHandler;
        PreviousAbortSignalHandler = SIG_DFL;
        std::signal(SIGABRT, SIG_DFL);
        if (previousHandler != nullptr && previousHandler != SIG_DFL && previousHandler != SIG_IGN) {
            previousHandler(signalValue);
            return;
        }

        std::raise(SIGABRT);
    }

    /// Receives CRT debug-report text and mirrors it into the lifecycle log.
    int __cdecl Win32Application::HandleDebugReport(int reportType, char* message, int* returnValue) {
        if (DebugAllocationRawReportLoggingActive) {
            if (ActiveCrashLoggingApplication != nullptr &&
                ActiveCrashLoggingApplication->DebugAllocationLogFile != nullptr &&
                message != nullptr) {
                std::fprintf(ActiveCrashLoggingApplication->DebugAllocationLogFile, "%s", message);
                std::fflush(ActiveCrashLoggingApplication->DebugAllocationLogFile);
            }

            if (returnValue != nullptr) {
                *returnValue = 0;
            }

            return TRUE;
        }

        if (ActiveCrashLoggingApplication != nullptr && message != nullptr) {
            std::ostringstream messageBuilder;
            messageBuilder << "CRT report type " << reportType << ": " << message;
            ActiveCrashLoggingApplication->WriteLifecycleLog(messageBuilder.str().c_str());
            if (reportType == _CRT_ASSERT || reportType == _CRT_ERROR) {
                ActiveCrashLoggingApplication->WriteCurrentThreadStackTrace("CRT report stack trace.", 1);
            }
        }

        return FALSE;
    }
#endif

    /// Builds the runtime platform metadata stamped into the packaged player.
    PlatformInfo* Win32Application::BuildRuntimePlatformInfo() {
#if __has_include("Core.hpp")
        const char* platformName = he_get_runtime_platform_name();
        if (platformName == nullptr || platformName[0] == '\0') {
            throw std::runtime_error("Packaged runtime platform name was not embedded into this build.");
        }

        const char* platformVersion = he_get_runtime_platform_version();
        if (platformVersion == nullptr || platformVersion[0] == '\0') {
            throw std::runtime_error("Packaged runtime platform version was not embedded into this build.");
        }

        {
            std::ostringstream messageBuilder;
            messageBuilder << "Runtime platform info resolved to '" << platformName << "' version '" << platformVersion << "'.";
            std::string message = messageBuilder.str();
            WriteLifecycleLog(message.c_str());
        }

        return new PlatformInfo(std::string(platformName), std::string(platformVersion));
#else
        throw std::runtime_error("Generated engine core is not included in this Windows build.");
#endif
    }

    /// Loads the packaged startup scene from the built content root when one is present.
    void Win32Application::LoadPackagedStartupScene() {
#if __has_include("Core.hpp")
        if (EngineCore == nullptr) {
            throw std::runtime_error("Windows startup scene loading requires an initialized engine core.");
        }

        CoreInitializationOptions* initializationOptions = EngineCore->get_InitializationOptions();
        if (initializationOptions == nullptr || initializationOptions->get_SceneCatalog() == nullptr) {
            throw std::runtime_error("Windows startup requires a runtime scene catalog.");
        }

        RuntimeSceneCatalog* runtimeSceneCatalog = initializationOptions->get_SceneCatalog();
        Array<RuntimeSceneCatalogEntry*>* catalogEntries = runtimeSceneCatalog->get_Entries();
        if (catalogEntries == nullptr || catalogEntries->get_Length() == 0) {
            throw std::runtime_error("Windows startup requires at least one runtime scene catalog entry.");
        }

        RuntimeSceneCatalogEntry* startupEntry = (*catalogEntries)[0];
        if (startupEntry == nullptr || startupEntry->get_SceneId().empty()) {
            throw std::runtime_error("Windows startup requires the first runtime scene catalog entry to define a scene id.");
        }

        if (CommandLineOptions.HasScene()) {
            const std::string& requestedSceneId = CommandLineOptions.GetSceneId();
            RuntimeSceneCatalogEntry* requestedEntry = nullptr;
            for (int32_t entryIndex = 0; entryIndex < catalogEntries->get_Length(); entryIndex++) {
                RuntimeSceneCatalogEntry* candidateEntry = (*catalogEntries)[entryIndex];
                if (candidateEntry != nullptr && candidateEntry->get_SceneId() == requestedSceneId) {
                    requestedEntry = candidateEntry;
                    break;
                }
            }

            if (requestedEntry == nullptr) {
                std::string message = "Requested scene was not found in the packaged catalog: " + requestedSceneId;
                WriteLifecycleLog(message.c_str());
                throw Win32ExitRequest(2, message);
            }

            startupEntry = requestedEntry;
        }

        {
            std::ostringstream messageBuilder;
            messageBuilder << "Loading startup scene from runtime scene catalog entry '" << startupEntry->get_SceneId().raw() << "'.";
            std::string message = messageBuilder.str();
            WriteLifecycleLog(message.c_str());
        }

        if (EngineCore->get_SceneManager() == nullptr) {
            throw std::runtime_error("Windows startup scene loading requires an initialized scene manager.");
        }

        const std::string loadingScreenSceneId = he_get_runtime_loading_screen_scene_id();
        if (loadingScreenSceneId.empty() || loadingScreenSceneId == startupEntry->get_SceneId()) {
            EngineCore->get_SceneManager()->RequestSceneTransition(startupEntry->get_SceneId());
            WriteLifecycleLog("Packaged startup scene queued for incremental materialization.");
        } else {
            RuntimeSceneCatalogEntry* loadingScreenEntry = nullptr;
            for (int32_t entryIndex = 0; entryIndex < catalogEntries->get_Length(); entryIndex++) {
                RuntimeSceneCatalogEntry* candidateEntry = (*catalogEntries)[entryIndex];
                if (candidateEntry != nullptr && candidateEntry->get_SceneId() == loadingScreenSceneId) {
                    if (loadingScreenEntry != nullptr) {
                        throw std::runtime_error("Packaged loading screen scene id is ambiguous: " + loadingScreenSceneId);
                    }
                    loadingScreenEntry = candidateEntry;
                }
            }
            if (loadingScreenEntry == nullptr) {
                throw std::runtime_error("Packaged loading screen is absent from the runtime catalog: " + loadingScreenSceneId);
            }
            EngineCore->get_SceneManager()->LoadScene(loadingScreenSceneId, SceneLoadMode::Additive);
            EngineCore->get_SceneManager()->CommitPendingOperationsAtFrameBoundary();
            WriteLifecycleLog(("Persistent loading screen prepared: " + loadingScreenSceneId).c_str());
            EngineCore->get_SceneManager()->RequestSceneTransition(startupEntry->get_SceneId());
            WriteLifecycleLog(("Packaged startup scene transition queued: " + startupEntry->get_SceneId()).c_str());
        }
#endif
    }

    /// Separates healthy loading frames from frames containing the completed startup scene.
    bool Win32Application::IsStartupSceneReady() const {
#if __has_include("Core.hpp")
        if(EngineCore==nullptr || EngineCore->get_SceneManager()==nullptr) return false;
        SceneManager* scenes=EngineCore->get_SceneManager();
        return !scenes->get_IsSceneTransitionActive() && scenes->get_LoadedScenes()->get_Count()>0;
#else
        return true;
#endif
    }

    /// Requires the actual current output pipelines rather than inferring readiness from a successfully cleared frame.
    bool Win32Application::IsRenderedOutputReady() const {
#if __has_include("Core.hpp")
#if defined(HELENGINE_WINDOWS_DIRECTX9)
        return EngineRenderManager3D && EngineRenderManager3D->get_LastDrawCallCount() > 0;
#elif defined(HELENGINE_WINDOWS_VULKAN)
        return EngineRenderManager3D && static_cast<vulkan::VulkanRenderManager3D*>(EngineRenderManager3D)->IsOutputReady(1);
#else
        return EngineRenderManager3D!=nullptr && EngineRenderManager3D->IsOutputReady();
#endif
#else
        return true;
#endif
    }

    /// Resolves the runtime player profile that controls initial window sizing.
    RuntimePlayerProfile Win32Application::ResolveRuntimePlayerProfile() const {
        int defaultWindowWidth = 1280;
        int defaultWindowHeight = 720;

#if __has_include("runtime/runtime_player_settings_manifest.hpp")
        defaultWindowWidth = he_get_runtime_default_window_width();
        defaultWindowHeight = he_get_runtime_default_window_height();
#endif

        RuntimePlayerProfileLoader loader;
        std::string lifecycleMessage;
        try {
            RuntimePlayerProfile profile = loader.LoadOrCreateProfile(
                ResolveApplicationDirectoryPath(),
                defaultWindowWidth,
                defaultWindowHeight,
                lifecycleMessage);
            if (!lifecycleMessage.empty()) {
                WriteLifecycleLog(lifecycleMessage.c_str());
            }

            return profile;
        } catch (const RuntimePlayerProfileConfigurationError& configurationError) {
            // Run()'s Win32ExitRequest handler logs the message, so it is not logged here as well.
            throw Win32ExitRequest(2, configurationError.what());
        }
    }

    /// Resolves the window-mode settings that control overlay behavior, converting an invalid combination (for
    /// example --hit-test-probe supplied without both --frames and an effective overlay window mode) into a
    /// Win32ExitRequest with exit code 2 instead of a generic startup failure.
    Win32WindowModeSettings Win32Application::ResolveWindowModeSettings(const RuntimePlayerProfile& profile) const {
        try {
            return Win32WindowModeSettings::Resolve(profile, CommandLineOptions);
        } catch (const std::invalid_argument& configurationError) {
            // Run()'s Win32ExitRequest handler logs the message, so it is not logged here as well.
            throw Win32ExitRequest(2, configurationError.what());
        }
    }

    /// Resolves the opt-in DPI-awareness settings from the command line over the runtime profile, converting an
    /// invalid configuration into a Win32ExitRequest with exit code 2 instead of a generic startup failure, like
    /// ResolveWindowModeSettings.
    /// <param name="profile">Runtime player profile supplying the dpiAwareness field.</param>
    /// <returns>The validated effective DPI-awareness settings.</returns>
    Win32DpiAwarenessSettings Win32Application::ResolveDpiAwarenessSettings(const RuntimePlayerProfile& profile) const {
        try {
            return Win32DpiAwarenessSettings::Resolve(profile, CommandLineOptions);
        } catch (const std::invalid_argument& configurationError) {
            // Run()'s Win32ExitRequest handler logs the message, so it is not logged here as well.
            throw Win32ExitRequest(2, configurationError.what());
        }
    }

    /// Applies the DPI awareness to the process before the first monitor query or window: only when Per-Monitor v2 is
    /// opted into, it sets the process context to DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 through
    /// SetProcessDpiAwarenessContext and logs the configuration; the unaware default makes no call and writes no log
    /// line, so today's startup is unchanged. Throws std::runtime_error naming the call and GetLastError() when the
    /// context cannot be set.
    /// <param name="dpiAwarenessSettings">Resolved DPI-awareness settings.</param>
    void Win32Application::ApplyDpiAwareness(const Win32DpiAwarenessSettings& dpiAwarenessSettings) const {
        if (dpiAwarenessSettings.IsPerMonitorV2()) {
            if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
                DWORD errorCode = GetLastError();
                std::ostringstream messageBuilder;
                messageBuilder << "SetProcessDpiAwarenessContext failed for the HelEngine Windows host with Win32 error " << errorCode << ".";
                throw std::runtime_error(messageBuilder.str());
            }
            std::string dpiAwarenessMessage = "DPI awareness configured: " + dpiAwarenessSettings.Describe();
            WriteLifecycleLog(dpiAwarenessMessage.c_str());
        }
    }

    /// Resolves the overlay window's screen rectangle from the primary monitor (the monitor containing the origin):
    /// its full bounds for overlayBounds=monitor, or the profile resolution at its top-left for
    /// overlayBounds=profile. Throws std::runtime_error when the primary monitor's information cannot be read.
    /// <param name="windowModeSettings">Resolved window-mode settings; only called in overlay mode.</param>
    /// <param name="profile">Runtime player profile supplying the resolution for overlayBounds=profile.</param>
    /// <returns>The overlay window's rectangle in screen coordinates.</returns>
    RECT Win32Application::ResolveOverlayRectangle(const Win32WindowModeSettings& windowModeSettings, const RuntimePlayerProfile& profile) const {
        POINT primaryMonitorOrigin { 0, 0 };
        HMONITOR primaryMonitor = MonitorFromPoint(primaryMonitorOrigin, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO monitorInfo {};
        monitorInfo.cbSize = sizeof(MONITORINFO);
        if (!GetMonitorInfoW(primaryMonitor, &monitorInfo)) {
            throw std::runtime_error("GetMonitorInfoW failed for the primary monitor while resolving the overlay window bounds.");
        }

        if (windowModeSettings.GetOverlayBounds() == Win32OverlayBounds::Monitor) {
            return monitorInfo.rcMonitor;
        }

        RECT profileRectangle {
            monitorInfo.rcMonitor.left,
            monitorInfo.rcMonitor.top,
            monitorInfo.rcMonitor.left + profile.ResolutionWidth,
            monitorInfo.rcMonitor.top + profile.ResolutionHeight
        };
        return profileRectangle;
    }

    /// Builds the runtime scene catalog consumed by packaged menu scene transitions.
    RuntimeSceneCatalog* Win32Application::BuildRuntimeSceneCatalog() {
#if __has_include("Core.hpp")
        std::size_t entryCount = 0;
        const HERuntimeSceneCatalogEntry* manifestEntries = he_runtime_scene_catalog_entries(&entryCount);
        if (manifestEntries == nullptr || entryCount == 0) {
            WriteLifecycleLog("No runtime scene catalog entries were embedded into this build.");
            return nullptr;
        }

        Array<RuntimeSceneCatalogEntry*>* catalogEntries = new Array<RuntimeSceneCatalogEntry*>(static_cast<int32_t>(entryCount));
        for (std::size_t index = 0; index < entryCount; index++) {
            const HERuntimeSceneCatalogEntry& manifestEntry = manifestEntries[index];
            if (manifestEntry.SceneId == nullptr || manifestEntry.SceneId[0] == '\0') {
                throw std::runtime_error("Runtime scene catalog entries must define a scene id.");
            }
            if (manifestEntry.CookedRelativePath == nullptr || manifestEntry.CookedRelativePath[0] == '\0') {
                throw std::runtime_error("Runtime scene catalog entries must define a cooked relative path.");
            }

            (*catalogEntries)[static_cast<int32_t>(index)] = new RuntimeSceneCatalogEntry(
                std::string(manifestEntry.SceneId),
                std::string(manifestEntry.CookedRelativePath));
        }

        {
            std::ostringstream messageBuilder;
            messageBuilder << "Runtime scene catalog initialized with " << entryCount << " scene entries.";
            std::string message = messageBuilder.str();
            WriteLifecycleLog(message.c_str());
        }

        return new RuntimeSceneCatalog(catalogEntries);
#else
        return nullptr;
#endif
    }

    /// Samples the current renderer cache counters exposed by the Windows bridge.
    RuntimeRenderCounters Win32Application::BuildRenderCounters() const {
        RuntimeRenderCounters counters {};
#if defined(HELENGINE_WINDOWS_DIRECTX11)
        if (EngineRenderManager2D != nullptr) {
            counters.TextureResourceCount = EngineRenderManager2D->GetTextureResourceCount();
            counters.EngineOwnedTextureResourceCount = EngineRenderManager2D->GetEngineOwnedTextureResourceCount();
            counters.SceneOwnedTextureResourceCount = counters.TextureResourceCount >= counters.EngineOwnedTextureResourceCount
                ? counters.TextureResourceCount - counters.EngineOwnedTextureResourceCount
                : 0;
        } else if (EngineRenderManager3D != nullptr) {
            counters.TextureResourceCount = EngineRenderManager3D->GetTextureResourceCount();
            counters.SceneOwnedTextureResourceCount = counters.TextureResourceCount;
        }

        if (EngineRenderManager3D != nullptr) {
            counters.MaterialShaderResourceCount = EngineRenderManager3D->GetMaterialShaderResourceCount();
            counters.MaterialConstantBufferCount = EngineRenderManager3D->GetMaterialConstantBufferCount();
            counters.ModelBufferCount = EngineRenderManager3D->GetModelBufferCount();
            counters.ModelVertexBufferBytes = EngineRenderManager3D->GetModelVertexBufferBytes();
            counters.ModelIndexBufferBytes = EngineRenderManager3D->GetModelIndexBufferBytes();
            counters.MaterialConstantBufferBytes = EngineRenderManager3D->GetMaterialConstantBufferBytes();
        }
#endif

        return counters;
    }

    /// Captures the current runtime memory snapshot using shared diagnostics when available.
    RuntimeMemorySnapshot Win32Application::CaptureRuntimeMemorySnapshot(std::string* detailMetrics) const {
        if (detailMetrics == nullptr) {
            return RuntimeMemorySnapshot::Capture();
        }

#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS) && __has_include("Core.hpp") && __has_include("RuntimeMemoryDiagnosticsSnapshot.hpp")
        if (EngineCore != nullptr && EngineCore->get_RuntimeDiagnosticsService() != nullptr) {
            RuntimeMemoryDiagnosticsSnapshot* sharedSnapshot = EngineCore->get_RuntimeDiagnosticsService()->CaptureSnapshot();
            if (sharedSnapshot != nullptr) {
                RuntimeMemorySnapshot nativeSnapshot;
                nativeSnapshot.WorkingSetBytes = sharedSnapshot->get_ResidentBytes();
                nativeSnapshot.PeakWorkingSetBytes = sharedSnapshot->get_PeakResidentBytes();
                nativeSnapshot.PrivateUsageBytes = sharedSnapshot->get_CommittedBytes();
                nativeSnapshot.PagefileUsageBytes = sharedSnapshot->get_CommittedBytes();
                nativeSnapshot.PeakPagefileUsageBytes = sharedSnapshot->get_PeakCommittedBytes();
                nativeSnapshot.AvailablePhysicalBytes = sharedSnapshot->get_AvailablePhysicalBytes();
                nativeSnapshot.PageFaultCount = sharedSnapshot->get_PageFaultCount();

                List<RuntimeDiagnosticsMetric*>* snapshotDetailMetrics = sharedSnapshot->get_DetailMetrics();
                if (snapshotDetailMetrics != nullptr) {
                    std::ostringstream detailMetricsBuilder;
                    for (int32_t index = 0; index < snapshotDetailMetrics->get_Count(); index++) {
                        RuntimeDiagnosticsMetric* detailMetric = (*snapshotDetailMetrics)[index];
                        if (detailMetric == nullptr) {
                            continue;
                        }

                        const std::string& metricName = detailMetric->get_Name().raw();
                        std::uint64_t metricValue = detailMetric->get_Value();
                        if (metricName == "pagefile_usage_bytes") {
                            nativeSnapshot.PagefileUsageBytes = metricValue;
                        } else if (metricName == "quota_paged_pool_bytes") {
                            nativeSnapshot.QuotaPagedPoolBytes = metricValue;
                        } else if (metricName == "quota_nonpaged_pool_bytes") {
                            nativeSnapshot.QuotaNonPagedPoolBytes = metricValue;
                        } else if (metricName == "system_commit_total_bytes") {
                            nativeSnapshot.SystemCommitTotalBytes = metricValue;
                        } else if (metricName == "system_commit_limit_bytes") {
                            nativeSnapshot.SystemCommitLimitBytes = metricValue;
                        } else if (detailMetrics != nullptr && !metricName.empty()) {
                            detailMetricsBuilder
                                << " "
                                << metricName
                                << "="
                                << metricValue;
                        }
                    }

                    if (detailMetrics != nullptr) {
                        *detailMetrics = detailMetricsBuilder.str();
                    }
                }

                DeleteRuntimeMemoryDiagnosticsSnapshot(sharedSnapshot);
                return nativeSnapshot;
            }
        }
#endif

        return RuntimeMemorySnapshot::Capture();
    }

    /// Builds the currently tracked loaded scene id list from shared runtime state.
    std::string Win32Application::BuildTrackedLoadedSceneIds() const {
#if __has_include("Core.hpp")
        if (EngineCore == nullptr || EngineCore->get_SceneManager() == nullptr) {
            return std::string();
        }

        List<HeCppString>* sceneIds = EngineCore->get_SceneManager()->GetLoadedSceneIds();
        if (sceneIds == nullptr || sceneIds->get_Count() == 0) {
            delete sceneIds;
            return std::string();
        }

        std::ostringstream builder;
        for (int32_t index = 0; index < sceneIds->get_Count(); index++) {
            if (index > 0) {
                builder << ",";
            }

            builder << (*sceneIds)[index].raw();
        }

        std::string trackedSceneIds = builder.str();
        delete sceneIds;
        return trackedSceneIds;
#else
        return std::string();
#endif
    }

    /// Writes one named scene diagnostics checkpoint into the Windows diagnostics log.
    void Win32Application::WriteSceneDiagnosticsCheckpoint(const char* label) {
#if __has_include("Core.hpp")
        if (!EnableSceneDiagnosticsCheckpointLogging && !CommandLineOptions.HasFrameLimit()) {
            return;
        }

        std::string detailMetrics;
        RuntimeMemorySnapshot memorySnapshot = CaptureRuntimeMemorySnapshot(&detailMetrics);
        RuntimeRenderCounters renderCounters = BuildRenderCounters();
#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
        if (EnableDebugAllocationTracking) {
            if (!DebugAllocationBaselineCaptured) {
                CaptureDebugAllocationBaseline();
            } else {
                _CrtMemState currentState {};
                _CrtMemState deltaState {};
                _CrtMemCheckpoint(&currentState);
                if (_CrtMemDifference(&deltaState, &DebugAllocationBaselineState, &currentState) != FALSE) {
                    std::ostringstream allocationMetricsBuilder;
                    allocationMetricsBuilder
                        << " debug_normal_blocks_delta=" << deltaState.lCounts[_NORMAL_BLOCK]
                        << " debug_normal_bytes_delta=" << deltaState.lSizes[_NORMAL_BLOCK]
                        << " debug_crt_blocks_delta=" << deltaState.lCounts[_CRT_BLOCK]
                        << " debug_crt_bytes_delta=" << deltaState.lSizes[_CRT_BLOCK];
                    detailMetrics += allocationMetricsBuilder.str();
                }
            }
        }
#endif

        std::string coreStage;
        std::string sceneManagerStage;
        std::string sceneManagerSceneId;
        int loadedSceneCount = -1;
        int pendingOperationCount = -1;
        std::string sceneLoadStage;
        int rootEntityIndex = -1;
        int entityDepth = -1;
        std::string componentTypeId;
        std::string textureRelativePath;
        std::string textureLoadStage;
        std::string textFontRelativePath;
        std::string textFontLoadStage;
        std::string fontDeserializeStage;

        if (EngineCore != nullptr) {
            coreStage = EngineCore->get_LastSceneTransitionStage().raw();
            SceneManager* sceneManager = EngineCore->get_SceneManager();
            if (sceneManager != nullptr) {
                sceneManagerStage = sceneManager->get_LastTraceStage().raw();
                sceneManagerSceneId = sceneManager->get_LastTraceSceneId().raw();
                loadedSceneCount = sceneManager->get_LastTraceLoadedSceneCount();
                pendingOperationCount = sceneManager->get_LastTracePendingOperationCount();
            }

            RuntimeSceneLoadService* sceneLoadService = EngineCore->get_SceneLoadService();
            if (sceneLoadService != nullptr) {
                sceneLoadStage = sceneLoadService->get_LastTraceStage().raw();
                rootEntityIndex = sceneLoadService->get_LastTraceRootEntityIndex();
                entityDepth = sceneLoadService->get_LastTraceEntityDepth();
                componentTypeId = sceneLoadService->get_LastTraceComponentTypeId().raw();
            }

#if __has_include("RuntimeSceneAssetReferenceResolver.hpp")
            RuntimeSceneAssetReferenceResolver* referenceResolver = EngineCore->get_SceneAssetReferenceResolver();
            if (referenceResolver != nullptr) {
                textureRelativePath = referenceResolver->get_LastTextureRelativePath().raw();
                textureLoadStage = referenceResolver->get_LastTextureLoadStage().raw();
                textFontRelativePath = referenceResolver->get_LastTextFontRelativePath().raw();
                textFontLoadStage = referenceResolver->get_LastTextLoadStage().raw();
            }
#endif
#if __has_include("FontAssetBinarySerializer.hpp")
            fontDeserializeStage = FontAssetBinarySerializer::get_LastDeserializeStage().raw();
#endif
        }

        RuntimeRenderDiagnostics::WriteSceneCheckpoint(
            label != nullptr ? std::string(label) : std::string(),
            memorySnapshot,
            renderCounters,
            detailMetrics,
            coreStage,
            BuildTrackedLoadedSceneIds(),
            sceneManagerStage,
            sceneManagerSceneId,
            loadedSceneCount,
            pendingOperationCount,
            sceneLoadStage,
            rootEntityIndex,
            entityDepth,
            componentTypeId,
            textureRelativePath,
            textureLoadStage,
            textFontRelativePath,
            textFontLoadStage,
            fontDeserializeStage);
#else
        (void)label;
#endif
    }

    /// Polls generated core scene-transition trace fields and emits checkpoints when they change.
    void Win32Application::PollSceneTransitionDiagnostics() {
#if __has_include("Core.hpp")
        if (!EnableSceneDiagnosticsCheckpointLogging) {
            return;
        }

        if (!EngineInitialized || EngineCore == nullptr) {
            return;
        }

        std::string coreStage = EngineCore->get_LastSceneTransitionStage().raw();
        std::string sceneManagerStage;
        std::string sceneManagerSceneId;
        int loadedSceneCount = -1;
        int pendingOperationCount = -1;
        std::string sceneLoadStage;
        std::string componentTypeId;
        int rootEntityIndex = -1;
        int entityDepth = -1;

        SceneManager* sceneManager = EngineCore->get_SceneManager();
        if (sceneManager != nullptr) {
            sceneManagerStage = sceneManager->get_LastTraceStage().raw();
            sceneManagerSceneId = sceneManager->get_LastTraceSceneId().raw();
            loadedSceneCount = sceneManager->get_LastTraceLoadedSceneCount();
            pendingOperationCount = sceneManager->get_LastTracePendingOperationCount();
        }

        RuntimeSceneLoadService* sceneLoadService = EngineCore->get_SceneLoadService();
        if (sceneLoadService != nullptr) {
            sceneLoadStage = sceneLoadService->get_LastTraceStage().raw();
            componentTypeId = sceneLoadService->get_LastTraceComponentTypeId().raw();
            rootEntityIndex = sceneLoadService->get_LastTraceRootEntityIndex();
            entityDepth = sceneLoadService->get_LastTraceEntityDepth();
        }

        bool hasChanged = coreStage != LastObservedCoreSceneTransitionStage
            || sceneManagerStage != LastObservedSceneManagerTraceStage
            || sceneManagerSceneId != LastObservedSceneManagerSceneId
            || loadedSceneCount != LastObservedLoadedSceneCount
            || pendingOperationCount != LastObservedPendingOperationCount
            || sceneLoadStage != LastObservedSceneLoadStage
            || componentTypeId != LastObservedSceneLoadComponentTypeId
            || rootEntityIndex != LastObservedSceneLoadRootEntityIndex
            || entityDepth != LastObservedSceneLoadEntityDepth;

        if (hasChanged) {
            LastObservedCoreSceneTransitionStage = coreStage;
            LastObservedSceneManagerTraceStage = sceneManagerStage;
            LastObservedSceneManagerSceneId = sceneManagerSceneId;
            LastObservedLoadedSceneCount = loadedSceneCount;
            LastObservedPendingOperationCount = pendingOperationCount;
            LastObservedSceneLoadStage = sceneLoadStage;
            LastObservedSceneLoadComponentTypeId = componentTypeId;
            LastObservedSceneLoadRootEntityIndex = rootEntityIndex;
            LastObservedSceneLoadEntityDepth = entityDepth;
            FramesSinceSceneTraceChange = 0;
            PendingSteadyStateCheckpoint = true;
            WriteSceneDiagnosticsCheckpoint("scene_trace_change");
            return;
        }

        if (!PendingSteadyStateCheckpoint) {
            return;
        }

        FramesSinceSceneTraceChange++;
        if (FramesSinceSceneTraceChange >= 120) {
            PendingSteadyStateCheckpoint = false;
            WriteSceneDiagnosticsCheckpoint("scene_steady_state");
        }
#endif
    }

    /// Loads one packaged serialized asset from a build-relative path.
    Asset* Win32Application::LoadPackagedAsset(const std::string& relativePath) {
#if __has_include("Core.hpp")
        std::filesystem::path fullPath = ResolveApplicationDirectoryPath() / relativePath;
        {
            std::ostringstream messageBuilder;
            messageBuilder << "Loading packaged asset '" << fullPath.string() << "'.";
            std::string message = messageBuilder.str();
            WriteLifecycleLog(message.c_str());
        }
        if (!std::filesystem::exists(fullPath)) {
            throw std::runtime_error(std::string("Required packaged asset was not found: ") + fullPath.string());
        }

        RuntimeRenderDiagnostics::RecordPackagedAssetLoad(relativePath, fullPath.string());
        std::unique_ptr<FileStream> stream(File::OpenRead(fullPath.string()));
        WriteLifecycleLog("Packaged asset file opened.");
        WriteLifecycleLog("Deserializing packaged asset.");
        Asset* asset = AssetSerializer::Deserialize(stream.get());
        WriteLifecycleLog("Packaged asset deserialized.");
        WriteLifecycleLog("Packaged asset load completed.");
        return asset;
#else
        (void)relativePath;
        throw std::runtime_error("Generated engine core is not included in this Windows build.");
#endif
    }

    /// Resolves the current executable directory used as the packaged content root.
    std::filesystem::path Win32Application::ResolveApplicationDirectoryPath() const {
        wchar_t buffer[MAX_PATH];
        DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
        if (length == 0) {
            throw std::runtime_error("Failed to resolve the current executable path.");
        }

        return std::filesystem::path(buffer).parent_path();
    }

    /// Resolves the lifecycle log file path beside the executable.
    std::filesystem::path Win32Application::ResolveLogFilePath() const {
        return ResolveApplicationDirectoryPath() / "helengine_windows.startup.log";
    }

    /// Resolves the reduced-BEPU differential trace file path beside the executable.
    std::filesystem::path Win32Application::ResolveBepuDifferentialTraceFilePath() const {
        return ResolveApplicationDirectoryPath() / "helengine_windows.bepu_differential_trace.log";
    }

    /// Runs one non-blocking message pump pass. After each dispatch it rethrows any exception a window message handler
    /// raised, so the failure reaches Run()'s fatal handler through ordinary C++ frames.
    bool Win32Application::PumpMessages() {
        MSG message {};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                ExitCode = static_cast<int>(message.wParam);
                return false;
            }

            TranslateMessage(&message);
            DispatchMessageW(&message);
            MainWindow->RethrowPendingException();
#if defined(HELENGINE_WINDOWS_DIRECTX11)
            for (const auto& view : SecondaryWindows) { view->GetWindow().RethrowPendingException(); }
#endif
        }

        if(ActivityTracker && ActivityTracker->ConsumeDisplayChange()) RefreshDesktopMonitorBounds();
        MainWindow->ValidateDesktopAttachment();
#if defined(HELENGINE_WINDOWS_DIRECTX11)
        for (const auto& view : SecondaryWindows) { view->GetWindow().ValidateDesktopAttachment(); }
#endif
        return true;
    }

    /// Renders and presents the current frame.
    void Win32Application::RenderFrame(DirectX11PipelineTrace* trace) {
#if defined(HELENGINE_WINDOWS_DIRECTX11)
        Win32DebugRest::Tick(Bootstrap->GetWidth(), Bootstrap->GetHeight(), Bootstrap->IsHdrOutput());
#endif
#if defined(HELENGINE_WINDOWS_HAS_APPLICATION_SERVICES)
        if (!ApplicationServices) Win32UiTextUtils::RefreshTextScale();
#else
        Win32UiTextUtils::RefreshTextScale();
#endif
        HELENGINE_TRACY_ZONE_N("Frame");
        static Win32FrameRateLimit frameRateLimit;
#if defined(HELENGINE_WINDOWS_DIRECTX11)
        HELENGINE_TRACY_PLOT("Render.GpuBudgetSampleMs", Bootstrap->GetLatestGpuRenderMilliseconds());
        { HELENGINE_TRACY_ZONE_N("Frame.RateLimit"); frameRateLimit.Wait(Bootstrap->GetLatestGpuRenderMilliseconds()); }
#else
        { HELENGINE_TRACY_ZONE_N("Frame.RateLimit"); frameRateLimit.Wait(0.0); }
#endif
        const bool immediateFrame = Win32ImmediateFrameRequest::Consume();
        HELENGINE_TRACY_PLOT("Render.ImmediateFrame", immediateFrame ? 1.0 : 0.0);
#if defined(HELENGINE_WINDOWS_DIRECTX11)
        if (MultipleWindowsEnabled) {
            BeginWindowsTracyProfilerFrame();
            try {
                RenderMultiWindowFrame(immediateFrame);
                EmitWindowsTracyProfilerPlots();
#if defined(TRACY_ENABLE) && __has_include("IRuntimeCpuProfileSink.hpp")
                FlushWindowsCpuProfileSink(EngineCore);
#endif
            } catch (...) {
                CollectWindowsTracyProfilerGpu();
                throw;
            }
            CollectWindowsTracyProfilerGpu();
            return;
        }
#endif
        int clientWidth = MainWindow->GetClientWidth();
        int clientHeight = MainWindow->GetClientHeight();
        if (clientWidth <= 0 || clientHeight <= 0) {
            if (Win32FrameHarness::Enabled()) { throw std::runtime_error("Frame harness lost the hidden render target."); }
            return;
        }

        BeginWindowsTracyProfilerFrame();
        const char* frameStage = "begin";
        if (RenderedFrameCount == 0 && CommandLineOptions.HasFrameLimit() && !Win32FrameHarness::Enabled()
            && !CommandLineOptions.HasCapturePath() && CommandLineOptions.GetFrameLimit() <= 250000) {
            wchar_t enabled[2]{};
            if (GetEnvironmentVariableW(L"HELENGINE_WINDOWS_STAGE_TRACE", enabled, 2) == 1 && enabled[0] == L'1') {
                StageRows.resize(CommandLineOptions.GetFrameLimit());
            }
        }
        const bool recordStages = !StageRows.empty();
        StageRow stage{};
        const auto stampStage = [this, &stage, recordStages](size_t slot) {
            if (recordStages) {
                stage[slot] = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - PlayerMeasurementStart).count();
            }
        };
        stampStage(0);
#if defined(HELENGINE_WINDOWS_VULKAN) && __has_include("Core.hpp")
        // Reuse the engine trace only on bounded, normal-window runs. The inspection pipes stay binary.
        const bool traceVulkan = CommandLineOptions.HasFrameLimit() && !Win32FrameHarness::Enabled()
            && EngineInitialized && EngineRenderManager3D && vulkan::VulkanFrameTrace::IsEnabled();
        if (traceVulkan) { vulkan::VulkanFrameTrace::BeginFrame(RenderedFrameCount); }
#endif

        try {
            if (Bootstrap->GetWidth() != clientWidth || Bootstrap->GetHeight() != clientHeight) {
                frameStage = "resize";
#if !defined(HELENGINE_WINDOWS_VULKAN)
                Bootstrap->Resize(clientWidth, clientHeight);
#endif
#if __has_include("Core.hpp")
                if (EngineInitialized && EngineRenderManager3D != nullptr) {
                    EngineRenderManager3D->OnWindowResize(
#if defined(HELENGINE_WINDOWS_VULKAN)
                        1,
#else
                        reinterpret_cast<intptr_t>(MainWindow->GetHandle()),
#endif
                        clientWidth,
                        clientHeight);
                }
#endif
            }

            const bool shouldTraceFirstFrame = FramesSinceLastStatisticLog == 0;
            if (EngineInitialized && EngineCore != nullptr) {
#if __has_include("Core.hpp")
                if (shouldTraceFirstFrame) {
                    WriteLifecycleLog("First frame entering EngineCore->Update().");
                    WriteSceneDiagnosticsCheckpoint("first_frame_before_update");
                }
                frameStage = "engine_update";
#if defined(HELENGINE_WINDOWS_DIRECTX11)
                if (trace) { trace->Begin("update"); }
#endif
                {
                    HELENGINE_TRACY_ZONE_N("Engine.Update");
#if defined(HELENGINE_WINDOWS_VULKAN)
                    vulkan::VulkanFrameTraceScope updateTrace("Core.Update");
#endif
#if defined(HELENGINE_WINDOWS_HAS_APPLICATION_SERVICES)
                    if(ApplicationServices) ApplicationServices->Refresh(ActivityTracker && ActivityTracker->ConsumeUiPreferencesChange());
#endif
                    stampStage(1);
                    if (CommandLineOptions.HasFixedDelta()) {
                        EngineCore->Update(CommandLineOptions.GetFixedDeltaSeconds());
                    } else {
                        EngineCore->Update();
                    }
                    stampStage(2);
                    if (Win32FrameHarness::ObserveUpdates) { Win32FrameHarness::ObserveUpdate(); }
                }
#if defined(HELENGINE_WINDOWS_DIRECTX11)
                if (trace) { trace->End(); }
#endif
                if (shouldTraceFirstFrame) {
                    WriteLifecycleLog("First frame completed EngineCore->Update().");
                    WriteSceneDiagnosticsCheckpoint("first_frame_after_update");
                }
                frameStage = "bepu_debug_snapshot";
                LogBepuStackBoxesDebugSnapshot();
                if (shouldTraceFirstFrame) {
                    WriteLifecycleLog("First frame entering PollSceneTransitionDiagnostics().");
                }
                frameStage = "scene_transition_diagnostics";
                PollSceneTransitionDiagnostics();
                if (shouldTraceFirstFrame) {
                    WriteLifecycleLog("First frame completed PollSceneTransitionDiagnostics().");
                    WriteSceneDiagnosticsCheckpoint("first_frame_after_poll");
                    WriteLifecycleLog("First frame entering EngineCore->Draw().");
                }
#if defined(HELENGINE_WINDOWS_DIRECTX9)
                if (!Bootstrap->Begin()) { throw std::runtime_error("Direct3D 9 lost the game render target."); }
#elif defined(HELENGINE_WINDOWS_DIRECTX11)
                Bootstrap->BeginTemporalFrame();
                Bootstrap->BeginGpuRenderSegment();
#endif
                frameStage = "engine_draw";
#if defined(HELENGINE_WINDOWS_DIRECTX11)
                if (trace) { trace->Begin("draw"); }
#endif
                {
                    HELENGINE_TRACY_ZONE_N("Engine.Draw");
#if defined(HELENGINE_WINDOWS_VULKAN)
                    vulkan::VulkanFrameTraceScope drawTrace("Core.Draw");
#endif
                    stampStage(3);
                    EngineCore->Draw();
                    stampStage(4);
                }
#if defined(HELENGINE_WINDOWS_DIRECTX11)
                if (trace) { trace->End(); }
#endif
                EmitWindowsTracyProfilerPlots();
#if defined(TRACY_ENABLE) && __has_include("IRuntimeCpuProfileSink.hpp")
                FlushWindowsCpuProfileSink(EngineCore);
#endif
                if (shouldTraceFirstFrame) {
                    WriteLifecycleLog("First frame completed EngineCore->Draw().");
                    WriteSceneDiagnosticsCheckpoint("first_frame_after_draw");
                }
#endif
            }

#if defined(HELENGINE_WINDOWS_DIRECTX11)
            if (trace) { trace->Begin("resolve"); }
            Bootstrap->ResolveOutput();
            if (trace) {
                trace->End();
                trace->Begin("finish");
            }
            Bootstrap->EndGpuRenderSegment();
            Bootstrap->EndTemporalFrame();
            if (trace) { trace->End(); }
#else
#if defined(HELENGINE_WINDOWS_DIRECTX9)
            Bootstrap->End(false);
#endif
#endif
            if (CommandLineOptions.HasCapturePath() && CommandLineOptions.ShouldCaptureFrame(RenderedFrameCount)) {
                frameStage = "capture";
                try {
#if defined(HELENGINE_WINDOWS_DIRECTX11)
                    BackBufferCapture->CaptureToBmp(CommandLineOptions.GetCapturePathForFrame(RenderedFrameCount));
#else
                    int width, height;
                    auto pixels = ReadCurrentFrame(width, height);
                    BmpImageWriter::WriteTopDownBgra32(CommandLineOptions.GetCapturePathForFrame(RenderedFrameCount), width, height, pixels);
#endif
                } catch (const std::exception& error) {
                    throw Win32ExitRequest(3, std::string("Back-buffer capture failed: ") + error.what());
                }
            }

#if defined(HELENGINE_WINDOWS_DIRECTX11)
            // Overlay mode only: sample the drawn pixel under the cursor (or the fixed --hit-test-probe point) before
            // it is presented and update the click-through state from it.
            if (OverlayHitTestController) {
                frameStage = "hit_test";
                OverlayHitTestController->SampleFrame();
            }
#endif

            if (shouldTraceFirstFrame) {
                WriteLifecycleLog("First frame entering Presenter->RenderFrame().");
            }
            frameStage = "present";
            stampStage(5);
            HRESULT presentResult = S_OK;
            {
                HELENGINE_TRACY_ZONE_N("Frame.PacingAndIdle");
                if (Win32FrameHarness::Enabled()) {
                    // Keep the resolved back buffer readable until the next update, including while paused.
#if defined(HELENGINE_WINDOWS_DIRECTX11)
                    Bootstrap->GetDeviceContext()->Flush();
#endif
                } else {
#if defined(HELENGINE_WINDOWS_DIRECTX9)
                    presentResult = Bootstrap->GetDevice()->Present(nullptr, nullptr, nullptr, nullptr);
                    DirectX9Bootstrap::Check(presentResult, "Present");
#elif defined(HELENGINE_WINDOWS_VULKAN)
                    {
                        vulkan::VulkanFrameTraceScope presentTrace("Host.Present");
                        if (!Bootstrap->Present()) {
                            presentTrace.Finish();
                            vulkan::VulkanFrameTrace::DiscardFrame();
                            CollectWindowsTracyProfilerGpu();
                            return;
                        }
                    }
#else
                    Win32DebugRest::BeforePresent(*Bootstrap);
                    presentResult = Presenter->RenderFrame(immediateFrame);
                    Win32DebugRest::Presented(presentResult == S_OK);
#endif
                    stampStage(6);
                    const bool startupReady = IsStartupSceneReady();
                    const bool outputReady = IsRenderedOutputReady();
                    if (CommandLineOptions.HasFrameLimit() && presentResult == S_OK) {
                        const auto timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now() - PlayerMeasurementStart).count();
                        if (SuccessfulPresents == 0) {
                            FirstPresentNs = timestamp;
                        } else {
                            LongestPresentGapNs = (std::max)(LongestPresentGapNs, timestamp - LastPresentNs);
                        }
                        LastPresentNs = timestamp;
                        ++SuccessfulPresents;
                        // An initialized pipeline can still have only cleared the render target.
#if __has_include("Core.hpp")
                        const bool geometrySubmitted = EngineRenderManager3D && EngineRenderManager3D->get_LastDrawCallCount() > 0;
                        if (recordStages) {
                            stage[7] = timestamp;
                            stage[8] = EngineRenderManager3D ? EngineRenderManager3D->get_LastDrawCallCount() : 0;
                            stage[9] = startupReady && outputReady && geometrySubmitted ? 1 : 0;
                        }
#else
                        const bool geometrySubmitted = false;
#endif
                        if (startupReady && outputReady && geometrySubmitted) {
                            if (ReadyPresents == 0) { FirstDrawnPresentNs = timestamp; }
                            LastDrawnPresentNs = timestamp;
                            ++ReadyPresents;
                        }
                    }
                    Win32PresentationHealth::RecordPresentation(MainWindow->GetHandle(), presentResult, startupReady, outputReady);
                }
            }
#if defined(HELENGINE_WINDOWS_VULKAN) && __has_include("Core.hpp")
            if (traceVulkan) {
                auto* scene = static_cast<vulkan::VulkanRenderManager3D*>(EngineRenderManager3D);
                vulkan::VulkanFrameTrace::EndFrame(std::cerr, scene->get_LastDrawCallCount(), scene->GetLastVisibleMeshSamples(),
                    scene->GetRootMaterialCacheHits(), scene->GetRootMaterialCacheMisses(), clientWidth, clientHeight, scene->IsOutputReady(1));
            }
#endif
            if (CommandLineOptions.HasFrameLimit()) {
#if defined(HELENGINE_WINDOWS_DIRECTX11)
                if (HostFingerprint->RecordPresent(presentResult)) {
                    std::string presentFailureMessage = DirectX11HostFingerprint::DescribePresentFailure(presentResult);
                    WriteLifecycleLog(presentFailureMessage.c_str());
                }
#endif
                if (recordStages) { StageRows.at(RenderedFrameCount) = stage; }
                RenderedFrameCount++;
                if (CurrentFrameIsIdle) {
                    IdleFrameCount++;
                } else {
                    ActiveFrameCount++;
                }
                if (RenderedFrameCount >= CommandLineOptions.GetFrameLimit()) {
#if defined(HELENGINE_WINDOWS_DIRECTX11)
                    std::string fingerprintLine = HostFingerprint->Describe(RenderedFrameCount, IdleFramePacer != nullptr, IdleFrameCount, ActiveFrameCount, WindowModeSettings->GetWindowMode());
                    WriteLifecycleLog(fingerprintLine.c_str());
#else
                    WriteLifecycleLog(("Native frame limit reached. Frames=" + std::to_string(RenderedFrameCount)).c_str());
#endif
                    // Emit only raw counters once, after the last present. The C# harness validates
                    // coverage and derives rates. Frame inspection never enters this live path.
                    std::ostringstream presentation;
                    presentation << "HELENGINE_WINDOWS_PRESENT {\"renderer\":\""
#if defined(HELENGINE_WINDOWS_DIRECTX9)
                        << "directx9"
#elif defined(HELENGINE_WINDOWS_VULKAN)
                        << "vulkan"
#else
                        << "directx11"
#endif
                        << "\",\"width\":" << MainWindow->GetClientWidth()
                        << ",\"height\":" << MainWindow->GetClientHeight()
                        << ",\"frames\":" << RenderedFrameCount
                        << ",\"successful\":" << SuccessfulPresents
                        << ",\"drawn\":" << ReadyPresents
                        << ",\"idle\":" << IdleFrameCount
                        << ",\"firstNs\":" << FirstPresentNs
                        << ",\"lastNs\":" << LastPresentNs
                        << ",\"firstDrawnNs\":" << FirstDrawnPresentNs
                        << ",\"lastDrawnNs\":" << LastDrawnPresentNs
                        << ",\"longestGapNs\":" << LongestPresentGapNs << "}";
                    WriteLifecycleLog(presentation.str().c_str());
                    if (recordStages) {
                        std::ostringstream rows;
                        size_t ordinal = 0;
                        for (const auto& row : StageRows) {
                            rows << "HELENGINE_WINDOWS_STAGE_V1 " << ++ordinal;
                            for (auto value : row) { rows << ' ' << value; }
                            rows << '\n';
                            if (ordinal % 256 == 0) {
                                std::cerr << rows.str();
                                rows.str("");
                            }
                        }
                        std::cerr << rows.str();
                    }
                    WriteSceneDiagnosticsCheckpoint("frame_limit");
                    WriteHitTestProbeResult();
                    PostQuitMessage(0);
                }
            }
            if (shouldTraceFirstFrame) {
                WriteLifecycleLog("First frame completed Presenter->RenderFrame().");
                WriteSceneDiagnosticsCheckpoint("first_frame_after_present");
            }
            frameStage = "update_frame_statistics";
            UpdateFrameStatistics();
            CollectWindowsTracyProfilerGpu();
        } catch (const std::bad_alloc&) {
            CollectWindowsTracyProfilerGpu();
            RuntimeRenderDiagnostics::WriteHostEvent("frame-bad-alloc", std::string("stage=") + frameStage);
            throw;
        } catch (...) {
            CollectWindowsTracyProfilerGpu();
            throw;
        }
    }

    /// Writes the HIT_TEST line of a --hit-test-probe run after its last frame:
    /// `HIT_TEST x=<x> y=<y> alpha=<a> clickThrough=<on|off>`, where clickThrough is the state the alpha < 8 threshold
    /// would select (probe runs never toggle the window style). When no readback completed during the run, it writes
    /// `alpha=pending` instead of guessing and throws Win32ExitRequest with exit code 3. Does nothing without
    /// --hit-test-probe.
    void Win32Application::WriteHitTestProbeResult() {
        if (!CommandLineOptions.HasHitTestProbe()) {
            return;
        }

#if defined(HELENGINE_WINDOWS_DIRECTX11)
        // --hit-test-probe is only accepted in overlay mode, so the hit-test controller exists here.
        std::string hitTestLine = OverlayHitTestController->DescribeProbeResult();
        WriteLifecycleLog(hitTestLine.c_str());
        if (!OverlayHitTestController->HasProbeAlpha()) {
            throw Win32ExitRequest(3, "The --hit-test-probe readback never completed, so the probe alpha is unknown.");
        }
#endif
    }

    /// Runs the opt-in idle-throttled render loop until WM_QUIT: while the player is idle it sleeps in
    /// MsgWaitForMultipleObjectsEx until the next idle frame is due or a message arrives, and while it is active
    /// it renders immediately like the default loop. Each iteration decides whether to wait, pumps messages (which
    /// lets the activity tracker see any wake-up input), decides the mode of the frame again, and renders. When a
    /// message that is not activity ends the wait before the idle frame is due, the loop waits again for the rest of
    /// the interval instead of rendering early; a wait that timed out always renders, since any remainder the second
    /// decision reports is only timer granularity. The loop never spins: an idle iteration waits until one idle interval
    /// after the previous frame started, even when RenderFrame returned early because the window has no client area,
    /// and an active iteration with no client area also waits one idle interval before retrying.
    void Win32Application::RunIdleThrottledLoop() {
        long long lastFrameStartMilliseconds = Win32IdleFramePacer::ToMilliseconds(std::chrono::steady_clock::now());
        while (true) {
            long long waitCheckMilliseconds = Win32IdleFramePacer::ToMilliseconds(std::chrono::steady_clock::now());
            long long lastActivityMilliseconds = Win32IdleFramePacer::ToMilliseconds(ActivityTracker->GetLastActivity());
            Win32IdleFrameDecision waitDecision = IdleFramePacer->Decide(
                waitCheckMilliseconds,
                lastActivityMilliseconds,
                lastFrameStartMilliseconds,
                IsEngineKeepAwake());
            int waitMilliseconds = waitDecision.WaitMilliseconds;
            bool windowHasNoClientArea = !HasRenderableWindow();
            if (waitDecision.Active && windowHasNoClientArea) {
                waitMilliseconds = IdleFramePacer->GetIdleFrameIntervalMilliseconds();
            }

            bool waitTimedOut = false;
            if (waitMilliseconds > 0) {
                HELENGINE_TRACY_ZONE_N("Frame.PacingAndIdle");
                HANDLE frameRequested = Win32ImmediateFrameRequest::Event();
                DWORD waitResult = MsgWaitForMultipleObjectsEx(1, &frameRequested, static_cast<DWORD>(waitMilliseconds), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                if (waitResult == WAIT_FAILED) {
                    throw std::runtime_error("MsgWaitForMultipleObjectsEx failed in the idle-throttled loop with error " + std::to_string(GetLastError()) + ".");
                }
                waitTimedOut = waitResult == WAIT_TIMEOUT;
            }

            if (!PumpMessages()) {
                break;
            }

#if defined(HELENGINE_WINDOWS_DIRECTX11)
            if (WindowModeSettings->GetWindowMode() == Win32WindowMode::Overlay) {
                // While click-through is on the overlay receives no mouse messages, so the tracker cannot see the
                // cursor moving over transparent areas: the hit-test controller reports a cursor move inside the
                // overlay's window rectangle as activity.
                if (OverlayHitTestController->ObserveCursorForActivity()) {
                    ActivityTracker->MarkActivity();
                }
            }

            for (const auto& view : SecondaryWindows) {
                if (view->GetWindow().GetHandle() != nullptr && view->ObserveCursorForActivity()) {
                    ActivityTracker->MarkActivity();
                }
            }
#endif

            long long frameStartMilliseconds = Win32IdleFramePacer::ToMilliseconds(std::chrono::steady_clock::now());
            long long frameActivityMilliseconds = Win32IdleFramePacer::ToMilliseconds(ActivityTracker->GetLastActivity());
            Win32IdleFrameDecision frameDecision = IdleFramePacer->Decide(
                frameStartMilliseconds,
                frameActivityMilliseconds,
                lastFrameStartMilliseconds,
                IsEngineKeepAwake());
            if (!waitTimedOut && !Win32ImmediateFrameRequest::IsPending() && !frameDecision.Active && frameDecision.WaitMilliseconds > 0) {
                // A message that is not activity woke the wait before the idle frame was due: go back to waiting
                // for the rest of the interval instead of rendering early. A wait that timed out renders even when
                // the second decision still reports a millisecond or two left, because that remainder is only timer
                // granularity.
                continue;
            }

            CurrentFrameIsIdle = !frameDecision.Active;
            lastFrameStartMilliseconds = frameStartMilliseconds;
            RenderFrame();
        }
    }

    /// Returns whether the engine needs full-rate frames right now: physics will step this update (the previous
    /// update's physics-step prediction is positive), a looping audio voice is playing (its restart at the end of the
    /// buffer happens in the audio backend's Update, so an idle interval between frames would be heard as a gap), or
    /// the scene manager reports an active scene transition or pending scene operations. Returns false before the
    /// engine core is initialized or when the build has no generated core.
    bool Win32Application::IsEngineKeepAwake() const {
#if __has_include("Core.hpp")
        if (!EngineInitialized || EngineCore == nullptr) {
            return false;
        }

        if (EngineCore->get_PredictedPhysicsStepSeconds() > 0.0) {
            return true;
        }

        if (EngineAudioBackend != nullptr && EngineAudioBackend->HasActiveLoopingVoice()) {
            return true;
        }

        SceneManager* sceneManager = EngineCore->get_SceneManager();
        return sceneManager != nullptr
            && (sceneManager->get_IsSceneTransitionActive() || sceneManager->get_LastTracePendingOperationCount() > 0);
#else
        return false;
#endif
    }

    /// Emits profiler plots from the core-owned snapshot without inventing unavailable runtime metrics.
    void Win32Application::EmitWindowsTracyProfilerPlots() const {
#if __has_include("Core.hpp") && defined(HELENGINE_WINDOWS_HAS_RUNTIME_PROFILER_METRICS)
        if (EngineCore == nullptr) {
            return;
        }

        RuntimeProfilerMetricsSnapshot* snapshot = EngineCore->get_RuntimeProfilerMetrics();
        if (snapshot == nullptr) {
            return;
        }

        HELENGINE_TRACY_PLOT("Core.FixedUpdates", snapshot->get_FixedUpdateCount());
        HELENGINE_TRACY_PLOT("Core.SceneOperations", snapshot->get_SceneOperationCount());
        if (snapshot->get_HasPhysicsBodyCount()) {
            HELENGINE_TRACY_PLOT("Physics.Bodies", snapshot->get_PhysicsBodyCount());
        }
        if (snapshot->get_HasPhysicsContactCount()) {
            HELENGINE_TRACY_PLOT("Physics.Contacts", snapshot->get_PhysicsContactCount());
        }
        if (snapshot->get_HasPhysicsConstraintCount()) {
            HELENGINE_TRACY_PLOT("Physics.Constraints", snapshot->get_PhysicsConstraintCount());
        }
#if __has_include("BepuPhysicsWorld3D.hpp")
        if (snapshot->get_FixedUpdateCount() > 0) {
            BepuPhysicsWorld3D* bepuWorld = dynamic_cast<BepuPhysicsWorld3D*>(EngineCore->get_PhysicsRuntime());
            if (bepuWorld != nullptr) {
                HELENGINE_TRACY_PLOT("Physics.Bepu.TimestepMs", bepuWorld->get_LastTimestepMilliseconds());
                HELENGINE_TRACY_PLOT("Physics.Bepu.SyncMs", bepuWorld->get_LastEntitySynchronizationMilliseconds());
                HELENGINE_TRACY_PLOT("Physics.Bepu.TriggerMs", bepuWorld->get_LastTriggerCollectionMilliseconds());
                HELENGINE_TRACY_PLOT("Physics.Bepu.AwakeDynamicBodies", bepuWorld->get_AwakeDynamicBodyCount());
            }
        }
#endif
        if (snapshot->get_HasDrawCallCount()) {
            HELENGINE_TRACY_PLOT("Render.DrawCalls", snapshot->get_DrawCallCount());
        }
        if (snapshot->get_HasTriangleCount()) {
            HELENGINE_TRACY_PLOT("Render.Triangles", snapshot->get_TriangleCount());
        }
#endif
    }

    /// Writes one bounded BEPU stack-boxes physics snapshot into the lifecycle log when that diagnostic scene is active.
    void Win32Application::LogBepuStackBoxesDebugSnapshot() {
#if __has_include("Core.hpp") && __has_include("BepuPhysicsWorld3D.hpp")
        if (EngineCore == nullptr) {
            if (BepuDebugSnapshotStatusLogCount < 4) {
                WriteLifecycleLog("BEPU debug snapshot skipped because EngineCore is null.");
                BepuDebugSnapshotStatusLogCount++;
            }
            return;
        }

        IPhysicsRuntime* physicsRuntime = EngineCore->get_PhysicsRuntime();
        if (physicsRuntime == nullptr) {
            if (BepuDebugSnapshotStatusLogCount < 4) {
                WriteLifecycleLog("BEPU debug snapshot skipped because physics runtime is null.");
                BepuDebugSnapshotStatusLogCount++;
            }
            return;
        }

        BepuPhysicsWorld3D* bepuWorld = dynamic_cast<BepuPhysicsWorld3D*>(physicsRuntime);
        if (bepuWorld == nullptr) {
            if (BepuDebugSnapshotStatusLogCount < 4) {
                WriteLifecycleLog("BEPU debug snapshot skipped because physics runtime is not BepuPhysicsWorld3D.");
                BepuDebugSnapshotStatusLogCount++;
            }
            return;
        }

        std::string snapshot = bepuWorld->TryBuildStackBoxesDebugSnapshot();
        if (snapshot.empty()) {
            return;
        }

        std::istringstream snapshotReader(snapshot);
        std::string snapshotLine;
        while (std::getline(snapshotReader, snapshotLine)) {
            if (snapshotLine.rfind("frame=", 0) == 0) {
                if (BepuDifferentialTraceFile.is_open()) {
                    BepuDifferentialTraceFile << snapshotLine << '\n';
                    BepuDifferentialTraceFile.flush();
                }
            } else if (LifecycleLogFile.is_open()) {
                LifecycleLogFile << snapshotLine << '\n';
                LifecycleLogFile.flush();
            }
        }
#endif
    }

    /// Writes one lifecycle message to the host console.
    void Win32Application::WriteLifecycleLog(const char* message) const {
        std::cout << "[Host] " << message << std::endl;
        RuntimeRenderDiagnostics::WriteHostEvent("lifecycle", message != nullptr ? std::string(message) : std::string());
        if (LifecycleLogFile.is_open()) {
            LifecycleLogFile << "[Host] " << message << '\n';
            LifecycleLogFile.flush();
        }
    }

    /// Updates and emits periodic frame statistics for the host loop.
    void Win32Application::UpdateFrameStatistics() {
        FramesSinceLastStatisticLog++;

        std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        std::chrono::duration<double> elapsed = now - FrameStatisticStartTime;
        if (elapsed.count() < 5.0) {
            return;
        }

        double seconds = elapsed.count();
        double fps = static_cast<double>(FramesSinceLastStatisticLog) / seconds;
        double averageFrameTimeMs = (seconds * 1000.0) / static_cast<double>(FramesSinceLastStatisticLog);

#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
        if (EnableDebugAllocationTracking) {
            if (!DebugAllocationBaselineCaptured) {
                CaptureDebugAllocationBaseline();
            } else {
                LogDebugAllocationDelta();
            }
        }
#endif

        if (!EnableFrameStatisticLifecycleLogging && !EnableFrameStatisticRuntimeSampling) {
            FrameStatisticStartTime = now;
            FramesSinceLastStatisticLog = 0;
            return;
        }

        std::ostringstream messageBuilder;
        messageBuilder << std::fixed << std::setprecision(1)
            << "FPS: " << fps
            << " | Avg Frame: ";
        messageBuilder << std::setprecision(2) << averageFrameTimeMs
            << " ms"
            << " | Frames: " << FramesSinceLastStatisticLog;
        if (EnableFrameStatisticRuntimeSampling) {
            try {
                RuntimeMemorySnapshot memorySnapshot = CaptureRuntimeMemorySnapshot();
                RuntimeRenderCounters renderCounters = BuildRenderCounters();
                messageBuilder
                    << " | " << memorySnapshot.ToSummaryString()
                    << " | texture_resources=" << renderCounters.TextureResourceCount
                    << " | scene_owned_texture_resources=" << renderCounters.SceneOwnedTextureResourceCount
                    << " | engine_owned_texture_resources=" << renderCounters.EngineOwnedTextureResourceCount
                    << " | material_shader_resources=" << renderCounters.MaterialShaderResourceCount
                    << " | material_constant_buffers=" << renderCounters.MaterialConstantBufferCount;
            } catch (const std::exception&) {
            }
        }

        std::string message = messageBuilder.str();
        if (EnableFrameStatisticLifecycleLogging) {
            WriteLifecycleLog(message.c_str());
        }

        FrameStatisticStartTime = now;
        FramesSinceLastStatisticLog = 0;
    }

#if defined(HELENGINE_WINDOWS_DEBUG_RUNTIME_DIAGNOSTICS)
    /// Captures the CRT debug heap state used as the steady-state allocation baseline.
    void Win32Application::CaptureDebugAllocationBaseline() {
        EnsureDebugAllocationCallsiteTrackerInitialized();
        _CrtMemCheckpoint(&DebugAllocationBaselineState);
        if (EnableDebugWin32HeapSampling) {
            DebugWin32HeapBaseline = CaptureDebugWin32HeapSummary();
        } else {
            DebugWin32HeapBaseline = DebugWin32HeapSummary();
        }
        if (EnableDebugWin32HeapSampling && EnableDebugHeapBlockAttribution) {
            DebugWin32HeapBaselineSnapshotCount = CaptureDebugWin32HeapSnapshots(DebugWin32HeapBaselineSnapshots);
        } else {
            DebugWin32HeapBaselineSnapshotCount = 0;
        }
        if (EnableDebugAllocationCallsiteTracking && DebugTrackedAllocationStacks != nullptr) {
            for (std::size_t stackIndex = 0; stackIndex < DebugAllocationTrackedStackCapacity; stackIndex++) {
                DebugTrackedAllocationStack* stackEntry = &DebugTrackedAllocationStacks[stackIndex];
                if (!stackEntry->Occupied) {
                    continue;
                }

                stackEntry->BaselineLiveBytes = stackEntry->LiveBytes;
                stackEntry->BaselineLiveAllocations = stackEntry->LiveAllocations;
            }
        }
        DebugAllocationBaselineCaptured = true;

        char message[1024];
        std::snprintf(
            message,
            sizeof(message),
            "Debug allocation baseline captured: normal_blocks=%ld normal_bytes=%ld crt_blocks=%ld crt_bytes=%ld client_blocks=%ld client_bytes=%ld | heap_count=%llu failed_heap_count=%llu busy_blocks=%llu busy_bytes=%llu region_committed_bytes=%llu region_reserved_bytes=%llu region_uncommitted_bytes=%llu",
            DebugAllocationBaselineState.lCounts[_NORMAL_BLOCK],
            DebugAllocationBaselineState.lSizes[_NORMAL_BLOCK],
            DebugAllocationBaselineState.lCounts[_CRT_BLOCK],
            DebugAllocationBaselineState.lSizes[_CRT_BLOCK],
            DebugAllocationBaselineState.lCounts[_CLIENT_BLOCK],
            DebugAllocationBaselineState.lSizes[_CLIENT_BLOCK],
            static_cast<unsigned long long>(DebugWin32HeapBaseline.HeapCount),
            static_cast<unsigned long long>(DebugWin32HeapBaseline.FailedHeapCount),
            static_cast<unsigned long long>(DebugWin32HeapBaseline.BusyBlockCount),
            static_cast<unsigned long long>(DebugWin32HeapBaseline.BusyBytes),
            static_cast<unsigned long long>(DebugWin32HeapBaseline.RegionCommittedBytes),
            static_cast<unsigned long long>(DebugWin32HeapBaseline.RegionReservedBytes),
            static_cast<unsigned long long>(DebugWin32HeapBaseline.RegionUncommittedBytes));
        WriteDebugAllocationLog(message);
        _CrtMemCheckpoint(&DebugAllocationBaselineState);
        if (EnableDebugAllocationCallsiteTracking && DebugTrackedAllocationStacks != nullptr) {
            for (std::size_t stackIndex = 0; stackIndex < DebugAllocationTrackedStackCapacity; stackIndex++) {
                DebugTrackedAllocationStack* stackEntry = &DebugTrackedAllocationStacks[stackIndex];
                if (!stackEntry->Occupied) {
                    continue;
                }

                stackEntry->BaselineLiveBytes = stackEntry->LiveBytes;
                stackEntry->BaselineLiveAllocations = stackEntry->LiveAllocations;
            }
        }
    }

    /// Logs the live CRT debug heap delta relative to the captured steady-state baseline.
    void Win32Application::LogDebugAllocationDelta() {
        static std::uint32_t DebugAllocationDeltaLogCount = 0;
        static bool DebugAllocationMenuBaselineCaptured = false;
        static int DebugAllocationMenuDeltaDumpCount = 0;
        static long DebugAllocationLastDumpedNormalBlocks = 0;
        DebugAllocationDeltaLogCount++;
        _CrtMemState currentState {};
        _CrtMemState deltaState {};
        _CrtMemCheckpoint(&currentState);
        std::array<DebugWin32HeapSnapshot, 32> currentHeapSnapshots {};
        std::uint32_t currentHeapSnapshotCount = 0;
        if (EnableDebugWin32HeapSampling && EnableDebugHeapBlockAttribution) {
            currentHeapSnapshotCount = CaptureDebugWin32HeapSnapshots(currentHeapSnapshots);
        }
        DebugWin32HeapSummary currentHeapSummary = EnableDebugWin32HeapSampling
            ? CaptureDebugWin32HeapSummary()
            : DebugWin32HeapSummary();

        if (_CrtMemDifference(&deltaState, &DebugAllocationBaselineState, &currentState) == FALSE) {
            char message[4096];
            std::size_t writtenLength = static_cast<std::size_t>(std::snprintf(
                message,
                sizeof(message),
                "Debug allocation delta: no CRT heap delta from baseline. | heap_count_delta=%lld failed_heap_count_delta=%lld busy_blocks_delta=%lld busy_bytes_delta=%lld region_committed_bytes_delta=%lld region_reserved_bytes_delta=%lld region_uncommitted_bytes_delta=%lld",
                static_cast<long long>(currentHeapSummary.HeapCount) - static_cast<long long>(DebugWin32HeapBaseline.HeapCount),
                static_cast<long long>(currentHeapSummary.FailedHeapCount) - static_cast<long long>(DebugWin32HeapBaseline.FailedHeapCount),
                static_cast<long long>(currentHeapSummary.BusyBlockCount) - static_cast<long long>(DebugWin32HeapBaseline.BusyBlockCount),
                static_cast<long long>(currentHeapSummary.BusyBytes) - static_cast<long long>(DebugWin32HeapBaseline.BusyBytes),
                static_cast<long long>(currentHeapSummary.RegionCommittedBytes) - static_cast<long long>(DebugWin32HeapBaseline.RegionCommittedBytes),
                static_cast<long long>(currentHeapSummary.RegionReservedBytes) - static_cast<long long>(DebugWin32HeapBaseline.RegionReservedBytes),
                static_cast<long long>(currentHeapSummary.RegionUncommittedBytes) - static_cast<long long>(DebugWin32HeapBaseline.RegionUncommittedBytes)));
            if (EnableDebugHeapBlockAttribution) {
                AppendDebugWin32HeapBlockDelta(message, sizeof(message), writtenLength, currentHeapSnapshots, currentHeapSnapshotCount);
            }
            WriteDebugAllocationLog(message);
            return;
        }

        int ownedFontReferenceCount = -1;
        int ownedTextureReferenceCount = -1;
        int ownedModelReferenceCount = -1;
        int ownedMaterialReferenceCount = -1;
        int entityCount = -1;
        int updateableCount = -1;
        int entityCapacity = -1;
        int updateableCapacity = -1;
        int drawable2DCapacity = -1;
        int drawable3DCapacity = -1;
        int interactableCapacity = -1;
        int pendingUpdateOperationCount = -1;
        int pendingUpdateOperationCapacity = -1;
        int liveFontAssetCount = -1;
        int constructedFontAssetCount = -1;
        int disposedFontAssetCount = -1;
        int liveFontCharacterCount = -1;
        int liveSceneEntityAssetCount = -1;
        int liveSceneComponentRecordCount = -1;
        int activeFpsComponentCount = -1;
        RuntimeRenderCounters renderCounters = BuildRenderCounters();
#if __has_include("Core.hpp")
        if (EngineCore != nullptr && EngineCore->get_SceneManager() != nullptr) {
            SceneManager* sceneManager = EngineCore->get_SceneManager();
            ownedFontReferenceCount = sceneManager->get_ActiveOwnedFontReferenceCount();
            ownedTextureReferenceCount = sceneManager->get_ActiveOwnedTextureReferenceCount();
            ownedModelReferenceCount = sceneManager->get_ActiveOwnedModelReferenceCount();
            ownedMaterialReferenceCount = sceneManager->get_ActiveOwnedMaterialReferenceCount();
        }
        if (EngineCore != nullptr && EngineCore->get_ObjectManager() != nullptr) {
            ObjectManager* objectManager = EngineCore->get_ObjectManager();
            entityCount = objectManager->get_Entities() != nullptr ? objectManager->get_Entities()->get_Count() : -1;
            updateableCount = objectManager->get_Updateables() != nullptr ? objectManager->get_Updateables()->get_Count() : -1;
            entityCapacity = objectManager->get_Entities() != nullptr ? objectManager->get_Entities()->get_Capacity() : -1;
            updateableCapacity = objectManager->get_Updateables() != nullptr ? objectManager->get_Updateables()->get_Capacity() : -1;
            drawable2DCapacity = objectManager->get_Drawables2D() != nullptr ? objectManager->get_Drawables2D()->get_Capacity() : -1;
            drawable3DCapacity = objectManager->get_Drawables3D() != nullptr ? objectManager->get_Drawables3D()->get_Capacity() : -1;
            interactableCapacity = objectManager->get_Interactables() != nullptr ? objectManager->get_Interactables()->get_Capacity() : -1;
            pendingUpdateOperationCount = objectManager->get_PendingUpdateOperationCount();
            pendingUpdateOperationCapacity = objectManager->get_PendingUpdateOperationCapacity();
        }
#endif
#if __has_include("FontAsset.hpp")
        liveFontAssetCount = FontAsset::get_LiveInstanceCount();
        constructedFontAssetCount = FontAsset::get_ConstructedInstanceCount();
        disposedFontAssetCount = FontAsset::get_DisposedInstanceCount();
        liveFontCharacterCount = FontAsset::get_LiveCharacterCount();
#endif
#if __has_include("FPSComponent.hpp")
        activeFpsComponentCount = FPSComponent::get_ActiveComponentCount();
#endif
#if __has_include("SceneEntityAsset.hpp")
        liveSceneEntityAssetCount = SceneEntityAsset::get_LiveInstanceCount();
#endif
#if __has_include("SceneComponentAssetRecord.hpp")
        liveSceneComponentRecordCount = SceneComponentAssetRecord::get_LiveInstanceCount();
#endif

        if (!DebugAllocationMenuBaselineCaptured &&
            ownedTextureReferenceCount == 1 &&
            ownedModelReferenceCount == 0 &&
            ownedMaterialReferenceCount == 0 &&
            entityCount == 227 &&
            updateableCount == 10 &&
            liveFontAssetCount == 1 &&
            constructedFontAssetCount >= 1) {
            _CrtMemCheckpoint(&DebugAllocationBaselineState);
            DebugWin32HeapBaseline = currentHeapSummary;
            if (EnableDebugAllocationCallsiteTracking && DebugTrackedAllocationStacks != nullptr) {
                for (std::size_t stackIndex = 0; stackIndex < DebugAllocationTrackedStackCapacity; stackIndex++) {
                    DebugTrackedAllocationStack* stackEntry = &DebugTrackedAllocationStacks[stackIndex];
                    if (!stackEntry->Occupied) {
                        continue;
                    }

                    stackEntry->BaselineLiveBytes = stackEntry->LiveBytes;
                    stackEntry->BaselineLiveAllocations = stackEntry->LiveAllocations;
                }

                for (std::size_t requestIndex = 0; requestIndex < DebugAllocationTrackedRequestCapacity; requestIndex++) {
                    DebugTrackedAllocationRequest* requestEntry = &DebugTrackedAllocationRequests[requestIndex];
                    if (requestEntry->State == 1) {
                        requestEntry->State = 3;
                    }
                }
            }
            DebugAllocationMenuBaselineCaptured = true;
            WriteDebugAllocationLog("Debug allocation baseline recaptured at first stable menu state.");
            return;
        }

        char message[4096];
        std::size_t writtenLength = static_cast<std::size_t>(std::snprintf(
            message,
            sizeof(message),
            "Debug allocation delta: normal_blocks=%ld normal_bytes=%ld crt_blocks=%ld crt_bytes=%ld client_blocks=%ld client_bytes=%ld free_blocks=%ld free_bytes=%ld owned_fonts=%d owned_textures=%d owned_models=%d owned_materials=%d entities=%d updateables=%d cap_entities=%d cap_updateables=%d cap_d2=%d cap_d3=%d cap_interactables=%d pending_update_ops=%d cap_pending_update_ops=%d font_live=%d font_constructed=%d font_disposed=%d font_chars=%d fps_active=%d scene_entity_assets=%d scene_component_records=%d tex_res=%zu scene_tex_res=%zu engine_tex_res=%zu model_buffers=%zu material_shaders=%zu | heap_count_delta=%lld failed_heap_count_delta=%lld busy_blocks_delta=%lld busy_bytes_delta=%lld region_committed_bytes_delta=%lld region_reserved_bytes_delta=%lld region_uncommitted_bytes_delta=%lld",
            deltaState.lCounts[_NORMAL_BLOCK],
            deltaState.lSizes[_NORMAL_BLOCK],
            deltaState.lCounts[_CRT_BLOCK],
            deltaState.lSizes[_CRT_BLOCK],
            deltaState.lCounts[_CLIENT_BLOCK],
            deltaState.lSizes[_CLIENT_BLOCK],
            deltaState.lCounts[_FREE_BLOCK],
            deltaState.lSizes[_FREE_BLOCK],
            ownedFontReferenceCount,
            ownedTextureReferenceCount,
            ownedModelReferenceCount,
            ownedMaterialReferenceCount,
            entityCount,
            updateableCount,
            entityCapacity,
            updateableCapacity,
            drawable2DCapacity,
            drawable3DCapacity,
            interactableCapacity,
            pendingUpdateOperationCount,
            pendingUpdateOperationCapacity,
            liveFontAssetCount,
            constructedFontAssetCount,
            disposedFontAssetCount,
            liveFontCharacterCount,
            activeFpsComponentCount,
            liveSceneEntityAssetCount,
            liveSceneComponentRecordCount,
            renderCounters.TextureResourceCount,
            renderCounters.SceneOwnedTextureResourceCount,
            renderCounters.EngineOwnedTextureResourceCount,
            renderCounters.ModelBufferCount,
            renderCounters.MaterialShaderResourceCount,
            static_cast<long long>(currentHeapSummary.HeapCount) - static_cast<long long>(DebugWin32HeapBaseline.HeapCount),
            static_cast<long long>(currentHeapSummary.FailedHeapCount) - static_cast<long long>(DebugWin32HeapBaseline.FailedHeapCount),
            static_cast<long long>(currentHeapSummary.BusyBlockCount) - static_cast<long long>(DebugWin32HeapBaseline.BusyBlockCount),
            static_cast<long long>(currentHeapSummary.BusyBytes) - static_cast<long long>(DebugWin32HeapBaseline.BusyBytes),
            static_cast<long long>(currentHeapSummary.RegionCommittedBytes) - static_cast<long long>(DebugWin32HeapBaseline.RegionCommittedBytes),
            static_cast<long long>(currentHeapSummary.RegionReservedBytes) - static_cast<long long>(DebugWin32HeapBaseline.RegionReservedBytes),
            static_cast<long long>(currentHeapSummary.RegionUncommittedBytes) - static_cast<long long>(DebugWin32HeapBaseline.RegionUncommittedBytes)));
        if (EnableDebugHeapBlockAttribution) {
            AppendDebugWin32HeapBlockDelta(message, sizeof(message), writtenLength, currentHeapSnapshots, currentHeapSnapshotCount);
        }
        WriteDebugAllocationLog(message);
        if (DebugAllocationMenuBaselineCaptured &&
            DebugAllocationMenuDeltaDumpCount < 2 &&
            entityCount == 227 &&
            updateableCount == 10 &&
            deltaState.lCounts[_NORMAL_BLOCK] > 0 &&
            deltaState.lCounts[_NORMAL_BLOCK] != DebugAllocationLastDumpedNormalBlocks) {
            DebugAllocationMenuDeltaDumpCount++;
            DebugAllocationLastDumpedNormalBlocks = deltaState.lCounts[_NORMAL_BLOCK];
            char dumpBeginMessage[256];
            std::snprintf(
                dumpBeginMessage,
                sizeof(dumpBeginMessage),
                "Debug allocation post-baseline menu object dump %d begin normal_blocks=%ld normal_bytes=%ld.",
                DebugAllocationMenuDeltaDumpCount,
                deltaState.lCounts[_NORMAL_BLOCK],
                deltaState.lSizes[_NORMAL_BLOCK]);
            WriteDebugAllocationLog(dumpBeginMessage);
            if (DebugAllocationLogFile != nullptr) {
                DebugAllocationRawReportLoggingActive = true;
                _CrtMemDumpAllObjectsSince(&DebugAllocationBaselineState);
                DebugAllocationRawReportLoggingActive = false;
            }
            char dumpEndMessage[128];
            std::snprintf(
                dumpEndMessage,
                sizeof(dumpEndMessage),
                "Debug allocation post-baseline menu object dump %d end.",
                DebugAllocationMenuDeltaDumpCount);
            WriteDebugAllocationLog(dumpEndMessage);
        }
        if (EnableDebugAllocationCallsiteTracking &&
            DebugAllocationMenuBaselineCaptured &&
            entityCount == 227 &&
            updateableCount == 10 &&
            deltaState.lCounts[_NORMAL_BLOCK] > 0 &&
            DebugTrackedAllocationStacks != nullptr &&
            EnsureDebugSymbolsInitialized()) {
            struct TopTrackedAllocationStack {
                std::uint32_t StackIndex;
                std::uint64_t DeltaBytes;
                std::uint32_t DeltaAllocations;
            };

            struct ExactTrackedAllocationStack {
                std::uint32_t StackIndex;
                std::uint64_t Size;
                std::uint64_t Bytes;
                std::uint32_t Allocations;
            };

            std::array<TopTrackedAllocationStack, 5> topStacks {};
            std::array<TopTrackedAllocationStack, 8> smallStacks {};
            std::array<ExactTrackedAllocationStack, 8> exactSmallStacks {};
            for (std::size_t stackIndex = 0; stackIndex < DebugAllocationTrackedStackCapacity; stackIndex++) {
                DebugTrackedAllocationStack* stackEntry = &DebugTrackedAllocationStacks[stackIndex];
                if (!stackEntry->Occupied || stackEntry->LiveBytes <= stackEntry->BaselineLiveBytes) {
                    continue;
                }

                std::uint64_t deltaBytes = stackEntry->LiveBytes - stackEntry->BaselineLiveBytes;
                std::uint32_t deltaAllocations = stackEntry->LiveAllocations >= stackEntry->BaselineLiveAllocations
                    ? stackEntry->LiveAllocations - stackEntry->BaselineLiveAllocations
                    : 0;
                for (std::size_t topIndex = 0; topIndex < topStacks.size(); topIndex++) {
                    if (deltaBytes <= topStacks[topIndex].DeltaBytes) {
                        continue;
                    }

                    for (std::size_t shiftIndex = topStacks.size() - 1; shiftIndex > topIndex; shiftIndex--) {
                        topStacks[shiftIndex] = topStacks[shiftIndex - 1];
                    }

                    topStacks[topIndex].StackIndex = static_cast<std::uint32_t>(stackIndex);
                    topStacks[topIndex].DeltaBytes = deltaBytes;
                    topStacks[topIndex].DeltaAllocations = deltaAllocations;
                    break;
                }

                if (deltaBytes > 65536) {
                    continue;
                }

                for (std::size_t smallIndex = 0; smallIndex < smallStacks.size(); smallIndex++) {
                    if (deltaBytes <= smallStacks[smallIndex].DeltaBytes) {
                        continue;
                    }

                    for (std::size_t shiftIndex = smallStacks.size() - 1; shiftIndex > smallIndex; shiftIndex--) {
                        smallStacks[shiftIndex] = smallStacks[shiftIndex - 1];
                    }

                    smallStacks[smallIndex].StackIndex = static_cast<std::uint32_t>(stackIndex);
                    smallStacks[smallIndex].DeltaBytes = deltaBytes;
                    smallStacks[smallIndex].DeltaAllocations = deltaAllocations;
                    break;
                }
            }

            for (std::size_t requestIndex = 0; requestIndex < DebugAllocationTrackedRequestCapacity; requestIndex++) {
                DebugTrackedAllocationRequest* requestEntry = &DebugTrackedAllocationRequests[requestIndex];
                if (requestEntry->State != 1 ||
                    requestEntry->StackIndex >= DebugAllocationTrackedStackCapacity ||
                    (requestEntry->Size != 16 && requestEntry->Size != 24 && requestEntry->Size != 40)) {
                    continue;
                }

                std::size_t targetIndex = exactSmallStacks.size();
                for (std::size_t exactIndex = 0; exactIndex < exactSmallStacks.size(); exactIndex++) {
                    if (exactSmallStacks[exactIndex].Bytes > 0 &&
                        exactSmallStacks[exactIndex].StackIndex == requestEntry->StackIndex &&
                        exactSmallStacks[exactIndex].Size == requestEntry->Size) {
                        targetIndex = exactIndex;
                        break;
                    }

                    if (exactSmallStacks[exactIndex].Bytes == 0 && targetIndex == exactSmallStacks.size()) {
                        targetIndex = exactIndex;
                    }
                }

                if (targetIndex == exactSmallStacks.size()) {
                    continue;
                }

                exactSmallStacks[targetIndex].StackIndex = requestEntry->StackIndex;
                exactSmallStacks[targetIndex].Size = requestEntry->Size;
                exactSmallStacks[targetIndex].Bytes += requestEntry->Size;
                exactSmallStacks[targetIndex].Allocations++;
            }

            DebugAllocationCallsiteTrackingSuspended = true;
            DebugAllocationStackFrameLoggingActive = true;
            for (std::size_t topIndex = 0; topIndex < topStacks.size(); topIndex++) {
                if (topStacks[topIndex].DeltaBytes == 0 || topStacks[topIndex].StackIndex >= DebugAllocationTrackedStackCapacity) {
                    continue;
                }

                DebugTrackedAllocationStack* stackEntry = &DebugTrackedAllocationStacks[topStacks[topIndex].StackIndex];
                std::ostringstream stackMessageBuilder;
                stackMessageBuilder
                    << "Debug allocation top stack #" << (topIndex + 1)
                    << ": delta_bytes=" << topStacks[topIndex].DeltaBytes
                    << " delta_allocations=" << topStacks[topIndex].DeltaAllocations
                    << " live_bytes=" << stackEntry->LiveBytes
                    << " live_allocations=" << stackEntry->LiveAllocations;
                if (DebugAllocationCallsiteTrackerOverflowed) {
                    stackMessageBuilder << " tracker_overflowed=true";
                }
                std::string stackMessage = stackMessageBuilder.str();
                WriteDebugAllocationLog(stackMessage.c_str());

                for (USHORT frameIndex = 0; frameIndex < stackEntry->FrameCount; frameIndex++) {
                    WriteResolvedStackFrame(frameIndex, reinterpret_cast<std::uint64_t>(stackEntry->Frames[frameIndex]));
                }
            }
            for (std::size_t smallIndex = 0; smallIndex < smallStacks.size(); smallIndex++) {
                if (smallStacks[smallIndex].DeltaBytes == 0 || smallStacks[smallIndex].StackIndex >= DebugAllocationTrackedStackCapacity) {
                    continue;
                }

                DebugTrackedAllocationStack* stackEntry = &DebugTrackedAllocationStacks[smallStacks[smallIndex].StackIndex];
                std::ostringstream stackMessageBuilder;
                stackMessageBuilder
                    << "Debug allocation small stack #" << (smallIndex + 1)
                    << ": delta_bytes=" << smallStacks[smallIndex].DeltaBytes
                    << " delta_allocations=" << smallStacks[smallIndex].DeltaAllocations
                    << " live_bytes=" << stackEntry->LiveBytes
                    << " live_allocations=" << stackEntry->LiveAllocations;
                if (DebugAllocationCallsiteTrackerOverflowed) {
                    stackMessageBuilder << " tracker_overflowed=true";
                }
                std::string stackMessage = stackMessageBuilder.str();
                WriteDebugAllocationLog(stackMessage.c_str());

                for (USHORT frameIndex = 0; frameIndex < stackEntry->FrameCount; frameIndex++) {
                    WriteResolvedStackFrame(frameIndex, reinterpret_cast<std::uint64_t>(stackEntry->Frames[frameIndex]));
                }
            }
            for (std::size_t exactIndex = 0; exactIndex < exactSmallStacks.size(); exactIndex++) {
                if (exactSmallStacks[exactIndex].Bytes == 0 ||
                    exactSmallStacks[exactIndex].StackIndex >= DebugAllocationTrackedStackCapacity) {
                    continue;
                }

                DebugTrackedAllocationStack* stackEntry = &DebugTrackedAllocationStacks[exactSmallStacks[exactIndex].StackIndex];
                std::ostringstream stackMessageBuilder;
                stackMessageBuilder
                    << "Debug allocation exact small stack #" << (exactIndex + 1)
                    << ": size=" << exactSmallStacks[exactIndex].Size
                    << " bytes=" << exactSmallStacks[exactIndex].Bytes
                    << " allocations=" << exactSmallStacks[exactIndex].Allocations;
                std::string stackMessage = stackMessageBuilder.str();
                WriteDebugAllocationLog(stackMessage.c_str());

                for (USHORT frameIndex = 0; frameIndex < stackEntry->FrameCount; frameIndex++) {
                    WriteResolvedStackFrame(frameIndex, reinterpret_cast<std::uint64_t>(stackEntry->Frames[frameIndex]));
                }
            }
            DebugAllocationStackFrameLoggingActive = false;
            DebugAllocationCallsiteTrackingSuspended = false;
        }
    }

    /// Captures the current Win32 process-heap summary used by debug allocation diagnostics.
    Win32Application::DebugWin32HeapSummary Win32Application::CaptureDebugWin32HeapSummary() const {
        DebugWin32HeapSummary summary;

        DWORD reportedHeapCount = GetProcessHeaps(0, nullptr);
        if (reportedHeapCount == 0) {
            summary.FailedHeapCount = 1;
            return summary;
        }

        std::array<HANDLE, 32> heaps {};
        if (reportedHeapCount > heaps.size()) {
            summary.FailedHeapCount = 1;
            return summary;
        }

        DWORD actualHeapCount = GetProcessHeaps(reportedHeapCount, heaps.data());
        if (actualHeapCount == 0) {
            summary.FailedHeapCount = 1;
            return summary;
        }

        if (actualHeapCount > reportedHeapCount) {
            summary.FailedHeapCount = 1;
            return summary;
        }

        for (DWORD heapIndex = 0; heapIndex < actualHeapCount; heapIndex++) {
            HANDLE heapHandle = heaps[heapIndex];
            if (heapHandle == nullptr) {
                summary.FailedHeapCount++;
                continue;
            }

            summary.HeapCount++;
            if (HeapLock(heapHandle) == FALSE) {
                summary.FailedHeapCount++;
                continue;
            }

            PROCESS_HEAP_ENTRY entry {};
            SetLastError(ERROR_SUCCESS);
            while (HeapWalk(heapHandle, &entry) != FALSE) {
                if ((entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) != 0) {
                    summary.BusyBlockCount++;
                    summary.BusyBytes += static_cast<std::uint64_t>(entry.cbData);
                } else if ((entry.wFlags & PROCESS_HEAP_REGION) != 0) {
                    summary.RegionCommittedBytes += static_cast<std::uint64_t>(entry.Region.dwCommittedSize);
                    summary.RegionUncommittedBytes += static_cast<std::uint64_t>(entry.Region.dwUnCommittedSize);
                    summary.RegionReservedBytes += static_cast<std::uint64_t>(entry.Region.dwCommittedSize)
                        + static_cast<std::uint64_t>(entry.Region.dwUnCommittedSize);
                }
            }

            DWORD heapWalkError = GetLastError();
            if (heapWalkError != ERROR_NO_MORE_ITEMS && heapWalkError != ERROR_SUCCESS) {
                summary.FailedHeapCount++;
            }

            HeapUnlock(heapHandle);
        }

        return summary;
    }

    /// Captures the current Win32 process-heap snapshots used for block-level attribution.
    std::uint32_t Win32Application::CaptureDebugWin32HeapSnapshots(std::array<DebugWin32HeapSnapshot, 32>& snapshots) const {
        for (std::size_t snapshotIndex = 0; snapshotIndex < snapshots.size(); snapshotIndex++) {
            snapshots[snapshotIndex] = DebugWin32HeapSnapshot();
        }
        DWORD reportedHeapCount = GetProcessHeaps(0, nullptr);
        if (reportedHeapCount == 0) {
            return 0;
        }

        std::array<HANDLE, 32> heaps {};
        if (reportedHeapCount > heaps.size()) {
            return 0;
        }

        DWORD actualHeapCount = GetProcessHeaps(reportedHeapCount, heaps.data());
        if (actualHeapCount == 0) {
            return 0;
        }

        if (actualHeapCount > reportedHeapCount) {
            return 0;
        }

        std::uint32_t capturedSnapshotCount = 0;
        for (DWORD heapIndex = 0; heapIndex < actualHeapCount; heapIndex++) {
            HANDLE heapHandle = heaps[heapIndex];
            if (heapHandle == nullptr) {
                continue;
            }
            if (HeapLock(heapHandle) == FALSE) {
                continue;
            }

            DebugWin32HeapSnapshot& snapshot = snapshots[capturedSnapshotCount];
            snapshot.HeapHandleValue = reinterpret_cast<std::uintptr_t>(heapHandle);

            PROCESS_HEAP_ENTRY entry {};
            while (HeapWalk(heapHandle, &entry) != FALSE) {
                if ((entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) != 0) {
                    snapshot.BusyBlockCount++;
                    snapshot.BusyBytes += static_cast<std::uint64_t>(entry.cbData);
                    if (snapshot.BusyBlockSampleCount < snapshot.BusyBlocks.size()) {
                        DebugWin32HeapBusyBlock& busyBlock = snapshot.BusyBlocks[snapshot.BusyBlockSampleCount];
                        busyBlock.Address = reinterpret_cast<std::uintptr_t>(entry.lpData);
                        busyBlock.Size = static_cast<std::uint64_t>(entry.cbData);
                        snapshot.BusyBlockSampleCount++;
                    } else {
                        snapshot.BusyBlockOverflowCount++;
                    }
                } else if ((entry.wFlags & PROCESS_HEAP_REGION) != 0) {
                    snapshot.RegionCommittedBytes += static_cast<std::uint64_t>(entry.Region.dwCommittedSize);
                    snapshot.RegionUncommittedBytes += static_cast<std::uint64_t>(entry.Region.dwUnCommittedSize);
                    snapshot.RegionReservedBytes += static_cast<std::uint64_t>(entry.Region.dwCommittedSize)
                        + static_cast<std::uint64_t>(entry.Region.dwUnCommittedSize);
                }
            }

            HeapUnlock(heapHandle);
            std::sort(
                snapshot.BusyBlocks.begin(),
                snapshot.BusyBlocks.begin() + snapshot.BusyBlockSampleCount,
                [](const DebugWin32HeapBusyBlock& left, const DebugWin32HeapBusyBlock& right) {
                    return left.Address < right.Address;
                });
            capturedSnapshotCount++;
        }

        std::sort(
            snapshots.begin(),
            snapshots.begin() + capturedSnapshotCount,
            [](const DebugWin32HeapSnapshot& left, const DebugWin32HeapSnapshot& right) {
                return left.HeapHandleValue < right.HeapHandleValue;
            });
        return capturedSnapshotCount;
    }

    /// Appends capped block-level Win32 heap delta attribution to the supplied diagnostics builder.
    void Win32Application::AppendDebugWin32HeapBlockDelta(
        char* buffer,
        std::size_t bufferSize,
        std::size_t& writtenLength,
        const std::array<DebugWin32HeapSnapshot, 32>& currentHeapSnapshots,
        std::uint32_t currentHeapSnapshotCount) const {
        constexpr std::size_t MaximumLoggedNewBlocks = 8;
        std::size_t loggedNewBlocks = 0;

        for (std::size_t currentHeapIndex = 0; currentHeapIndex < currentHeapSnapshotCount; currentHeapIndex++) {
            const DebugWin32HeapSnapshot& currentHeapSnapshot = currentHeapSnapshots[currentHeapIndex];
            const DebugWin32HeapSnapshot* baselineHeapSnapshot = nullptr;
            for (std::size_t baselineHeapIndex = 0; baselineHeapIndex < DebugWin32HeapBaselineSnapshotCount; baselineHeapIndex++) {
                if (DebugWin32HeapBaselineSnapshots[baselineHeapIndex].HeapHandleValue == currentHeapSnapshot.HeapHandleValue) {
                    baselineHeapSnapshot = &DebugWin32HeapBaselineSnapshots[baselineHeapIndex];
                    break;
                }
            }

            const std::int64_t busyBytesDelta = static_cast<std::int64_t>(currentHeapSnapshot.BusyBytes)
                - static_cast<std::int64_t>(baselineHeapSnapshot != nullptr ? baselineHeapSnapshot->BusyBytes : 0);
            const std::int64_t busyBlocksDelta = static_cast<std::int64_t>(currentHeapSnapshot.BusyBlockCount)
                - static_cast<std::int64_t>(baselineHeapSnapshot != nullptr ? baselineHeapSnapshot->BusyBlockCount : 0);
            if (busyBytesDelta <= 0 && busyBlocksDelta <= 0) {
                continue;
            }

            for (std::size_t blockIndex = 0; blockIndex < currentHeapSnapshot.BusyBlockSampleCount; blockIndex++) {
                const DebugWin32HeapBusyBlock& currentBusyBlock = currentHeapSnapshot.BusyBlocks[blockIndex];
                bool existedInBaseline = false;
                if (baselineHeapSnapshot != nullptr) {
                    auto baselineBlockIterator = std::lower_bound(
                        baselineHeapSnapshot->BusyBlocks.begin(),
                        baselineHeapSnapshot->BusyBlocks.begin() + baselineHeapSnapshot->BusyBlockSampleCount,
                        currentBusyBlock.Address,
                        [](const DebugWin32HeapBusyBlock& block, std::uintptr_t address) {
                            return block.Address < address;
                        });
                    existedInBaseline = baselineBlockIterator != (baselineHeapSnapshot->BusyBlocks.begin() + baselineHeapSnapshot->BusyBlockSampleCount)
                        && baselineBlockIterator->Address == currentBusyBlock.Address
                        && baselineBlockIterator->Size == currentBusyBlock.Size;
                }

                if (existedInBaseline) {
                    continue;
                }

                if (writtenLength >= bufferSize) {
                    return;
                }
                int appendedLength = std::snprintf(
                    buffer + writtenLength,
                    bufferSize - writtenLength,
                    " | new_heap_block[%zu]=heap=0x%llx,addr=0x%llx,size=%llu",
                    loggedNewBlocks,
                    static_cast<unsigned long long>(currentHeapSnapshot.HeapHandleValue),
                    static_cast<unsigned long long>(currentBusyBlock.Address),
                    static_cast<unsigned long long>(currentBusyBlock.Size));
                if (appendedLength <= 0) {
                    return;
                }
                writtenLength += static_cast<std::size_t>(appendedLength);
                loggedNewBlocks++;
                if (loggedNewBlocks >= MaximumLoggedNewBlocks) {
                    return;
                }
            }
        }
    }

    /// Writes one allocation-diagnostics line without mirroring it into structured runtime diagnostics.
    void Win32Application::WriteDebugAllocationLog(const char* message) const {
        if (DebugAllocationLogFile == nullptr) {
            std::filesystem::path logPath = ResolveApplicationDirectoryPath() / "helengine_windows.alloc.log";
            DebugAllocationLogFile = std::fopen(logPath.string().c_str(), "w");
        }
        if (DebugAllocationLogFile == nullptr) {
            return;
        }

        std::fprintf(DebugAllocationLogFile, "[Host] %s\n", message);
        std::fflush(DebugAllocationLogFile);
    }
#endif
    /// Resolves startup monitor coverage and validates automatic-view limits before creating native resources.
    void Win32Application::ConfigureDesktopMonitors(const Win32WindowModeSettings& windowModeSettings) {
        if ((windowModeSettings.GetWindowMode() == Win32WindowMode::Desktop || windowModeSettings.GetWindowMode() == Win32WindowMode::Shell)) {
            DesktopMonitorRectangles = Win32DesktopHost::GetMonitorRectangles();
            if (DesktopMonitorRectangles.size() + CommandLineOptions.GetAdditionalWindows().size() > 16) {
                throw Win32ExitRequest(2, "Desktop monitors and explicit windows exceed the maximum of 16 views.");
            }
            for (const auto& settings : CommandLineOptions.GetAdditionalWindows()) {
                std::string tag = settings.GetTag();
                for (char& character : tag) { character = static_cast<char>(std::tolower(static_cast<unsigned char>(character))); }
                if (tag.rfind("desktop-monitor-", 0) == 0) {
                    throw Win32ExitRequest(2, "The desktop-monitor- tag prefix is reserved for automatic monitor views.");
                }
            }
        }
    }

    /// Re-enumerates only on native display events; rendering and layout already consume each window's refreshed size.
    void Win32Application::RefreshDesktopMonitorBounds() {
        if(DesktopMonitorRectangles.empty()) return;
        const auto current=Win32DesktopHost::GetMonitorRectangles();
#if defined(HELENGINE_WINDOWS_DIRECTX11)
        for(const auto& view : SecondaryWindows) {
            HWND window=view->GetWindow().GetHandle();
            if(!window || (view->GetMode()!=Win32WindowMode::Overlay && view->GetMode()!=Win32WindowMode::Desktop && view->GetMode()!=Win32WindowMode::Shell)) continue;
            RECT previous=Win32DesktopHost::ReadPhysicalWindowRectangle(window),target{};
            if(Win32DesktopHost::RemapMonitorRectangle(DesktopMonitorRectangles,current,previous,target))
                view->GetWindow().SetPhysicalBounds(target);
        }
#endif
        MainWindow->SetPhysicalBounds(current.front());
        DesktopMonitorRectangles=current;
        std::string message="Display event applied: primary="+std::to_string(current.front().right-current.front().left)
            +"x"+std::to_string(current.front().bottom-current.front().top);
        WriteLifecycleLog(message.c_str());
    }

#if defined(HELENGINE_WINDOWS_DIRECTX11)
    /// Creates independent secondary presentation resources after process DPI and the primary device are ready.
    void Win32Application::CreateSecondaryWindows() {
        std::vector<Win32AdditionalWindowSettings> windows = CommandLineOptions.GetAdditionalWindows();
        for (size_t index = 1; index < DesktopMonitorRectangles.size(); index++) {
            const RECT& bounds = DesktopMonitorRectangles[index];
            windows.push_back(Win32AdditionalWindowSettings::Parse("desktop-monitor-" + std::to_string(index + 1)
                + (WindowModeSettings->GetWindowMode() == Win32WindowMode::Shell ? ",shell," : ",desktop,") + std::to_string(bounds.left) + "," + std::to_string(bounds.top)
                + "," + std::to_string(bounds.right - bounds.left) + "," + std::to_string(bounds.bottom - bounds.top)));
        }
        if (windows.empty()) { return; }
        MultipleWindowsEnabled = true;
        Win32DpiAwareness awareness = AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(),
            DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) ? Win32DpiAwareness::PerMonitorV2 : Win32DpiAwareness::Unaware;
        for (const auto& settings : windows) {
            SecondaryWindows.push_back(std::make_unique<Win32SecondaryWindow>(settings, *Bootstrap, awareness,
                ActivityTracker.get(), CommandLineOptions));
            std::string message = "Secondary window initialized: " + settings.GetTag();
            WriteLifecycleLog(message.c_str());
        }
    }
#endif

    /// Checks visible views so hidden outputs suspend rendering while visible secondary views remain active.
    bool Win32Application::HasRenderableWindow() const {
        if (IsWindowVisible(MainWindow->GetHandle()) && MainWindow->GetClientWidth() > 0 && MainWindow->GetClientHeight() > 0) { return true; }
#if defined(HELENGINE_WINDOWS_DIRECTX11)
        for (const auto& view : SecondaryWindows) {
            if (IsWindowVisible(view->GetWindow().GetHandle()) && view->GetWindow().GetClientWidth() > 0
                && view->GetWindow().GetClientHeight() > 0) { return true; }
        }
#endif
        return false;
    }

#if defined(HELENGINE_WINDOWS_DIRECTX11)
    /// Retains focused keyboard input while routing the pointer into the actual opaque overlay under the cursor.
    void Win32Application::SelectMultiWindowInput() {
#if __has_include("Core.hpp")
        Win32Window* selected = MainWindow.get();
        HWND foreground = GetForegroundWindow();
        for (const auto& view : SecondaryWindows) {
            if (view->GetWindow().GetHandle() == foreground) { selected = &view->GetWindow(); break; }
        }
        EngineInputBackend->SelectWindow(*selected);
        HWND keyboardWindow = selected->GetHandle();
        POINT cursor {};
        const bool hasCursor = GetCursorPos(&cursor) != FALSE;
        HWND hitWindow = hasCursor ? WindowFromPoint(cursor) : nullptr;
        bool retainedPointer = MainWindow->HasPendingPointerInput();
        if (retainedPointer || (hasCursor && MainWindow->UsesMessagePointer()
            && Win32PointerWindowRouting::IsPointerTarget(MainWindow->GetHandle(), hitWindow))) {
            selected = MainWindow.get(); EngineInputBackend->SelectPointerWindow(*selected);
        }
        for (const auto& view : SecondaryWindows) {
            if (!retainedPointer && view->GetWindow().HasPendingPointerInput()) {
                selected = &view->GetWindow(); EngineInputBackend->SelectPointerWindow(*selected);
                retainedPointer = true; break;
            }
        }
        for (const auto& view : SecondaryWindows) {
            if (retainedPointer || !hasCursor || (view->GetMode() != Win32WindowMode::Overlay && view->GetMode() != Win32WindowMode::Shell)) { continue; }
            const POINT pointer = Win32PointerWindowRouting::ResolveScreenPoint(view->GetWindow().GetHandle(), cursor);
            const HWND candidateHit = WindowFromPoint(pointer);
            if (Win32PointerWindowRouting::IsPointerTarget(view->GetWindow().GetHandle(), candidateHit)) {
                hitWindow = candidateHit;
                selected = &view->GetWindow();
                EngineInputBackend->SelectPointerWindow(*selected);
                break;
            }
        }
        EngineRenderManager3D->SelectInputWindow(reinterpret_cast<intptr_t>(selected->GetHandle()));
        if (LastLoggedPointerWindow != selected->GetHandle()) {
            std::ostringstream message;
            message << "time_ms=" << GetTickCount64() << " keyboard_window=" << keyboardWindow
                << " pointer_window=" << selected->GetHandle() << " native_hit=" << hitWindow;
            RuntimeRenderDiagnostics::WriteHostEvent("input.pointer-window", message.str());
            LastLoggedPointerWindow = selected->GetHandle();
        }
#endif
    }

    /// Records the blocking boundary and monotonic time when the first multi-window frame fails to finish.
    void Win32Application::TraceFirstMultiWindowFrame(const char* stage,const char* tag) const {
        Win32FrameStageTimings::Observe(stage, tag);
        if(HasCompletedFirstMultiWindowFrame) return;
        std::string message="First multi-window frame: window="+std::string(tag)+" stage="+stage+" tick="+std::to_string(GetTickCount64());
        WriteLifecycleLog(message.c_str());
    }

    /// Commits scene work once, updates once and renders the resulting shared scene into every visible window.
    void Win32Application::RenderMultiWindowFrame(bool immediateFrame) {
        if (!HasRenderableWindow()) {
            if (!IdleFramePacer) { WaitMessage(); }
            return;
        }
#if __has_include("Core.hpp")
        TraceFirstMultiWindowFrame("begin","all");
        for (auto iterator = SecondaryWindows.begin(); iterator != SecondaryWindows.end();) {
            if ((*iterator)->GetWindow().GetHandle() == nullptr) {
                EngineInputBackend->SelectWindow(*MainWindow);
                EngineRenderManager3D->RemoveWindow(reinterpret_cast<intptr_t>((*iterator)->GetRegisteredHandle()));
                iterator = SecondaryWindows.erase(iterator);
            } else { iterator++; }
        }
        int2 mainSize = EngineRenderManager3D->GetWindowSize(reinterpret_cast<intptr_t>(MainWindow->GetHandle()));
        if (mainSize.X != MainWindow->GetClientWidth() || mainSize.Y != MainWindow->GetClientHeight()) {
            EngineRenderManager3D->OnWindowResize(reinterpret_cast<intptr_t>(MainWindow->GetHandle()),
                MainWindow->GetClientWidth(), MainWindow->GetClientHeight());
        }
        for (const auto& view : SecondaryWindows) {
            int2 size = EngineRenderManager3D->GetWindowSize(reinterpret_cast<intptr_t>(view->GetRegisteredHandle()));
            if (size.X != view->GetWindow().GetClientWidth() || size.Y != view->GetWindow().GetClientHeight()) {
                EngineRenderManager3D->OnWindowResize(reinterpret_cast<intptr_t>(view->GetRegisteredHandle()),
                    view->GetWindow().GetClientWidth(), view->GetWindow().GetClientHeight());
            }
        }
        TraceFirstMultiWindowFrame("input.begin","all");
        SelectMultiWindowInput();
        TraceFirstMultiWindowFrame("update.begin","all");
        { HELENGINE_TRACY_ZONE_N("Frame.Update");
#if defined(HELENGINE_WINDOWS_HAS_APPLICATION_SERVICES)
            if(ApplicationServices) ApplicationServices->Refresh(ActivityTracker && ActivityTracker->ConsumeUiPreferencesChange());
#endif
            if (CommandLineOptions.HasFixedDelta()) { EngineCore->Update(CommandLineOptions.GetFixedDeltaSeconds()); }
            else { EngineCore->Update(); }
        }
        TraceFirstMultiWindowFrame("update.end","all");
        PollSceneTransitionDiagnostics();
        TraceFirstMultiWindowFrame("scene-diagnostics.end","all");
        bool finalFrame = CommandLineOptions.HasFrameLimit() && RenderedFrameCount + 1 == CommandLineOptions.GetFrameLimit();
        bool coreDrawCompleted = false;
        Bootstrap->BeginTemporalFrame();
        // A visible overlay owns VSync ahead of desktop views so interaction follows its monitor's refresh rate.
        // Hidden outputs keep observing scene updates but consume no draw, hit-test or presentation work.
        Win32SecondaryWindow* pacingView = nullptr;
        for (const auto& view : SecondaryWindows) {
            if (IsWindowVisible(view->GetWindow().GetHandle()) && view->GetWindow().GetClientWidth() > 0
                && view->GetWindow().GetClientHeight() > 0 && (pacingView == nullptr || view->GetMode() == Win32WindowMode::Overlay
                    || pacingView->GetMode() != Win32WindowMode::Overlay)) { pacingView = view.get(); }
        }
        int primaryWidth = MainWindow->GetClientWidth();
        int primaryHeight = MainWindow->GetClientHeight();
        int2 primarySize = EngineRenderManager3D->GetWindowSize(reinterpret_cast<intptr_t>(MainWindow->GetHandle()));
        if (primarySize.X != primaryWidth || primarySize.Y != primaryHeight) {
            EngineRenderManager3D->OnWindowResize(reinterpret_cast<intptr_t>(MainWindow->GetHandle()), primaryWidth, primaryHeight);
        }
        if (primaryWidth > 0 && primaryHeight > 0 && IsWindowVisible(MainWindow->GetHandle())) {
            if (Bootstrap->GetWidth() != primaryWidth || Bootstrap->GetHeight() != primaryHeight) {
                Bootstrap->Resize(primaryWidth, primaryHeight);
            }
            EngineRenderManager3D->SelectOutputWindow(reinterpret_cast<intptr_t>(MainWindow->GetHandle()), *Bootstrap, WindowModeSettings->GetWindowMode() == Win32WindowMode::Overlay
                ? Win32RenderAlphaMode::Premultiplied : Win32RenderAlphaMode::Straight, WindowModeSettings->GetOverlayBackground());
            Bootstrap->BeginGpuRenderSegment();
            TraceFirstMultiWindowFrame("draw.begin","main");
            EngineCore->Draw();
            TraceFirstMultiWindowFrame("draw.end","main");
            coreDrawCompleted = true;
            TraceFirstMultiWindowFrame("resolve.begin","main");
            Bootstrap->ResolveOutput();
            TraceFirstMultiWindowFrame("resolve.end","main");
            Bootstrap->EndGpuRenderSegment();
            if (BackBufferCapture && CommandLineOptions.ShouldCaptureFrame(RenderedFrameCount)) {
                BackBufferCapture->CaptureToBmp(CommandLineOptions.GetCapturePathForFrame(RenderedFrameCount));
            }
            if (OverlayHitTestController) { HELENGINE_TRACY_ZONE_N("Frame.HitTestReadback"); OverlayHitTestController->SampleFrame(); }
            TraceFirstMultiWindowFrame("present.begin","main");
            Win32DebugRest::BeforePresent(*Bootstrap);
            HRESULT result = pacingView == nullptr ? Presenter->RenderFrame(immediateFrame) : Presenter->RenderFrameWithoutWait(immediateFrame);
            if (FAILED(result)) { throw std::runtime_error(DirectX11HostFingerprint::DescribePresentFailure(result)); }
            Win32PresentationHealth::RecordPresentation(MainWindow->GetHandle(),result,IsStartupSceneReady(),IsRenderedOutputReady());
            Win32DebugRest::Presented(result == S_OK);
            TraceFirstMultiWindowFrame("present.end","main");
            if (HostFingerprint) { HostFingerprint->RecordPresent(result); }
            if (CommandLineOptions.HasFrameLimit()) {
                MultiWindowPrimaryFrames++;
                if (CurrentFrameIsIdle) { IdleFrameCount++; } else { ActiveFrameCount++; }
            }
        } else if (BackBufferCapture && finalFrame) {
            throw Win32ExitRequest(3, "The primary window is minimized and its final capture is unavailable.");
        }
        for (const auto& view : SecondaryWindows) {
            Win32Window& window = view->GetWindow();
            if (!IsWindowVisible(window.GetHandle())) { continue; }
            int width = window.GetClientWidth();
            int height = window.GetClientHeight();
            intptr_t handle = reinterpret_cast<intptr_t>(view->GetRegisteredHandle());
            int2 previous = EngineRenderManager3D->GetWindowSize(handle);
            if (previous.X != width || previous.Y != height) { EngineRenderManager3D->OnWindowResize(handle, width, height); }
            if (width <= 0 || height <= 0) {
                if (finalFrame && CommandLineOptions.HasCapturePath()) {
                    throw Win32ExitRequest(3, "Final capture unavailable for minimized window " + view->GetTag());
                }
                continue;
            }
            DirectX11Bootstrap& output = view->GetBootstrap();
            if (output.GetWidth() != width || output.GetHeight() != height) { output.Resize(width, height); }
            EngineRenderManager3D->SelectOutputWindow(handle, output, view->GetMode() == Win32WindowMode::Overlay
                ? Win32RenderAlphaMode::Premultiplied : Win32RenderAlphaMode::Straight, Win32OverlayBackground::Transparent);
            Bootstrap->BeginGpuRenderSegment();
            TraceFirstMultiWindowFrame("draw.begin",view->GetTag().c_str());
            if (!coreDrawCompleted) { EngineCore->Draw(); coreDrawCompleted = true; }
            else { EngineRenderManager3D->Draw(); }
            TraceFirstMultiWindowFrame("draw.end",view->GetTag().c_str());
            view->CompleteFrame(view.get() == pacingView, CurrentFrameIsIdle, finalFrame,IsStartupSceneReady(),IsRenderedOutputReady(), immediateFrame);
            TraceFirstMultiWindowFrame("present.end",view->GetTag().c_str());
        }
        EngineRenderManager3D->SelectOutputWindow(reinterpret_cast<intptr_t>(MainWindow->GetHandle()), *Bootstrap, WindowModeSettings->GetWindowMode() == Win32WindowMode::Overlay
            ? Win32RenderAlphaMode::Premultiplied : Win32RenderAlphaMode::Straight, WindowModeSettings->GetOverlayBackground());
        Bootstrap->EndTemporalFrame();
        TraceFirstMultiWindowFrame("completed","all");
        HasCompletedFirstMultiWindowFrame=true;
        if (CommandLineOptions.HasFrameLimit()) { RenderedFrameCount++; }
        if (finalFrame) {
            std::string fingerprint = HostFingerprint->Describe(MultiWindowPrimaryFrames, IdleFramePacer != nullptr,
                IdleFrameCount, ActiveFrameCount, WindowModeSettings->GetWindowMode());
            WriteLifecycleLog(fingerprint.c_str());
            WriteHitTestProbeResult();
            for (const auto& view : SecondaryWindows) {
                std::string line = view->DescribeFingerprint(IdleFramePacer != nullptr);
                WriteLifecycleLog(line.c_str());
                if (view->HasHitTestProbe()) { line = view->DescribeProbeResult(); WriteLifecycleLog(line.c_str()); }
            }
            PostQuitMessage(0);
        }
#else
        throw std::runtime_error("Multiple windows require the generated engine core.");
#endif
    }
#endif

}

