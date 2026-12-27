## Why

- `Recorder::Start()` 在界面线程上打开所有设备，叠加摄像头时界面会停到驱动返回为止。
- 倒计时结束后才开始打开设备，录制总要再晚一会儿。
- 设备打不开时，要等倒计时走完才知道。
- 测试时发现：窗口录制暂停后继续，第一帧是暂停期间的旧画面。

## What Changes

- 设备在录制线程上打开，倒计时一开始就打开；倒计时结束时立即开始录制
- 设备还没准备好时进入"正在启动…"，屏幕中央显示"…"，可以取消
- 可选设备打不开时，在倒计时数字下方提示；屏幕或输出打不开时立即结束倒计时
- 取消后界面立即恢复，设备在后台关闭，不留下文件；马上重新开始时，等设备释放后再打开
- 实时源在正式开始之前与暂停时一样：设备照常运行，数据丢弃
- 取消倒计时后，状态行恢复为"就绪"（原来停在"即将开始…"）
- **BREAKING**（`mvp::Recorder`）：`Start(options)` 拆分为 `Prepare(options)` 与 `Start()`；新增 `Cancel()`、状态回调、`kPreparing`/`kReady` 与 `kNotStarted`/`kCancelled`
- **BREAKING**（`mvp::CameraPreview`）：`Release()` 移除，改为 `Stop(on_released)`

## Capabilities

### New Capabilities

### Modified Capabilities
- `screen-recorder`：准备、开始与取消；预览的释放通知
- `live-capture-sources`：开始之前的空转
- `recorder-ui`：倒计时期间准备设备、"正在启动"阶段

## Impact

- 代码：`recorder/recording_graph`、`recorder/recording_worker`（新增，由 `recorder.cc` 拆出）；`live_source_node`、`screen_capture_node`、`window_picture_source`、`camera_preview_worker`；`recording_controller`、`recorder_page`、`camera_section`、`countdown_overlay`
- 测试：新增界面测试目标 `mvp_recorder_ui_tests`
- 麦克风的使用提示、摄像头指示灯比正式录制早亮，早的时间为倒计时时长