#include "win32_application_services.hpp"
#include "user_file_backend.hpp"
#include "user_file_write_backend.hpp"
#include "image_decode_backend.hpp"
#include "win32_ui_services.hpp"
#include "platform/windows/painting/win32_paint_surface_factory.hpp"
#include "CoreInitializationOptions.hpp"
#include <chrono>
#include <stdexcept>
#include <vector>
namespace helengine::windows {
/// Provider declaration order keeps the borrowed writer inside its filesystem worker lifetime.
class Win32ApplicationServices::State {
public:
    /// Owns root-confined, serialized filesystem work.
    WindowsUserFileBackend Files;
    /// Borrows the file worker for coordinated immutable writes and descriptor publication.
    WindowsUserFileWriteBackend Writes;
    /// Owns bounded WIC image decode work.
    WindowsImageDecodeBackend Images;
    /// Owns window metrics and native text responder borrows.
    Win32UiServices Ui;
    /// Owns the D3D11 provider while renderer registrations remain alive.
    Win32PaintSurfaceFactory Painting;
    /// Creates providers without modifying the explicit root's contents.
    State(HWND window, Win32RenderManager2D& renderer2D, Win32RenderManager3D& renderer3D, const std::string& root)
        : Files(root), Writes(Files.WorkerForWrites()), Ui(window), Painting(renderer2D,renderer3D) {}
};
Win32ApplicationServices::Win32ApplicationServices(HWND window, Win32RenderManager2D& renderer2D, Win32RenderManager3D& renderer3D, const std::string& root)
    : Data(std::make_unique<State>(window,renderer2D,renderer3D,root)) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    while(!Data->Painting.IsReady()) {
        if(std::chrono::steady_clock::now()>=deadline) throw std::runtime_error("Windows painting shader preparation timed out.");
        Sleep(1);
    }
}
Win32ApplicationServices::~Win32ApplicationServices() { Data->Ui.CancelActive(); }
void Win32ApplicationServices::Configure(CoreInitializationOptions& options) {
    options.set_UserFileBackend(&Data->Files);
    options.set_UserFileWriteBackend(&Data->Writes);
    options.set_ImageDecodeBackend(&Data->Images);
    options.set_UiEnvironmentBackend(&Data->Ui);
    options.set_TextEntryBackend(&Data->Ui);
    options.set_PaintSurfaceFactory(&Data->Painting);
}
void Win32ApplicationServices::Refresh(bool preferencesChanged) { Data->Ui.Refresh(preferencesChanged); }
std::string Win32ApplicationServices::ReadDocumentRoot() {
    const DWORD count=GetEnvironmentVariableW(L"HELENGINE_USER_DOCUMENTS_ROOT",nullptr,0);
    if(count==0) { if(GetLastError()==ERROR_ENVVAR_NOT_FOUND) return {}; throw std::runtime_error("Cannot read HELENGINE_USER_DOCUMENTS_ROOT."); }
    std::vector<wchar_t> value(count);
    const DWORD written=GetEnvironmentVariableW(L"HELENGINE_USER_DOCUMENTS_ROOT",value.data(),count);
    if(written==0||written>=count) throw std::runtime_error("Document root environment value changed while reading.");
    const int bytes=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(written),nullptr,0,nullptr,nullptr);
    if(bytes<=0) throw std::runtime_error("Document root is not valid Unicode.");
    std::string result(static_cast<std::size_t>(bytes),'\0');
    if(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(written),result.data(),bytes,nullptr,nullptr)!=bytes) throw std::runtime_error("Cannot encode document root.");
    return result;
}
}
