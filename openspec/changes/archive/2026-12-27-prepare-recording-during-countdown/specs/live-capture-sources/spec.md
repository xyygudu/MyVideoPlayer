## RENAMED Requirements

- FROM: `### Requirement: 实时源在暂停时丢弃数据`
- TO: `### Requirement: 实时源空转时丢弃数据`

## MODIFIED Requirements

### Requirement: LiveSourceNode 在设备线程上管理设备
系统 SHALL 提供 `LiveSourceNode` 基类（Source 类型、Active）。`Open()` SHALL 启动设备线程并等待其在该线程调用 `OpenDevice()` 的结果：成功时以设备报告的格式作为输出端口格式（媒体类型写入输出 caps），失败时节点进入 `kError`、线程结束、`Open()` 返回 false。设备线程 SHALL 从 `Prepare()` 起反复调用 `CaptureStep()`，结束时在同一线程调用 `CloseDevice()`。派生类 SHALL 在析构函数中调用 `Stop()`。

#### Scenario: 设备打不开
- **WHEN** 音频源的设备 id 不存在
- **THEN** `Open()` 返回 false，节点 `State()` 为 `kError`，没有遗留线程

#### Scenario: 打开但未启动就停止
- **WHEN** 图 Open 成功、Negotiate 失败后调用 `MediaGraph::Stop()`
- **THEN** 设备线程不进入采集，关闭设备后退出

### Requirement: 实时源空转时丢弃数据
`Start()` 之前以及 `SetPaused(true)` 之后，实时源 SHALL 空转：设备照常运行，`Emit()` 丢弃数据（返回 true）。开始或恢复后，设备在空转期间排队的声音与画面 SHALL NOT 进入输出。图暂停同时冻结所有时钟，因此恢复后时间戳从暂停时刻继续。`Emit()` SHALL 在下游链路已中止时返回 false，并使 `Capturing()` 变为 false。

#### Scenario: 暂停时长不进入文件
- **WHEN** 录制 1 秒、暂停 1 秒、再录制 1 秒后停止
- **THEN** 输出视频时长约 2 秒，约 60 帧（30fps）

#### Scenario: 暂停期间窗口内容变化
- **WHEN** 窗口录制暂停期间，窗口画了几种颜色后恢复原样，再继续录制
- **THEN** 录像的每一帧都是原来的颜色

#### Scenario: 提前打开声卡
- **WHEN** 设备打开 4 秒后才开始录制，期间一直在播放声音
- **THEN** 录音中没有开始之前的声音
### Requirement: 屏幕采集后端
`capture::CreateScreenSource(options, device)` 在有设备且方式不为 `kGdi` 时 SHALL 返回画面留在该 GPU 上的屏幕源，否则返回内存屏幕源。两者 SHALL 按 `CaptureMode` 解析目标：`kMonitor`（显示器 id，空为主显示器）、`kRegion`（物理像素矩形）、`kWindow`（窗口可见边框，录像尺寸以开始时为准、位置每帧跟随，最小化/关闭时保持最后一帧；GPU 屏幕源的自动方式见「窗口本身的采集」）。宽高 SHALL 向下取偶，小于 16 时打开失败。Windows 实现 SHALL 在 `kAuto`/`kDesktopDuplication` 且区域完全位于一块显示器内时使用 DXGI 桌面复制，否则或其不可用（旋转屏、内存屏幕源遇到 HDR 模式的显示器、非预期格式的桌面图像、复制失败）时使用 GDI `BitBlt(CAPTUREBLT)`；DXGI 运行中失效 SHALL 自动切换到 GDI；GPU 屏幕源 SHALL 把 GDI 画面上传后继续。没有呈现时间的复制帧不含桌面内容（每次建立复制后的第一张即如此），SHALL NOT 作为画面使用。GPU 屏幕源在 HDR 显示器上 SHALL 以 FP16 复制桌面，除以 SDR 白点后编码为 sRGB。采集线程 SHALL 使用每显示器 DPI 感知，并在采集期间将系统计时器精度设为 1ms。

#### Scenario: 指定桌面复制
- **WHEN** 以 `kDesktopDuplication` 录制主显示器内的区域
- **THEN** 日志显示 "DXGI desktop duplication"，录像内容与屏幕一致

#### Scenario: 空区域
- **WHEN** 区域宽或高为 0
- **THEN** 屏幕源打开失败，录制以 `kNotStarted` 完成

#### Scenario: HDR 显示器上的颜色
- **WHEN** 显示器处于 HDR 模式，屏幕上显示 sRGB (0,192,0) 的纯色
- **THEN** 录像中该颜色仍为 (0,192,0)，不会过曝为 (0,255,0)

#### Scenario: 第一帧不是黑的
- **WHEN** 在静止的桌面上开始录制
- **THEN** 录像从第一帧起就是桌面画面
