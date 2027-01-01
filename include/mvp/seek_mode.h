#ifndef MVP_SEEK_MODE_H_
#define MVP_SEEK_MODE_H_

namespace mvp {

/// Which picture a seek shows.
enum class SeekMode {
    kExact,     // The one at the target. Decodes everything since the keyframe
                // before it, which takes up to a second in long-GOP 4K video.
    kKeyframe,  // The last keyframe up to the target: seconds early at worst,
                // but on screen after decoding a single picture.
};

}  // namespace mvp

#endif  // MVP_SEEK_MODE_H_
