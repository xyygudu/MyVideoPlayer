## Why

窗口录制抓的是窗口所在的屏幕区域：被别的窗口挡住就录到别的窗口，窗口变大的部分被裁掉。它还只能用 GDI，1080p60 占用约 49% 个核心。

## What Changes

- 窗口模式在"自动"方式下改用 Windows.Graphics.Capture（WGC），只录窗口本身，不受遮挡影响
- 窗口大小改变时，画面在固定尺寸的录像中居中：放得下就保持原始像素，放不下就等比缩小
- GPU 屏幕源的取图方式改为可替换的 `PictureSource`（桌面复制、窗口捕获、GDI），失效时统一退回 GDI
- 选择"桌面复制"或"GDI"时仍录窗口所在的屏幕区域，用于需要录到弹出菜单的场合
- 录制外框按窗口的实际大小跟随，窗口最小化时隐藏

## Capabilities

### New Capabilities

### Modified Capabilities
- `live-capture-sources`：窗口目标的采集方式与尺寸变化
- `recorder-ui`：窗口模式外框、捕获方式提示

## Impact

- 代码：`capture/win/picture_source`、`window_picture_source`（新增）、`gpu_screen_source`、`capture_target`、`desktop_compose_ps.hlsl`；`recording_controller`、`recorder_page`
- 构建：链接 `runtimeobject`
- 公共接口不变；`CaptureMode::kWindow` 的含义更新
