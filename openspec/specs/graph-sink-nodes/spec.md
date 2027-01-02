## Purpose

Defines the sink nodes (VideoSinkNode, AudioSinkNode, FileSinkNode) that
consume processed media data at the end of the graph pipeline, and
VideoSyncNode, which decides when the video sink gets a frame.

## Requirements

### Requirement: VideoSyncNode 在帧到期时放行
系统 SHALL 定义 `VideoSyncNode`（Transform 类型，Active），位于视频解码器之后、特效与 `VideoSinkNode` 之前，决定每一帧何时显示。其下游节点 SHALL 均为 Passive，在本节点的线程（渲染线程）上同步执行，因此放行返回时该帧已上屏。

VideoSyncNode SHALL 提供：
- 时基：自持一个时钟并在每帧放行时更新，通过 `ProvideClock()` 参与主时钟仲裁（优先级低于音频）
- 同步逻辑：`Negotiate()` 取得 `MasterClock()`；主时钟非自身时按 frame_timer 累积算法收敛，主时钟为自身或为空时按帧间隔自由走时
- 当前帧：SHALL 保留最后一次放行的帧（特效处理之前），供重绘使用
- `Negotiate()`：SHALL 校验输入端口已连接且为视频格式，并从输入端口格式读取帧率；SHALL NOT 依赖外部 setter 注入帧率或时钟
- 等待：没有可放行的帧时 SHALL 等待 `LinkReadySignal`，由新数据、seek、重绘、恢复播放与停止唤醒，SHALL NOT 定时轮询，也 SHALL NOT 阻塞在 `Pull()` 中（否则播放结束后无法响应重绘）

**放行与时基推进 SHALL 是两个独立动作**：时基 SHALL 在新帧上屏之后（下游特效与渲染都已完成）推进，重绘当前帧 SHALL NOT 推进播放位置。

每个世代的第一帧上屏后 SHALL 向总线投递 `kFirstFrame`。VideoSyncNode SHALL NOT 放行过期世代的新帧。

#### Scenario: Frame sync against master clock
- **WHEN** 主时钟由其他节点提供，video_pts 与主时钟差值在容差内
- **THEN** frame_timer 累积算法计算 display delay，等待后放行

#### Scenario: Frame rate read from input port format
- **WHEN** VideoSyncNode::Negotiate() 执行且上游已发布含 frame_rate 的 VideoFormat
- **THEN** 节点自身取得帧率用于显示时序计算，无需外部调用 SetVideoFps

#### Scenario: Own clock updated regardless of role
- **WHEN** VideoSyncNode 放行一帧 PTS=5.0 且当前为从钟
- **THEN** 仍更新自身时钟为 5.0（为将来的漂移统计与主时钟切换保留可用时基）

#### Scenario: 时基在呈现时刻推进
- **WHEN** 从钟模式下等待 display delay 后放行一帧，特效耗时 30 ms
- **THEN** 时钟在该帧上屏时被设置，SHALL NOT 在计算延迟之前或特效处理之前就推进

#### Scenario: 重绘不推进时基
- **WHEN** 重绘当前帧
- **THEN** 播放位置不变，`MasterClock()->Get()` 不因重绘而改变

#### Scenario: Missing video format fails negotiation
- **WHEN** 输入端口未连接或格式不是视频
- **THEN** Negotiate() 记录 ERROR 并返回 false

### Requirement: 特效耗时不影响音画同步
VideoSyncNode SHALL 测量最近一帧从放行到上屏的耗时（特效与渲染），并以此补偿后续帧：

- **提前放行**：SHALL 比应显示的时刻提前这段耗时放行，使帧按时上屏（VLC 的 `render_delay`）。
- **跳帧**：跟随外部主时钟，且这段耗时超过帧间隔时，预计上屏时落后主时钟超过 `kSyncThresholdMin` 的帧 SHALL 在进入特效之前跳过（ffplay 的 `frame_last_filter_delay`）。画面静止满 0.5 秒时 SHALL 放行一帧。流结束时最后一帧若被跳过，SHALL 补显示。

特效跟得上时 SHALL NOT 跳帧：此时帧迟到是解码慢等原因造成的，跳帧换不回时间。视频自身为主时钟时也 SHALL NOT 跳帧。

同步放在特效之前而不是之后，是因为跳帧必须在耗时发生之前决定，重绘也需要特效处理前的帧。

