## ADDED Requirements

### Requirement: Recorder 在 GPU 上处理画面
`RecordOptions::gpu_processing` 为真（默认）且采集方式不为 `kGdi` 时，Recorder SHALL 为图创建驱动目标显示器的 GPU 设备。带设备的图无法打开、协商或准备时，SHALL 不带设备重建并重试。`Sources().gpu_processing` SHALL 报告本次录制是否使用 GPU 路径。两条路径录下的颜色 SHALL 一致。

#### Scenario: 默认录制
- **WHEN** 在支持的显卡上以默认选项录制
- **THEN** `Sources().gpu_processing` 为 true，每一帧颜色与屏幕相差不超过 2 个码值

#### Scenario: 没有可用的 GPU
- **WHEN** 创建设备失败
- **THEN** 录制在内存中进行，`Sources().gpu_processing` 为 false
