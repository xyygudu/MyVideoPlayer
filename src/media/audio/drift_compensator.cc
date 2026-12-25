#include "audio/drift_compensator.h"

#include <algorithm>

namespace mvp {
namespace {

// Time constant of the loop: slow enough to ignore timestamp jitter, fast
// enough to catch a drift long before it adds up to something audible.
constexpr double kTimeConstant = 20.0;
constexpr double kMaxCorrection = 0.001;

double Limited(double correction) { return std::clamp(correction, -kMaxCorrection, kMaxCorrection); }

}  // namespace

std::optional<double> DriftCompensator::Observe(int64_t error, int count) {
    error_sum_ += static_cast<double>(error) * count;
    samples_ += count;
    if (samples_ < sample_rate_) {
        return std::nullopt;
    }
    const double error_seconds = error_sum_ / static_cast<double>(samples_) / sample_rate_;
    const double elapsed_seconds = static_cast<double>(samples_) / sample_rate_;
    Restart();
    // These gains make the loop critically damped.
    drift_ = Limited(drift_ + error_seconds * elapsed_seconds / (kTimeConstant * kTimeConstant));
    return Limited(drift_ + 2.0 * error_seconds / kTimeConstant);
}

void DriftCompensator::Restart() {
    error_sum_ = 0.0;
    samples_ = 0;
}

}  // namespace mvp