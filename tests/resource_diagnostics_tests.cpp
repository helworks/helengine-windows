#include "platform/windows/runtime/runtime_render_diagnostics.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

/// Rejects a failed opt-in contract without hiding the failing operation.
void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

/// Exercises actual file creation, disabled-state preservation and strict flag parsing without opening windows.
int main(int argc, char** argv) {
    try {
        Require(argc == 2, "Expected an isolated fixture directory.");
        const std::filesystem::path root(argv[1]);
        Require(!std::filesystem::exists(root), "Fixture directory already exists.");
        const auto log = root / "helengine_windows.diagnostics.log";
        using helengine::windows::RuntimeRenderDiagnostics;
        _putenv_s("HELENGINE_RESOURCE_DIAGNOSTICS", "");
        RuntimeRenderDiagnostics::Initialize(root);
        RuntimeRenderDiagnostics::RecordAssetBuild("model", "test", "disabled", 1);
        RuntimeRenderDiagnostics::RecordAssetReleaseRequested("model", "test", "disabled");
        RuntimeRenderDiagnostics::RecordAssetReleaseCompleted("model", "test", "disabled");
        Require(!std::filesystem::exists(root), "Default launch created diagnostic files.");
        _putenv_s("HELENGINE_RESOURCE_DIAGNOSTICS", "1");
        RuntimeRenderDiagnostics::Initialize(root);
        RuntimeRenderDiagnostics::RecordAssetBuild("model", "test", "enabled", 1);
        std::ifstream input(log);
        const std::string contents((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        input.close();
        Require(contents.find("asset.build") != std::string::npos, "Opt-in did not emit a resource event.");
        const auto size = std::filesystem::file_size(log);
        _putenv_s("HELENGINE_RESOURCE_DIAGNOSTICS", "0");
        RuntimeRenderDiagnostics::Initialize(root);
        RuntimeRenderDiagnostics::Reset();
        RuntimeRenderDiagnostics::WriteHostEvent("test", "must not append");
        RuntimeRenderDiagnostics::RecordAssetBuild("model", "test", "disabled", 1);
        Require(std::filesystem::file_size(log) == size, "Disabling truncated or appended the existing log.");
        _putenv_s("HELENGINE_RESOURCE_DIAGNOSTICS", "invalid");
        bool rejected = false;
        try { RuntimeRenderDiagnostics::Initialize(root); } catch (const std::invalid_argument&) { rejected = true; }
        Require(rejected, "Malformed opt-in was silently accepted.");
        _putenv_s("HELENGINE_RESOURCE_DIAGNOSTICS", "");
        std::filesystem::remove(log);
        std::filesystem::remove(root);
        std::cout << "PASS: resource diagnostics default-off, opt-in, disabled preservation and invalid flag.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
