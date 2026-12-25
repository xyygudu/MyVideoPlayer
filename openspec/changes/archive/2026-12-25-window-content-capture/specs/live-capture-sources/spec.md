## MODIFIED Requirements

### Requirement: 屏幕采集后端
`capture::CreateScreenSource(options, device)` 在有设备且方式不为 `kGdi` 时 SHALL 返回画面留在该 GPU 上的屏幕源，否则返回内存屏幕源。两者 SHALL 按 `CaptureMode` 解析目标：`kMonitor`（显示器 id，空为主显示器）、`kRegion`（物理像素矩形）、`kWindow`（窗口可见边框，录像尺寸以开始时为准、位置每帧跟随，最小化/关闭时保持最后一帧；GPU 屏幕源的自动方式见「窗口本身的采集」）。宽高 SHALL 向下取偶，小于 16 时打开失败。Windows 实现 SHALL 在 `kAuto`/`kDesktopDuplication` 且区域完全位于一块显示器内时使用 DXGI 桌面复制，否则或其不可用（旋转屏、内存屏幕源遇到 HDR 模式的显示器、非预期格式的桌面图像、复制失败）时使用 GDI `BitBlt(CAPTUREBLT)`；DXGI 运行中失效 SHALL 自动切换到 GDI；GPU 屏幕源 SHALL 把 GDI 画面上传后继续。没有呈现时间的复制帧不含桌面内容（每次建立复制后的第一张即如此），SHALL NOT 作为画面使用。GPU 屏幕源在 HDR 显示器上 SHALL 以 FP16 复制桌面，除以 SDR 白点后编码为 sRGB。采集线程 SHALL 使用每显示器 DPI 感知，并在采集期间将系统计时器精度设为 1ms。

#### Scenario: 指定桌面复制
- **WHEN** 以 `kDesktopDuplication` 录制主显示器内的区域
- **THEN** 日志显示 "DXGI desktop duplication"，录像内容与屏幕一致

#### Scenario: 空区域
- **WHEN** 区域宽或高为 0
- **THEN** 屏幕源打开失败，`Recorder::Start()` 返回 false

#### Scenario: HDR 显示器上的颜色
- **WHEN** 显示器处于 HDR 模式，屏幕上显示 sRGB (0,192,0) 的纯色
- **THEN** 录像中该颜色仍为 (0,192,0)，不会过曝为 (0,255,0)

#### Scenario: 第一帧不是黑的
- **WHEN** 在静止的桌面上开始录制
- **THEN** 录像从第一帧起就是桌面画面

## ADDED Requirements

### Requirement: 窗口本身的采集
`kWindow` 且方式为 `kAuto` 时，GPU 屏幕源 SHALL 用 Windows.Graphics.Capture 采集窗口本身，与遮挡它的窗口无关；窗口弹出的菜单与对话框不在画面中。会话无法建立、不能关闭系统光标（早于 Windows 10 2004）或 1 秒内没有画面时，SHALL 改为采集窗口所在的屏幕区域；方式不为 `kAuto` 时同样采集屏幕区域。画面 SHALL 在固定的录像尺寸内居中：不超出时保持原始像素，超出时等比缩小，其余为黑色。光标 SHALL 只在指向该窗口或其拥有的窗口时绘制。反复录制 SHALL NOT 因系统捕获组件被卸载而崩溃。

#### Scenario: 窗口被遮挡
- **WHEN** 录制窗口的过程中，另一个窗口完全盖住它
- **THEN** 每一帧都是被录制的窗口，没有遮挡物

#### Scenario: 窗口改变大小
- **WHEN** 以 320x240 开始录制后，窗口变为 960x480
- **THEN** 录像仍为 320x240，窗口画面缩小为 320x160 并居中，即使窗口此后没有重绘

#### Scenario: 最小化
- **WHEN** 录制中窗口被最小化
- **THEN** 录像停在最后的画面，恢复后继续
