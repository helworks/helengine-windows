#include "platform/windows/win32/win32_frame_harness.hpp"
#include "platform/windows/win32/win32_frame_mailbox.hpp"
#include "platform/windows/win32/win32_application.hpp"
#include "platform/windows/win32/win32_window.hpp"
#if defined(HELENGINE_WINDOWS_DIRECTX11)
#include "platform/windows/directx11/directx11_bootstrap.hpp"
#include "platform/windows/directx11/directx11_pipeline_trace.hpp"
#include "platform/windows/directx11/directx11_back_buffer_capture.hpp"
#else
#if defined(HELENGINE_WINDOWS_VULKAN)
#include "platform/windows/vulkan/win32_vulkan_bootstrap.hpp"
#else
#include "platform/windows/directx9/directx9_bootstrap.hpp"
#endif
#endif

#if __has_include("Core.hpp")
#include "Core.hpp"
#include "Entity.hpp"
#include "ObjectManager.hpp"
#include "Real.hpp"
#include "TextComponent.hpp"
#include "float3.hpp"
#endif
#include <cmath>
#include <iomanip>
#include <intrin.h>
#include <sstream>
#include <stdexcept>

namespace helengine::windows {
    /// <summary>Keep a distinct call site in the PE, independent of the debugger's stop thread.</summary>
    __declspec(noinline) void Win32FrameHarness::ObserveUpdate() {
        UpdatePc = _ReturnAddress();
    }

    namespace {
        /// <summary>Write diagnostics-free replies to the inherited pipe only, including partial writes.</summary>
        void WriteReply(const void* bytes, size_t length) {
            auto data = static_cast<const char*>(bytes);
            while (length) {
                DWORD written = 0;
                const DWORD size = static_cast<DWORD>((std::min)(length, size_t(65536)));
                if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), data, size, &written, nullptr) || !written) {
                    throw std::runtime_error("Frame harness reply pipe closed.");
                }
                data += written;
                length -= written;
            }
        }

        /// <summary>Leave incomplete lines in the pipe so the window message pump stays responsive.</summary>
        bool ReadCommand(std::string& command) {
            HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
            char buffer[128];
            DWORD count = 0;
            if (!PeekNamedPipe(input, buffer, sizeof(buffer), &count, nullptr, nullptr)) {
                if (GetLastError() == ERROR_BROKEN_PIPE) { return false; }
                throw std::runtime_error("Frame harness command pipe failed.");
            }
            command.clear();
            auto end = std::string_view(buffer, count).find('\n');
            if (end == std::string_view::npos) {
                if (count == sizeof(buffer)) { throw std::invalid_argument("Frame harness command too long."); }
                return true;
            }
            if (!ReadFile(input, buffer, static_cast<DWORD>(end + 1), &count, nullptr) || count != end + 1 || !end) {
                throw std::runtime_error("Invalid frame harness command.");
            }
            command.assign(buffer, end);
            return true;
        }

        /// <summary>Forward the exact resolved top-down BGRA pixels, without showing or advancing the player.</summary>
        void SendFrame(const std::vector<uint8_t>& pixels, int width, int height, uint64_t frame) {
            std::string header = "{\"frame\":" + std::to_string(frame) + ",\"width\":" + std::to_string(width)
                + ",\"height\":" + std::to_string(height) + ",\"bytes\":" + std::to_string(pixels.size()) + "}\n";
            WriteReply(header.data(), header.size());
            WriteReply(pixels.data(), pixels.size());
        }

