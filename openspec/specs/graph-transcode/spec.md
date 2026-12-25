## Purpose

Defines the Transcoder class and MuxNode for transcode scenarios —
building transcode graphs that process media from source to encoded output.

## Requirements

### Requirement: Transcoder builds transcode graph
系统 SHALL 定义 `Transcoder` 类，作为转码场景的预设图构建器。

Transcoder SHALL 提供：
- `SetInput(const std::string& url)`
- `SetOutput(const std::string& path, const TranscodeOptions& options)`
- `Start()`：构建图并启动（无 Clock，全速处理）
- `Cancel()`：提前结束运行中的转码
- `SetProgressCallback(ProgressCallback)` / `SetCompletionCallback(std::function<void(TranscodeResult)>)`

`TranscodeResult` SHALL 为 `kSucceeded`（完整输出已写尾、关闭并发布）、`kCancelled`（已成功收尾的取消，是否发布部分输出取决于目标和已写媒体包）、`kFailed`（启动或运行阶段失败，详见日志）。

`TranscodeOptions` SHALL 定义为：
```cpp
struct EncodeParams {
    std::string codec_name;                 // 空字符串 = 不输出该媒体类型
    RateControlMode rate_control{RateControlMode::kCrf};
    int crf{23};
    int64_t bitrate_bps{0};                 // rate_control == kBitrate 时生效
    int gop_size{250};
    int max_b_frames{2};
    std::string preset{"medium"};           // 仅对支持 preset 的编码器（如 libx264）生效
};

struct TranscodeOptions {
    EncodeParams video;
    EncodeParams audio;
};
```

Transcoder 内部图构建（v1 范围，不含 AVFilter/裁剪/直通拷贝/两遍编码/硬件编码）：
```
FileSource → Demux ─┬─► Decoder(V) → Encoder(V) ─┐
                    └─► Decoder(A) → Encoder(A) ──┤
                                                    └─► MuxNode → FileSink
```

v1 SHALL 仅支持单条视频流 + 单条音频流（或仅其一），`EncodeParams::codec_name` 为空表示该媒体类型不参与输出（既不创建 Decoder 也不创建 Encoder 分支）。

#### Scenario: Progress callback reports percentage
- **WHEN** 输入 60 秒文件，全速转码
- **THEN** ProgressCallback 被多次调用，百分比从 0 单调不减地升至 100

#### Scenario: Completion callback reports success
- **WHEN** 所有输入达到 EOS，MuxNode 写完 trailer、关闭文件且最终目标已发布
- **THEN** SetCompletionCallback 注册的回调被调用一次，参数为 kSucceeded，回调内可直接打开目标

#### Scenario: Completion callback reports failure on encode/mux error
- **WHEN** EncoderNode 或 MuxNode 在处理中报错（如 avcodec_send_frame 失败）
- **THEN** 错误通过 SPDLOG_ERROR 记录，SetCompletionCallback 注册的回调被调用一次，参数为 kFailed

#### Scenario: Cancel reports cancelled and finalizes the file
- **WHEN** 目标原本不存在，已写入可播放的媒体包，转码进行中调用 Cancel() 且收尾成功
- **THEN** 回调在 Cancel() 返回前以 kCancelled 被调用一次，输出文件已写 trailer、可被正常探测

#### Scenario: Second start while running is rejected
- **WHEN** 转码运行中再次调用 Start()
- **THEN** 返回 false，记录错误日志，不调用回调，原转码不受影响

#### Scenario: Missing input fails through the callback
- **WHEN** 输入文件不存在时调用 Start()
- **THEN** 回调以 kFailed 被调用一次，Start() 返回 false

#### Scenario: Video-only or audio-only output
- **WHEN** TranscodeOptions.audio.codec_name 为空字符串且输入含视频
- **THEN** Transcoder 不创建音频 Decoder/Encoder 分支，仅转码视频流

#### Scenario: 启动阶段失败
- **WHEN** 输入输出校验、建图、协商、准备或启动失败
- **THEN** 在调用线程记录原因并以 kFailed 调用一次完成回调，之后 Start() 返回 false，已有目标不变

#### Scenario: 输出发布与完成回调重入
- **WHEN** 运行自然结束，收尾者已确定发布或丢弃本轮输出
- **THEN** 本轮恰好上报一次 TranscodeResult；自然结束时回调在内部事件线程上执行，回调中可以销毁 Transcoder 或启动新一轮，但不得阻塞等待属主线程。新一轮不继承上次暂存或进度

