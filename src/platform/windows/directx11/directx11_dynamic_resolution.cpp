#include "platform/windows/directx11/directx11_dynamic_resolution.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace helengine::windows {
    /// <summary>Uses the standard 60-Hz GPU budget when no explicit settings were supplied.</summary>
    DirectX11DynamicResolution::DirectX11DynamicResolution() : DirectX11DynamicResolution(Settings{}) {}

    /// <summary>Accepts only a valid GPU timing policy and clamps the initial ratio to the SDK interval.</summary>
    DirectX11DynamicResolution::DirectX11DynamicResolution(const Settings& settings) : Configuration(settings) {
        Validate(Configuration);
        Reset();
    }

    /// <summary>Rejects invalid configuration instead of silently constructing a replacement policy.</summary>
    void DirectX11DynamicResolution::Validate(const Settings& settings) {
        if (!std::isfinite(settings.GpuBudgetMilliseconds) || settings.GpuBudgetMilliseconds <= 0.0
            || !std::isfinite(settings.MinimumScale) || !std::isfinite(settings.MaximumScale)
            || settings.MinimumScale <= 0.0 || settings.MaximumScale > 1.0 || settings.MinimumScale > settings.MaximumScale
            || !std::isfinite(settings.InitialScale) || settings.InitialScale <= 0.0 || settings.InitialScale > 1.0
            || settings.CooldownSamples == 0 || settings.DownscaleCooldownSamples == 0 || settings.RecoverySamples == 0) {
            throw std::invalid_argument("Dynamic resolution requires a positive finite GPU budget, valid SDK scales in (0,1] and nonzero cooldown/recovery counts.");
        }
    }

    /// <summary>Restarts allocation hysteresis and an unfinished pixel-cost probe while preserving filtered GPU history.</summary>
    void DirectX11DynamicResolution::RestartHysteresis() {
        CooldownRemaining = Configuration.CooldownSamples;
        PressureSamples = 0;
        HeadroomSamples = 0;
        ProbePending = false;
        Insensitive = false;
    }

    /// <summary>Restores the configured initial ratio within the latest SDK limits and forgets old GPU samples.</summary>
    void DirectX11DynamicResolution::Reset() {
        CurrentScale = std::clamp(Configuration.InitialScale, Configuration.MinimumScale, Configuration.MaximumScale);
        SmoothedMilliseconds = 0.0;
        RestartHysteresis();
        CooldownRemaining = 0;
    }

    /// <summary>Filters valid GPU durations, reduces rapidly under sustained pressure and restores quality only with sustained headroom.</summary>
    bool DirectX11DynamicResolution::ObserveGpuMilliseconds(double milliseconds) {
        if (!std::isfinite(milliseconds) || milliseconds <= 0.0) { return false; }
        SmoothedMilliseconds = SmoothedMilliseconds == 0.0 ? milliseconds : SmoothedMilliseconds + (milliseconds - SmoothedMilliseconds) * 0.2;
        if (CooldownRemaining > 0) {
            --CooldownRemaining;
            return false;
        }

        if (ProbePending) {
            const double scaleRatio = CurrentScale / ProbeScale;
            const double expectedImprovement = 1.0 - scaleRatio * scaleRatio;
            const double actualImprovement = (ProbeMilliseconds - SmoothedMilliseconds) / ProbeMilliseconds;
            Insensitive = actualImprovement < expectedImprovement * 0.15;
            ProbePending = false;
        }

        const double upperBoundary = Configuration.GpuBudgetMilliseconds * 1.04;
        const double recoveryBoundary = Configuration.GpuBudgetMilliseconds * 0.85;
        const bool pressured = SmoothedMilliseconds > upperBoundary;
        const bool headroom = SmoothedMilliseconds < recoveryBoundary;
        PressureSamples = pressured ? std::min(PressureSamples, 1u) + 1u : 0u;
        HeadroomSamples = headroom ? std::min(HeadroomSamples, Configuration.RecoverySamples - 1u) + 1u : 0u;
        if (headroom) { Insensitive = false; }

        double nextScale = CurrentScale;
        constexpr double quantum = 1.0 / 32.0;
        if (PressureSamples >= 2u && CurrentScale > Configuration.MinimumScale) {
            const double predicted = CurrentScale * std::sqrt(Configuration.GpuBudgetMilliseconds / SmoothedMilliseconds);
            nextScale = std::floor(std::max(CurrentScale - 0.25, std::min(CurrentScale - quantum, predicted)) / quantum) * quantum;
            nextScale = std::max(nextScale, Configuration.MinimumScale);
        } else if (HeadroomSamples >= Configuration.RecoverySamples && CurrentScale < Configuration.MaximumScale) {
            nextScale = std::min(CurrentScale + quantum, Configuration.MaximumScale);
        }
        if (nextScale == CurrentScale) { return false; }

        if (nextScale < CurrentScale) {
            ProbeMilliseconds = SmoothedMilliseconds;
            ProbeScale = CurrentScale;
            ProbePending = true;
        } else {
            ProbePending = false;
        }
        const bool reducing = nextScale < CurrentScale;
        CurrentScale = nextScale;
        CooldownRemaining = reducing ? Configuration.DownscaleCooldownSamples : Configuration.CooldownSamples;
        PressureSamples = 0;
        HeadroomSamples = 0;
        return true;
    }

    /// <summary>Accepts a new GPU clock budget atomically while preserving current resolution and measured GPU duration.</summary>
    void DirectX11DynamicResolution::SetBudgetMilliseconds(double milliseconds) {
        Settings next = Configuration;
        next.GpuBudgetMilliseconds = milliseconds;
        Validate(next);
        if (next.GpuBudgetMilliseconds == Configuration.GpuBudgetMilliseconds) { return; }
        Configuration = next;
        RestartHysteresis();
    }

    /// <summary>Clamps immediately to new SDK bounds and avoids restarting cooldown when the interval is unchanged.</summary>
    void DirectX11DynamicResolution::SetScaleBounds(double minimumScale, double maximumScale) {
        Settings next = Configuration;
        next.MinimumScale = minimumScale;
        next.MaximumScale = maximumScale;
        Validate(next);
        if (minimumScale == Configuration.MinimumScale && maximumScale == Configuration.MaximumScale) { return; }
        Configuration = next;
        CurrentScale = std::clamp(CurrentScale, minimumScale, maximumScale);
        RestartHysteresis();
    }

    /// <summary>Exposes the shared dimensionless internal/output ratio used by all cameras.</summary>
    double DirectX11DynamicResolution::Scale() const { return CurrentScale; }

    /// <summary>Exposes the latest filtered GPU clock duration without adding CPU-frame time.</summary>
    double DirectX11DynamicResolution::SmoothedGpuMilliseconds() const { return SmoothedMilliseconds; }

    /// <summary>Reports pressure beyond the permitted floor; no additional allocation attempt is made while saturated.</summary>
    bool DirectX11DynamicResolution::BudgetSaturated() const {
        return CurrentScale <= Configuration.MinimumScale && SmoothedMilliseconds > Configuration.GpuBudgetMilliseconds * 1.04;
    }

    /// <summary>Distinguishes observed fixed GPU cost from GPU work that improved meaningfully after reducing pixels.</summary>
    bool DirectX11DynamicResolution::PixelCostInsensitive() const { return Insensitive; }

    /// <summary>Applies each camera's independent SDK dimension limits after rounding its scaled fixed output size.</summary>
    std::uint32_t DirectX11DynamicResolution::CalculateExtent(std::uint32_t output, double scale, std::uint32_t minimum, std::uint32_t maximum) {
        if (output == 0 || minimum == 0 || maximum < minimum || !std::isfinite(scale) || scale <= 0.0 || scale > 1.0) {
            throw std::invalid_argument("Dynamic resolution extent requires a positive output, a scale in (0,1] and ordered nonzero SDK bounds.");
        }
        const double extent = std::clamp(std::floor(static_cast<double>(output) * scale + 0.5), static_cast<double>(minimum), static_cast<double>(maximum));
        return static_cast<std::uint32_t>(extent);
    }
}
