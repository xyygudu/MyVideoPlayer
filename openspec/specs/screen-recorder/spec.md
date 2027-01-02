# screen-recorder Specification

## Purpose
Defines the `mvp::Recorder` and `mvp::CameraPreview` facades: how a
recording graph is built, degraded when optional devices fail, paused,
finished and reported.

## Requirements

### Requirement: Recorder 构建录屏图
`mvp::Recorder::Prepare(RecordOptions)` SHALL 立即返回，在录制线程上建立并打开图：`ScreenCaptureNode`（启用摄像头时经 `VideoCompositorNode` 与 `CameraCaptureNode` 合成）→ 视频 `EncoderNode` → `MuxNode` 视频输入；启用系统声音或麦克风时，各自的 `AudioCaptureNode` → `AudioMixerNode` → 音频 `EncoderNode` → `MuxNode` 音频输入。容器由输出文件扩展名决定。期间状态为 `kPreparing`，图 Open/Negotiate/Prepare 全部成功后 SHALL 进入 `kReady` 并经状态回调通知；屏幕或输出打不开时 SHALL 以 `kNotStarted` 完成，不留下文件。上一次录制尚未完成时 `Prepare()` SHALL 返回 false。

#### Scenario: 屏幕加系统声音
- **WHEN** 录制主显示器并启用系统声音 5 秒后停止
- **THEN** 文件含 H.264 视频与 48kHz 立体声 AAC 音频，两者时长相差小于 0.1 秒

#### Scenario: 空区域
- **WHEN** 以宽高为 0 的区域调用 `Prepare()`
- **THEN** 不等 `Start()`，完成回调收到 `kNotStarted`，没有输出文件

### Requirement: Recorder 选择实时编码参数
Recorder SHALL 只采用 `video_encoder` 的编码器名与 `crf`：码率控制固定为恒定质量；预设由编码器决定（libx264 `veryfast`、*_nvenc `p4`、*_qsv `veryfast`、其余不设）；GOP 为 2 秒的帧数；libx264 最多 2 个 B 帧，硬件编码器不使用 B 帧。音频使用 `audio_encoder` 原样参数。

#### Scenario: NVENC
- **WHEN** 选择 h264_nvenc、画质 23
- **THEN** 编码器以 CQ 23、预设 p4 打开，GOP 为帧率 × 2

### Requirement: 打不开的可选源被剔除
图 Open 失败且失败节点（`State()==kError`）是摄像头、麦克风或系统声音时，Recorder SHALL 记录告警、在选项中去掉该源并重建图重试，直到成功或失败的是屏幕/输出。`Sources()` SHALL 从 `kReady` 起报告本次录制实际包含的系统声音、麦克风、摄像头。

#### Scenario: 不存在的麦克风与摄像头
- **WHEN** 麦克风与摄像头都给了不存在的设备 id
- **THEN** 录制照常进行，`Sources()` 中二者为 false，文件没有音频流

### Requirement: Recorder 暂停与音量
`Pause()`/`Resume()` SHALL 在 `kRecording`/`kPaused` 间切换，通过 `MediaGraph::SetPaused` 冻结全部时钟，暂停的时长不进入文件。`SetVolume(source, volume)` SHALL 从 `Prepare()` 起有效，录制中即时改变对应混音输入的增益。

#### Scenario: 暂停一秒
- **WHEN** 录 1 秒、暂停 1 秒、再录 1 秒
- **THEN** 文件约 2 秒

### Requirement: Recorder 停止与完成回调
录制中的 `Stop()` SHALL 立即返回并进入 `kStopping`：广播 `kEndOfStream`，各源推 EOS，编码器冲刷，MuxNode 写尾后经总线上报 kEos，此时完成回调以 `kSucceeded`（因磁盘空间不足提前停止时为 `kDiskFull`）调用一次并回到 `kIdle`。任何节点上报 kError，或停止后 15 秒仍未完成，SHALL 以 `kFailed` 完成（MuxNode 中止时仍写尾，已编码的内容可播放）。每次被接受的 `Prepare()` SHALL 对应恰好一次完成回调，在所有设备关闭之后于内部线程调用，可在回调中销毁 Recorder 或准备新录制。析构 SHALL 中止录制且不调用回调；已开始的录制仍写尾，尚未开始的不留下文件。

#### Scenario: 正常停止
- **WHEN** 录制中调用 `Stop()`
- **THEN** `State()` 立即为 `kStopping` 或 `kIdle`，随后回调收到 `kSucceeded`，`State()` 为 `kIdle`

### Requirement: Recorder 统计
`Stats()` SHALL 返回：已录制时长（主时钟，暂停不计；`Stop()` 时冻结）、输出文件当前大小、屏幕已采集帧数与丢帧数、系统声音与麦克风自上次调用以来的峰值电平（已乘音量）。

#### Scenario: 录制中查询
- **WHEN** 录制 1.5 秒时调用 `Stats()`
- **THEN** 时长约 1.5 秒，采集帧数大于 25，文件大小大于 0