#### Scenario: 取消与自然结束竞争
- **WHEN** 调用 Cancel() 时本轮仍在运行且取消取得收尾权
- **THEN** 在调用线程上同步上报一次 kCancelled，若收尾失败则为 kFailed，不再上报成功；无运行中转码时 Cancel() 为空操作

#### Scenario: 析构中止
- **WHEN** 未结束的任务因 Transcoder 析构而中止
- **THEN** 析构停止运行中的转码且不调用回调，不发布中间结果

#### Scenario: 仅输出音频
- **WHEN** 纯音频源启用音频编码，或音视频源只启用音频编码
- **THEN** 转码成功，输出恰好一条可解码的音频流，无视频，时长与源音轨相差不超过 0.1 秒

#### Scenario: 无可输出的流
- **WHEN** 两种编码器均未选择，或纯音频源只选择视频编码
- **THEN** Start() 返回 false，同步上报一次 kFailed，不创建或改动目标

### Requirement: MuxNode multiplexes streams
系统 SHALL 定义 `MuxNode`（Sink 类型），使用 FFmpeg `avformat_write_header()` / `av_interleaved_write_frame()` / `av_write_trailer()`。

MuxNode SHALL 提供：
- N 个输入端口（每路输出媒体流一个），无输出端口
- ThreadingMode：Active——自身持有一个 fan-in 工作线程，从当前可用的输入中取包，保持每路编码包顺序，按解码时间交织，不等待所有输入同时有包；避免多个上游 Encoder 线程并发调用同一个 AVFormatContext
- 容器格式由输出文件扩展名推断，不写死具体格式
- 容器需求声明：`DeclareCaps()` SHALL 用 `av_guess_format` 解析输出容器，按 `AVFMT_GLOBALHEADER` 将各输入端口 caps 的 `HeaderPlacement` 声明为 `kGlobal` 或 `kInBand`，供上游 Encoder 在协商期读取
- 编码器兼容性声明：`DeclareCaps()` SHALL 查询该容器支持的编码器集合（复用 `container-codec-caps` 提供的探测逻辑），将各输入端口 caps 的 `codec_ids` 声明为该媒体类型下容器支持的 codec_id 集合
- 可选的进度钩子：`SetProgressHook(std::function<void(double pts_seconds)>)`，每次成功写入主流（视频优先，否则音频）的包后调用

#### Scenario: Mux interleaves video and audio
- **WHEN** 视频含 B 帧且视频、音频编码包异步到达
- **THEN** 保留每条流的编码顺序、显示时间和音画偏移，按容器要求交织写入，不因 PTS 重排产生非法 DTS

#### Scenario: Write trailer on stop
- **WHEN** 所有输入端口均收到 kEos
- **THEN** 所有待写包写完后调用一次 av_write_trailer()，关闭成功才上报完成

#### Scenario: Single-threaded muxer access
- **WHEN** 视频 Encoder 线程和音频 Encoder 线程同时有数据到达 MuxNode 的输入 Link
- **THEN** MuxNode 自身的 fan-in 线程串行地从两个 Link 取数据并调用 av_interleaved_write_frame，不存在两个线程同时调用 FFmpeg muxer API 的情况

#### Scenario: MuxNode declares header placement in caps
- **WHEN** `DeclareCaps()` 解析输出为 matroska（含 `AVFMT_GLOBALHEADER`）
- **THEN** 各输入端口 caps 的 HeaderPlacement 为 kGlobal；解析为 mpegts 时为 kInBand

#### Scenario: Unknown container falls back to in-band headers
- **WHEN** `av_guess_format` 无法推断输出格式
- **THEN** 记录 WARN，HeaderPlacement 声明为 kInBand，不阻塞转码

#### Scenario: Progress hook reports current PTS
- **WHEN** MuxNode 成功写入一个主流包，其 PTS 为 12.5 秒
- **THEN** 已注册的 SetProgressHook 回调被调用一次，参数为 12.5

#### Scenario: MuxNode declares supported codecs in caps
- **WHEN** `DeclareCaps()` 解析输出容器为 mp4
- **THEN** 视频输入端口 caps 的 `codec_ids` 包含该容器支持的编码器（如 H.264），不支持的编码器不在集合内

#### Scenario: 暂存与直接写入协商相同的输出格式
- **WHEN** 同一目标容器使用本地暂存路径或直接写入路径进行协商
- **THEN** 两种路径解析出的容器、各端口的头信息位置和编码器集合相同，实际封装格式与目标后缀一致

