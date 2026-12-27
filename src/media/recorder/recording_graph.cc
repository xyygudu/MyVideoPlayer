#include "recorder/recording_graph.h"

#include <algorithm>
#include <filesystem>
#include <system_error>

#include <spdlog/spdlog.h>

#include "gpu/gpu_device.h"
#include "mvp/capture_devices.h"
#include "nodes/audio_capture_node.h"
#include "nodes/audio_mixer_node.h"
#include "nodes/camera_capture_node.h"
#include "nodes/encoder_node.h"
#include "nodes/mux_node.h"
#include "nodes/screen_capture_node.h"
#include "nodes/video_compositor_node.h"

namespace mvp {
namespace {

// Link depths. Raw screen frames are big (8 MB at 1080p), so only a few
// absorb encoder hiccups; camera frames are drained newest-first; audio
// packets (10 ms) and mix chunks (21 ms) are small.
constexpr int kVideoDepth = 6;
constexpr int kCameraDepth = 4;
constexpr int kAudioDepth = 64;
constexpr int kMixDepth = 16;

// Real-time speed presets, OBS's defaults for these encoders. Empty keeps
// the encoder's default (AMF's is already real-time).
std::string RealtimePreset(const std::string& codec) {
    if (codec == "libx264") return "veryfast";
    if (codec.find("_nvenc") != std::string::npos) return "p4";
    if (codec.find("_qsv") != std::string::npos) return "veryfast";
    return "";
}

EncodeParams RealtimeVideoParams(EncodeParams params, int frame_rate) {
    params.rate_control = RateControlMode::kCrf;
    params.preset = RealtimePreset(params.codec_name);
    params.gop_size = std::max(1, frame_rate) * 2;  // A keyframe every 2 s keeps the file seekable
    // B-frame support differs between hardware encoder generations.
    params.max_b_frames = params.codec_name == "libx264" ? 2 : 0;
    return params;
}

// The monitor showing the middle of what is recorded, else the primary one.
std::string DisplayOf(const VideoCaptureOptions& video) {
    if (video.mode == CaptureMode::kMonitor && !video.monitor_id.empty()) {
        return video.monitor_id;
    }
    DesktopRect area = video.region;
    if (video.mode == CaptureMode::kWindow) {
        area = CaptureDevices::WindowBounds(video.window_id).value_or(DesktopRect{});
    }
    const int x = area.x + area.width / 2;
    const int y = area.y + area.height / 2;
    std::string display;
    for (const MonitorInfo& monitor : CaptureDevices::Monitors()) {
        const DesktopRect& b = monitor.bounds;
        const bool inside = !area.IsEmpty() && x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height;
        if (inside) return monitor.id;
        if (monitor.primary) display = monitor.id;
    }
    return display;
}

std::shared_ptr<gpu::GpuDevice> CreateGpuDevice(const RecordOptions& options) {
    if (!options.gpu_processing || options.video.method == ScreenCaptureMethod::kGdi) {
        return nullptr;
    }
    return gpu::GpuDevice::CreateForDisplay(DisplayOf(options.video));
}

}  // namespace

std::unique_ptr<RecordingGraph> RecordingGraph::Open(const RecordOptions& options,
                                                     const CaptureDeviceFactory& devices,
                                                     const std::atomic<bool>& cancelled) {
    std::unique_ptr<RecordingGraph> graph(new RecordingGraph(options, devices));
    return graph->OpenWithFallbacks(cancelled) ? std::move(graph) : nullptr;
}

bool RecordingGraph::OpenWithFallbacks(const std::atomic<bool>& cancelled) {
    std::shared_ptr<gpu::GpuDevice> device = CreateGpuDevice(options_);
    while (!cancelled) {
        Build(device);
        const bool opened = graph_->Open();
        if (opened && graph_->Negotiate() && graph_->Prepare()) {
            return true;
        }
        if (opened) {
            graph_->Stop();  // Joins the device threads the sources opened
        } else if (DropFailedOptionalSource()) {
            continue;
        }
        if (!device) {
            return false;
        }
        SPDLOG_WARN("Recorder: cannot record on the GPU, trying in system memory");
        device.reset();
    }
    return false;
}

bool RecordingGraph::DropFailedOptionalSource() {
    auto failed = [](const graph::INode* node) { return node && node->State() == graph::NodeState::kError; };
    if (failed(nodes_.camera)) {
        SPDLOG_WARN("Recorder: the camera cannot be opened, recording without it");
        options_.camera.enabled = false;
    } else if (failed(nodes_.microphone)) {
        SPDLOG_WARN("Recorder: the microphone cannot be opened, recording without it");
        options_.microphone.enabled = false;
    } else if (failed(nodes_.system_audio)) {
        SPDLOG_WARN("Recorder: the system audio cannot be captured, recording without it");
        options_.system_audio.enabled = false;
    } else {
        return false;  // The screen or the output: no recording without them
    }
    return true;
}

void RecordingGraph::Build(std::shared_ptr<gpu::GpuDevice> device) {
    graph_ = std::make_unique<graph::MediaGraph>();
    graph_->SetGpuDevice(std::move(device));
    nodes_ = {};
    const bool has_audio = options_.system_audio.enabled || options_.microphone.enabled;
    nodes_.mux = Add<graph::MuxNode>(options_.output_path, true, has_audio, graph::MuxOptions{true});

    graph::OutputPort* video = AddVideoSource();
    AddEncoder(video, RealtimeVideoParams(options_.video_encoder, options_.video.frame_rate), kVideoDepth,
               nodes_.mux->Inputs()[0]);
    if (has_audio) {
        AddEncoder(AddAudioMix(), options_.audio_encoder, kMixDepth, nodes_.mux->Inputs()[1]);
    }
}

graph::OutputPort* RecordingGraph::AddVideoSource() {
    nodes_.screen = Add<graph::ScreenCaptureNode>(options_.video);
    graph::OutputPort* screen = nodes_.screen->Outputs()[0];
    if (!options_.camera.enabled) {
        return screen;
    }
    nodes_.camera = Add<graph::CameraCaptureNode>(devices_.camera(options_.camera.device_id));
    auto* compositor = Add<graph::VideoCompositorNode>(options_.camera);
    graph_->Connect(screen, compositor->Inputs()[0], graph::LinkCapacity::ForFrames(kVideoDepth));
    graph_->Connect(nodes_.camera->Outputs()[0], compositor->Inputs()[1],
                    graph::LinkCapacity::ForFrames(kCameraDepth));
    return compositor->Outputs()[0];
}

graph::OutputPort* RecordingGraph::AddAudioMix() {
    const int inputs = (options_.system_audio.enabled ? 1 : 0) + (options_.microphone.enabled ? 1 : 0);
    nodes_.mixer = Add<graph::AudioMixerNode>(inputs);
    int next_input = 0;
    if (options_.system_audio.enabled) {
        nodes_.system_input = next_input++;
        nodes_.system_audio = AddAudioSource(AudioDeviceKind::kOutput, options_.system_audio, nodes_.system_input);
    }
    if (options_.microphone.enabled) {
        nodes_.microphone_input = next_input++;
        nodes_.microphone = AddAudioSource(AudioDeviceKind::kInput, options_.microphone, nodes_.microphone_input);
    }
    return nodes_.mixer->Outputs()[0];
}

graph::AudioCaptureNode* RecordingGraph::AddAudioSource(AudioDeviceKind kind, const AudioCaptureOptions& options,
                                                        int mixer_input) {
    auto* source = Add<graph::AudioCaptureNode>(
        kind, [create = devices_.audio, kind, id = options.device_id] { return create(kind, id); });
    graph_->Connect(source->Outputs()[0], nodes_.mixer->Inputs()[static_cast<size_t>(mixer_input)],
                    graph::LinkCapacity::ForFrames(kAudioDepth));
    nodes_.mixer->SetGain(mixer_input, options.volume);
    return source;
}

void RecordingGraph::AddEncoder(graph::OutputPort* from, EncodeParams params, int depth, graph::InputPort* to) {
    auto* encoder = Add<graph::EncoderNode>(std::move(params));
    graph_->Connect(from, encoder->Inputs()[0], graph::LinkCapacity::ForFrames(depth));
    graph_->Connect(encoder->Outputs()[0], to, graph::LinkCapacity::ForPackets());
}

void RecordingGraph::End() {
    FreezeElapsed();
    graph_->SendCommand({graph::CommandType::kEndOfStream});
}

void RecordingGraph::Stop() {
    if (graph_) {
        FreezeElapsed();
        graph_->Stop();
    }
}

void RecordingGraph::RemoveFile() const {
    std::error_code error;
    if (!std::filesystem::remove(std::filesystem::u8path(options_.output_path), error)) {
        SPDLOG_WARN("Recorder: cannot remove '{}': {}", options_.output_path, error.message());
    }
}

bool RecordingGraph::IsFileComplete(const graph::GraphMessage& message) const {
    return message.type == graph::GraphMessageType::kEos && message.source == nodes_.mux;
}

double RecordingGraph::RunningTime() const {
    const IClock* clock = graph_->MasterClock();
    return clock ? std::max(0.0, clock->Get()) : 0.0;
}

void RecordingGraph::FreezeElapsed() {
    if (final_elapsed_ < 0.0) {
        final_elapsed_ = RunningTime();
    }
}

RecordingSources RecordingGraph::Sources() const {
    return {nodes_.system_audio != nullptr, nodes_.microphone != nullptr, nodes_.camera != nullptr,
            graph_->GpuDevice() != nullptr};
}

RecordingStats RecordingGraph::Stats() const {
    RecordingStats stats;
    const double final_elapsed = final_elapsed_;
    stats.elapsed_seconds = final_elapsed >= 0.0 ? final_elapsed : RunningTime();
    stats.frames_captured = nodes_.screen->FramesCaptured();
    stats.frames_dropped = nodes_.screen->FramesDropped();
    if (nodes_.system_input >= 0) {
        stats.system_audio_level = nodes_.mixer->TakeLevel(nodes_.system_input);
    }
    if (nodes_.microphone_input >= 0) {
        stats.microphone_level = nodes_.mixer->TakeLevel(nodes_.microphone_input);
    }
    std::error_code error;
    const auto size = std::filesystem::file_size(std::filesystem::u8path(options_.output_path), error);
    stats.bytes_written = error ? 0 : static_cast<int64_t>(size);
    return stats;
}

void RecordingGraph::SetVolume(AudioSourceKind source, float volume) {
    const int input = source == AudioSourceKind::kSystemAudio ? nodes_.system_input : nodes_.microphone_input;
    if (input >= 0) {
        nodes_.mixer->SetGain(input, volume);
    }
}

}  // namespace mvp