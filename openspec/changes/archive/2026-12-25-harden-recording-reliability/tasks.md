## 1. 颜色

- [x] 1.1 `display_color`：查询 HDR 状态与 SDR 白点；`DxgiGrabber` 遇 HDR 输出报告不支持
- [x] 1.2 测试：屏幕纯色窗口录制后解码比对 BT.709 YUV（自动、GDI）

## 2. 文件安全

- [x] 2.1 `MuxOptions::crash_safe`：混合 MP4 与逐包刷新，录屏启用
- [x] 2.2 `min_free_bytes` 与 `RecordResult::kDiskFull`，录屏页开始前检查与结束提示
- [x] 2.3 测试：录制中的文件副本可播放、结束后为普通 MP4；空间变少时优雅停止；空间不足拒绝开始

## 3. 音频设备

- [x] 3.1 `DefaultEndpointListener` 与 `AudioSource::ReadStatus`，`AudioCaptureNode` 立即重开
- [x] 3.2 测试：脚本化设备切换与丢失；监听器只理会对应方向的控制台角色

## 4. 选区

- [x] 4.1 `SnapToReachedEdges` 及单元测试
- [x] 4.2 真实进程界面验证 35 项：框选/取消、八向缩放、边框与控制条平移、贴边翻转、满高内嵌、点击与滚轮穿透、3 秒倒计时、录像逐像素无残留、强杀进程后文件可播放
