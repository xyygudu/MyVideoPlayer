## Purpose

Defines the source nodes (DemuxNode, DecoderNode) that ingest media data into
the graph pipeline — opening media files, demuxing streams, and decoding
compressed packets into raw frames.
## Requirements
### Requirement: DemuxNode opens file and routes packets by stream
系统 SHALL 定义 `DemuxNode`（**Source 类型**），负责打开媒体文件并按流分发压缩包。

DemuxNode SHALL 提供：
- 无输入端口（Source 节点）
- 输出端口：构造时按选定的流索引创建（视频端口在前，音频端口在后）
- `Open()`：调用 `avformat_open_input()` + `avformat_find_stream_info()`，保留幂等守卫
- `Negotiate()`：纯格式推理——读取已打开上下文的 `codecpar` 发布各输出端口格式，SHALL NOT 打开文件或分配资源；访问 `format_ctx_->streams[index]` 前 SHALL 校验 index 小于 `nb_streams`，越界返回 false
- `Start()`：启动内部线程循环调用 `av_read_frame()`
- ThreadingMode：Active

DemuxNode SHALL 实现 seek：Flush() 时丢弃内部缓冲，工作线程在下次循环时定位到目标及之前的关键帧（见「从目标之前的关键帧开始读」）。

#### Scenario: Demux routes video/audio packets to separate ports
- **WHEN** 输入文件含 1 个视频流和 1 个音频流
- **THEN** av_read_frame 后按 stream_index 路由

#### Scenario: Demux emits EOS buffer on EOF
- **WHEN** av_read_frame() 返回 AVERROR_EOF
- **THEN** 每个输出端口 Push 一个 flags=kEos 的 MediaBuffer

#### Scenario: File opened in Open phase not negotiation
- **WHEN** MediaGraph::Open() 调用 DemuxNode::Open()
- **THEN** 文件被打开；随后的 Negotiate() 不再调用 avformat_open_input

#### Scenario: Stream index out of range fails negotiation
- **WHEN** Negotiate 中 video_stream_index >= nb_streams
- **THEN** 记录 ERROR 日志并返回 false

### Requirement: DecoderNode decodes compressed packets to frames
系统 SHALL 定义 `DecoderNode`（Transform 类型），使用 FFmpeg `avcodec_send_packet()` / `avcodec_receive_frame()` 解码。

DecoderNode SHALL 提供：
- 单个输入端口 + 单个输出端口
- Prepare()：创建 AVCodecContext，打开解码器
- 保留 seek 优化：`SetDropUntilPts(double)`
- ThreadingMode：Active

#### Scenario: Decode video packet to frame
- **WHEN** 输入一个视频 AVPacket，解码器产生一个 AVFrame
- **THEN** 输出端口 Push 一个 payload 为 MediaFrame 的 MediaBuffer

#### Scenario: EOS propagates through decoder
- **WHEN** 输入端口收到 flags=kEos 的 MediaBuffer
- **THEN** 调用 avcodec_send_packet(nullptr) 冲刷解码器缓冲，最后输出 kEos

### Requirement: DemuxNode 时间轴从 0 开始
DemuxNode SHALL 将每个输出包的 pts/dts 减去容器 `start_time`，使时间轴从 0 开始（MPEG-TS 常从 1.4 秒或任意偏移开始）；seek 目标 SHALL 按同一偏移换算回容器时间。

#### Scenario: 起点为 10 秒的 TS
- **WHEN** 播放时间戳从 10 秒开始的 TS 文件
- **THEN** 起播时 `CurrentPosition()` 与屏幕帧 pts 都小于 2 秒，`Duration()` 约为文件实际时长

### Requirement: 从目标之前的关键帧开始读
选中视频流时，seek 之后读到的第一个视频关键帧 SHALL 是**显示时间**不晚于目标的关键帧，使目标及之后的每一帧都能解码。解复用器自身不保证这一点：它按解码时间定位，开放式 GOP 的关键帧可能显示在目标之后；没有索引的容器（MPEG-TS、MPEG-PS）会停在两个关键帧之间的任意位置。

`PacketReader::SeekTo()` SHALL 在定位后预读到下一个关键帧，来得太晚时从更早的位置重试，退后距离逐次加倍，最多 16 秒；预读的包 SHALL 随后按原顺序交出，不重复也不丢失。目标早于第一个关键帧时 SHALL 从文件开头读起；在范围内找不到关键帧时 SHALL 退回解复用器给出的位置。

#### Scenario: 目标落在显示于关键帧之前的帧上
- **WHEN** 关键帧显示于 0.96 秒，其后解码的帧显示于 0.88 与 0.92 秒，精确 seek 到 0.9 秒
- **THEN** 从上一个关键帧开始读，屏幕显示 0.92 秒的帧

#### Scenario: 没有索引的 TS
- **WHEN** 关键帧间隔 2 秒的 TS，精确 seek 到 1.3 秒
- **THEN** 屏幕显示 1.3 秒处的帧，而不是 2 秒处的下一个关键帧

