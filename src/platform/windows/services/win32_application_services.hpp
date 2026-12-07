#pragma once
#include <Windows.h>
#include <memory>
#include <string>
class CoreInitializationOptions;
namespace helengine::windows {
class Win32RenderManager2D;
class Win32RenderManager3D;
/// Owns opt-in native application services until the borrowing Core and its scene resources retire.
class Win32ApplicationServices final {
    /// Hides generated-interface storage from the platform host header.
    class State;
    /// Owns the workers, environment and same-device painting provider.
    std::unique_ptr<State> Data;
public:
    /// Creates application providers for one window and explicit document root; never selects personal Documents.
    Win32ApplicationServices(HWND window, Win32RenderManager2D& renderer2D, Win32RenderManager3D& renderer3D, const std::string& root);
    /// Cancels responders and joins asynchronous providers while window and GPU owners remain live.
    ~Win32ApplicationServices();
    /// Binds borrowed providers before Core.Initialize constructs its generic service facades.
    void Configure(CoreInitializationOptions& options);
    /// Refreshes client facts every update and OS preferences only after a coalesced settings notification.
    void Refresh(bool preferencesChanged);
    /// Reads the explicitly configured native document root as strict UTF-8; empty disables application services.
    static std::string ReadDocumentRoot();
};
}
