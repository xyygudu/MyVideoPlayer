#ifndef MVP_RECORD_OPTIONS_H_
#define MVP_RECORD_OPTIONS_H_

#include <cstdint>
#include <string>

#include "mvp/capture_devices.h"
#include "mvp/transcode_options.h"

namespace mvp {

// Separate from recorder.h so capture backends and graph nodes need not see the Recorder facade.

enum class CaptureMode {
    kMonitor,  // A whole monitor
    kRegion,   // A rectangle of the desktop
    /// A window by itself, whatever covers it; the video keeps the size the
    /// window has at the start. Its menus and dialogs are windows of their own
    /// and left out. With another method than kAuto, or where Windows cannot
    /// do that (before Windows 10 2004): the area of the screen it is on.
    kWindow,
};

enum class ScreenCaptureMethod {
    kAuto,                // The best for the mode: window capture or desktop duplication, else GDI
    kDesktopDuplication,  // DXGI: fast, one monitor at a time
    kGdi,                 // BitBlt: slower, works everywhere
};

enum class OverlayCorner { kTopLeft, kTopRight, kBottomLeft, kBottomRight };

struct VideoCaptureOptions {
    CaptureMode mode{CaptureMode::kMonitor};
    std::string monitor_id;  // kMonitor: MonitorInfo::id, empty = primary
    DesktopRect region;      // kRegion
    uint64_t window_id{0};   // kWindow: WindowInfo::id
    int frame_rate{30};
    bool capture_cursor{true};
    bool highlight_clicks{false};
    ScreenCaptureMethod method{ScreenCaptureMethod::kAuto};
    /// On a display in HDR mode: keep detail in what is brighter than white
    /// (HDR games and videos) instead of clipping it, at the price of colors
    /// close to white getting a little darker. The video is SDR either way.
    /// Without effect with kGdi or without RecordOptions::gpu_processing:
    /// Windows has clipped those pictures already.
    bool compress_highlights{false};
};

struct AudioCaptureOptions {
    bool enabled{false};
    std::string device_id;  // AudioDeviceInfo::id, empty = system default
    float volume{1.0f};     // Linear gain, 0..2
};

struct CameraOverlayOptions {
    bool enabled{false};
    std::string device_id;  // CameraInfo::id
    OverlayCorner corner{OverlayCorner::kBottomRight};
    double width_ratio{0.25};  // Overlay width as a fraction of the video width
    bool mirror{true};         // Like a mirror, as webcam apps show the user
};

struct RecordOptions {
    VideoCaptureOptions video;
    AudioCaptureOptions system_audio;  // Loopback of an output device
    AudioCaptureOptions microphone;
    CameraOverlayOptions camera;
    /// Only codec_name and the quality (crf) are taken; the recorder picks
    /// the speed preset, GOP and B-frames for real-time encoding.
    EncodeParams video_encoder;  // e.g. "libx264", "h264_nvenc" (see CaptureDevices::VideoEncoders)
    EncodeParams audio_encoder;  // e.g. codec_name "aac" and bitrate_bps; used when any audio is on
    std::string output_path;     // Container from the extension (.mp4, .mkv)
    /// The recording does not start, or ends early with a complete file
    /// (RecordResult::kDiskFull), when the output drive has less than this
    /// left: a full disk would cut the file off in the middle.
    int64_t min_free_bytes{200LL * 1024 * 1024};
    /// Keep the pictures on the GPU from the screen to the encoder. Falls back
    /// to system memory by itself where that does not work; false (or
    /// ScreenCaptureMethod::kGdi) forces it, e.g. to rule out driver trouble.
    bool gpu_processing{true};
};

}  // namespace mvp

#endif  // MVP_RECORD_OPTIONS_H_
