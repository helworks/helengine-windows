#include "platform/windows/services/win32_ui_services.hpp"
#if __has_include("IUiEnvironmentBackend.hpp") && __has_include("ITextEntryBackend.hpp")
#include "platform/windows/services/win32_text_entry_session.hpp"
#include "platform/windows/services/win32_ui_text_utils.hpp"
#include <stdexcept>

namespace helengine::windows {
/// Retains per-window environment facts without holding generated controls or owning their sessions.
class Win32UiServices::State final {
public:
    /// Binds all native calls to this live HWND and its creating thread.
    HWND Window = nullptr;
    /// Borrows the caller-owned session only while it is active.
    Win32TextEntrySession* Active = nullptr;
    /// Records cached client pixels and DPI independently from reference-canvas layout.
    int Width = -1, Height = -1;
    /// Records monitor DPI and Windows accessibility text-size percentage.
    UINT Dpi = 96;
    DWORD TextScale = 100;
    /// Tracks general environment changes separately from foreground transitions.
    int32_t Revision = 0, ForegroundRevision = 0;
    /// Retains system appearance and motion preferences.
    bool Dark = false, Reduced = false, Foreground = false;
    /// Caches the category string so generated getters do not allocate each frame.
    HeCppString Category;
};
Win32UiServices::Win32UiServices(HWND window) : Data(std::make_unique<State>()) {
    Win32UiTextUtils::CheckThread(window);
    Data->Window = window;
    Refresh(true);
}
Win32UiServices::~Win32UiServices() { CancelActive(); }
ITextEntrySession* Win32UiServices::Begin(HeCppString text, int32_t start, int32_t length, int32_t maximum) {
    Win32UiTextUtils::CheckThread(Data->Window);
    CancelActive();
    auto session = std::make_unique<Win32TextEntrySession>(*this, Data->Window, text, start, length, maximum);
    Data->Active = session.get();
    return session.release();
}
void Win32UiServices::CancelActive() {
    if (Data->Active) Data->Active->Cancel();
}
void Win32UiServices::Detach(Win32TextEntrySession* session) {
    if (Data->Active == session) Data->Active = nullptr;
}
void Win32UiServices::Refresh(bool preferencesChanged) {
    auto& state = *Data;
    Win32UiTextUtils::CheckThread(state.Window);
    RECT client{};
    if (!GetClientRect(state.Window, &client)) throw std::runtime_error("Cannot read Windows UI client dimensions.");
    UINT dpi = GetDpiForWindow(state.Window);
    if (dpi == 0 || dpi > 6144) throw std::runtime_error("Windows UI returned invalid monitor DPI.");
    const bool foreground = GetAncestor(GetForegroundWindow(), GA_ROOT) == GetAncestor(state.Window, GA_ROOT);
    DWORD light = state.Dark ? 0 : 1;
    BOOL animation = state.Reduced ? FALSE : TRUE;
    DWORD textScale = state.TextScale;
    if (preferencesChanged || (foreground && !state.Foreground)) {
        light = 1;
        DWORD bytes = sizeof(light);
        LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &bytes);
        if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND && status != ERROR_PATH_NOT_FOUND)
            throw std::runtime_error("Cannot read the Windows application appearance preference.");
        if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animation, 0)) throw std::runtime_error("Cannot read Windows reduced-motion preference.");
        Win32UiTextUtils::RefreshTextScale();
        textScale = Win32UiTextUtils::TextScalePercent();
    }
    if (foreground && !state.Foreground) Win32UiTextUtils::Bump(state.ForegroundRevision);
    if (!foreground && state.Foreground) CancelActive();
    state.Foreground = foreground;
    const int width = client.right - client.left, height = client.bottom - client.top;
    const bool dark = light == 0, reduced = animation == FALSE;
    if (width != state.Width || height != state.Height || dpi != state.Dpi || textScale != state.TextScale || dark != state.Dark || reduced != state.Reduced) {
        state.Width = width; state.Height = height; state.Dpi = dpi;
        state.TextScale = textScale; state.Dark = dark; state.Reduced = reduced;
        state.Category = std::string("windows-text-scale-") + std::to_string(textScale);
        Win32UiTextUtils::Bump(state.Revision);
    }
}
int32_t Win32UiServices::get_Revision() { return Data->Revision; }
int32_t Win32UiServices::get_ForegroundRevision() { return Data->ForegroundRevision; }
float2 Win32UiServices::get_LogicalSize() { return float2(Data->Width * 96.f / Data->Dpi, Data->Height * 96.f / Data->Dpi); }
float Win32UiServices::get_DrawableScale() { return Data->Dpi / 96.f; }
float4 Win32UiServices::get_SafeAreaInsets() { return float4(0, 0, 0, 0); }
bool Win32UiServices::get_DarkAppearance() { return Data->Dark; }
bool Win32UiServices::get_ReducedMotion() { return Data->Reduced; }
float4 Win32UiServices::get_KeyboardOcclusion() { return float4(0, 0, 0, 0); }
HeCppString Win32UiServices::get_ContentSizeCategory() { return Data->Category; }
}
#endif