#### Scenario: 特效慢但跟得上
- **WHEN** 25fps 视频跟随音频播放，特效每帧耗时 30 ms
- **THEN** 每一帧都显示，上屏时刻与主时钟相差不超过约 20 ms

#### Scenario: 特效跟不上帧率
- **WHEN** 25fps 视频跟随音频播放，特效每帧耗时 100 ms
- **THEN** 约每 100 ms 显示一帧，落后不随时间累积；最后显示的是视频的最后一帧

#### Scenario: 只是解码慢
- **WHEN** 解码慢于帧率，特效耗时小于帧间隔
- **THEN** 每一帧都显示

### Requirement: VideoSyncNode 在暂停态支持步进与重绘
暂停状态下 VideoSyncNode SHALL 停止推进显示时序，但 SHALL 响应两类请求：

- **步进（step）**：收到 `kSeek` 后取一帧并立即放行，随后自动回到暂停等待。语义对齐 FFplay 的 `step_to_next_frame`，SHALL NOT 引入"预览帧"之类的自创概念。
- **重绘**：收到 `kRedraw`（特效设置已改变）或 `kResize` 后，SHALL 把保留的当前帧再次送过下游的特效与 sink，SHALL NOT 从输入端口取新数据，也 SHALL NOT 重新解码（VLC 的 vout 同样对 `displayed.decoded` 重新过滤）。处理前的多次请求 SHALL 合并为一次。

恢复播放时 SHALL 清除未消费的步进请求。

#### Scenario: 暂停态 seek 步进一帧
- **WHEN** 暂停中收到 {kSeek, T}
- **THEN** 节点取一帧显示后重新进入暂停等待，SHALL NOT 连续消费后续帧

#### Scenario: 步进取到的必然是目标帧
- **WHEN** 暂停态 seek，输入链路中残留 pre-seek 的在途帧
- **THEN** 端口校验已将其丢弃，节点取到的第一帧即为 post-seek 数据

#### Scenario: 重绘不消费新数据
- **WHEN** 暂停中收到 kRedraw 或 kResize
- **THEN** 当前帧经最新的特效设置重新显示，输入链路的队列长度不变

#### Scenario: 播放结束后仍可重绘
- **WHEN** EOS 已处理、没有后续数据时收到 kRedraw 或 kResize
- **THEN** 最后一帧被重新显示

#### Scenario: 特效不改写保留的帧
- **WHEN** 同一帧先后以两组不同的特效参数重绘
- **THEN** 第二次的结果只取决于第二组参数，不叠加第一次的结果

#### Scenario: 无当前帧时重绘安全
- **WHEN** 尚未显示过任何帧就需要重绘
- **THEN** 节点不做任何渲染，不崩溃

### Requirement: VideoSinkNode renders video frames to display
系统 SHALL 定义 `VideoSinkNode`（Sink 类型，Passive），在 `Process()` 中把收到的帧立即用 SDL3 渲染到窗口，不决定显示时刻。

VideoSinkNode SHALL 提供：
- 单个输入端口：接收 MediaBuffer（payload 为 MediaFrame）
- 渲染路径：D3D11 零拷贝 → NV12 → YUV420P → swscale fallback
- 屏幕帧：SHALL 保存最后一次显示的帧（特效处理之后）及其 pts，供其他线程截图与查询
- EOS：收到当前世代的 EOS 时 SHALL 向总线投递 `kEos`

#### Scenario: Render a YUV420P software frame
- **WHEN** 输入端口收到 YUV420P 的 MediaFrame
- **THEN** 使用 SDL_UpdateYUVTexture 上传并渲染

#### Scenario: Missing video format fails negotiation
- **WHEN** 输入端口未连接或格式不是视频
- **THEN** Negotiate() 记录 ERROR 并返回 false

### Requirement: VideoSinkNode 在渲染线程应用窗口尺寸变化
`VideoSinkNode` SHALL 在收到 `kResize` 时仅暂存目标尺寸，并在渲染线程上处理下一帧之前应用到渲染器；该帧由 `VideoSyncNode` 响应同一命令时重绘产生。命令按 sink 优先的顺序分发，因此重绘时新尺寸 SHALL 已经暂存。

`OnCommand` 由控制线程调用，SHALL NOT 直接触碰渲染器 —— 渲染器由渲染线程独占。暂存 SHALL 保证宽高作为整体被读到，不会出现新宽配旧高的组合。

