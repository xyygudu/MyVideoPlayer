## MODIFIED Requirements

### Requirement: 屏幕采集后端
`capture::CreateScreenSource()` SHALL 按 `CaptureMode` 解析目标：`kMonitor`（显示器 id，空为主显示器）、`kRegion`（物理像素矩形）、`kWindow`（窗口可见边框，大小以开始时为准、位置每帧跟随，最小化/关闭时保持最后一帧）。宽高 SHALL 向下取偶，小于 16 时打开失败。Windows 实现 SHALL 在 `kAuto`/`kDesktopDuplication` 且区域完全位于一块显示器内时使用 DXGI 桌面复制，否则或其不可用（旋转屏、HDR 模式的显示器、非 8 位 BGRA 桌面图像、复制失败）时使用 GDI `BitBlt(CAPTUREBLT)`；DXGI 运行中失效 SHALL 自动切换到 GDI。采集线程 SHALL 使用每显示器 DPI 感知，并在采集期间将系统计时器精度设为 1ms。

#### Scenario: 指定桌面复制
- **WHEN** 以 `kDesktopDuplication` 录制主显示器内的区域
- **THEN** 日志显示 "DXGI desktop duplication"，录像内容与屏幕一致

#### Scenario: 空区域
- **WHEN** 区域宽或高为 0
- **THEN** 屏幕源打开失败，`Recorder::Start()` 返回 false

#### Scenario: HDR 显示器上的颜色
- **WHEN** 显示器处于 HDR 模式，屏幕上显示 sRGB (0,192,0) 的纯色
- **THEN** 录像中该颜色仍为 (0,192,0)，不会过曝为 (0,255,0)

### Requirement: AudioCaptureNode 采集环回或麦克风
`AudioCaptureNode(kind, device_id)` SHALL 以设备混音格式输出音频帧（float/s16/s32 交错），每 10ms 读取一次设备缓冲。`kOutput` SHALL 以 WASAPI 环回采集该输出设备正在播放的声音，`kInput` 采集麦克风；`device_id` 为空时使用系统默认设备，并 SHALL 在系统切换默认设备（控制台角色）时立即关闭并打开新的默认设备。每个包的 pts SHALL 为 `Now() − age`，`age` 由设备给出的首样本 QPC 时间戳计算（限制在 0..1 秒）。设备失效（拔出、禁用）时 SHALL 关闭并每秒重试打开，期间不产生数据、不上报错误。

#### Scenario: 拔出耳机
- **WHEN** 录制中默认输出设备被拔出
- **THEN** 录制继续，该段音频为静音；设备恢复（或默认设备切换后重开）后继续采集

#### Scenario: 录制中插上耳机
- **WHEN** 以系统默认设备录制系统声音时，Windows 把默认输出切换到刚插上的耳机
- **THEN** 节点不等待重试间隔，立即改为采集耳机正在播放的声音