#### Scenario: 视频晚起或提前结束
- **WHEN** 音频从 0 秒持续 19 秒，25 fps 视频只占最后 3 秒或最初 3 秒，连续音频包数量超过现有队列容量
- **THEN** 两个样本均无需手动取消即可结束，保留 75 帧视频，视频起点分别为 16 秒和 0 秒，音频结束于 19 秒，各时间误差不超过 0.1 秒

#### Scenario: 音频晚起或提前结束
- **WHEN** 25 fps 视频连续 30 秒，音频仅占前 2 秒或后 2 秒
- **THEN** 不等待稀疏音轨而阻塞，输出保留 750 个视频帧及音轨的实际起止位置，时间误差不超过 0.1 秒

#### Scenario: 空队列、停止与唤醒
- **WHEN** 所有未结束的端口暂无包，随后任一端口到包、收到 EOS 或图被中止
- **THEN** 空闲时不忙等，事件发生后能够继续处理或及时退出；暂时无包和中止均不被当作正常 EOS

### Requirement: 编码器与容器的兼容性在协商期校验
`EncoderNode::DeclareCaps()` SHALL 解析出编码器后，将其 codec_id 声明到输出端口 caps 的 `codec_ids`（单元素集合），媒体类型取自该编码器的 `AVMediaType`，不依赖尚未协商的输入格式。

编码器与容器的兼容性 SHALL 通过 `MediaGraph::Negotiate()` 已有的 `ValidateCaps()` 阶段校验——不引入额外的校验路径。不兼容组合 SHALL 在此阶段使协商失败，早于 `avcodec_open2` 与 `avformat_write_header`。

#### Scenario: 不兼容的编码器在协商期被拒绝
- **WHEN** EncoderNode 解析出的编码器不在下游 MuxNode 声明的 `codec_ids` 内
- **THEN** `MediaGraph::Negotiate()` 返回 false，`avcodec_open2`/`avformat_write_header` 均不会被调用

#### Scenario: 兼容的编码器正常协商通过
- **WHEN** EncoderNode 解析出的编码器在下游 MuxNode 声明的 `codec_ids` 内
- **THEN** `MediaGraph::Negotiate()` 正常返回 true，转码按原有流程继续

#### Scenario: 不确定的兼容性不阻塞协商
- **WHEN** MuxNode 对某编码器的支持性探测结果为"不确定"（`avformat_query_codec` 返回负值）
- **THEN** 该编码器被包含在 `codec_ids` 内，协商正常通过；真正的不兼容留给 `avformat_write_header` 的现有错误日志兜底

### Requirement: 转码图各链路声明缓冲量
转码图的每一条连接 SHALL 显式声明容量。Decoder→Encoder 与 Encoder→Mux 两条链路 SHALL NOT 依赖任何隐式默认值。

Decoder→Encoder 的深度 SHALL 按"避免编码器饥饿"选取，而非沿用播放图的深度 —— 后者服务于 A/V 同步前瞻，转码无此需求。编码单帧的耗时远高于解码单帧，少量缓冲即足够；继续加深不带来收益，因为编码器自身持有的前瞻缓冲远大于链路缓冲。

#### Scenario: 转码不因缺失背压而耗尽内存
- **WHEN** 转码一个高分辨率长片，编码速度显著慢于解码
- **THEN** 解码线程被链路背压限速，峰值内存保持在与缓冲深度相称的量级，SHALL NOT 随片长增长

#### Scenario: 背压不降低转码吞吐
- **WHEN** 为 Decoder→Encoder 链路加上容量限制
- **THEN** 转码总耗时与输出内容不变 —— 编码器本就是瓶颈，解码器领先与否不影响完成时间

### Requirement: 转码折叠时间戳跳变
Transcoder SHALL 以 `DemuxOptions{correct_ts_discontinuities = true}` 构造 DemuxNode，使带 `AVFMT_TS_DISCONT` 标志的容器（MPEG-TS 等）中的 DTS 跳变被折叠，输出时间轴连续（ffmpeg 命令行语义）。

#### Scenario: 两段起点相同的 TS 首尾相接
- **WHEN** 输入由两段各 3 秒、时间戳起点相同的 TS 直接拼接而成
- **THEN** 输出视频 DTS 严格递增、时长约 6 秒、约 150 帧，后一段接在前一段之后

