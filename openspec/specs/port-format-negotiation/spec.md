## Purpose

Defines the port-level format negotiation mechanism: MediaFormat carrying
AVCodecParameters as shared copies, OutputPort::Connect auto-propagating
format to downstream, and downstream nodes self-configuring from input
port format without external setters.

## Requirements

### Requirement: MediaFormat carries codec parameters as shared copy
MediaFormat SHALL 持有 `std::shared_ptr<AVCodecParameters>` 成员，代表该端口传输的流的编码参数。提供 `FromStream()` 工厂方法深拷贝构造，`codec_params()` 访问器。

#### Scenario: DemuxNode fills codec params on output port
- **WHEN** DemuxNode::Prepare() 发现视频流
- **THEN** 输出端口的 MediaFormat 通过 FromStream() 携带完整 AVCodecParameters 拷贝

#### Scenario: MediaFormat copy is cheap (shared_ptr)
- **WHEN** MediaFormat 被拷贝
- **THEN** 内部 codec_params_ 仅增加引用计数

### Requirement: OutputPort::Connect propagates format to downstream InputPort
OutputPort::Connect() SHALL 在建立连接后调用 `peer->SetFormat(format_)` 将上游输出格式传播到下游输入端口。

#### Scenario: Downstream reads format after connect
- **WHEN** DemuxNode OutputPort 连接到 DecoderNode InputPort
- **THEN** DecoderNode 的 InputPort::Format() 返回 DemuxNode 输出端口的 MediaFormat

### Requirement: Downstream node negotiates from input port format
下游节点的 Negotiate() SHALL 从 InputPort::Format() 读取上游格式并自我配置，不再需要外部手动设置参数。

#### Scenario: DecoderNode self-configures from port format
- **WHEN** MediaGraph::Negotiate() 按拓扑序调用 DecoderNode::Negotiate()
- **THEN** DecoderNode 从 input_port_->Format().codec_params() 获取编码参数

### Requirement: Nodes declare port caps and graph validates compatibility
节点 SHALL 在 `DeclareCaps()` 中通过 `InputPort::SetCaps()` 声明本端口可接受的格式与需求。`FormatCaps` 中留空的维度 SHALL 表示“无约束”，不参与兼容性判定。

MediaGraph SHALL 在 `DeclareCaps()` 之后、`Negotiate()` 之前对每条连接执行 `FormatCaps::Compatible()` 校验；某一维度被双方同时约束且无交集 SHALL 判定为不兼容并使协商失败。该校验 SHALL NOT 在 `OutputPort::Connect()` 中执行——Connect 发生于建图期，早于 caps 声明。

上游节点 SHALL 通过 `output_port_->Peer()->Caps()` 读取下游需求，据此决定自身输出格式（对应 "downstream suggests, upstream decides"）。

VideoFormat SHALL 携带 `hw_sw_format` 字段:硬件域帧底下实际软件布局(kNV12 等),软件帧为 kUnknown。

硬件帧域(kD3D11 等)与软格式同处 `pixel_formats` 维度:节点声明可生产/接受的帧域,兼容性判断规则不变(双方同时约束且无交集才冲突)。帧域不在 caps 中单独成维度,也不采用泛化的"hardware"取值——域必须精确到设备,以便将来协商跨设备映射。

#### Scenario: Empty caps means no constraint
- **WHEN** 某端口未声明任何 caps
- **THEN** 与任意上游格式均判定为兼容

#### Scenario: Incompatible caps fail negotiation
- **WHEN** 上下游端口的 FormatCaps 存在相互矛盾的维度
- **THEN** MediaGraph::Negotiate() 返回 false 并记录不匹配的连接

#### Scenario: Upstream reads downstream caps during negotiation
- **WHEN** EncoderNode::Negotiate() 执行
- **THEN** 可通过 output_port_->Peer()->Caps() 读到下游 MuxNode 声明的需求

#### Scenario: 硬件域参与交集判断
- **WHEN** 上游 caps 声明 {kD3D11, kYUV420P} 而下游声明 {kYUV420P}
- **THEN** 两 caps 兼容(有交集),上游协商时选择 kYUV420P

#### Scenario: 域冲突
- **WHEN** 上游仅声明 {kD3D11} 而下游仅声明 {kNV12}
- **THEN** ValidateCaps 判定不兼容,协商失败

### Requirement: FormatCaps carries header placement requirement
`FormatCaps` SHALL 包含 `HeaderPlacement` 维度，取值 `kAny`（默认，无约束）、`kGlobal`（要求编码器把参数集写入 extradata）、`kInBand`（要求参数集随码流内联）。

#### Scenario: Muxer declares global header requirement
- **WHEN** 输出容器带 `AVFMT_GLOBALHEADER`（如 matroska/mp4）
- **THEN** MuxNode 在 DeclareCaps() 中将输入端口的 HeaderPlacement 声明为 kGlobal

#### Scenario: Muxer declares in-band requirement
- **WHEN** 输出容器不带 `AVFMT_GLOBALHEADER`（如 mpegts/avi）
- **THEN** MuxNode 声明 HeaderPlacement 为 kInBand

### Requirement: FormatCaps carries codec compatibility constraint
`FormatCaps` SHALL 包含 `codec_ids` 维度（`std::vector<int>`，空表示无约束），用于声明某端口能产出或能接受的编码器集合。`FormatCaps::Compatible()` SHALL 在该维度双方都非空且交集为空时判定为不兼容，与其余维度使用相同的"双方都约束、且无交集才拒绝"规则；`FormatCaps::Intersect()` SHALL 对该维度取交集。