#### Scenario: 渲染器只被渲染线程修改
- **WHEN** UI 线程在播放过程中广播 {kResize, w, h}
- **THEN** 渲染器的尺寸状态仅由渲染线程写入，不存在跨线程的无同步读写

#### Scenario: 宽高整体生效
- **WHEN** 连续快速拖拽窗口产生多次 kResize
- **THEN** 渲染线程读到的始终是某一次完整的宽高组合，不会混用不同次的宽与高

#### Scenario: 暂停态尺寸变化立即生效
- **WHEN** 暂停时收到 {kResize, w, h}
- **THEN** 渲染线程应用新尺寸并重绘当前帧，画面立即重新适配

### Requirement: AudioSinkNode plays audio frames through SDL
系统 SHALL 定义 `AudioSinkNode`（Sink 类型），使用 SDL 音频输出。

AudioSinkNode SHALL 提供：
- 单个输入端口：接收 MediaFrame（media_type=kAudio）
- SDL 音频设备驱动：内部 Pull 数据、resample 到 SDL 格式
- 时基：自持一个时钟，通过 `ProvideClock()` 以最高优先级参与主时钟仲裁
- `Negotiate()`：SHALL 从输入端口格式读取 sample_rate / channels（格式推理属协商期职责）
- `Prepare()`：SHALL 仅打开 SDL 音频设备，不再做格式推理
- ThreadingMode：Active

**时钟 SHALL 报告已呈现位置而非已提交位置**：设置时钟时 SHALL 扣除设备队列中尚未播放的时长。扣除量 SHALL 在把当前帧交给设备**之前**测量 —— 此时队列恰好覆盖 `[已听到位置, 当前帧 pts)`，二者之差即已听到位置，是精确等式而非估算。

**缓冲深度 SHALL 只有一个定义处**，同时服务于喂入限流与时钟补偿。调整缓冲深度 SHALL NOT 改变同步精度。

#### Scenario: Audio clock drives master clock
- **WHEN** AudioSinkNode 消费完 PTS=5.0 的帧且设备队列中尚有 0.1s 未播放
- **THEN** 主时钟报告约 4.9（用户正在听到的位置），而非 5.0

#### Scenario: 调整缓冲深度不影响同步
- **WHEN** 把设备队列目标深度从 0.1s 改为 0.3s
- **THEN** 主时钟报告的位置不变，音画同步不受影响（仅抗欠载能力变化）

#### Scenario: 队列为空时无补偿
- **WHEN** 刚启动或 seek 后清空缓冲，设备队列为空
- **THEN** 补偿量为 0，时钟直接等于帧 PTS，无跳变

#### Scenario: Audio params resolved during negotiation
- **WHEN** AudioSinkNode::Negotiate() 执行
- **THEN** sample_rate 与 channels 从输入端口格式解析完成，Prepare() 直接用其打开 SDL 设备

#### Scenario: Missing audio params fails negotiation
- **WHEN** 输入端口未连接，或已发布格式不是已解码音频，或采样率/声道数无效
- **THEN** Negotiate() 记录 ERROR 并返回 false

### Requirement: 音频播放端拒绝用编码参数代替原始帧格式
音频播放端 SHALL 声明只接收原始音频帧，并在协商时检查已发布的实际输入格式。即使能从编码参数获取有效的采样率和声道布局，播放端也 SHALL NOT 将压缩包当作已解码的音频帧。

#### Scenario: 未声明能力的上游实际提供压缩音频
- **WHEN** 上游未声明能力，随后发布了包含采样率和声道布局的压缩音频格式
- **THEN** 音频播放端在自身协商时拒绝该输入，不进入设备准备或播放循环

#### Scenario: 解码器尚不能确定样本格式
- **WHEN** 已解码的音频有有效采样率和声道数，但实际采样格式要等首帧到达才能确定
- **THEN** 播放端按已有采样率和声道数协商，不因采样格式暂未确定而拒绝，收到帧后按实际格式转换

### Requirement: FileSinkNode writes data to file
系统 SHALL 定义 `FileSinkNode`（Sink 类型），用于转码场景的最终输出。

#### Scenario: Write AVPacket to output file
- **WHEN** 输入端口收到一个 AVPacket，输出文件已打开
- **THEN** AVPacket 数据被写入文件
