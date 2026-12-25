## MODIFIED Requirements

### Requirement: ScreenCaptureNode 以恒定时隙采集
`ScreenCaptureNode(VideoCaptureOptions)` SHALL 输出 BGRA 帧：图有 GPU 设备时为该设备域的硬件帧（`hw_sw_format` 为 `kRGB32`），否则为内存中的 `kRGB32` 帧，格式帧率为 `frame_rate`（限制在 1..120）。第 n 帧 SHALL 在运行时间到达 n/fps 时采集、pts 为 n/fps；采集落后时 SHALL 跳到当前时隙，把跳过的时隙计入 `FramesDropped()`，不补发。`FramesCaptured()` SHALL 统计成功送出的帧数。屏幕无法再采集时 SHALL 经总线上报 kError。

#### Scenario: 帧数与时长一致
- **WHEN** 以 30fps 录制 2 秒 640x360 区域
- **THEN** 输出约 60 帧（允许少量丢帧），时间戳都在 1/30 秒网格上

### Requirement: 屏幕采集后端
`capture::CreateScreenSource(options, device)` 在有设备且方式不为 `kGdi` 时 SHALL 返回画面留在该 GPU 上的屏幕源，否则返回内存屏幕源。两者 SHALL 按 `CaptureMode` 解析目标：`kMonitor`（显示器 id，空为主显示器）、`kRegion`（物理像素矩形）、`kWindow`（窗口可见边框，大小以开始时为准、位置每帧跟随，最小化/关闭时保持最后一帧）。宽高 SHALL 向下取偶，小于 16 时打开失败。Windows 实现 SHALL 在 `kAuto`/`kDesktopDuplication` 且区域完全位于一块显示器内时使用 DXGI 桌面复制，否则或其不可用（旋转屏、内存屏幕源遇到 HDR 模式的显示器、非预期格式的桌面图像、复制失败）时使用 GDI `BitBlt(CAPTUREBLT)`；DXGI 运行中失效 SHALL 自动切换到 GDI；GPU 屏幕源 SHALL 把 GDI 画面上传后继续。没有呈现时间的复制帧不含桌面内容（每次建立复制后的第一张即如此），SHALL NOT 作为画面使用。GPU 屏幕源在 HDR 显示器上 SHALL 以 FP16 复制桌面，除以 SDR 白点后编码为 sRGB。采集线程 SHALL 使用每显示器 DPI 感知，并在采集期间将系统计时器精度设为 1ms。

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

### Requirement: 光标与点击高亮绘制在画面中
`capture_cursor` 为真时，屏幕源 SHALL 在每帧画布上按当前光标形状与热点绘制鼠标指针；`highlight_clicks` 为真且左/右键按下时，SHALL 先在光标位置绘制半透明光圈（左键黄色、右键蓝色，半径随系统 DPI 缩放）。GPU 屏幕源绘制的光标 SHALL 与 GDI 绘制的一致，包括透明与反色光标。

#### Scenario: 录到指针
- **WHEN** 鼠标停在录制区域内
- **THEN** 录像中可见与屏幕相同的指针
