## MODIFIED Requirements

### Requirement: CameraPreview 预览摄像头
`mvp::CameraPreview::Start(device_id, max_width, on_frame, on_failed)` SHALL 立即返回，在内部线程以 `CameraCaptureNode` → `FrameCallbackSinkNode` 两节点图打开摄像头，把每帧转换为宽度不超过 `max_width` 的 RGBA `CapturedFrame` 交给 `on_frame`；摄像头打不开时 SHALL 调用 `on_failed`。`Stop()` SHALL 立即返回，返回后不再有回调，摄像头在后台关闭。`Release()` SHALL 在 `Stop()` 的基础上等到摄像头可供他人使用。再次 `Start()` 时 SHALL 先关闭前一个摄像头再打开新的；尚未开始打开就被取代的摄像头 SHALL 不被打开。

#### Scenario: 录制前预览
- **WHEN** 页面显示且启用了摄像头叠加
- **THEN** 预览区显示摄像头实时画面；录制打开设备之前预览已释放摄像头

#### Scenario: 打开很慢的摄像头
- **WHEN** 摄像头需要 1 秒才能打开
- **THEN** `Start()` 与 `Stop()` 都不等待它

#### Scenario: 快速切换
- **WHEN** 摄像头 A 正在打开时依次选择 B、C
- **THEN** 只打开 A 与 C，且不会同时打开；只有 C 的画面被交付