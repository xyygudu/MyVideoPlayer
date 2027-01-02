#ifndef MVP_PROBE_TRUNCATED_INPUT_H_
#define MVP_PROBE_TRUNCATED_INPUT_H_

#include <cstdint>
#include <optional>

struct AVFormatContext;

namespace mvp {

/// For a stream whose index describes samples past the end of the file, e.g.
/// of an incomplete download: when the last complete one starts, in
/// AV_TIME_BASE units on the container's timeline. nullopt when nothing is
/// missing or there is no index to tell (it may come at the end of the file).
std::optional<int64_t> TruncatedStreamEnd(const AVFormatContext* input, int stream_index);

/// Where the audio and video of the file end when all of it is truncated.
std::optional<int64_t> TruncatedEnd(const AVFormatContext* input);

}  // namespace mvp

#endif  // MVP_PROBE_TRUNCATED_INPUT_H_
