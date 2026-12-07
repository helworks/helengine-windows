#pragma once
#include <Windows.h>
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <stdexcept>

namespace helengine::windows {
    /// <summary>Preserves inherited protocol stdout while routing all CRT diagnostics to inherited stderr.</summary>
    class Win32BinaryStdio {
        /// <summary>Owns the protocol output handle independently of CRT redirection.</summary>
        HANDLE ProtocolOutput = nullptr;
        /// <summary>Retains stdin independently from GUI CRT descriptor initialization.</summary>
        HANDLE ProtocolInput = nullptr;
    public:
        /// <summary>Starts without taking ownership of any process standard handle.</summary>
        Win32BinaryStdio() = default;
        /// <summary>Prevents duplicate ownership of the retained protocol handle.</summary>
        Win32BinaryStdio(const Win32BinaryStdio&) = delete;
        /// <summary>Prevents replacing ownership through a shallow assignment.</summary>
        Win32BinaryStdio& operator=(const Win32BinaryStdio&) = delete;
        /// <summary>Releases the retained output only after the application has disposed its engine components.</summary>
        ~Win32BinaryStdio() { if (ProtocolOutput != nullptr) { CloseHandle(ProtocolOutput); } if (ProtocolInput != nullptr) { CloseHandle(ProtocolInput); } }

        /// <summary>Enables binary-protocol-safe diagnostics only for a launcher that explicitly supplies all three pipe handles.</summary>
        bool Initialize() {
            wchar_t enabled[2]{};
            if (GetEnvironmentVariableW(L"HELENGINE_BINARY_STDIO", enabled, 2) != 1 || enabled[0] != L'1') { return false; }
            if (ProtocolOutput != nullptr) { throw std::runtime_error("Binary stdio was initialized twice."); }
            HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
            HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
            HANDLE error = GetStdHandle(STD_ERROR_HANDLE);
            if (GetFileType(input) != FILE_TYPE_PIPE || GetFileType(output) != FILE_TYPE_PIPE || GetFileType(error) != FILE_TYPE_PIPE) {
                throw std::runtime_error("Binary stdio requires inherited stdin, stdout and stderr pipes.");
            }
            if (!DuplicateHandle(GetCurrentProcess(), input, GetCurrentProcess(), &ProtocolInput, 0, FALSE, DUPLICATE_SAME_ACCESS)) { throw std::runtime_error("Cannot retain binary stdin."); }
            HANDLE diagnostics = nullptr;
            if (!DuplicateHandle(GetCurrentProcess(), output, GetCurrentProcess(), &ProtocolOutput, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
                throw std::runtime_error("Cannot retain binary stdout.");
            }
            if (!DuplicateHandle(GetCurrentProcess(), error, GetCurrentProcess(), &diagnostics, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
                throw std::runtime_error("Cannot retain diagnostic stderr.");
            }
            const int descriptor = _open_osfhandle(reinterpret_cast<intptr_t>(diagnostics), _O_WRONLY | _O_BINARY);
            if (descriptor == -1) { CloseHandle(diagnostics); throw std::runtime_error("Cannot bind inherited stderr to the CRT."); }
            FILE* stream = nullptr;
            // A GUI subsystem may start with invalid CRT descriptors despite valid STARTUPINFO handles.
            // Opening NUL initializes those descriptors before they are replaced by the diagnostic pipe.
            if (freopen_s(&stream, "NUL", "w", stdout) != 0 || freopen_s(&stream, "NUL", "w", stderr) != 0 ||
                _dup2(descriptor, _fileno(stderr)) != 0 || _dup2(descriptor, _fileno(stdout)) != 0) {
                _close(descriptor); throw std::runtime_error("Cannot route CRT diagnostics to inherited stderr.");
            }
            _close(descriptor);
            if (!SetStdHandle(STD_INPUT_HANDLE, ProtocolInput) || !SetStdHandle(STD_OUTPUT_HANDLE, ProtocolOutput) ||
                !SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stderr))))) {
                throw std::runtime_error("Cannot restore protocol-safe Windows standard handles.");
            }
            return true;
        }
    };
}
