## Purpose

Defines the core MediaGraph infrastructure — the unified data carrier
(MediaBuffer), port format negotiation (MediaFormat), bounded async links
between nodes, and the graph orchestrator that manages topology and lifecycle.
## Requirements
### Requirement: MediaBuffer unifies pipeline data carrier
系统 SHALL 定义 `MediaBuffer` 类型，作为图中所有节点间传输的统一数据载体。payload SHALL 为 `std::variant<AVPacketPtr, MediaFrame>`，禁止使用 void* 或 type-erasure。

MediaBuffer SHALL 携带以下元数据：
- `Timestamp timestamp`：`pts`（秒）与 `time_base`。`time_base` 仅对包载荷有意义 —— 用于把 AVPacket 原生的 pts/dts 换算到目标流；帧载荷的 pts 已是秒制
- `BufferFlags flags`：位标记（kEos, kDiscontinuity, kKeyFrame, kCorrupt）
- `int serial`：seek 世代标记，用于识别过期在途数据

MediaBuffer SHALL NOT 携带媒体类型：媒体类型是**链路的属性**而非单个 buffer 的属性，同一条 Link 上流过的 buffer 类型必然相同，权威来源是协商期确定的 `InputPort::Format()`。把已协商的状态复制进数据流 SHALL 被避免。

`Timestamp` SHALL NOT 包含无读者的派生字段。秒制的 dts 与 duration SHALL NOT 存在 —— 需要时数据在 AVPacket / AVFrame 内。

两个构造函数 SHALL 形状一致，仅 payload 类型不同。`MakeEos(int serial)` SHALL 不接收媒体类型 —— EOS 送往哪一路由输出端口的选择决定。

MediaBuffer SHALL 为 move-only 语义。`IsPacket()` / `IsFrame()` / `AsPacket()` / `AsFrame()` 提供类型安全访问。

#### Scenario: Packet payload flows through Link
- **WHEN** DemuxNode 产生一个 AVPacket 并包装为 MediaBuffer Push 到下游 Link
- **THEN** DecoderNode 从 Link Pop 后可通过 `AsPacket()` 获取 AVPacket，`IsFrame()` 返回 false

#### Scenario: Frame payload flows through Link
- **WHEN** DecoderNode 解码出 MediaFrame 并包装为 MediaBuffer Push 到下游 Link
- **THEN** 下游节点通过 `AsFrame()` 获取 MediaFrame，`IsPacket()` 返回 false

#### Scenario: 媒体类型来自端口而非 buffer
- **WHEN** 某节点需要知道输入数据是音频还是视频
- **THEN** 它读取 `input_port_->Format().media_type()`，而非从 buffer 上取

#### Scenario: 构造不读取已移动的对象
- **WHEN** 以 MediaFrame 构造 MediaBuffer
- **THEN** 构造函数 SHALL NOT 从被移动的载荷上读取任何元数据

#### Scenario: EOS flag marks end of stream
- **WHEN** Source 节点到达文件末尾
- **THEN** Push 一个 `flags_ & kEos` 为 true 的 MediaBuffer，下游节点据此停止拉取

#### Scenario: Serial detects stale frame after seek
- **WHEN** Seek 后 Flush() 递增 serial 为 5，但队列中仍有 serial=4 的残留 MediaBuffer
- **THEN** 消费端入队时比对 serial，丢弃 serial < 当前值的过期帧

#### Scenario: Move semantics transfer ownership
- **WHEN** MediaBuffer 被 move 到另一个对象
- **THEN** 源对象 payload 变为空 variant，目标对象持有完整数据

### Requirement: MediaFormat describes negotiated port format
系统 SHALL 定义 `MediaFormat` 类，描述端口的协商后格式。对视频包含：width, height, pixel_format, frame_rate；对音频包含：sample_rate, channels, channel_layout, sample_format；对压缩包包含：codec_id。含 `time_base`（AVRational）。

MediaFormat SHALL 不暴露任何 FFmpeg 类型，pixel_format 和 sample_format 使用项目定义的枚举值。

#### Scenario: Video format negotiation
- **WHEN** DecoderNode 输出端口声明格式 {width=1920, height=1080, pixel_format=YUV420P}
- **THEN** 下游 AVFilterNode 输入端口接受该格式，协商成功

#### Scenario: Format mismatch causes negotiation failure
- **WHEN** 上游输出 pixel_format=D3D11，下游仅支持 YUV420P/NV12
- **THEN** MediaGraph::Negotiate() 返回 false，spdlog 报告具体不匹配字段