#if __has_include("Core.hpp")
        /// <summary>Quote UTF-8 engine text without letting a multiline label split a protocol reply.</summary>
        void WriteLabel(std::ostream& output, const HeCppString& text) {
            constexpr char hex[] = "0123456789abcdef";
            output << '"';
            for (size_t index = 0; index < text.size(); ++index) {
                const auto byte = static_cast<unsigned char>(text[index]);
                if (byte < 32) {
                    output << "\\u00" << hex[byte >> 4] << hex[byte & 15];
                } else {
                    if (byte == '"' || byte == '\\') { output << '\\'; }
                    output << static_cast<char>(byte);
                }
            }
            output << '"';
        }

        /// <summary>Read registered text components at one paused update boundary, bounded by the pipe line limit.</summary>
        bool InspectLabels(Core* core, uint64_t frame) {
            if (!core || !core->get_ObjectManager()) { return false; }
            auto entities = core->get_ObjectManager()->get_Entities();
            if (!entities) { return false; }
            std::ostringstream output;
            output << std::boolalpha << "{\"frame\":" << frame << ",\"labels\":[";
            bool first = true;
            for (int index = 0; index < entities->get_Count(); ++index) {
                auto entity = (*entities)[index];
                if (!entity || !entity->get_Components()) { continue; }
                auto components = entity->get_Components();
                for (int slot = 0; slot < components->get_Count(); ++slot) {
                    auto label = dynamic_cast<TextComponent*>((*components)[slot]);
                    if (!label) { continue; }
                    if (!first) { output << ','; }
                    first = false;
                    output << "{\"index\":" << index << ",\"id\":" << entity->get_SceneEntityRuntimeId()
                           << ",\"component\":" << slot << ",\"enabled\":" << entity->get_IsHierarchyEnabled()
                           << ",\"text\":";
                    const auto text = label->get_Text();
                    if (text.size() > 65532) { return false; }
                    if (text.is_null()) { output << "null"; }
                    else { WriteLabel(output, text); }
                    output << '}';
                    if (output.tellp() > 65532) { return false; }
                }
            }
            output << "]}\n";
            const auto line = output.str();
            WriteReply(line.data(), line.size());
            return true;
        }

        /// <summary>Inspect a live entity or edit its position through the engine setter, never a process address.</summary>
        bool InspectEntity(Core* core, uint64_t frame, bool edit, std::istringstream& args) {
            int index;
            if (!core || !core->get_ObjectManager() || !(args >> index)) { return false; }
            auto entities = core->get_ObjectManager()->get_Entities();
            if (!entities || index < 0 || index >= entities->get_Count()) { return false; }
            auto entity = (*entities)[index];
            if (!entity) { return false; }
            if (edit) {
                float x, y, z;
                if (!(args >> x >> y >> z) || !args.eof() || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                    return false;
                }
                entity->set_Position(float3(Real::FromDouble(x), Real::FromDouble(y), Real::FromDouble(z)));
            } else if (!args.eof()) {
                return false;
            }
            auto position = entity->get_Position();
            std::ostringstream reply;
            reply << std::setprecision(9) << "{\"frame\":" << frame << ",\"index\":" << index
                  << ",\"entities\":" << entities->get_Count() << ",\"id\":" << entity->get_SceneEntityRuntimeId()
                  << ",\"position\":[" << position.X.ToSingle() << ',' << position.Y.ToSingle()
                  << ',' << position.Z.ToSingle() << "]}\n";
            const auto line = reply.str();
            WriteReply(line.data(), line.size());
            return true;
        }