### Requirement: 编码器输入时间戳严格递增
EncoderNode SHALL 保证视频编码输入 PTS 严格递增。对源时间轴上确实重复或回退的帧，SHALL 丢弃、首次告警并在关闭时汇总；离线转码 SHALL NOT 因平均帧率量化或缺失 PTS 把合法帧误判为重复帧。音频编码 PTS SHALL 由起点及实际送入编码器的样本数推算，包含补入的静音、不含被裁掉的重叠样本。录屏保持原有标称帧间隔和采集时钟策略。

#### Scenario: 拼接点重复的时间戳
- **WHEN** 源在拼接点出现与上一帧相同的 pts
- **THEN** 该帧被丢弃，编码器不产生非法 DTS，muxer 不拒包

#### Scenario: 先快后慢的变帧率视频
- **WHEN** 将前 2 秒 60 fps、后 2 秒 15 fps 共 150 帧的 MP4 转码为 H.264 MP4
- **THEN** 输出可解码出 150 帧，按显示顺序对比源帧时间误差不超过 1 毫秒，视频 DTS 严格递增，结束时间误差不超过一个末帧时长

#### Scenario: 无 PTS 的裸视频
- **WHEN** 240 帧裸 H.264 没有可用 PTS，但包含可用帧时长或帧率
- **THEN** 从零点恢复时间轴，输出 240 个可解码帧，按可用时序递增，不能只输出首帧

#### Scenario: 无法确定帧时间
- **WHEN** 连续视频帧既没有可用显示时间，也不能从时长、相邻时间或有效帧率恢复
- **THEN** 明确记录原因并上报 kFailed，不把单帧或错误时间轴发布为完整文件

### Requirement: 编码器适配源格式中途变化
EncoderNode SHALL 按协商期确定的编码格式输出：源分辨率或像素格式中途变化时缩放/转换到编码器尺寸；音频经共享的 `AudioResampler` 跟随输入采样率、声道布局、样本格式的变化。编码器参数 SHALL 经 `avcodec_get_supported_config` 协商（如 Opus 只支持 48kHz 系列，44.1kHz 输入被重采样到 48kHz）。

#### Scenario: 后半段变为 320x240 / 48kHz 单声道
- **WHEN** 输入前 3 秒为 640x360 / 44.1kHz 立体声，后 3 秒为 320x240 / 48kHz 单声道
- **THEN** 转码成功，输出保持 640x360 / 44.1kHz 立体声，音视频时长均约 6 秒

#### Scenario: Opus 输出
- **WHEN** 以 libopus 编码 44.1kHz 音频
- **THEN** 转码成功，输出音频为 48kHz

### Requirement: MuxNode 防损坏写入
`MuxOptions{crash_safe}`（默认 false）为真时，MuxNode SHALL 在每个包写入后刷新输出，并对 MP4/MOV 使用 `movflags=hybrid_fragmented+frag_keyframe`：写入过程中文件为可播放的分段 MP4，正常写尾后为普通 MP4（顶层不含 moof）。

#### Scenario: 写入中途进程消失
- **WHEN** 以 2 秒 GOP 写入 5.5 秒后进程被强制结束
- **THEN** 留下的 MP4 可以播放，至少包含前 3 秒

#### Scenario: 正常结束
- **WHEN** 所有输入到达 EOS 并写尾成功
- **THEN** 文件为普通 MP4，顶层只有 ftyp、free、mdat、moov

### Requirement: 本地转码保护输入与既有输出
对本地文件，转码 SHALL 在写入前按文件身份拒绝输入输出相同的任务。写入过程 SHALL NOT 截断或提前移除目标。仅当全部选中流均写入媒体包且正常写尾、关闭后，才可一次性发布完整目标。失败、取消或析构 SHALL NOT 覆盖既有文件。未发布的临时输出 SHALL 在正常退出各路径清理，清理失败须记录位置和原因。

#### Scenario: 同一文件有多个路径
- **WHEN** 输出与输入是同一路径，或相对路径、大小写别名、符号链接、硬链接实际指向同一文件
- **THEN** Start() 返回 false 并同步上报一次 kFailed，输入逐字节不变，别名关系不被破坏

#### Scenario: 成功替换已有目标
- **WHEN** 目标为不同的既有文件，转码尚在写入，随后成功完成
- **THEN** 在发布前旧文件内容不变，发布后目标为可解码的新文件，无中间空文件或半成品可见

#### Scenario: 启动失败、运行失败或析构
- **WHEN** 转码未成功发布即失败，或运行中对象被销毁
- **THEN** 已有目标内容不变，原本不存在的目标不出现；失败只回调一次，析构中止不回调