### Requirement: Link connects nodes with bounded async queue
系统 SHALL 使用统一的非模板 `Link` 为主动下游提供异步队列，同时按条目数与载荷报告的字节数限制容量。判满与容量来源遵循 `link-capacity`。

Link SHALL 提供：
- `Push(MediaBuffer buf)`：容量不足时阻塞或因中止而退出；保留生产者写入的世代
- `Pop()`：阻塞直到数据可用或链路中止，返回 `std::optional<MediaBuffer>`
- `TryPop()`：非阻塞出队，与 `Pop()` 按相同口径扣减占用
- `Flush()`：清空队列、清零占用并唤醒等待者，不自行改变图的世代
- `Abort()` / `Reset()`：异常终止与恢复
- 内部同步：`std::mutex` + 条件变量（cond_push / cond_pop）

#### Scenario: Back-pressure blocks producer on full queue
- **WHEN** Link 达到最大帧容量
- **THEN** Push() 阻塞调用线程，直到消费者 Pop 释放容量

#### Scenario: Flush discards stale data and bumps serial
- **WHEN** Seek 导致图级 Flush，当前 serial=3
- **THEN** 图先将世代递增为 4，再清空链路；随后到达的旧世代数据由输入端口过滤，链路不重写 serial

#### Scenario: 字节容量可重复释放
- **WHEN** 单个大包使空队列达到字节上限，随后消费者出队或控制线程清空队列
- **THEN** 等待容量的生产者能继续写入；重复出入队后不残留占用

### Requirement: 载荷自行报告链路计量字节数
传输缓冲 SHALL 提供只读的系统内存字节数查询，按 `link-capacity` 的既有口径对包和帧计量。查询 SHALL NOT 修改或复制载荷、下载硬件画面或要求调用方了解底层缓冲布局。计量按每个排队条目计算，不是全局物理内存去重统计。

#### Scenario: 压缩包和无载荷标记
- **WHEN** 查询有效压缩包、空缓冲、已移出的缓冲和仅含 EOS 的标记
- **THEN** 压缩包按有效数据长度计量，其余字节数为零；EOS 入队仍占一个条目

#### Scenario: 帧持有多份缓冲引用
- **WHEN** 音频帧的缓冲引用超出固定数组，或一块视频缓冲承载多个平面
- **THEN** 计入所有固定及扩展缓冲引用的长度，不因同一缓冲存在多个平面指针而重复计量

#### Scenario: 硬件画面保持在设备上
- **WHEN** 对显存中的画面查询计量字节数
- **THEN** 只计持有的系统内存缓冲，帧仍可在原设备上使用，不以分辨率估算显存为系统内存

### Requirement: Port represents a typed connection point
系统 SHALL 定义 `InputPort` 和 `OutputPort` 类，作为节点的类型化连接端点。每个 Port 携带：
- `FormatCaps` 能力描述
- `MediaFormat` 协商后格式
- `Link` 底层队列引用（Active 节点绑定）

`OutputPort::Connect()` SHALL 建立连接，SHALL NOT 在建图期检查能力交集。`MediaGraph::Negotiate()` SHALL 在所有节点完成能力声明后、主时钟仲裁和各节点协商前检查连接的能力兼容性。

OutputPort::Push() 的调度规则：
- **Passive 下游**：同步调用下游 Process()，数据不经过 Link
- **Active 下游**：Push 到 Link 队列，由下游线程异步取走

#### Scenario: Passive downstream processes on caller's thread
- **WHEN** Active 节点 Push 到 Passive 节点的输入端口
- **THEN** 不经过 Link，同步调用 Passive 节点的 Process(MediaBuffer, emit)

#### Scenario: 建图后声明的能力发生冲突
- **WHEN** 两个端口在建图时成功连接，随后声明互斥的像素格式
- **THEN** 图在校验时拒绝这条连接并记录两端节点，协商返回失败，不进入时钟仲裁或节点协商

### Requirement: MediaGraph orchestrates node lifecycle and topology
系统 SHALL 定义 `MediaGraph` 类，作为图的拓扑管理器。

