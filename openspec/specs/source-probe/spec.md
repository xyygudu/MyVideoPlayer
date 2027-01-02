## Purpose

Defines the SourceProbe utility for pre-graph source inspection, returning
SourceInfo. Probe is independent of Graph lifecycle — it opens, reads
metadata, and closes the file as a pure function.

## Requirements

### Requirement: ISourceNode 探测接口
系统 SHALL 定义 `SourceProbe` 工具类，提供静态方法 `static SourceInfo Probe(const std::string& filepath)`。

Probe SHALL 独立于 Graph 生命周期：打开文件 → `avformat_find_stream_info` → 填充 SourceInfo → 关闭文件。Probe SHALL 不持有任何 Graph Node 引用，不依赖 `AVFormatContext` 的长生命周期。

```cpp
class SourceProbe {
public:
    static SourceInfo Probe(const std::string& filepath);
};
```

Probe 失败时 SHALL 返回空的 SourceInfo（`video_streams` 和 `audio_streams` 均为空），由调用方判空。

#### Scenario: 成功探测含视频的文件
- **WHEN** `SourceProbe::Probe("sample.mp4")` 在含 1 个视频流和 1 个音频流的文件上调用
- **THEN** 返回的 `SourceInfo` 中 `video_streams.size() == 1`，`audio_streams.size() == 1`
- **AND** 各流的 `codec_name`、分辨率、帧率、采样率等信息正确

#### Scenario: 探测失败返回空结构
- **WHEN** `SourceProbe::Probe("nonexistent.mp4")` 在不存在或损坏的文件上调用
- **THEN** 返回的 `SourceInfo` 中 `video_streams` 和 `audio_streams` 均为空

### Requirement: 视频缩略图
系统 SHALL 提供 `VideoThumbnail::Extract(filepath, max_width)`，与 `SourceProbe` 一样独立于 Graph：打开文件，定位到前十分之一内的最后一个关键帧，软件解码一帧，转换为宽度不超过 `max_width` 的 RGBA `CapturedFrame`（保持宽高比、不放大，使用帧自身的矩阵与范围），然后关闭文件。没有可读画面时 SHALL 记录日志并返回 `width == 0`。调用会阻塞数十毫秒，界面代码 SHALL 在其他线程调用。

#### Scenario: 缩小并保持颜色
- **WHEN** 对 320x240 的 BT.709 纯色视频以 `max_width` 160 取缩略图
- **THEN** 得到 160x120 的图像，颜色与播放时一致

#### Scenario: 没有画面的文件
- **WHEN** 文件不存在、只有音频或视频流没有任何帧
- **THEN** 返回 `width == 0`，不崩溃

### Requirement: 任意位置的关键帧读取
系统 SHALL 提供 `KeyframeReader::Open(filepath, {max_width, hardware_decode})` 与 `ReadAt(position_seconds)`，用于进度条悬停预览，独立于 Graph 与 MediaPlayer。文件与解码器 SHALL 保持打开；每次读取 SHALL 只解码一个关键帧：定位后跳过非关键帧，送入关键帧后立即排空解码器。

位置与返回的 `pts` SHALL 位于播放器时间轴（从 0 开始，与文件起始时间戳无关）。返回目标及之前的最后一个关键帧；没有索引的容器（MPEG-TS）可能返回下一个关键帧。没有画面时返回 `width == 0`。

硬件解码 SHALL 使用自己的 GPU 设备，不与播放争用设备锁；不支持时 SHALL 回退到 CPU。解码表面池 SHALL 保持 FFmpeg 的默认大小：开放 GOP 的关键帧会为缺失的参考帧占用表面，缩小后会解码失败。`VideoThumbnail` 与它共用内部的 `KeyframeDecoder`。

#### Scenario: 任意顺序读取
- **WHEN** 对关键帧间隔 2 秒的视频依次读取 7.3、0.0、29.9 秒
- **THEN** 每次返回不晚于目标、且相差不超过 2 秒的画面

#### Scenario: 起始时间戳不为 0
- **WHEN** 对时间戳从 10 秒开始的 TS 文件读取 1.0 秒
- **THEN** 返回画面的 `pts` 在 1.0 秒附近，而不是 11.0 秒

### Requirement: 探测独立于图统一生命周期
源探测 SHALL 作为完全独立于 Graph 的前置阶段。MediaPlayer::Open SHALL 先调用 `SourceProbe::Probe()` 获取 `SourceInfo` 并缓存为成员 `info_`，选择默认流索引（第一个视频流、第一个音频流），然后调用 `BuildGraph()` 构建拓扑，最后图统一 Open→Negotiate→Prepare。

由于图为静态连线（`Connect()` 早于所有生命周期阶段，端口数量在建图时固定），建图前探测 SHALL 保留：不先知道文件含哪些流就无法决定创建几个端口。

DemuxNode SHALL 在 `Open()` 中打开文件（`avformat_open_input`），`Negotiate()` SHALL NOT 打开文件或分配资源。`OpenFile()` 保留幂等守卫以支持多次调用。

#### Scenario: 探测先于建图
- **WHEN** MediaPlayer::Open(path)
- **THEN** 顺序为：SourceProbe::Probe(path) → 选择流索引 → BuildGraph() → graph->Open() → graph->Negotiate() → graph->Prepare()

#### Scenario: DemuxNode 边界校验
- **WHEN** Negotiate 中 video_stream_index >= nb_streams
- **THEN** 记录 ERROR 日志并返回 false（防止越界访问）

### Requirement: 探测时识别截断的文件
所有音视频流的索引都指向文件末尾之外时，`SourceInfo::duration` SHALL 为各流最后一个完整样本的最晚时间，而非容器声称的时长，并记录警告。没有索引可供判断（例如索引在文件末尾、已丢失）时 SHALL 保留容器声称的时长，由播放中的 `kSourceEnd` 校正。

#### Scenario: 索引在开头的截断 MP4
- **WHEN** 探测一个声称 30 秒、只有前 12 秒数据的 faststart MP4
- **THEN** `duration` 约为 12

### Requirement: MediaPlayer 缓存 SourceInfo 和流索引
MediaPlayer SHALL 将 `SourceProbe::Probe()` 的返回值缓存为成员 `info_`，并将选择的流索引缓存为 `video_stream_index_` / `audio_stream_index_`。

Duration() SHALL 返回 `info_.duration`（文件声称的时长与数据不符时会被校正，见 playback-control）。CurrentPosition() SHALL 查询 `graph_->MasterClock()`，SHALL NOT 依据流索引自行选择时钟——主时钟的选择只在 MediaGraph 仲裁期发生一次。VideoFps() SHALL 从 `info_.video_streams[0]` 按需计算。

#### Scenario: Duration 读缓存不触碰节点
- **WHEN** MediaPlayer::Duration() 被调用
- **THEN** 返回 `info_.duration`，不访问任何节点

#### Scenario: 无音频时 CurrentPosition 仍走主时钟
- **WHEN** audio_stream_index_ < 0
- **THEN** CurrentPosition() 返回 `MasterClock()->Get()`（此时主时钟由 VideoSyncNode 提供）

#### Scenario: 未打开文件时 CurrentPosition 安全返回
- **WHEN** graph 尚未构建或无任何时钟提供者
- **THEN** CurrentPosition() 返回 0.0，不解引用空指针