#### Scenario: 回到 TS 的开头
- **WHEN** 第一个关键帧的解码时间早于容器的 `start_time`，seek 到 0
- **THEN** 从第一个关键帧开始读

### Requirement: DemuxNode 上报数据真正结束的位置
容器声称的时长可能与数据不符（例如下载不完整的文件）。读到文件末尾时，DemuxNode SHALL 在 EOS 之前向总线投递 `kSourceEnd`，`pts` 为最近一次重定位以来送出的包的最晚结束时间。此间没有送出任何包，或容器带 `AVFMT_TS_DISCONT` 标志（时间戳可能跳变）时，SHALL 不投递。

#### Scenario: 截断的文件
- **WHEN** 文件声称 30 秒，数据在 12 秒处结束，读到末尾
- **THEN** 投递 `kSourceEnd`，`pts` 约为 12

#### Scenario: 直接 seek 到末尾
- **WHEN** seek 后第一次读取就返回 EOF
- **THEN** 不投递 `kSourceEnd`

### Requirement: DemuxNode 不 seek 到截断文件缺失的部分
索引位于文件开头的容器（MP4/MOV faststart）即使被截断，索引仍描述全部样本，按它 seek 会落到文件之外，读不到任何包。主导流（有视频时为视频流）的索引指向文件末尾之外时，DemuxNode SHALL 把 seek 目标限制在该流最后一个完整样本处。

#### Scenario: 没有下载完的 MP4
- **WHEN** 对索引在开头、只有前 12 秒数据的 30 秒 MP4 执行 `Seek(25.0)`
- **THEN** 从第 12 秒之前的关键帧开始读到文件末尾，屏幕显示最后一帧

### Requirement: 越过末尾的精确 seek 给出最后一帧
精确 seek 的目标晚于最后一个视频帧时，视频 DecoderNode SHALL 在 EOS 之前输出追赶过程中丢弃的最后一帧（mpv 同样保留它以备是最后一帧）。音频不输出。

#### Scenario: 目标超出末尾
- **WHEN** 对 6 秒的文件执行 `Seek(11.0, SeekMode::kExact)`
- **THEN** 解码器输出最后一帧，随后输出 EOS

### Requirement: DemuxNode 可选折叠时间戳跳变
DemuxNode SHALL 接受 `DemuxOptions{correct_ts_discontinuities}`（默认 false）。开启且容器带 `AVFMT_TS_DISCONT` 标志时，DemuxNode SHALL 按流跟踪期望的下一个 DTS，当实际 DTS 偏离超过阈值或明显后退时，把偏差累加进一个跨流共享的偏移量并平移此后所有包（ffmpeg 命令行 `ts_discontinuity_detect` 语义），记录告警；seek 时 SHALL 清空跟踪状态与偏移。播放 SHALL 不开启（ffplay 语义）。

#### Scenario: 折叠后跳
- **WHEN** 开启折叠，某流 DTS 从 4.4 秒跳回 1.4 秒
- **THEN** 后续包整体平移 3 秒，输出时间轴连续，日志记录一次跳变

### Requirement: 已选流的端口映射在协商和运行期一致
解封装节点 SHALL 仅为已选流提供端口，按视频在前、音频在后的顺序紧凑排列。每条流的格式、数据和结束标记 SHALL 使用同一端口，端口序号不依赖其在容器中的流索引。流索引越界或流类型不符时 SHALL 拒绝协商。

#### Scenario: 纯音频输入
- **WHEN** 输入只含一条音轨且已选中该音轨
- **THEN** 唯一的端口 0 发布音频格式、输出音频包，并在文件结束时输出一次 EOS

#### Scenario: 从双流文件只选音频
- **WHEN** 视频为流 0、音频为流 1，仅选择流 1
- **THEN** 仅通过端口 0 发布流 1 的音频格式、音频包和 EOS，未选择的视频不占端口

#### Scenario: 流索引不决定端口顺序
- **WHEN** 音频为流 0、视频为流 1，两者均被选择
- **THEN** 端口 0 仅输出视频，端口 1 仅输出音频，各自收到一次 EOS

#### Scenario: 打开后的流与所选类型不符
- **WHEN** 原先选中的音频索引在实际打开的文件中越界或指向视频
- **THEN** 协商失败并记录错误，不启动解码

### Requirement: 离线解码保留有效的显示时间和时长
用于离线转码的解码输出 SHALL 保留归零和跳变校正后的帧显示时间、可用的帧时长及其换算依据。缺少显示时间时 SHALL 优先使用解码器给出的最佳估计，仍不可用时 SHALL 让下游区分缺失值和真实的 0 秒。该行为 SHALL NOT 改变播放的 seek、丢帧或时钟策略。

#### Scenario: 缺失原始显示时间但存在估计值
- **WHEN** 解码帧没有原始 PTS，解码器提供了有效的最佳估计显示时间
- **THEN** 下游获得对应的显示时间，真实的零点仍为有效时间

#### Scenario: 连续缺失显示时间
- **WHEN** 多个解码帧均无有效 PTS 和估计值，但帧时长可用
- **THEN** 下游能按时长恢复时间轴，不会把这些帧作为同一零秒的重复帧