MediaGraph SHALL 提供：
- `AddNode(unique_ptr<INode>)`：注册节点并获取所有权，SHALL 自动向节点注入自身引用（节点不再需要外部 `SetGraph`）
- `Connect(OutputPort*, InputPort*, LinkCapacity)`：连接两个端口。容量参数 SHALL NOT 有默认值 —— 遗漏应当编译失败而非静默退化为无限缓冲
- `Open()`：拓扑排序后按序调用各节点的 Open()；任一节点失败时 SHALL 回滚已 Open 的节点
- `Negotiate()`：三步协商——先逆拓扑序调用各节点 `DeclareCaps()`，再执行图级 caps 兼容性校验，随后仲裁主时钟，最后按拓扑序调用各节点 `Negotiate()`
- `Prepare()` / `Start()` / `Stop()`：级联调用
- `Flush()`：递增 seek 世代并广播到所有节点和 Link
- `MasterClock()`：返回仲裁出的主时钟（非拥有指针，无提供者时为 nullptr）
- `SeekEpoch()`：返回当前 seek 世代，供生产者锁存与消费端校验
- `Bus()`：节点向应用层上报的消息总线（见「MessageBus 承载节点上报」）

MediaGraph SHALL 使用 Kahn 算法进行拓扑排序，检测环路。

MediaGraph SHALL NOT 持有播放状态，也 SHALL NOT 在节点线程上回调应用层：播放/转码状态归各 facade 所有，由 facade 的事件线程根据总线消息推进。

#### Scenario: Graph builds topology from connections
- **WHEN** 添加 Source→Transform→Sink 并 Connect
- **THEN** TopologicalSort 产生正确顺序 [Source, Transform, Sink]

#### Scenario: 连接必须声明缓冲量
- **WHEN** 调用 Connect 时未提供容量
- **THEN** 编译失败，不存在"忘记传参即无限缓冲"的路径

#### Scenario: 节点上报不回调应用层
- **WHEN** 解码节点在自身线程遇到不可恢复错误
- **THEN** 它投递 kError 到 `Bus()` 后返回，应用层状态由 facade 的事件线程更新

### Requirement: MediaGraph arbitrates the master clock during negotiation
`MediaGraph::Negotiate()` SHALL 在 caps 校验之后、节点 `Negotiate()` 之前收集所有节点的 `ProvideClock()` 结果，选出优先级最高者作为主时钟。该顺序 SHALL 保证节点在自身 `Negotiate()` 中即可读到 `MasterClock()`。

仲裁 SHALL 只在协商期执行一次，运行期不切换。

#### Scenario: Consumer reads master clock during its own negotiation
- **WHEN** VideoSyncNode::Negotiate() 执行
- **THEN** `graph->MasterClock()` 已完成仲裁，返回最终主时钟

#### Scenario: Arbitration is order-independent
- **WHEN** 调整 AddNode 的调用次序但节点集合不变
- **THEN** 仲裁结果不变（由优先级而非添加顺序决定）

### Requirement: MediaGraph broadcasts pause and seek to all clocks
`SetPaused(bool)` SHALL 在暂停/恢复所有节点后，将同一状态广播给图内全部时钟。
`Seek(double, SeekMode)` SHALL 依次执行：`Flush()` → 广播 seek 命令 → 将全部时钟重置到目标位置。seek 世代的递增由 `Flush()` 承担，`Seek()` SHALL NOT 自行递增。

时钟的暂停与重置 SHALL 只有这一条路径，facade SHALL NOT 直接持有或操作时钟对象。

#### Scenario: Pause freezes every clock
- **WHEN** 调用 MediaGraph::SetPaused(true)
- **THEN** 所有节点进入暂停且所有时钟冻结，`MasterClock()->Get()` 不再随墙钟推进

#### Scenario: Seek repositions every clock
- **WHEN** 调用 MediaGraph::Seek(30.0, SeekMode::kExact)
- **THEN** 世代递增、Link 清空、节点收到 {kSeek, 30.0}、所有时钟重置为 30.0

### Requirement: MediaGraph owns the seek epoch
`MediaGraph` SHALL 持有 `seek_epoch_` 并提供只读访问 `SeekEpoch()`。该计数器 SHALL 是全图唯一的 seek 世代来源。

`MediaGraph::Connect()` SHALL 在建立连接后为下游输入端口绑定世代来源，使端口无需依赖 `MediaGraph` 类型即可读取当前世代。

#### Scenario: 端口以最小权限访问世代
- **WHEN** InputPort 需要判断 buffer 是否过期
- **THEN** 它只持有指向世代计数器的只读引用，不持有 MediaGraph 指针，`port.h` 不包含 `media_graph.h`

#### Scenario: 未连接端口的世代退化安全
- **WHEN** 某输入端口未经 `MediaGraph::Connect` 建立连接
- **THEN** 其 Pull() 直接返回空，不会因缺少世代来源而误判数据

