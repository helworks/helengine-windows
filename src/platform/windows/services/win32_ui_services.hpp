#pragma once
#if __has_include("IUiEnvironmentBackend.hpp") && __has_include("ITextEntryBackend.hpp")
#include <Windows.h>
#include <memory>
#include "IUiEnvironmentBackend.hpp"
#include "ITextEntryBackend.hpp"
#include "float2.hpp"
#include "float4.hpp"

namespace helengine::windows {
class Win32TextEntrySession;
/// Host-owned Win32 environment and native text responder; generated controls retain presentation and layout.
class Win32UiServices final : public ::IUiEnvironmentBackend, public ::ITextEntryBackend {
    /// Stores window facts and the currently borrowed caller-owned text session.
    class State;
    /// Owns cached native facts independently from generated control lifetimes.
    std::unique_ptr<State> Data;
public:
    /// Binds UI facts and responder creation to one live native host window.
    explicit Win32UiServices(HWND window);
    /// Cancels the active borrow before the host destroys its native window.
    ~Win32UiServices() override;
    /// Creates a caller-owned, single-line Win32 EDIT responder with full native editing behavior.
    ::ITextEntrySession* Begin(HeCppString text, int32_t start, int32_t length, int32_t maximum) override;
    /// Ends current text entry when the host loses focus or shuts down.
    void CancelActive() override;
    /// Updates DPI, geometry and focus each frame; refreshes preferences on notification or foreground return.
    void Refresh(bool preferencesChanged = false);
    /// Releases a borrow only if the disposing session still owns the active responder.
    void Detach(Win32TextEntrySession* session);
    /// Gets a change revision for cached layout-affecting environment facts.
    int32_t get_Revision() override;
    /// Gets a separate revision for transitions back into the foreground.
    int32_t get_ForegroundRevision() override;
    /// Gets native client dimensions in 96-DPI logical points.
    ::float2 get_LogicalSize() override;
    /// Gets physical pixels per logical point for the host monitor.
    float get_DrawableScale() override;
    /// Gets zero desktop client safe-area insets; non-client chrome is outside the view.
    ::float4 get_SafeAreaInsets() override;
    /// Gets the current Windows application appearance preference.
    bool get_DarkAppearance() override;
    /// Gets the Windows client-area animation accessibility preference.
    bool get_ReducedMotion() override;
    /// Gets no occlusion for the desktop hardware-keyboard responder.
    ::float4 get_KeyboardOcclusion() override;
    /// Gets a stable category identifying the native desktop text size preference.
    HeCppString get_ContentSizeCategory() override;
};
}
#endif
