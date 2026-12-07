#pragma once

#include <cstdint>

namespace helengine::windows {
    /// <summary>Controls one shared frame's internal pixel scale using GPU duration, never CPU or presentation time.</summary>
    class DirectX11DynamicResolution {
    public:
        /// <summary>Defines the frame budget and legal SDK scale interval; sample counts refer only to valid completed GPU frames.</summary>
        struct Settings {
            /// <summary>GPU milliseconds available to the entire shared frame before presentation.</summary>
            double GpuBudgetMilliseconds = 16.67;
            /// <summary>Smallest legal internal/output linear resolution ratio.</summary>
            double MinimumScale = 0.25;
            /// <summary>Largest legal internal/output linear resolution ratio.</summary>
            double MaximumScale = 1.0;
            /// <summary>Starting ratio, clamped into the legal interval.</summary>
            double InitialScale = 1.0;
            /// <summary>Completed samples held after reallocating to let asynchronous timings and the filter settle.</summary>
            unsigned CooldownSamples = 8;
            /// <summary>Short pause after a reduction so sustained overload can reach the legal floor rapidly.</summary>
            unsigned DownscaleCooldownSamples = 2;
            /// <summary>Consecutive samples with substantial headroom required for a single small upward step.</summary>
            unsigned RecoverySamples = 30;
        };

        /// <summary>Constructs a controller with a 60-Hz GPU budget and full initial internal resolution.</summary>
        DirectX11DynamicResolution();
        /// <summary>Validates the supplied timing budget and SDK scale interval before accepting any frame samples.</summary>
        explicit DirectX11DynamicResolution(const Settings& settings);
        /// <summary>Observes a completed GPU frame; invalid samples do not advance smoothing, hysteresis or cooldown. Returns whether scale changed.</summary>
        bool ObserveGpuMilliseconds(double milliseconds);
        /// <summary>Changes the GPU budget without discarding the current scale or smoothed GPU duration.</summary>
        void SetBudgetMilliseconds(double milliseconds);
        /// <summary>Updates SDK limits, clamping the current scale immediately and restarting adjustment hysteresis.</summary>
        void SetScaleBounds(double minimumScale, double maximumScale);
        /// <summary>Drops timing history and restores the configured initial scale clamped to the current SDK bounds.</summary>
        void Reset();
        /// <summary>Returns the common linear internal/output scale; each camera must still clamp its actual SDK dimensions.</summary>
        double Scale() const;
        /// <summary>Returns the filtered GPU duration, or zero before the first valid sample.</summary>
        double SmoothedGpuMilliseconds() const;
        /// <summary>Reports GPU budget pressure that cannot be relieved by further legal pixel reductions.</summary>
        bool BudgetSaturated() const;
        /// <summary>Reports a completed downscale probe whose filtered GPU cost did not improve meaningfully with fewer pixels.</summary>
        bool PixelCostInsensitive() const;
        /// <summary>Rounds one camera dimension to the nearest pixel then clamps it to that camera's inclusive SDK limits.</summary>
        static std::uint32_t CalculateExtent(std::uint32_t output, double scale, std::uint32_t minimum, std::uint32_t maximum);

    private:
        /// <summary>Rejects nonsensical budgets and unordered, nonfinite or out-of-range scale settings.</summary>
        static void Validate(const Settings& settings);
        /// <summary>Clears adjustment counters while preserving measured timing history.</summary>
        void RestartHysteresis();
        /// <summary>Holds the accepted GPU timing and SDK scale policy.</summary>
        Settings Configuration;
        /// <summary>Current dimensionless control ratio, quantized to avoid reallocating for tiny noise.</summary>
        double CurrentScale = 1.0;
        /// <summary>Filtered GPU clock duration in milliseconds, independent of engine numeric storage policy.</summary>
        double SmoothedMilliseconds = 0.0;
        /// <summary>Number of valid samples still required before another adjustment is permitted.</summary>
        unsigned CooldownRemaining = 0;
        /// <summary>Consecutive valid samples above the upper deadband boundary.</summary>
        unsigned PressureSamples = 0;
        /// <summary>Consecutive valid samples below the recovery threshold.</summary>
        unsigned HeadroomSamples = 0;
        /// <summary>Filtered GPU duration before the latest substantial downscale probe.</summary>
        double ProbeMilliseconds = 0.0;
        /// <summary>Linear ratio before the latest downscale probe.</summary>
        double ProbeScale = 1.0;
        /// <summary>Whether a downscale probe is waiting for cooldown before checking its timing improvement.</summary>
        bool ProbePending = false;
        /// <summary>Whether the latest settled downscale probe found predominantly non-pixel GPU cost.</summary>
        bool Insensitive = false;
    };
}