### Requirement: CameraPreview 预览摄像头
`mvp::CameraPreview::Start(device_id, max_width, on_frame, on_failed)` SHALL 立即返回，在内部线程以 `CameraCaptureNode` → `FrameCallbackSinkNode` 两节点图打开摄像头，把每帧转换为宽度不超过 `max_width` 的不透明 RGBA `CapturedFrame`，仅在转换完整时交给 `on_frame`；摄像头打不开时 SHALL 调用 `on_failed`。单帧转换失败或输出行数不完整时 SHALL 记录原因、跳过该帧并继续预览，不调用 `on_failed`。`Stop(on_released)` SHALL 立即返回，返回后不再有画面或失败回调，摄像头在后台关闭；摄像头可供他人使用时（本来就没有打开则立即）SHALL 在内部线程调用一次 `on_released`，除非此前又调用了 `Start()` 或对象已析构。再次 `Start()` 时 SHALL 先关闭前一个摄像头再打开新的；尚未开始打开就被取代的摄像头 SHALL 不被打开。

#### Scenario: 录制前预览
- **WHEN** 页面显示且启用了摄像头叠加
- **THEN** 预览区显示摄像头实时画面；录制打开设备之前预览已释放摄像头

#### Scenario: 打开很慢的摄像头
- **WHEN** 摄像头需要 1 秒才能打开
- **THEN** `Start()` 与 `Stop()` 都不等待它

#### Scenario: 快速切换
- **WHEN** 摄像头 A 正在打开时依次选择 B、C
- **THEN** 只打开 A 与 C，且不会同时打开；只有 C 的画面被交付

#### Scenario: 转换失败后恢复
- **WHEN** 依次收到四帧，第一帧转换成功，第二帧转换报错，第三帧只转换出一部分行，第四帧转换成功
- **THEN** 只回调第一帧和第四帧，各自的像素、尺寸和时间戳来自同一帧，期间不触发设备打开失败回调

### Requirement: Recorder 磁盘空间保护
Recorder SHALL 以防损坏方式写文件（`MuxOptions::crash_safe`）。输出所在磁盘可用空间低于 `RecordOptions::min_free_bytes`（默认 200 MB）时录制 SHALL 不开始，以 `kNotStarted` 完成；录制中 SHALL 每秒检查一次，低于该值时 SHALL 按 `Stop()` 的流程结束，得到完整文件并以 `RecordResult::kDiskFull` 完成。

#### Scenario: 录制中磁盘将满
- **WHEN** 录制期间其他程序占用空间，使可用空间低于 `min_free_bytes`
- **THEN** 录制自动结束，回调收到 `kDiskFull`，文件可正常播放

### Requirement: Recorder 在 GPU 上处理画面
`RecordOptions::gpu_processing` 为真（默认）且采集方式不为 `kGdi` 时，Recorder SHALL 为图创建驱动目标显示器的 GPU 设备。带设备的图无法打开、协商或准备时，SHALL 不带设备重建并重试。`Sources().gpu_processing` SHALL 报告本次录制是否使用 GPU 路径。两条路径录下的颜色 SHALL 一致。

#### Scenario: 默认录制
- **WHEN** 在支持的显卡上以默认选项录制
- **THEN** `Sources().gpu_processing` 为 true，每一帧颜色与屏幕相差不超过 2 个码值

#### Scenario: 没有可用的 GPU
- **WHEN** 创建设备失败
- **THEN** 录制在内存中进行，`Sources().gpu_processing` 为 false

### Requirement: Recorder 准备后随时开始
`Start()` SHALL 立即返回：`kReady` 时从此刻开始录制，`kPreparing` 时在准备完成后立即开始；开始后 SHALL 进入 `kRecording` 并经状态回调通知。文件 SHALL NOT 包含开始之前的画面或声音，无论设备已打开多久。除析构外，控制方法 SHALL NOT 等待设备打开或关闭。

#### Scenario: 倒计时期间准备
- **WHEN** `Prepare()` 完成 2 秒后调用 `Start()`，期间被录窗口多次改变内容
- **THEN** 100 毫秒内进入 `kRecording`，录像第一帧是当前画面，时长从 `Start()` 算起

#### Scenario: 摄像头打开很慢
- **WHEN** 摄像头需要数秒才能打开，期间调用 `Start()`
- **THEN** 调用立即返回，摄像头打开后录制开始

### Requirement: Recorder 取消录制
`Cancel()` SHALL 在任何状态下放弃本次录制并立即返回；录制开始之前的 `Stop()` SHALL 等同于 `Cancel()`。所有设备关闭、输出文件删除之后，完成回调 SHALL 以 `kCancelled` 调用一次。

#### Scenario: 正在打开设备时取消
- **WHEN** 摄像头正在打开时调用 `Cancel()`
- **THEN** 调用立即返回，状态为 `kStopping`；摄像头打开后随即关闭，回调收到 `kCancelled`，没有输出文件，之后可以再次 `Prepare()`
