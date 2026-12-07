#pragma once
#include <Windows.h>
#include <climits>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace helengine::windows {
/// Converts validated, bounded engine UTF-8 and Win32 UTF-16 without replacement characters.
class Win32UiTextUtils final {
public:
    /// Decodes a complete UTF-8 value, rejecting malformed input and oversized native strings.
    static std::wstring Decode(const std::string& value, int maximum = 16384) {
        if (value.size() > 65536) throw std::length_error("Windows UI text exceeds its UTF-8 byte bound.");
        if (value.empty()) return {};
        int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
        if (count <= 0) throw std::invalid_argument("Windows UI text requires valid UTF-8.");
        if (count > maximum) throw std::length_error("Windows UI text exceeds its UTF-16 bound.");
        std::wstring result(count, L'\0');
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), count) != count)
            throw std::runtime_error("Windows UI UTF-8 decoding failed.");
        return result;
    }
    /// Encodes a complete native snapshot, rejecting invalid UTF-16 instead of publishing partial text.
    static std::string Encode(const std::wstring& value) {
        if (value.empty()) return {};
        int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
        if (count <= 0) throw std::invalid_argument("Windows UI snapshot contains invalid UTF-16.");
        std::string result(count, '\0');
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), count, nullptr, nullptr) != count)
            throw std::runtime_error("Windows UI UTF-16 encoding failed.");
        return result;
    }
    /// Ensures all native responder and environment access happens on the HWND's owning UI thread.
    static void CheckThread(HWND window) {
        if (!IsWindow(window) || GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId())
            throw std::logic_error("Windows UI services require their live window's owning thread.");
    }
    /// Advances a snapshot revision without hiding an exhausted revision counter.
    static void Bump(int32_t& revision) {
        if (revision == INT32_MAX) throw std::overflow_error("Windows UI snapshot revision exhausted.");
        ++revision;
    }
    /// Reads Windows' user text-size accessibility setting, whose absent registry value means 100 percent.
    static DWORD TextScalePercent() {
        if (!TextScaleValid) RefreshTextScale();
        return CachedTextScale;
    }
    /// Refreshes on OS notification or foreground return; layout requests share the retained preference snapshot.
    static void RefreshTextScale() {
        CachedTextScale = ReadTextScale();
        TextScaleValid = true;
    }
    /// Reads the registry only when establishing a preference snapshot, preserving errors and missing-value semantics.
    static DWORD ReadTextScale() {
        DWORD value = 100, size = sizeof(value);
        LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Accessibility", L"TextScaleFactor", RRF_RT_REG_DWORD, nullptr, &value, &size);
        if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND && status != ERROR_PATH_NOT_FOUND)
            throw std::runtime_error("Cannot read the Windows accessibility text-size preference.");
        if (value < 100 || value > 500) throw std::runtime_error("Windows text-size preference is outside its supported range.");
        return value;
    }
    /// Render-thread preference storage; thread-local avoids unsynchronized cross-window readers.
    inline static thread_local DWORD CachedTextScale = 100;
    /// Indicates that this thread has observed its first valid snapshot.
    inline static thread_local bool TextScaleValid = false;
    /// Prevents selections from dividing a UTF-16 surrogate pair.
    static int Boundary(const std::wstring& text, int64_t index) {
        int result = static_cast<int>(index < 0 ? 0 : index > static_cast<int64_t>(text.size()) ? text.size() : index);
        if (result > 0 && result < static_cast<int>(text.size()) && text[result] >= 0xdc00 && text[result] <= 0xdfff && text[result - 1] >= 0xd800 && text[result - 1] <= 0xdbff) --result;
        return result;
    }
};
}
