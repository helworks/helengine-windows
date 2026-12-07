#pragma once
#if __has_include("ITextEntrySession.hpp")
#include <Windows.h>
#include <memory>
#include "ITextEntrySession.hpp"

namespace helengine::windows {
class Win32UiServices;
/// Caller-owned hidden native EDIT responder providing keyboard, clipboard and IME composition to engine controls.
class Win32TextEntrySession final : public ::ITextEntrySession {
    /// Retains native responder resources and immutable snapshots consumed by the generated UI.
    class State;
    /// Owns the responder until Dispose while the UI service holds only an active borrow.
    std::unique_ptr<State> Data;
    /// Intercepts only submission, cancellation and native focus loss; EDIT handles ordinary text editing.
    static LRESULT CALLBACK EditProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR reference);
public:
    /// Opens a native responder with a validated initial snapshot and UTF-16 selection.
    Win32TextEntrySession(Win32UiServices& owner, HWND host, HeCppString text, int32_t start, int32_t length, int32_t maximum);
    /// Releases native responder resources and detaches its owner borrow.
    ~Win32TextEntrySession() override;
    /// Gets the snapshot revision, including native composition and selection updates.
    int32_t get_Revision() override;
    /// Gets the complete UTF-8 text snapshot.
    HeCppString get_Text() override;
    /// Gets the native selection's UTF-16 starting index.
    int32_t get_SelectionStart() override;
    /// Gets the native selection's UTF-16 length.
    int32_t get_SelectionLength() override;
    /// Gets the native IME composition start or minus one when unmarked.
    int32_t get_MarkedStart() override;
    /// Gets the current native composition's UTF-16 length.
    int32_t get_MarkedLength() override;
    /// Gets whether this responder still owns keyboard focus.
    bool get_IsActive() override;
    /// Gets whether Return submitted this session.
    bool get_Submitted() override;
    /// Gets whether Escape, focus loss or host cancellation ended this session.
    bool get_Canceled() override;
    /// Polls complete native text, selection and composition without generated callbacks.
    void Poll() override;
    /// Replaces the complete native text and selection after validating the complete proposal.
    void Replace(HeCppString text, int32_t start, int32_t length) override;
    /// Sets a surrogate-safe UTF-16 selection in the native responder.
    void Select(int32_t start, int32_t length) override;
    /// Cancels native composition and detaches the active responder.
    void Cancel() override;
    /// Idempotently destroys the native responder.
    void Dispose() override;
    /// Commits native composition and records submission.
    void Submit();
};
}
#endif
