#include "platform/windows/win32/win32_gpu_budget_policy.hpp"
#include <cmath>
#include <limits>
#include <iostream>
#include <cstdlib>
/// Rejects an incorrect deterministic frame delay with its actual and expected duration.
void Check(double actual, double expected) {
    if (std::abs(actual - expected) > .00001) {
        std::cerr << "FAIL actual=" << actual << " expected=" << expected << std::endl;
        std::exit(1);
    }
}
/// Verifies the GPU excess extends the base frame interval even after VSync has paid that base interval.
int main() {
    using P = helengine::windows::Win32GpuBudgetPolicy;
    constexpr double interval = 1000.0 / 120;
    Check(P::RemainingMilliseconds(5, 3, interval, interval), 2);
    Check(P::RemainingMilliseconds(6, 3, interval, interval), 3);
    Check(P::RemainingMilliseconds(2, 3, 2, interval), interval - 2);
    Check(P::RemainingMilliseconds(3, 3, interval, interval), 0);
    Check(P::RemainingMilliseconds(5, 3, 5, interval), interval + 2 - 5);
    Check(P::RemainingMilliseconds(8, 3, 8, interval), interval + 5 - 8);
    Check(P::RemainingMilliseconds(12, 3, 12, interval), 9);
    Check(P::RemainingMilliseconds(8, 3, 20, interval), 0);
    Check(P::RemainingMilliseconds(8, 3, 8, 0), 5);
    Check(P::RemainingMilliseconds(0, 3, 1, interval), interval - 1);
    Check(P::RemainingMilliseconds(std::numeric_limits<double>::quiet_NaN(), 3, 1, interval), interval - 1);
    Check(P::RemainingMilliseconds(8, 0, 8, interval), interval - 8);
    Check(P::RemainingMilliseconds(2, 3, 20, interval), 0);
    Check(P::RemainingMilliseconds(2, 3, 2, 0), 0);
    std::cout << "PASS 14 GPU pacing cases\n";
}