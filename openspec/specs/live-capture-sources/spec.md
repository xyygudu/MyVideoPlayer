# live-capture-sources Specification

## Purpose
Defines the live source nodes (LiveSourceNode and its screen, audio device
and camera subclasses), the platform capture backends behind
`capture::ScreenSource/AudioSource/CameraSource`, and device enumeration
(`CaptureDevices`).

## Requirements

### Requirement: LiveSourceNode 在设备线程上管理设备
系统 SHALL 提供 `LiveSourceNode` 基类（Source 类型、Active）。`Open()` SHALL 启动设备线程并等待其在该线程调用 `OpenDevice()` 的结果：成功时以设备报告的格式作为输出端口格式（媒体类型写入输出 caps），失败时节点进入 `kError`、线程结束、`Open()` 返回 false。设备线程 SHALL 从 `Prepare()` 起反复调用 `CaptureStep()`，结束时在同一线程调用 `CloseDevice()`。派生类 SHALL 在析构函数中调用 `Stop()`。

#### Scenario: 设备打不开
- **WHEN** 音频源的设备 id 不存在
- **THEN** `Open()` 返回 false，节点 `State()` 为 `kError`，没有遗留线程

#### Scenario: 打开但未启动就停止
- **WHEN** 图 Open 成功、Negotiate 失败后调用 `MediaGraph::Stop()`
- **THEN** 设备线程不进入采集，关闭设备后退出

### Requirement: 实时源共享主时钟并冻结到启动
每个 `LiveSourceNode` SHALL 通过 `ProvideClock()` 提供一个优先级为 50 的 `Clock`；`Prepare()` SHALL 将其复位到 0 并暂停，`Start()` SHALL 解除暂停。节点 SHALL 用 `MediaGraph::MasterClock()`（无主时钟时用自己的时钟）的当前值为数据打时间戳，使同一张图内所有实时源处于同一时间轴。

#### Scenario: 多个源同轴
- **WHEN** 屏幕源与系统声音源同时录制 2 秒
- **THEN** 两路时间戳都从 0 附近开始，结束时刻相差不超过一个视频帧间隔与一个音频块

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

### Requirement: kEndOfStream 结束实时流
收到 `OnCommand({kEndOfStream})` 时，实时源 SHALL 停止采集、在设备线程推送一个带当前 seek 世代的 EOS 缓冲，然后关闭设备；`InterruptDevice()` SHALL 让阻塞在设备读取中的 `CaptureStep()` 尽快返回。`Stop()` SHALL 中止采集而不推送 EOS。

#### Scenario: 优雅结束
- **WHEN** Recorder 广播 kEndOfStream
- **THEN** 屏幕、音频、摄像头节点各推送一次 EOS，日志记录 "end of stream"

### Requirement: ScreenCaptureNode 以恒定时隙采集
`ScreenCaptureNode(VideoCaptureOptions)` SHALL 输出 BGRA 帧：图有 GPU 设备时为该设备域的硬件帧（`hw_sw_format` 为 `kRGB32`），否则为内存中的 `kRGB32` 帧，格式帧率为 `frame_rate`（限制在 1..120）。第 n 帧 SHALL 在运行时间到达 n/fps 时采集、pts 为 n/fps；采集落后时 SHALL 跳到当前时隙，把跳过的时隙计入 `FramesDropped()`，不补发。`FramesCaptured()` SHALL 统计成功送出的帧数。屏幕无法再采集时 SHALL 经总线上报 kError。

#### Scenario: 帧数与时长一致
- **WHEN** 以 30fps 录制 2 秒 640x360 区域
- **THEN** 输出约 60 帧（允许少量丢帧），时间戳都在 1/30 秒网格上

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

### Requirement: 光标与点击高亮绘制在画面中
`capture_cursor` 为真时，屏幕源 SHALL 在每帧画布上按当前光标形状与热点绘制鼠标指针；`highlight_clicks` 为真且左/右键按下时，SHALL 先在光标位置绘制半透明光圈（左键黄色、右键蓝色，半径随系统 DPI 缩放）。GPU 屏幕源绘制的光标 SHALL 与 GDI 绘制的一致，包括透明与反色光标。

#### Scenario: 录到指针
- **WHEN** 鼠标停在录制区域内
- **THEN** 录像中可见与屏幕相同的指针

### Requirement: AudioCaptureNode 采集环回或麦克风
`AudioCaptureNode(kind, device_id)` SHALL 以设备混音格式输出音频帧（float/s16/s32 交错），每 10ms 读取一次设备缓冲。`kOutput` SHALL 以 WASAPI 环回采集该输出设备正在播放的声音，`kInput` 采集麦克风；`device_id` 为空时使用系统默认设备，并 SHALL 在系统切换默认设备（控制台角色）时立即关闭并打开新的默认设备。每个包的 pts SHALL 为 `Now() − age`，`age` 由设备给出的首样本 QPC 时间戳计算（限制在 −1..1 秒）；环回的时间戳是样本将被播放的时刻，`age` SHALL 可以为负。设备失效（拔出、禁用）时 SHALL 关闭并每秒重试打开，期间不产生数据、不上报错误。

#### Scenario: 拔出耳机
- **WHEN** 录制中默认输出设备被拔出
- **THEN** 录制继续，该段音频为静音；设备恢复（或默认设备切换后重开）后继续采集

#### Scenario: 录制中插上耳机
- **WHEN** 以系统默认设备录制系统声音时，Windows 把默认输出切换到刚插上的耳机
- **THEN** 节点不等待重试间隔，立即改为采集耳机正在播放的声音

#### Scenario: 环回时间戳晚于读取时刻
- **WHEN** 环回设备给出的时间戳比读取时刻晚 5 ms
- **THEN** 该包的 pts 为 `Now() + 5 ms`，不受读取线程何时醒来的影响

