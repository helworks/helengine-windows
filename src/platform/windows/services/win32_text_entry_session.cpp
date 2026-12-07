#include "platform/windows/services/win32_text_entry_session.hpp"
#if __has_include("ITextEntrySession.hpp") && __has_include("IUiEnvironmentBackend.hpp")
#include "platform/windows/services/win32_ui_services.hpp"
#include "platform/windows/services/win32_ui_text_utils.hpp"
#include <commctrl.h>
#include <imm.h>
#include <algorithm>
#include <exception>
#include <stdexcept>
#include <string>

namespace helengine::windows {
/// Keeps the native edit and its coherent engine snapshot in one caller-owned lifetime.
class Win32TextEntrySession::State final {
public:
    /// Borrows the host service until cancellation, submission or disposal detaches this session.
    Win32UiServices* Owner = nullptr;
    /// Owns a clipped child edit; its keyboard focus provides native text services without a second visible UI.
    HWND Host = nullptr, Edit = nullptr;
    /// Retains the most recent complete Unicode snapshot in native and engine encodings.
    std::wstring NativeText;
    HeCppString Text;
    /// Stores bounded UTF-16 text and selection/composition snapshot metrics.
    int32_t Maximum = 0, Revision = 0, Start = 0, Length = 0, MarkedStart = -1, MarkedLength = 0;
    /// Remembers where native composition started before EDIT adjusts its active selection.
    int32_t CompositionStart = -1;
    /// Records the complete pre-composition replacement size so oversize IME edits can be rejected whole.
    int32_t CompositionBaseLength = 0, CompositionSelectionLength = 0;
    /// Preserves terminal state independently from native HWND destruction.
    bool Active = true, Submitted = false, Canceled = false, Disposed = false;
    /// Transfers callback errors to Poll rather than unwinding through the Win32 callback boundary.
    std::exception_ptr Failure;
    /// Destroys a partially initialized native control on constructor failure.
    ~State() { if (Edit) DestroyWindow(Edit); }
    /// Reads the complete native edit snapshot, including empty strings.
    std::wstring Read() const {
        int count = GetWindowTextLengthW(Edit);
        if (count > Maximum) throw std::length_error("Windows native input exceeded its complete UTF-16 bound.");
        std::wstring result(count + 1, L'\0');
        int copied = GetWindowTextW(Edit, result.data(), count + 1);
        if (copied != count) throw std::runtime_error("Windows native input snapshot changed while being read.");
        result.resize(count);
        return result;
    }
    /// Validates a complete native insertion so native limits cannot truncate a supplementary scalar or paste.
    bool Accept(const std::wstring& insertion) const {
        if (insertion.find_first_of(L"\r\n") != std::wstring::npos) return false;
        DWORD first = 0, last = 0;
        SendMessageW(Edit, EM_GETSEL, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last));
        return GetWindowTextLengthW(Edit) - (last - first) + insertion.size() <= static_cast<size_t>(Maximum);
    }
    /// Clamps selection endpoints to scalar boundaries without changing marked native composition.
    void Selection(int32_t start, int32_t length) {
        if (length < 0) throw std::invalid_argument("Windows native selection length cannot be negative.");
        const auto text = Read();
        int first = Win32UiTextUtils::Boundary(text, start);
        int last = Win32UiTextUtils::Boundary(text, std::max<int64_t>(0, start) + static_cast<int64_t>(length));
        SendMessageW(Edit, EM_SETSEL, first, last);
    }
    /// Commits or cancels active native composition before a terminal snapshot is published.
    void EndComposition(DWORD action) {
        HIMC context = ImmGetContext(Edit);
        if (context) { ImmNotifyIME(context, NI_COMPOSITIONSTR, action, 0); ImmReleaseContext(Edit, context); }
    }
};
Win32TextEntrySession::Win32TextEntrySession(Win32UiServices& owner, HWND host, HeCppString text, int32_t start, int32_t length, int32_t maximum) : Data(std::make_unique<State>()) {
    Win32UiTextUtils::CheckThread(host);
    if (maximum < 1 || maximum > 16384) throw std::invalid_argument("Windows input maximum must be within 1..16384 UTF-16 units.");
    auto initial = Win32UiTextUtils::Decode(text.raw(), maximum);
    if (initial.find_first_of(L"\r\n") != std::wstring::npos || initial.find(L'\0') != std::wstring::npos) throw std::invalid_argument("Windows single-line input cannot contain line breaks or embedded nulls.");
    auto& state = *Data;
    state.Owner = &owner; state.Host = host; state.Maximum = maximum;
    state.Edit = CreateWindowExW(0, L"EDIT", initial.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 1, 1, host, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!state.Edit) throw std::runtime_error("Cannot create Windows native text responder.");
    HRGN emptyRegion = CreateRectRgn(0, 0, 0, 0);
    if (!emptyRegion) throw std::runtime_error("Cannot create the native text responder's empty paint region.");
    if (!SetWindowRgn(state.Edit, emptyRegion, FALSE)) {
        DeleteObject(emptyRegion);
        throw std::runtime_error("Cannot hide the native text responder's paint region.");
    }
    if (!SetWindowSubclass(state.Edit, EditProcedure, 1, reinterpret_cast<DWORD_PTR>(this))) throw std::runtime_error("Cannot attach Windows native text responder callbacks.");
    SendMessageW(state.Edit, EM_SETLIMITTEXT, maximum, 0);
    state.Selection(start, length);
    SetFocus(state.Edit);
    if (GetFocus() != state.Edit) throw std::runtime_error("Windows could not activate native text input.");
    Poll();
}
Win32TextEntrySession::~Win32TextEntrySession() { Dispose(); }
LRESULT CALLBACK Win32TextEntrySession::EditProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR reference) {
    (void)id;
    auto* session = reinterpret_cast<Win32TextEntrySession*>(reference);
    auto& state = *session->Data;
    try {
        if (message == WM_KEYDOWN && wParam == VK_RETURN) { session->Submit(); return 0; }
        if (message == WM_KEYDOWN && wParam == VK_ESCAPE) { session->Cancel(); return 0; }
        if (message == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == L'\n')) return 0;
        if (message == WM_CHAR && wParam >= 32) {
            const wchar_t value = static_cast<wchar_t>(wParam);
            // A high surrogate requires two remaining code units; its paired low surrogate arrives in the same message pump.
            if (!state.Accept(std::wstring(value >= 0xd800 && value <= 0xdbff ? 2 : 1, value))) return 0;
        }
        if (message == WM_PASTE) {
            if (!OpenClipboard(window)) throw std::runtime_error("Cannot open the clipboard for native text paste.");
            HANDLE handle = GetClipboardData(CF_UNICODETEXT);
            const auto* text = handle ? static_cast<const wchar_t*>(GlobalLock(handle)) : nullptr;
            bool accepted = false;
            try { accepted = text && state.Accept(text); } catch (...) { if (text) GlobalUnlock(handle); CloseClipboard(); throw; }
            if (text) GlobalUnlock(handle);
            CloseClipboard();
            if (!accepted) return 0;
        }
        if (message == WM_IME_STARTCOMPOSITION) {
            DWORD first = 0, last = 0;
            SendMessageW(window, EM_GETSEL, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last));
            state.CompositionStart = static_cast<int32_t>(first);
            state.CompositionBaseLength = GetWindowTextLengthW(window);
            state.CompositionSelectionLength = static_cast<int32_t>(last - first);
        }
        if (message == WM_IME_COMPOSITION && (lParam & (GCS_COMPSTR | GCS_RESULTSTR)) != 0) {
            HIMC context = ImmGetContext(window);
            if (context) {
                LONG bytes = ImmGetCompositionStringW(context, (lParam & GCS_RESULTSTR) ? GCS_RESULTSTR : GCS_COMPSTR, nullptr, 0);
                bool oversized = bytes > 0 && state.CompositionBaseLength - state.CompositionSelectionLength + bytes / sizeof(wchar_t) > state.Maximum;
                if (oversized) ImmNotifyIME(context, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
                ImmReleaseContext(window, context);
                if (oversized) return 0;
            }
        }
        if (message == WM_IME_ENDCOMPOSITION) state.CompositionStart = -1;
        if (message == WM_NCDESTROY) RemoveWindowSubclass(window, EditProcedure, 1);
        return DefSubclassProc(window, message, wParam, lParam);
    } catch (...) {
        state.Failure = std::current_exception();
        return 0;
    }
}
void Win32TextEntrySession::Poll() {
    auto& state = *Data;
    if (state.Failure) std::rethrow_exception(state.Failure);
    if (state.Disposed) return;
    Win32UiTextUtils::CheckThread(state.Host);
    if (state.Active && GetFocus() != state.Edit) { Cancel(); return; }
    std::wstring text = state.Read();
    DWORD start = 0, end = 0;
    SendMessageW(state.Edit, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end));
    int32_t markedStart = -1, markedLength = 0;
    HIMC context = ImmGetContext(state.Edit);
    if (context) {
        LONG bytes = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
        if (bytes > 0) { markedStart = state.CompositionStart >= 0 ? state.CompositionStart : static_cast<int32_t>(start); markedLength = bytes / sizeof(wchar_t); }
        ImmReleaseContext(state.Edit, context);
    }
    if (text != state.NativeText || static_cast<int32_t>(start) != state.Start || static_cast<int32_t>(end - start) != state.Length || markedStart != state.MarkedStart || markedLength != state.MarkedLength || state.Revision == 0) {
        state.Text = Win32UiTextUtils::Encode(text); state.NativeText = std::move(text);
        state.Start = static_cast<int32_t>(start); state.Length = static_cast<int32_t>(end - start);
        state.MarkedStart = markedStart; state.MarkedLength = markedLength;
        Win32UiTextUtils::Bump(state.Revision);
    }
}
void Win32TextEntrySession::Replace(HeCppString text, int32_t start, int32_t length) {
    auto& state = *Data;
    Win32UiTextUtils::CheckThread(state.Host);
    if (!state.Active || state.Disposed) throw std::logic_error("Cannot replace an inactive Windows text session.");
    auto replacement = Win32UiTextUtils::Decode(text.raw(), state.Maximum);
    if (replacement.find_first_of(L"\r\n") != std::wstring::npos || replacement.find(L'\0') != std::wstring::npos || length < 0) throw std::invalid_argument("Invalid Windows single-line text or selection.");
    state.EndComposition(CPS_CANCEL);
    if (!SetWindowTextW(state.Edit, replacement.c_str())) throw std::runtime_error("Cannot replace Windows native text.");
    state.Selection(start, length);
    Poll();
}
void Win32TextEntrySession::Select(int32_t start, int32_t length) {
    auto& state = *Data;
    Win32UiTextUtils::CheckThread(state.Host);
    if (!state.Active || state.Disposed) throw std::logic_error("Cannot select an inactive Windows text session.");
    state.Selection(start, length); Poll();
}
void Win32TextEntrySession::Cancel() {
    auto& state = *Data;
    if (state.Disposed || !state.Active) return;
    Win32UiTextUtils::CheckThread(state.Host);
    state.Active = false;
    state.EndComposition(CPS_CANCEL);
    Poll();
    state.Canceled = true; state.MarkedStart = -1; state.MarkedLength = 0;
    Win32UiTextUtils::Bump(state.Revision);
    if (state.Owner) { state.Owner->Detach(this); state.Owner = nullptr; }
    if (GetFocus() == state.Edit) SetFocus(state.Host);
}
void Win32TextEntrySession::Submit() {
    auto& state = *Data;
    if (state.Disposed || !state.Active) return;
    state.EndComposition(CPS_COMPLETE);
    Poll(); state.Active = false; state.Submitted = true; state.MarkedStart = -1; state.MarkedLength = 0;
    Win32UiTextUtils::Bump(state.Revision);
    if (state.Owner) { state.Owner->Detach(this); state.Owner = nullptr; }
    if (GetFocus() == state.Edit) SetFocus(state.Host);
}
void Win32TextEntrySession::Dispose() {
    auto& state = *Data;
    if (state.Disposed) return;
    Cancel();
    if (state.Owner) { state.Owner->Detach(this); state.Owner = nullptr; }
    state.Disposed = true;
    if (state.Edit) { RemoveWindowSubclass(state.Edit, EditProcedure, 1); DestroyWindow(state.Edit); state.Edit = nullptr; }
}
int32_t Win32TextEntrySession::get_Revision() { return Data->Revision; }
HeCppString Win32TextEntrySession::get_Text() { return Data->Text; }
int32_t Win32TextEntrySession::get_SelectionStart() { return Data->Start; }
int32_t Win32TextEntrySession::get_SelectionLength() { return Data->Length; }
int32_t Win32TextEntrySession::get_MarkedStart() { return Data->MarkedStart; }
int32_t Win32TextEntrySession::get_MarkedLength() { return Data->MarkedLength; }
bool Win32TextEntrySession::get_IsActive() { return Data->Active; }
bool Win32TextEntrySession::get_Submitted() { return Data->Submitted; }
bool Win32TextEntrySession::get_Canceled() { return Data->Canceled; }
}
#endif
