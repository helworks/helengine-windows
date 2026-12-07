#include "platform/windows/directx11/directx11_dlss.hpp"

#include <filesystem>
#include <iostream>
#include <limits>
#include <sl_helpers.h>
#include <sl_security.h>
#include <wrl/client.h>

namespace helengine::windows {
    DirectX11Dlss::~DirectX11Dlss() {
        Shutdown();
        if (Module) {
            FreeLibrary(Module);
            Module = nullptr;
        }
    }

    bool DirectX11Dlss::InitializeBeforeDevice() {
        if (Initialized) {
            return true;
        }
        std::wstring executable(32768, L'\0');
        const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
        if (length == 0 || length >= executable.size()) {
            return Fail("Cannot determine the executable directory for signed Streamline dependencies.");
        }
        executable.resize(length);
        PluginDirectory = (std::filesystem::path(executable).parent_path() / L"streamline").wstring();
        const auto interposerPath = (std::filesystem::path(PluginDirectory) / L"sl.interposer.dll").wstring();
        if (!std::filesystem::exists(interposerPath)) {
            return Fail("Optional Streamline 2.14.16 runtime is not packaged beside this executable.");
        }
        if (!sl::security::verifyEmbeddedSignature(interposerPath.c_str())) {
            return Fail("The Streamline interposer failed NVIDIA's embedded signature validation.");
        }
        if (!Module) {
            Module = LoadLibraryExW(interposerPath.c_str(), nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
        if (!Module) {
            return Fail("Cannot load the signed Streamline interposer (Win32 " + std::to_string(GetLastError()) + ").");
        }
        Init = reinterpret_cast<PFun_slInit*>(GetProcAddress(Module, "slInit"));
        Stop = reinterpret_cast<PFun_slShutdown*>(GetProcAddress(Module, "slShutdown"));
        IsFeatureSupported = reinterpret_cast<PFun_slIsFeatureSupported*>(GetProcAddress(Module, "slIsFeatureSupported"));
        SetDevice = reinterpret_cast<PFun_slSetD3DDevice*>(GetProcAddress(Module, "slSetD3DDevice"));
        GetNativeInterface = reinterpret_cast<PFun_slGetNativeInterface*>(GetProcAddress(Module, "slGetNativeInterface"));
        UpgradeInterface = reinterpret_cast<PFun_slUpgradeInterface*>(GetProcAddress(Module, "slUpgradeInterface"));
        GetNewFrameToken = reinterpret_cast<PFun_slGetNewFrameToken*>(GetProcAddress(Module, "slGetNewFrameToken"));
        SetConstants = reinterpret_cast<PFun_slSetConstants*>(GetProcAddress(Module, "slSetConstants"));
        EvaluateFeature = reinterpret_cast<PFun_slEvaluateFeature*>(GetProcAddress(Module, "slEvaluateFeature"));
        FreeResources = reinterpret_cast<PFun_slFreeResources*>(GetProcAddress(Module, "slFreeResources"));
        GetFeatureFunction = reinterpret_cast<PFun_slGetFeatureFunction*>(GetProcAddress(Module, "slGetFeatureFunction"));
        if (!Init || !Stop || !IsFeatureSupported || !SetDevice || !UpgradeInterface || !GetNativeInterface || !GetNewFrameToken ||
            !SetConstants || !EvaluateFeature || !FreeResources || !GetFeatureFunction) {
            Shutdown();
            return Fail("The Streamline interposer lacks required official SDK 2.14.16 entry points.");
        }
        const sl::Feature features[] = {sl::kFeatureDLSS};
        const wchar_t* paths[] = {PluginDirectory.c_str()};
        sl::Preferences preferences{};
        preferences.showConsole = false;
        preferences.logLevel = sl::LogLevel::eOff;
        preferences.pathsToPlugins = paths;
        preferences.numPathsToPlugins = 1;
        preferences.pathToLogsAndData = nullptr;
        preferences.logMessageCallback = &LogMessage;
        preferences.flags = sl::PreferenceFlags::eUseManualHooking | sl::PreferenceFlags::eDisableCLStateTracking |
            sl::PreferenceFlags::eDisableDebugText | sl::PreferenceFlags::eUseFrameBasedResourceTagging;
        preferences.featuresToLoad = features;
        preferences.numFeaturesToLoad = 1;
        preferences.renderAPI = sl::RenderAPI::eD3D11;
        preferences.engine = sl::EngineType::eCustom;
        preferences.engineVersion = "helengine-1.0";
        // A project GUID identifies this custom-engine integration; it is not an NVIDIA-issued application ID.
        preferences.projectId = "397c6819-364c-4b79-9e2c-734f169c6db0";
        if (!Check(Init(preferences, sl::kSDKVersion), "slInit")) {
            Shutdown();
            return false;
        }
        Initialized = true;
        UnavailableReason = "Streamline initialized; the D3D11 adapter has not been checked.";
        LogMessage(sl::LogType::eInfo, "Streamline 2.14.16 initialized for DLSS Super Resolution only; OTA and Frame Generation disabled.");
        return true;
    }

    bool DirectX11Dlss::AttachDevice(ID3D11Device* device) {
        if (!Initialized) {
            return false;
        }
        if (!device) {
            return Fail("DLSS device attachment requires a valid D3D11 device.");
        }
        if (Device) {
            if (Device != device) {
                return Fail("Streamline is already attached to a different D3D11 device; shut it down before device recreation.");
            }
            return Available;
        }
        Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC description{};
        if (FAILED(device->QueryInterface(IID_PPV_ARGS(dxgiDevice.GetAddressOf()))) ||
            FAILED(dxgiDevice->GetAdapter(adapter.GetAddressOf())) || FAILED(adapter->GetDesc(&description))) {
            return Fail("Cannot identify the D3D11 adapter LUID for DLSS capability validation.");
        }
        sl::AdapterInfo adapterInfo{};
        adapterInfo.deviceLUID = reinterpret_cast<uint8_t*>(&description.AdapterLuid);
        adapterInfo.deviceLUIDSizeInBytes = sizeof(description.AdapterLuid);
        if (!Check(IsFeatureSupported(sl::kFeatureDLSS, adapterInfo), "slIsFeatureSupported(DLSS, adapter)")) {
            return false;
        }
        if (!Check(SetDevice(device), "slSetD3DDevice")) {
            return false;
        }
        Device = device;
        void* function = nullptr;
        if (!Check(GetFeatureFunction(sl::kFeatureDLSS, "slDLSSGetOptimalSettings", function), "slDLSSGetOptimalSettings import")) {
            return false;
        }
        GetOptimalSettings = reinterpret_cast<PFun_slDLSSGetOptimalSettings*>(function);
        function = nullptr;
        if (!Check(GetFeatureFunction(sl::kFeatureDLSS, "slDLSSSetOptions", function), "slDLSSSetOptions import")) {
            return false;
        }
        SetOptions = reinterpret_cast<PFun_slDLSSSetOptions*>(function);
        if (!GetOptimalSettings || !SetOptions) {
            return Fail("The DLSS plugin did not return its required official evaluation functions.");
        }
        Available = true;
        UnavailableReason.clear();
        LogMessage(sl::LogType::eInfo, "DLSS Super Resolution is available on the renderer's D3D11 adapter.");
        return true;
    }

    bool DirectX11Dlss::UpgradeFactory(IDXGIFactory2** factory) {
        if (!Available) {
            return false;
        }
        if (!factory || !*factory) {
            return Fail("Streamline factory upgrade requires a valid DXGI factory before swap-chain creation.");
        }
        void* upgraded = *factory;
        if (!Check(UpgradeInterface(&upgraded), "slUpgradeInterface(DXGI factory)")) {
            return false;
        }
        *factory = static_cast<IDXGIFactory2*>(upgraded);
        return true;
    }

    bool DirectX11Dlss::UpgradeSwapChain(IDXGISwapChain1** swapChain) {
        if (!Available) {
            return false;
        }
        if (!swapChain || !*swapChain) {
            return Fail("Streamline swap-chain upgrade requires a valid newly created DXGI swap chain.");
        }
        // HWND creation through an upgraded factory already wraps the swap chain; composition creation does not.
        // Compare canonical COM identities through the public SDK API before requesting a new proxy.
        void* nativePointer = nullptr;
        if (!Check(GetNativeInterface(*swapChain, &nativePointer), "slGetNativeInterface(swap chain)")) return false;
        Microsoft::WRL::ComPtr<IUnknown> native;
        native.Attach(static_cast<IUnknown*>(nativePointer));
        Microsoft::WRL::ComPtr<IUnknown> nativeIdentity, suppliedIdentity;
        if (!native || FAILED(native.As(&nativeIdentity)) || FAILED((*swapChain)->QueryInterface(IID_PPV_ARGS(suppliedIdentity.GetAddressOf()))))
            return Fail("Cannot compare native and supplied swap-chain COM identities.");
        if (nativeIdentity.Get() != suppliedIdentity.Get()) return true;
        void* upgraded = *swapChain;
        if (!Check(UpgradeInterface(&upgraded), "slUpgradeInterface(swap chain)")) {
            return false;
        }
        *swapChain = static_cast<IDXGISwapChain1*>(upgraded);
        return true;
    }

    bool DirectX11Dlss::QuerySettings(sl::DLSSMode mode, uint32_t outputWidth, uint32_t outputHeight,
        sl::DLSSOptimalSettings& settings) {
        if (!Available) {
            return false;
        }
        if (outputWidth == 0 || outputHeight == 0 || mode == sl::DLSSMode::eOff || mode >= sl::DLSSMode::eCount) {
            return Fail("DLSS optimal settings require a nonzero output extent and an enabled SDK mode.");
        }
        sl::DLSSOptions options{};
        options.mode = mode;
        options.outputWidth = outputWidth;
        options.outputHeight = outputHeight;
        if (!Check(GetOptimalSettings(options, settings), "slDLSSGetOptimalSettings")) {
            return false;
        }
        if (settings.renderWidthMin == 0 || settings.renderHeightMin == 0 ||
            settings.renderWidthMax < settings.renderWidthMin || settings.renderHeightMax < settings.renderHeightMin ||
            settings.optimalRenderWidth < settings.renderWidthMin || settings.optimalRenderWidth > settings.renderWidthMax ||
            settings.optimalRenderHeight < settings.renderHeightMin || settings.optimalRenderHeight > settings.renderHeightMax) {
            return Fail("DLSS returned an invalid optimal/minimum/maximum render extent range.");
        }
        return true;
    }

    bool DirectX11Dlss::BeginFrame(uint32_t frameIndex) {
        if (!Available) {
            return false;
        }
        if (Frame && FrameIndex == frameIndex) {
            return true;
        }
        Frame = nullptr;
        if (!Check(GetNewFrameToken(Frame, &frameIndex), "slGetNewFrameToken")) {
            return false;
        }
        if (!Frame) {
            return Fail("Streamline returned a null frame token after successful token allocation.");
        }
        FrameIndex = frameIndex;
        return true;
    }

    bool DirectX11Dlss::Evaluate(uint32_t viewportId, ID3D11DeviceContext* context, const sl::DLSSOptions& options,
        const sl::Constants& constants, ID3D11Texture2D* colorIn, ID3D11Texture2D* colorOut,
        ID3D11Texture2D* depth, ID3D11Texture2D* motion, uint32_t renderWidth, uint32_t renderHeight) {
        if (!Available) {
            return false;
        }
        if (!Frame || !context || !colorIn || !colorOut || !depth || !motion || renderWidth == 0 || renderHeight == 0) {
            return Fail("DLSS evaluation requires a current frame token, context, all four textures and nonzero input extent.");
        }
        if (options.mode == sl::DLSSMode::eOff || options.outputWidth == 0 || options.outputHeight == 0 || colorIn == colorOut) {
            return Fail("DLSS evaluation requires an enabled mode, fixed output extent and distinct input/output color textures.");
        }
        D3D11_TEXTURE2D_DESC inputDescription{}, outputDescription{}, depthDescription{}, motionDescription{};
        colorIn->GetDesc(&inputDescription);
        colorOut->GetDesc(&outputDescription);
        depth->GetDesc(&depthDescription);
        motion->GetDesc(&motionDescription);
        if (renderWidth > inputDescription.Width || renderHeight > inputDescription.Height ||
            renderWidth > depthDescription.Width || renderHeight > depthDescription.Height ||
            renderWidth > motionDescription.Width || renderHeight > motionDescription.Height ||
            options.outputWidth > outputDescription.Width || options.outputHeight > outputDescription.Height ||
            inputDescription.SampleDesc.Count != 1 || outputDescription.SampleDesc.Count != 1 ||
            depthDescription.SampleDesc.Count != 1 || motionDescription.SampleDesc.Count != 1 ||
            (outputDescription.BindFlags & D3D11_BIND_UNORDERED_ACCESS) == 0) {
            return Fail("DLSS textures must be single-sample, contain their tagged extents, and provide UAV output binding.");
        }
        const auto previousMode = ViewportModes.find(viewportId);
        if (previousMode != ViewportModes.end() && previousMode->second != options.mode) {
            // SDK feature resources must outlive pending GPU commands before model replacement.
            D3D11_QUERY_DESC description{D3D11_QUERY_EVENT, 0};
            ID3D11Query* completion = nullptr;
            HRESULT result = Device->CreateQuery(&description, &completion);
            if (FAILED(result)) return Fail("Cannot create DLSS mode transition completion query: " + std::to_string(result));
            context->End(completion);
            context->Flush();
            do {
                result = context->GetData(completion, nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if (result == S_FALSE) Sleep(0);
            } while (result == S_FALSE);
            completion->Release();
            if (FAILED(result)) return Fail("Cannot complete DLSS mode transition GPU work: " + std::to_string(result));
            ReleaseViewport(viewportId);
            if (!Available) return false;
        }
        ViewportModes[viewportId] = options.mode;
        const sl::ViewportHandle viewport(viewportId);
        Viewports.insert(viewportId);
        if (!Check(SetOptions(viewport, options), "slDLSSSetOptions") ||
            !Check(SetConstants(constants, *Frame, viewport), "slSetConstants")) {
            return false;
        }
        const sl::Extent inputExtent{0, 0, renderWidth, renderHeight};
        const sl::Extent outputExtent{0, 0, options.outputWidth, options.outputHeight};
        sl::Resource inputResource(sl::ResourceType::eTex2d, colorIn);
        sl::Resource outputResource(sl::ResourceType::eTex2d, colorOut);
        sl::Resource depthResource(sl::ResourceType::eTex2d, depth);
        sl::Resource motionResource(sl::ResourceType::eTex2d, motion);
        sl::ResourceTag inputTag(&inputResource, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &inputExtent);
        sl::ResourceTag outputTag(&outputResource, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &outputExtent);
        sl::ResourceTag depthTag(&depthResource, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilEvaluate, &inputExtent);
        sl::ResourceTag motionTag(&motionResource, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilEvaluate, &inputExtent);
        const sl::BaseStructure* inputs[] = {&viewport, &inputTag, &outputTag, &depthTag, &motionTag};
        return Check(EvaluateFeature(sl::kFeatureDLSS, *Frame, inputs, static_cast<uint32_t>(std::size(inputs)), context),
            "slEvaluateFeature(DLSS)");
    }

    void DirectX11Dlss::ReleaseViewport(uint32_t viewportId) {
        const auto found = Viewports.find(viewportId);
        if (found == Viewports.end()) {
            return;
        }
        if (Initialized && FreeResources) {
            Check(FreeResources(sl::kFeatureDLSS, sl::ViewportHandle(viewportId)), "slFreeResources(DLSS viewport)");
        }
        ViewportModes.erase(viewportId);
        Viewports.erase(found);
    }

    bool DirectX11Dlss::IsAvailable() const {
        return Available;
    }

    const std::string& DirectX11Dlss::GetUnavailableReason() const {
        return UnavailableReason;
    }

    void DirectX11Dlss::Shutdown() {
        while (!Viewports.empty()) {
            ReleaseViewport(*Viewports.begin());
        }
        if (Initialized && Stop) {
            Check(Stop(), "slShutdown");
        }
        Initialized = false;
        Available = false;
        Device = nullptr;
        Frame = nullptr;
        GetOptimalSettings = nullptr;
        SetOptions = nullptr;
        Init = nullptr;
        Stop = nullptr;
        IsFeatureSupported = nullptr;
        SetDevice = nullptr;
        UpgradeInterface = nullptr;
        GetNativeInterface = nullptr;
        GetNewFrameToken = nullptr;
        SetConstants = nullptr;
        EvaluateFeature = nullptr;
        FreeResources = nullptr;
        GetFeatureFunction = nullptr;
    }

    bool DirectX11Dlss::Fail(const std::string& reason) {
        Available = false;
        UnavailableReason = reason;
        LogMessage(sl::LogType::eError, reason.c_str());
        return false;
    }

    bool DirectX11Dlss::Check(sl::Result result, const char* operation) {
        if (result == sl::Result::eOk) {
            return true;
        }
        return Fail(std::string(operation) + " failed: " + sl::getResultAsStr(result) + ". Native rendering remains available.");
    }

    void DirectX11Dlss::LogMessage(sl::LogType type, const char* message) {
        const std::string line = std::string("[DLSS ") + (type == sl::LogType::eError ? "error" :
            type == sl::LogType::eWarn ? "warning" : "info") + "] " + (message ? message : "") + "\n";
        OutputDebugStringA(line.c_str());
        std::clog << line;
    }
}
