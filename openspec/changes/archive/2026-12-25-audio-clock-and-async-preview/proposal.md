## Why

- 声卡按自己的晶振计数，录制时间轴用系统时钟，两者的微小偏差会一直累积；超过 20 ms 时混音时间线插入静音或丢弃样本，听起来是一次断音。
- 摄像头预览在界面线程打开和关闭设备，驱动要多久，界面就停多久。
- 用真实声卡验证时发现：系统声音的时间戳被截断，实际用的是"读到数据的时刻"，带有最多约 10 ms 的抖动。

## What Changes

- 每路音频输入按时间戳估计设备时钟的偏差，用重采样连续微调，不再累积到跳变
- 环回音频保留设备给出的时间戳（可以指向稍后的播放时刻）
- 摄像头预览在自己的线程里打开和关闭设备；界面显示"正在打开摄像头…"
- 录制打开设备之前等待预览释放摄像头
- 倒计时取消或录制启动失败后恢复预览（原来会停在"预览已暂停"）
- **BREAKING**（`mvp::CameraPreview`）：`Start()` 不再返回是否成功，改为失败回调；`IsRunning()` 移除；新增 `Release()`

## Capabilities

### New Capabilities

### Modified Capabilities
- `live-av-mixing`：混音输入跟随设备时钟
- `live-capture-sources`：环回时间戳的范围
- `screen-recorder`：`CameraPreview` 的异步接口
- `recorder-ui`：录制流程中预览的停止与恢复

## Impact

- 代码：`audio/live_audio_input`、`audio/drift_compensator`、`recorder/camera_preview_worker`（新增）；`audio_resampler`、`audio_mixer_node`、`wasapi_source`、`camera_capture_node`、`camera_section`、`recording_controller`、`recorder_page`
- 依赖不变