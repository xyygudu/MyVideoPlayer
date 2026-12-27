#include "mvp/recorder.h"

#include <utility>

#include "recorder/recording_worker.h"

namespace mvp {

Recorder::Recorder() : worker_(std::make_unique<RecordingWorker>()) {}
Recorder::~Recorder() = default;

bool Recorder::Prepare(const RecordOptions& options) { return worker_->Prepare(options); }
void Recorder::Start() { worker_->Start(); }
void Recorder::Pause() { worker_->SetPaused(true); }
void Recorder::Resume() { worker_->SetPaused(false); }
void Recorder::Stop() { worker_->Stop(); }
void Recorder::Cancel() { worker_->Cancel(); }
RecorderState Recorder::State() const { return worker_->State(); }
RecordingStats Recorder::Stats() const { return worker_->Stats(); }
RecordingSources Recorder::Sources() const { return worker_->Sources(); }
void Recorder::SetVolume(AudioSourceKind source, float volume) { worker_->SetVolume(source, volume); }
void Recorder::SetStateCallback(StateCallback cb) { worker_->SetStateCallback(std::move(cb)); }
void Recorder::SetCompletionCallback(CompletionCallback cb) { worker_->SetCompletionCallback(std::move(cb)); }

}  // namespace mvp