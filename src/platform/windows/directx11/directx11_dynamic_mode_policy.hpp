#pragma once
#include <cmath>
#include <stdexcept>
namespace helengine::windows {
    /// Selects the SDK's lower fixed-resolution mode only after the normal dynamic range is exhausted.
    class DirectX11DynamicModePolicy {
    public:
        /// Returns whether the fixed low-resolution mode currently owns reconstruction.
        bool IsReduced() const { return Reduced; }
        /// Clears adaptation after an explicit mode or dynamic-resolution preference change.
        void Reset() { Reduced=false; PressureSamples=0; RecoverySamples=0; }
        /// Observes valid GPU measurements and returns true only when the selected resolution tier changes.
        bool Observe(double milliseconds,double budget,bool saturated,double currentScale,double normalMinimumScale) {
            if (!std::isfinite(milliseconds) || milliseconds<=0) return false;
            if (!std::isfinite(budget) || budget<=0 || !std::isfinite(currentScale) || currentScale<=0
                || !std::isfinite(normalMinimumScale) || normalMinimumScale<=0)
                throw std::invalid_argument("Automatic DLSS mode requires a valid GPU budget and scale bounds.");
            if (!Reduced) {
                RecoverySamples=0;
                PressureSamples=saturated && milliseconds>budget*1.04 ? PressureSamples+1 : 0;
                if (PressureSamples<4) return false;
                Reduced=true;PressureSamples=0;return true;
            }
            const double ratio=normalMinimumScale/currentScale;
            const double projectedMilliseconds=milliseconds*ratio*ratio;
            RecoverySamples=projectedMilliseconds<budget*0.75 ? RecoverySamples+1 : 0;
            if (RecoverySamples<120) return false;
            Reduced=false;RecoverySamples=0;return true;
        }
    private:
        /// Tracks the fixed lower tier independently from the user's selected normal quality mode.
        bool Reduced=false;
        /// Counts consecutive over-budget measurements at the normal SDK floor.
        unsigned PressureSamples=0;
        /// Counts sustained headroom sufficient for the projected return to the normal SDK floor.
        unsigned RecoverySamples=0;
    };
}