## Why

补做 `redesign-region-recording-ux` 欠下的界面验证、并审查录制链路后，发现几类会让用户丢内容或录错内容的问题：

1. **HDR 屏录像过曝**：`IDXGIOutput1::DuplicateOutput` 把 HDR 桌面（线性光，SDR 白点为 80 尼特的数倍）截断为 8 位 BGRA，约 sRGB 156 以上全部变成纯白；
2. **MP4 中断即全损**：moov 只在写尾时写入，进程崩溃、断电或磁盘写满都会留下无法播放的文件，且没有任何磁盘空间检查；
3. **切换默认音频设备后无声**：录制中插上耳机，环回仍然录原来的扬声器，之后的系统声音全部丢失；
4. **选区贴不到屏幕边缘**：抓取点在选区外侧，光标被屏幕边缘挡住时选区还差 5~50 像素。

## What Changes

- HDR 输出不再使用 8 位桌面复制，改用颜色正确的 GDI；HDR 状态变化导致复制失效时同样生效
- 录屏的 MP4/MOV 以 `hybrid_fragmented` 写入：录制中是分段 MP4，正常结束时转换为普通 MP4；每个包写入后立即刷到操作系统
- `RecordOptions::min_free_bytes`（默认 200 MB）：空间不足时不开始；录制中低于该值时优雅停止并得到完整文件，结果为新增的 `RecordResult::kDiskFull`
- 默认设备模式注册 `IMMNotificationClient`，系统切换默认设备时立即改录新设备
- 拖动选区时，光标到达屏幕边缘的一侧自动贴边

## Capabilities

### New Capabilities

### Modified Capabilities
- `live-capture-sources`：HDR 输出的采集方式；音频源跟随默认设备
- `graph-transcode`：MuxNode 的防损坏写入选项
- `screen-recorder`：磁盘空间保护与 `kDiskFull`
- `recorder-ui`：磁盘空间提示；选区贴边

## Impact

- 公共头文件：`record_options.h`（`min_free_bytes`）、`recorder.h`（`RecordResult::kDiskFull`）
- 代码：`capture/win/display_color`（新增）、`screen_grabbers`、`wasapi_source`、`audio_endpoints`、`audio_source.h`、`audio_capture_node`、`mux_node`、`recorder`；`src/app/` 的 `region_geometry`、`region_frame`、`recording_controller`、`recorder_page`
- 转码输出不受影响（可重做，不启用防损坏写入）
