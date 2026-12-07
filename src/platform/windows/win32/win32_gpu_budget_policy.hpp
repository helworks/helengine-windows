#pragma once
#include <algorithm>
#include <cmath>
namespace helengine::windows {
    /// Calculates shared-frame deadlines without waiting or introducing accumulated debt.
    class Win32GpuBudgetPolicy {
    public:
        /// Adds GPU excess to the base cadence before crediting elapsed time, so VSync cannot absorb the penalty.
        static double RemainingMilliseconds(double gpu, double budget, double elapsed, double intervalMilliseconds) {
            const double interval = std::max(0.0, intervalMilliseconds);
            if (!std::isfinite(gpu) || gpu <= 0 || !std::isfinite(budget) || budget <= 0 || gpu <= budget)
                return std::max(0.0, interval - elapsed);
            const double excess = gpu - budget;
            const double target = std::max(interval, gpu) + excess;
            return std::max(0.0, target - elapsed);
        }
    };
}