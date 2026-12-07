#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <unordered_map>
#include <sl.h>
#include <sl_dlss.h>

namespace helengine::windows {
    /// Owns the optional, signed Streamline Super Resolution runtime for one shared D3D11 device.
    /// Calls belong to the renderer thread; separate viewport identifiers retain separate temporal histories.
    class DirectX11Dlss {
        /// Signed interposer loaded only from the executable's fixed Streamline dependency directory.
        HMODULE Module = nullptr;
        /// Device attached by the bootstrap; its lifetime must enclose this wrapper's runtime lifetime.
        ID3D11Device* Device = nullptr;
        /// Whether slInit succeeded and therefore requires a matching slShutdown.
        bool Initialized = false;
        /// Whether this device and its driver support a loaded DLSS Super Resolution feature.
        bool Available = false;
        /// Last precise failure, exposed to settings while native rendering continues.
        std::string UnavailableReason = "Streamline has not been initialized.";
        /// Absolute plugin directory retained while Streamline holds initialization preferences.
        std::wstring PluginDirectory;
        /// Current Streamline frame token shared by all camera viewports in this engine frame.
        sl::FrameToken* Frame = nullptr;
        /// Engine frame number belonging to Frame, for idempotent per-camera BeginFrame calls.
        uint32_t FrameIndex = 0;
        /// Camera viewport identifiers whose feature resources must be released before shutdown.
        std::unordered_set<uint32_t> Viewports;
        /// Tracks modes so SDK histories are retired before switching reconstruction models.
        std::unordered_map<uint32_t, sl::DLSSMode> ViewportModes;
        /// Official initialization entry point loaded without linking the optional interposer.
        PFun_slInit* Init = nullptr;
        /// Official shutdown entry point matching a successful initialization.
        PFun_slShutdown* Stop = nullptr;
        /// Official adapter capability query, preserving driver and hardware failure distinctions.
        PFun_slIsFeatureSupported* IsFeatureSupported = nullptr;
        /// Official explicit device registration used by the manual integration.
        PFun_slSetD3DDevice* SetDevice = nullptr;
        /// Official proxy upgrade entry point for swap-chain present and resize bookkeeping.
        /// Returns an owned native interface for distinguishing existing proxies from native objects.
        PFun_slGetNativeInterface* GetNativeInterface = nullptr;
        /// Official proxy upgrade entry point for swap-chain present and resize bookkeeping.
        PFun_slUpgradeInterface* UpgradeInterface = nullptr;
        /// Official frame token allocator used once per engine frame.
        PFun_slGetNewFrameToken* GetNewFrameToken = nullptr;
        /// Official per-camera constant submission entry point.
        PFun_slSetConstants* SetConstants = nullptr;
        /// Official Super Resolution evaluation entry point.
        PFun_slEvaluateFeature* EvaluateFeature = nullptr;
        /// Official per-camera feature resource release entry point.
        PFun_slFreeResources* FreeResources = nullptr;
        /// Official feature entry point lookup used after device attachment.
        PFun_slGetFeatureFunction* GetFeatureFunction = nullptr;
        /// Official optimal/minimum/maximum render extent query supplied by the DLSS plugin.
        PFun_slDLSSGetOptimalSettings* GetOptimalSettings = nullptr;
        /// Official per-viewport DLSS option submission entry point.
        PFun_slDLSSSetOptions* SetOptions = nullptr;

    public:
        /// Creates an unloaded optional runtime; initialization must precede swap-chain creation.
        DirectX11Dlss() = default;
        /// Shuts down and unloads the module after its caller has released every upgraded DXGI proxy.
        ~DirectX11Dlss();
        /// Prevents copying a process-global runtime initialization and native module ownership.
        DirectX11Dlss(const DirectX11Dlss&) = delete;
        /// Prevents assigning a second owner to the process-global Streamline runtime.
        DirectX11Dlss& operator=(const DirectX11Dlss&) = delete;
        /// Loads signed production DLLs from executable/streamline and requests only Super Resolution.
        /// Uses the engine project GUID, disables OTA, onscreen diagnostics and console allocation.
        bool InitializeBeforeDevice();
        /// Registers the shared native device and checks the exact DXGI adapter for DLSS support.
        bool AttachDevice(ID3D11Device* device);
        /// Upgrades the DXGI factory before swap-chain creation so Streamline sees creation hooks.
        bool UpgradeFactory(IDXGIFactory2** factory);
        /// Upgrades one newly created swap-chain interface so every Present runs Streamline bookkeeping.
        /// Call immediately after creation and before retaining the interface in presentation resources.
        bool UpgradeSwapChain(IDXGISwapChain1** swapChain);
        /// Returns the SDK's actual allowed internal render extent range for a fixed output and mode.
        bool QuerySettings(sl::DLSSMode mode, uint32_t outputWidth, uint32_t outputHeight, sl::DLSSOptimalSettings& settings);
        /// Gets one unique token shared by separate room/Glass viewport evaluations in this engine frame.
        bool BeginFrame(uint32_t frameIndex);
        /// Executes DLSS on HDR color, native D3D depth, and previous-minus-current nonjittered UV motion.
        /// Constants use unjittered row-major matrices and pixel jitter; set alphaUpscalingEnabled for Glass.
        /// Resources remain valid through the call; caller restores its D3D11 pipeline state afterwards.
        bool Evaluate(uint32_t viewportId, ID3D11DeviceContext* context, const sl::DLSSOptions& options,
            const sl::Constants& constants, ID3D11Texture2D* colorIn, ID3D11Texture2D* colorOut,
            ID3D11Texture2D* depth, ID3D11Texture2D* motion, uint32_t renderWidth, uint32_t renderHeight);
        /// Releases one removed camera's SDK temporal resources without resetting other cameras.
        void ReleaseViewport(uint32_t viewportId);
        /// Returns whether evaluation is supported and initialization has not reported a fatal failure.
        bool IsAvailable() const;
        /// Explains runtime, signature, adapter, driver, or evaluation failure for the native fallback UI.
        const std::string& GetUnavailableReason() const;
        /// Frees all feature histories and shuts down before presentation/device interfaces are destroyed.
        /// Retains the interposer module until destruction so live DXGI proxies can still be released safely.
        void Shutdown();

    private:
        /// Disables further evaluation and records an explicit diagnostic instead of reporting false success.
        bool Fail(const std::string& reason);
        /// Converts an official SDK result to a diagnostic retaining its operation and symbolic error name.
        bool Check(sl::Result result, const char* operation);
        /// Sends SDK diagnostics to the host's redirected streams and debugger without opening a console.
        static void LogMessage(sl::LogType type, const char* message);
    };
}