### Requirement: Flush 自持世代不变量
`MediaGraph::Flush()` SHALL 在清空 Link **之前**递增 seek 世代，使「清空队列」与「作废在途数据」成为不可分割的单一操作。

理由：清空队列会唤醒阻塞在 `Push` 上的生产者，它们随即把手中的旧数据入队。若世代递增交由调用方在 `Flush()` 前后自行安排，该不变量就依赖调用方记得配对 —— 单独调用 `Flush()` 将清空队列却不作废在途数据，导致陈旧数据被当作当代数据放行，且无任何报错。

`Flush()` SHALL 因此是独立可安全调用的操作，不要求调用方补做任何配套步骤。

#### Scenario: 单独调用 Flush 亦作废在途数据
- **WHEN** 直接调用 `MediaGraph::Flush()`（不经由 Seek）
- **THEN** 世代递增，此后抵达的 pre-flush 在途数据仍被端口校验丢弃

#### Scenario: 递增先于清空
- **WHEN** Flush 唤醒某个阻塞在 Push 上的生产者，它立即把手中的旧 buffer 入队
- **THEN** 消费者此时读到的已是新世代，该 buffer 被判定为过期

#### Scenario: Cycle detection prevents invalid graph
- **WHEN** 连接形成 A→B→C→A 环路
- **THEN** TopologicalSort 失败，MediaGraph 报告错误

#### Scenario: EOS from all sinks reaches the facade
- **WHEN** 所有 SinkNode 均在当前世代投递 kEos
- **THEN** facade 的事件线程收齐后将自身状态转为结束（播放为 kFinished，转码为 kSucceeded），图本身不持有该状态

#### Scenario: Open precedes negotiation
- **WHEN** facade 依次调用 graph->Open() → graph->Negotiate() → graph->Prepare()
- **THEN** 所有节点的 Open() 均在任一节点的 Negotiate() 之前完成

#### Scenario: Open failure rolls back opened nodes
- **WHEN** 某节点 Open() 返回 false
- **THEN** MediaGraph::Open() 返回 false，已成功 Open 的节点被 Stop() 释放资源

#### Scenario: Caps declared in reverse topological order
- **WHEN** MediaGraph::Negotiate() 执行
- **THEN** 先按 Sink→Source 顺序调用 DeclareCaps()，再按 Source→Sink 顺序调用 Negotiate()

#### Scenario: AddNode injects graph reference automatically
- **WHEN** 通过 AddNode 注册一个需要上报事件的节点
- **THEN** 该节点无需外部调用 SetGraph 即可通过 graph 的消息总线上报 EOS/错误

### Requirement: INode interface removes Configure(NodeConfig)
INode 接口 SHALL 移除 `virtual bool Configure(const NodeConfig& config)` 方法。NodeConfig 结构体 SHALL 被删除。各节点的配置 SHALL 改为构造参数注入或节点专属 setter 方法。

#### Scenario: INode has no Configure method
- **WHEN** MediaGraph 管理节点生命周期
- **THEN** 仅调用 Negotiate/Prepare/Start/Stop/Flush，不调用 Configure

### Requirement: MediaFormat extends with codec_params field
编码格式 SHALL 携带 `std::shared_ptr<AVCodecParameters> codec_params`（位于 `EncodedFormat` 分支）。`MediaFormat::FromStream` 工厂 SHALL 深拷贝流的 codecpar，由 shared_ptr 的删除器释放。

#### Scenario: 解码器从端口格式取得 codecpar
- **WHEN** DecoderNode 在 Negotiate 中读取输入端口格式
- **THEN** `AsEncoded().codec_params` 非空，且独立于 demuxer 的 AVStream 生命周期

### Requirement: NodeState kConfigured semantics adjustment
节点的 Prepare() SHALL 同时接受 kIdle 和 kConfigured 两种入口状态；已处于 kPrepared/kRunning 时 SHALL 直接返回成功。

#### Scenario: 未经配置也可准备
- **WHEN** 节点处于 kIdle 时调用 Prepare()
- **THEN** 正常分配资源并进入 kPrepared

### Requirement: MediaFormat 用 variant 拆分音视频
MediaFormat SHALL 用 `std::variant<std::monostate, EncodedFormat, VideoFormat, AudioFormat>` 承载类型专属字段。公共字段 media_type 和 time_base 留在外层。codec_params SHALL 只在 EncodedFormat 分支。访问通过 IsVideo/IsAudio/IsEncoded + AsVideo/AsAudio/AsEncoded。

