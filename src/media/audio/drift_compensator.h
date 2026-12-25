#ifndef MVP_AUDIO_DRIFT_COMPENSATOR_H_
#define MVP_AUDIO_DRIFT_COMPENSATOR_H_

#include <cstdint>
#include <optional>

namespace mvp {

/// Keeps the audio of a device in step with the running time. A device
/// counts its samples with a crystal of its own, so "48000 Hz" is really,
/// say, 48002 Hz by the system clock its packets are stamped with: the
/// samples slowly run ahead of (or behind) their timestamps.
///
/// A proportional-integral loop, like GStreamer's slave-method=resample or
/// ffplay's audio sync: from the distance between where timestamps say the
/// samples belong and where they are, averaged over a second, it derives the
/// fraction by which to stretch the audio. Once settled the integral holds
/// the drift of the device and the distance stays at zero. Corrections are
/// limited to 0.1 %, less than 2 cents of pitch, which nobody hears.
class DriftCompensator {
  public:
    explicit DriftCompensator(int sample_rate) : sample_rate_(sample_rate) {}

    /// `count` samples were written whose timestamp is `error` samples ahead
    /// of their position. Returns the fraction to stretch by from now on,
    /// about once a second.
    std::optional<double> Observe(int64_t error, int count);

    /// The stream jumped to its timestamps: forget the distance, keep the drift.
    void Restart();

    /// How much slower (> 0) or faster the device runs than it claims.
    double Drift() const { return drift_; }

  private:
    const int sample_rate_;
    double drift_{0.0};
    // Since the last correction.
    double error_sum_{0.0};
    int64_t samples_{0};
};

}  // namespace mvp

#endif  // MVP_AUDIO_DRIFT_COMPENSATOR_H_