#### Scenario: 编码器把自身声明为单一约束
- **WHEN** EncoderNode::DeclareCaps() 解析出编码器
- **THEN** 其输出端口 caps 的 `codec_ids` 为该编码器 codec_id 组成的单元素集合

#### Scenario: 不兼容的编码器使协商失败
- **WHEN** 上游端口声明的 `codec_ids` 与下游端口声明的 `codec_ids` 无交集
- **THEN** `FormatCaps::Compatible()` 返回 false，`MediaGraph::Negotiate()` 在 `ValidateCaps()` 阶段失败，早于任何 `avcodec_open2`/`avformat_write_header` 调用

#### Scenario: 未声明 codec_ids 的端口接受任意编码器
- **WHEN** 某端口的 caps 未设置 `codec_ids`（保持默认空）
- **THEN** 该维度不参与兼容性判定，视为无约束

### Requirement: 能力交集区分无限制和无解
对任意两份有效的端口能力声明，求交 SHALL 在且仅在兼容时返回有值的结果。结果 SHALL 保留双方共同允许的取值；交换两端不改变允许的范围。未声明能力与空列表分别表示整体无限制和相应维度无限制，SHALL NOT 被用来表示无解。

#### Scenario: 未声明能力
- **WHEN** 一端未声明能力，另一端仅接受 NV12 视频
- **THEN** 双方兼容，交集只接受 NV12 视频；若两端都未声明能力则返回有值的无限制结果

#### Scenario: 同一维度有部分重叠
- **WHEN** 两端视频格式分别为 `{NV12, YUV420P}` 和 `{YUV420P, D3D11}`
- **THEN** 双方兼容，交集只有 YUV420P

#### Scenario: 双方限制的列表不相交
- **WHEN** 像素格式、采样格式、采样率、声道数或编码器 ID 中任一维度的两份非空列表没有共同取值
- **THEN** 双方不兼容，交集无结果，不返回该维度为空列表的能力声明

#### Scenario: 媒体类型或参数集位置互斥
- **WHEN** 两端分别声明音频与视频，或同一媒体类型的两端分别要求全局头与码流内联头
- **THEN** 双方不兼容，交集无结果

#### Scenario: 单侧指定参数集位置
- **WHEN** 两端的其余约束兼容，一端不限制参数集位置，另一端要求全局头
- **THEN** 交集要求全局头，且保留其他维度的交集

#### Scenario: 尺寸边界
- **WHEN** 视频宽度下限为 1280、上限未限定，另一端宽度上限为 1280
- **THEN** 交集只允许宽度 1280；将另一端上限改为 1279 后交集无结果，兼容判定为否；高度遵循相同规则

### Requirement: 载荷种类与媒体类型独立参与协商
端口 SHALL 能分别表达对压缩包或原始帧的要求，以及是否限制音频或视频。载荷种类冲突时，即使媒体类型相同且其他列表均为空，能力交集也 SHALL 无解。未声明端口仍不施加约束。具体格式检查、能力求交和兼容性判定 SHALL 对已知种类作出一致判断。

#### Scenario: 媒体类型相同而载荷不同
- **WHEN** 一端声明视频压缩包，另一端声明原始视频帧，两端都未限定编码器或像素格式
- **THEN** 双向求交均无解，双方不兼容；原始视频帧端口也拒绝具体的压缩视频格式

#### Scenario: 媒体类型暂未确定
- **WHEN** 一端只允许压缩包，尚不知道是音频还是视频
- **THEN** 它与音频压缩包求交得到音频压缩包，与任意原始帧求交无解，与未声明端口求交仍只允许压缩包

#### Scenario: 同种载荷继续检查媒体属性
- **WHEN** 两端都要求原始帧，但一端限定音频而另一端限定视频，或双方限定了互斥的像素格式
- **THEN** 协商失败；载荷相同不能覆盖既有媒体类型或格式冲突

#### Scenario: 视频硬件帧仍是原始帧
- **WHEN** 解码器的输出允许原始帧，下游接受兼容的硬件视频域
- **THEN** 交集保留该域，不要求先下载为软件帧，也不把硬件帧视为压缩包

### Requirement: 图在启动前拒绝错误的包帧连接
内置节点 SHALL 声明其传输的包或帧种类；格式透明的视频特效仍只处理原始视频帧。声明已足以判定的冲突 SHALL 在所有声明完成后、时钟仲裁及任何节点协商之前被拒绝并记录连接双方。尚不能确定的媒体类型在实际格式发布后由接收端检查。不得仅凭占位格式拒绝合法的动态输入。

#### Scenario: 解复用输出接到播放端
- **WHEN** 绕过解码器，将音频或视频解复用输出直接接到对应播放端
- **THEN** 建图可以建立连接，但图级能力检查失败，不打开播放设备

#### Scenario: 错接通过特效节点
- **WHEN** 压缩视频接到视频特效输入，或视频特效输出接到仅接受压缩包的封装端
- **THEN** 协商失败，特效节点不会因透传下游约束而接受压缩包

#### Scenario: 合法的编解码链
- **WHEN** 解复用、解码、编码和封装顺序连接，或实时采集帧经混音或合成后送至对应编码器
- **THEN** 包与帧的合法转换通过种类校验，编码器、容器头位置与硬件域仍按各自约束决定