#### Scenario: 先判断再访问
- **WHEN** 视频 sink 协商时读取输入格式
- **THEN** 先以 `IsVideo()` 确认分支，再用 `AsVideo()` 读取宽高与帧率

### Requirement: FormatCaps Intersect 泛型化
FormatCaps::Intersect SHALL 用泛型辅助 IntersectVectors<T> 求各维度交集（空列表表示不限制），消除重复的 find-push 逻辑，函数体收缩到 50 行以内。

#### Scenario: 像素格式求交
- **WHEN** 上游支持 {NV12, YUV420P}，下游支持 {YUV420P, D3D11}
- **THEN** 交集为 {YUV420P}

### Requirement: INode 接口控制方法
INode SHALL 提供 `virtual void OnCommand(const Command& cmd)` 和 `virtual void SetPaused(bool)` 的默认空实现。MediaGraph SHALL 提供 Seek/SetPaused/SendCommand 高层操作，按图的规则把命令分发到各节点。

#### Scenario: 不关心命令的节点无需实现
- **WHEN** MediaGraph 广播 kSeek 命令
- **THEN** 未覆写 OnCommand 的节点忽略该命令，关心的节点各自重置状态

### Requirement: MediaGraph 缓存源时长元数据
MediaPlayer SHALL 缓存源 duration（来自 SourceProbe，由 `kSourceEnd` 校正，见 playback-control），Duration() 查询读缓存值，不在运行期访问 DemuxNode。

#### Scenario: 播放中查询时长
- **WHEN** 播放过程中调用 Duration()
- **THEN** 直接返回缓存的时长，不与 demux 线程交互

### Requirement: MessageBus 承载节点上报
`MediaGraph` SHALL 拥有一个 `MessageBus`，通过 `Bus()` 暴露。节点 SHALL 只经 `Bus().Post(GraphMessage)` 向应用层上报，`Post` SHALL NOT 阻塞在消费者上，总线关闭后投递被静默丢弃。

`GraphMessage` SHALL 包含：`type`（`kEos`、`kError`、`kDeviceLost`、`kFirstFrame`、`kSourceEnd`）、`source`（投递节点）、`serial`（触发该消息的数据所属 seek 世代）、`detail`（错误描述）、`pts`（`kFirstFrame` 时为该帧显示时间，`kSourceEnd` 时为数据结束的时间）。

facade SHALL 以单一事件线程 `Wait()` 消费总线，并以 `serial` 与当前世代比较丢弃过期消息；`Shutdown()` SHALL 唤醒消费者并使其退出。

#### Scenario: 投递不受消费者阻塞
- **WHEN** facade 正持锁停止图，而某节点线程在退出前投递 kEos
- **THEN** `Post` 立即返回，节点线程得以结束，`Stop()` 不会死锁

#### Scenario: 过期世代的消息被丢弃
- **WHEN** 视频 sink 投递 serial=3 的 kEos 之后用户发起 seek（世代变为 4）
- **THEN** 事件线程比较 serial 后忽略该 EOS，播放不会被判定结束

#### Scenario: 关闭唤醒消费者
- **WHEN** 事件线程阻塞在 `Wait()` 时调用 `Shutdown()`
- **THEN** `Wait()` 返回空，事件线程退出

### Requirement: InputPort::TryPull 非阻塞取数
`InputPort` SHALL 提供 `TryPull()`：与 `Pull()` 使用同一套过滤（丢弃旧世代与畸形缓冲），但链路中没有可用缓冲时立即返回空而不阻塞；底层 `Link::TryPop()` 与 `Pop()` 共用出队逻辑（字节计数与唤醒生产者）。多输入的 Active 节点 SHALL 用它轮询"非主"输入。

#### Scenario: 叠加输入为空
- **WHEN** VideoCompositorNode 处理主帧时摄像头链路为空
- **THEN** `TryPull()` 立即返回空，主帧照常输出

#### Scenario: 过滤旧世代
- **WHEN** 链路中只有旧 seek 世代的缓冲
- **THEN** `TryPull()` 丢弃它们并返回空

### Requirement: MessageBus 带超时等待
`MessageBus` SHALL 提供 `WaitFor(timeout)`：有消息时返回消息；超时或已关闭时返回空，二者以 `IsShutDown()` 区分。facade 的事件线程 SHALL 可借此在等待消息的同时检查自己的截止时间。

#### Scenario: 停止超时
- **WHEN** Recorder 停止后 15 秒仍未收到 MuxNode 的 kEos
- **THEN** 事件线程在某次 `WaitFor` 超时后发现截止时间已过，以失败结束录制

