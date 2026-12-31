# frame-position Specification

## Purpose

区分播放器的主时钟进度、已显示画面的时间戳和源视频的帧率，说明界面在估算帧位置或读取实际画面时应当使用哪一种信息。

## 历史记录（非现行要求）

以下是[早期帧号显示方案](../../changes/archive/2026-05-01-add-frame-position-tracking/proposal.md)的接口和场景。旧 `Player` 和 `CurrentVideoPosition()` 不属于现行公共接口。

### Video PTS tracking
系统 SHALL 在 `PlayerImpl` 中维护 `std::atomic<double> video_pts_`，记录最后渲染到屏幕的视频帧的 PTS（秒）。

#### PTS updated after each frame render
- **WHEN** VideoRenderLoop 完成一帧的渲染回调
- **THEN** `video_pts_` 被更新为该帧的 PTS 值

#### PTS reset on seek
- **WHEN** 用户执行 Seek 操作后第一帧渲染完成
- **THEN** `video_pts_` 反映新位置的帧 PTS

#### PTS initial value
- **WHEN** 文件 Open 完成但尚未开始播放
- **THEN** `video_pts_` 为 0.0

### CurrentVideoPosition API
系统 SHALL 提供 `Player::CurrentVideoPosition()` 接口，返回当前屏幕显示帧的精确时间位置（秒）。

#### Read position during playback
- **WHEN** 视频正在播放
- **THEN** `CurrentVideoPosition()` 返回最后渲染帧的 PTS，与屏幕画面一致

#### Read position while paused
- **WHEN** 视频暂停
- **THEN** `CurrentVideoPosition()` 返回暂停时最后渲染帧的 PTS

### VideoFps API
系统 SHALL 提供 `Player::VideoFps()` 接口，返回视频流的平均帧率。

#### Query FPS after open
- **WHEN** 文件已成功 Open
- **THEN** `VideoFps()` 返回 `avg_frame_rate` 计算得到的 double 值（如 29.97, 25.0, 60.0）

#### Query FPS with no video stream
- **WHEN** 文件仅包含音频流
- **THEN** `VideoFps()` 返回 0.0

### UI frame position display
UI SHALL 在进度条区域显示当前帧号和总帧数，格式为 `Frame <current> / <total>`。

#### Display frame info during playback
- **WHEN** QTimer tick 且视频正在播放
- **THEN** UI 读取 `CurrentVideoPosition()` 和 `VideoFps()`，计算 frame_number = pts × fps，显示 `Frame 74 / 2700`

#### Display frame info for audio-only file
- **WHEN** 文件无视频流
- **THEN** 帧号显示区域隐藏或显示 N/A

## Requirements

### Requirement: 播放进度与已显示帧的位置
播放器 SHALL 按 [playback-control](../playback-control/spec.md) 的约定，通过 `CurrentPosition()` 报告主时钟位置，通过 `VideoFps()` 提供帧率，并在成功捕获的画面中返回对应帧的 PTS。

#### Scenario: 读取已显示的画面
- **WHEN** 用户暂停后成功调用 `MediaPlayer::CaptureFrame()`
- **THEN** 返回的 `pts` 对应这张画面，不由主时钟读数乘以帧率反推