### Requirement: 音频交付不占用设备缓冲
采集端 SHALL 在调用任何可能等待下游的音频回调之前归还本次借用的设备缓冲。每次取得实际数据包后 SHALL 在同一设备线程恰好尝试归还一次，即使帧分配或复制失败；没有取得包时不得归还。交付的样本 SHALL 与设备缓冲的后续复用相互独立，时间戳仍以设备给出的首样本时刻为准。

#### Scenario: 下游因背压暂停接收
- **WHEN** 设备交付一个非静音包，回调在等待队列空间时阻塞
- **THEN** 回调开始时该包已经归还；设备改写原缓冲不改变回调收到的样本

#### Scenario: 环回静音包
- **WHEN** 设备以静音标记交付一包有样本数但无可读数据的音频
- **THEN** 归还包后交付相同样本数的零值数据，保留设备格式和首样本时间

#### Scenario: 无法制作独立副本
- **WHEN** 取得设备包后分配帧或复制样本失败
- **THEN** 归还该包，记录失败，不向下游交付本包，后续有效包仍可采集

#### Scenario: 设备在归还时失效
- **WHEN** 归还操作报告设备失效
- **THEN** 不重复归还，也不交付该包；按既有默认设备变更或设备丢失规则重开

#### Scenario: 包已被读空
- **WHEN** 读取报告当前没有数据包可借用
- **THEN** 不尝试归还、不调用下游回调，结束本轮读取

### Requirement: CameraCaptureNode 采集摄像头
`CameraCaptureNode(device_id)` SHALL 输出 BGR0 帧（第四字节未定义，不是 alpha：Media Foundation 的 RGB32 把它留为 0），pts 为帧到达时的运行时间。Windows 实现 SHALL 用 Media Foundation Source Reader（开启视频处理，以便解码 MJPEG 并转换为 RGB32），选择帧率不低于 24 中面积最接近 1280x720 的原生模式。读取失败或格式变化时 SHALL 关闭并每秒重开；`Interrupt()` 之后的所有读取 SHALL 立即返回。

#### Scenario: 摄像头被占用
- **WHEN** 录制中摄像头被其他程序独占
- **THEN** 节点每秒重试，录制不中断

### Requirement: CaptureDevices 枚举可录制的对象
`mvp::CaptureDevices` SHALL 提供：`Monitors()`（物理像素边界、恰有一个主显示器且原点为 (0,0)）、`Windows()`（可见、有标题、非工具窗口、未被 DWM 隐藏的顶层窗口，按 Z 序，边界为不含阴影的可见边框）、`WindowBounds(id)`（窗口关闭或最小化时为空）、`Cameras()`、`AudioDevices(kind)`（活动端点，标记默认设备）、`VideoEncoders()`（逐个打开 h264_nvenc、h264_qsv、h264_amf、libx264 会话，返回能打开的，硬件在前）。

#### Scenario: 编码器探测
- **WHEN** 机器有 NVIDIA 显卡但没有 Intel/AMD 编码器
- **THEN** `VideoEncoders()` 返回 {"h264_nvenc", "libx264"}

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

### Requirement: 压缩 HDR 高光
`VideoCaptureOptions::compress_highlights` 为真且显示器处于 HDR 模式时，GPU 屏幕源 SHALL 把比 SDR 白色更亮的内容压缩到白色以下，而不是截断：线性值不超过 SDR 白色 0.6 倍的像素 SHALL 与截断时完全相同；以上 SHALL 单调平滑地压缩，最亮的高光（显示器最高亮度与 1000 尼特中较大者）对应 sRGB 255；同一像素的各分量 SHALL 按同一比例缩放。默认 SHALL 为假。GDI 与内存屏幕源不受此选项影响。

#### Scenario: 高光保留层次
- **WHEN** SDR 白色为 240 尼特的 HDR 屏幕上显示白色 1、1.5、2、3 倍亮度的色带
- **THEN** 打开选项时录为依次变亮的四种灰度，SDR 白色约为 231；关闭时都录为 255

#### Scenario: 普通内容
- **WHEN** 打开选项，录制 sRGB 码值不超过 200 的内容
- **THEN** 颜色与关闭选项时完全相同

### Requirement: 查询 HDR 显示器
`CaptureDevices::HasHdrMonitor()` SHALL 返回调用时是否有显示器处于 HDR 模式。

#### Scenario: 开启 HDR 后查询
- **WHEN** 程序运行期间在 Windows 设置中为显示器打开 HDR，然后调用
- **THEN** 返回 true

### Requirement: 音频设备源移交自有帧
音频设备源 SHALL 通过项目的帧类型向采集节点移交样本所有权，另传以秒计的首样本时间差。节点 SHALL 能直接把该帧移动到传输缓冲，不依赖设备私有指针、第三方帧描述符或额外的样本复制。设备借用期、归还失败处理和时间差截限保持不变。

#### Scenario: 回调结束后消费
- **WHEN** 采集节点将帧移入队列，回调已经退出且设备复用了原缓冲
- **THEN** 消费者仍可读取原样本、采样率、样本数、采样格式和声道布局；从交付到出队使用同一份样本存储

#### Scenario: 负时间差
- **WHEN** 环回音频的首样本将在交付后 5 ms 播放
- **THEN** 采集节点以交付时的运行时间加 5 ms 形成时间戳，不改用裸帧时间或出队时间

#### Scenario: 默认设备重开后格式变化
- **WHEN** 默认输出从立体声浮点设备切换到另一种采样率和声道布局的整数设备
- **THEN** 新帧保留新设备的实际样本格式和布局，已排队帧仍可按旧格式读取，采集节点无需解读平台格式编号
