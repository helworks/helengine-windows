#pragma once
#include <Windows.h>
#include "platform/windows/win32/win32_immediate_frame_request.hpp"
#include "platform/windows/win32/win32_gpu_budget_policy.hpp"
#include <chrono>
#include <cwchar>
#include <stdexcept>

namespace helengine::windows {
    /// Caps shared host-frame starts without changing the swap chain's vertical synchronization.
    class Win32FrameRateLimit {
        /// Uses a monotonic clock so wall-clock/time-zone changes cannot disturb frame pacing.
        using Clock = std::chrono::steady_clock;
        /// Owns a high-resolution, nonperiodic timer; null when the cap is not configured.
        HANDLE Timer = nullptr;
        /// Holds the configured minimum interval between host frame starts.
        Clock::duration Interval{};
        /// Tracks the preceding actual frame start so presentation waits reduce the remaining penalty.
        Clock::time_point PreviousStart{};
        /// Enables optional GPU-overrun pacing independently of the FPS cap.
        double GpuBudgetMilliseconds = 0;
    public:
        /// Reads an optional integer limit once; an absent setting preserves existing host behavior.
        Win32FrameRateLimit() {
            wchar_t benchmark[2]{};
            if (GetEnvironmentVariableW(L"HELENGINE_BENCHMARK_UNCAPPED", benchmark, 2) == 1 && benchmark[0] == L'1') { return; }
            wchar_t value[32]{};
            const DWORD length = GetEnvironmentVariableW(L"HELENGINE_MAX_FPS", value, 32);
            wchar_t budgetValue[32]{};
            const DWORD budgetLength = GetEnvironmentVariableW(L"HELENGINE_GPU_FRAME_BUDGET_MS", budgetValue, 32);
            if (budgetLength >= 32) throw std::invalid_argument("GPU frame budget is too long.");
            if (budgetLength) {
                wchar_t* budgetEnd = nullptr;
                GpuBudgetMilliseconds = std::wcstod(budgetValue, &budgetEnd);
                if (budgetEnd == budgetValue || *budgetEnd || !std::isfinite(GpuBudgetMilliseconds) || GpuBudgetMilliseconds <= 0)
                    throw std::invalid_argument("GPU frame budget must be finite and positive.");
            }
            if (length == 0 && budgetLength == 0) return;
            if (length) {
            if (length >= 32) throw std::invalid_argument("HELENGINE_MAX_FPS is too long.");
            wchar_t* end = nullptr;
            const long limit = std::wcstol(value, &end, 10);
            if (end == value || *end != 0 || limit < 1 || limit > 1000)
                throw std::invalid_argument("HELENGINE_MAX_FPS must be an integer from 1 to 1000.");
            Interval = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / limit));
            }
            Timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            if (!Timer) throw std::runtime_error("Unable to create the host frame pacing timer.");
        }
        /// Releases the process-local timer without changing the Windows global timer resolution.
        ~Win32FrameRateLimit() { if (Timer) CloseHandle(Timer); }
        /// Disallows copying ownership of the native timer.
        Win32FrameRateLimit(const Win32FrameRateLimit&) = delete;
        /// Disallows assigning ownership of the native timer.
        Win32FrameRateLimit& operator=(const Win32FrameRateLimit&) = delete;
        /// Sleeps only the remaining budget; slow frames restart the schedule without catch-up bursts.
        void Wait(double gpuMilliseconds) {
            if (!Timer) return;
            auto now = Clock::now();
            if (Win32ImmediateFrameRequest::IsPending()) { PreviousStart = now; return; }
            if (PreviousStart == Clock::time_point{}) { PreviousStart = now; return; }
            const double interval = std::chrono::duration<double, std::milli>(Interval).count();
            const double elapsed = std::chrono::duration<double, std::milli>(now - PreviousStart).count();
            const double remaining = Win32GpuBudgetPolicy::RemainingMilliseconds(
                gpuMilliseconds, GpuBudgetMilliseconds, elapsed, interval);
            const auto deadline = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(remaining));
            while (now < deadline) {
                const auto nanoseconds = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now).count();
                LARGE_INTEGER due{};
                due.QuadPart = -(nanoseconds + 99) / 100;
                if (!SetWaitableTimerEx(Timer, &due, 0, nullptr, nullptr, nullptr, 0))
                    throw std::runtime_error("Unable to arm the host frame pacing timer.");
                const HANDLE waits[] = { Timer, Win32ImmediateFrameRequest::Event() };
                const DWORD result = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                if (result == WAIT_OBJECT_0 + 1) { now = Clock::now(); break; }
                if (result != WAIT_OBJECT_0) throw std::runtime_error("Host frame pacing timer wait failed.");
                now = Clock::now();
            }
            PreviousStart = now;
        }
    };
}