#endif
    }

    /// <summary>Apply commands at update boundaries. A step reply always follows its final successful draw.</summary>
    void Win32Application::RunFrameHarness() {
        Win32FrameMailbox mailbox;
        Win32FrameHarness::ObserveUpdates = mailbox.Enabled();
        uint64_t frame = 0;
        bool paused = true;
        std::string command;
        while (PumpMessages() && ReadCommand(command)) {
            if (command.empty() && paused) {
                Sleep(5);
                continue;
            }
            if (IsWindowVisible(MainWindow->GetHandle())) {
                throw std::runtime_error("Frame harness lost the hidden render target.");
            }

            std::istringstream args(command);
            std::string op;
            args >> op;
            int count = 0, key, x, y, button;
#if defined(HELENGINE_WINDOWS_DIRECTX11)
            std::unique_ptr<DirectX11PipelineTrace> trace;
#endif
            if (command.empty()) {
                count = 1;
            } else if (command == "quit") {
                return;
            } else if (command == "pause" || command == "resume") {
                paused = command == "pause";
            } else if (command == "frame" && frame > 0) {
                int width, height;
                auto pixels = ReadCurrentFrame(width, height);
                SendFrame(pixels, width, height, frame);
                continue;
#if __has_include("Core.hpp")
            } else if (command == "gpu" && paused && IsStartupSceneReady() && IsRenderedOutputReady()) {
#if defined(HELENGINE_WINDOWS_DIRECTX11)
                try {
                    trace = std::make_unique<DirectX11PipelineTrace>(*Bootstrap);
                } catch (const std::runtime_error&) {
                    constexpr std::string_view error = "{\"error\":\"D3D11 counters unavailable\"}\n";
                    WriteReply(error.data(), error.size());
                    continue;
                }
                count = 1;
#else
                constexpr std::string_view error = "{\"error\":\"D3D11 counters unavailable on this renderer\"}\n";
                WriteReply(error.data(), error.size());
                continue;
#endif
            } else if (command == "labels" && paused && IsStartupSceneReady() && InspectLabels(EngineCore, frame)) {
                continue;
            } else if ((op == "entity" || op == "position") && paused && IsStartupSceneReady() &&
                       InspectEntity(EngineCore, frame, op == "position", args)) {
                continue;
#endif
            } else if ((op == "step" || op == "ready") && paused && (args >> count) && args.eof() && count > 0 && count <= 10000) {
                if (op == "ready" && IsStartupSceneReady() && IsRenderedOutputReady()) { count = 0; }
            } else if ((op == "down" || op == "up") && (args >> key) && args.eof() && key > 0 && key < 256) {
                if (op == "down") { Win32FrameHarness::HeldKeys.insert(key); }
                else { Win32FrameHarness::HeldKeys.erase(key); }
            } else if (op == "pointer" && (args >> x >> y >> button) && args.eof() && (button == 0 || button == 1) &&
                       x >= 0 && x < Bootstrap->GetWidth() && y >= 0 && y < Bootstrap->GetHeight()) {
                Win32FrameHarness::X = x;
                Win32FrameHarness::Y = y;
                Win32FrameHarness::Down = button != 0;
            } else if (command != "state") {
                constexpr std::string_view error = "{\"error\":\"invalid command or player state\"}\n";
                WriteReply(error.data(), error.size());
                continue;
            }

            for (int index = 0; index < count; ++index) {
                if (index && (!PumpMessages() || !PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, nullptr, nullptr))) {
                    return;
                }
                Win32FrameHarness::UpdatePc = nullptr;
#if defined(HELENGINE_WINDOWS_DIRECTX11)
                RenderFrame(trace.get());
#else
                RenderFrame();
#endif
                ++frame;
#if __has_include("Core.hpp")
                if (mailbox.Enabled()) {
                    if (!EngineCore || !Win32FrameHarness::UpdatePc) {
                        throw std::runtime_error("Missing update witness for frame publication.");
                    }
                    int width, height;
                    auto pixels = ReadCurrentFrame(width, height);
                    mailbox.Publish(pixels, width, height, frame, EngineCore->get_TotalElapsedSeconds(), Win32FrameHarness::UpdatePc);
                }
#endif
                if (op == "ready" && IsStartupSceneReady() && IsRenderedOutputReady()) { break; }
            }
            if (command.empty()) { continue; }

            std::ostringstream reply;
            reply << std::boolalpha << "{\"frame\":" << frame << ",\"paused\":" << paused
                  << ",\"width\":" << Bootstrap->GetWidth() << ",\"height\":" << Bootstrap->GetHeight()
                  << ",\"ready\":" << IsStartupSceneReady() << ",\"rendered\":" << IsRenderedOutputReady()
                  << ",\"scenes\":" << std::quoted(BuildTrackedLoadedSceneIds())
                  << ",\"pointer\":[" << Win32FrameHarness::X << ',' << Win32FrameHarness::Y << ',' << Win32FrameHarness::Down
                  << "],\"keys\":[";
            bool first = true;
            for (int held : Win32FrameHarness::HeldKeys) {
                if (!first) { reply << ','; }
                reply << held;
                first = false;
            }
            reply << ']';
#if defined(HELENGINE_WINDOWS_DIRECTX11)
            if (trace) {
                reply << ",\"gpu\":";
                trace->WriteJson(*Bootstrap, reply);
            }
#endif
            reply << "}\n";
            const auto line = reply.str();
            WriteReply(line.data(), line.size());
        }
    }
}
