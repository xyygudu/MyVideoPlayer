## Why

HDR 屏幕上比 SDR 白色更亮的内容（HDR 游戏、视频的高光）录下来是一片白，没有层次。录制真正的 HDR 文件可以解决，但在很多播放器和网站上颜色会发灰，分享不便。

## What Changes

- 新增选项"保留高光层次"：把高光压缩到白色以下的范围，录像仍是普通 SDR 视频
- 默认关闭：打开后，接近白色的普通内容会稍微变暗
- 没有显示器开启 HDR，或捕获方式为 GDI 时，选项禁用并说明原因

## Capabilities

### New Capabilities

### Modified Capabilities
- `live-capture-sources`：HDR 高光的压缩；查询是否有 HDR 显示器
- `recorder-ui`：选项

## Impact

- 公共接口：`VideoCaptureOptions::compress_highlights`、`CaptureDevices::HasHdrMonitor()`
- 代码：`desktop_compose_ps.hlsl`、`capture/win/display_color`、`picture_source`、`gpu_screen_source`、`desktop_compose.h`（由 `gpu_screen_source.cc` 移出，供测试使用）；`recorder_page`
- 依赖与编码流程不变