#### Scenario: 取消不替换既有文件
- **WHEN** 正常取消时目标已经存在，或尚未写出任何可播放媒体包
- **THEN** 返回 kCancelled，旧文件保持不变，未写出媒体包时不创建空目标

#### Scenario: 发布前的冲突
- **WHEN** 原本不存在的目标在转码期间被其他程序创建，或最终替换被文件系统拒绝
- **THEN** 正常完成尝试发布时上报 kFailed，保留冲突文件，不退化为删除后重写

### Requirement: 离线转码失败不得伪装为成功
转码 SHALL 将不可恢复的帧转换、重采样、样本缓冲、编码、写包、写尾、关闭或发布错误记入日志，提供失败阶段和原因，并且只报告一次 kFailed。任何选中流未输出媒体包时 SHALL NOT 报告成功。已明确允许的源重复帧过滤不算写入错误。

#### Scenario: 封装器拒绝一个包
- **WHEN** 写包返回错误但底层文件仍可写
- **THEN** 任务失败，不发布缺包的文件，也不以随后的 EOS 覆盖错误

#### Scenario: 转换或样本缓冲失败
- **WHEN** 视频转换失败、音频重采样失败或样本缓冲发生短写或短读
- **THEN** 转码失败，不跳过损失的数据继续报告成功

#### Scenario: 收尾失败
- **WHEN** 正常结束或取消时写尾或关闭失败
- **THEN** 上报 kFailed，旧目标不变，不发布损坏的部分输出

#### Scenario: 空轨道
- **WHEN** 所选流之一已到 EOS 却未写出任何媒体包
- **THEN** 即使容器可以写尾，也报告失败并注明缺失的流

### Requirement: 离线音频保留源时间轴
转码 SHALL 保留首个有效音频起点，并依据校正后的时间戳和样本时长识别轨道内部的空隙与重叠。超出时间戳舍入容差的空隙 SHALL 补静音，重叠部分 SHALL 只保留一次。缺失时间戳时 SHALL 按已有样本连续推进。重采样延迟、格式切换和尾帧补齐 SHALL NOT 引入累计漂移。

#### Scenario: 中间缺失一秒音频
- **WHEN** 5 秒音视频的音频包在第 1 至第 2 秒之间缺失，后续时间戳保留原位置
- **THEN** 输出音频中间对应区间为静音，第 2 秒后恢复声音，音视频结束时间均为 5 秒，误差不超过 0.1 秒

#### Scenario: 重叠与微小抖动
- **WHEN** 音频片段重叠 100 毫秒，另有不超过 1 毫秒的时间戳舍入抖动
- **THEN** 重叠内容不重复播放，微小抖动不触发反复补静音或裁样，输出时长与去重时间轴相符

#### Scenario: 重采样过程中保持连续
- **WHEN** 连续 44.1 kHz 音频输出为 48 kHz，部分帧缺失时间戳
- **THEN** 没有额外间隙，音频末尾偏差不超过一个编码帧及编码器固有延迟

### Requirement: 保留像素宽高比
离线转码在输出分辨率不变且目标格式支持时 SHALL 保留源有效的像素宽高比（SAR），不将非方形像素当成方形。没有有效比例时 SHALL NOT 写入无效比例。

#### Scenario: 非方形像素
- **WHEN** 输入为 160×90、SAR 4:3 的 MP4，输出为相同分辨率的 H.264 MP4
- **THEN** 输出 SAR 等于 4:3，显示宽高比与输入一致

### Requirement: 转码进度以成功发布为终点
已注册进度回调时，已知时长的运行 SHALL 从 0 开始按主流已写入的最大有效显示时间报告，非终态不超过 99%。未知时长不伪造百分比。仅成功发布后，事件线程 SHALL 在完成回调前串行报告一次 100%；取消、失败和析构中止 SHALL NOT 报告 100%。每次运行独立计数。

#### Scenario: B 帧重排与复用
- **WHEN** 连续两次转码含 B 帧的已知时长视频，包的 PTS 有局部回退
- **THEN** 每次从 0 开始，回调值不倒退，100% 时目标已可读，完成后无后续进度

#### Scenario: 未知时长
- **WHEN** 无法探测输入总时长，但转码成功
- **THEN** 不报告估算的中间百分比，成功发布后报告一次 100%

#### Scenario: 已写完媒体但未成功发布
- **WHEN** 主流 PTS 达到或超过估计时长，随后取消或发布失败
- **THEN** 进度不超过 99%，完成回调仍反映真实结果
