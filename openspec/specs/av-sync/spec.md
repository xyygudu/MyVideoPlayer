# av-sync Specification

## Purpose

说明媒体图如何选择主时钟、扣除设备尚未播放的缓冲时长，以及视频输出在有无外部参考时基时如何决定显示节奏。

## Requirements

### Requirement: 主时钟报告已呈现位置
提供时基的节点 SHALL 报告**用户已经感知到**的位置，而非节点已提交给外部设备的位置。二者之间的设备缓冲时长 SHALL 被扣除。

理由：主时钟是全图对齐的基准。若它报告的是提交位置，所有从钟都会按缓冲深度提前呈现，且该偏移会随缓冲参数变化 —— 同步精度将被缓冲策略绑架。

#### Scenario: 音频时钟扣除设备队列
- **WHEN** AudioSinkNode 已把 PTS=5.0 的帧交给设备，设备中尚有 0.1s 音频未播放
- **THEN** 主时钟报告约 4.9

#### Scenario: 同步精度与缓冲深度正交
- **WHEN** 缓冲深度参数被调整
- **THEN** 音画同步关系不变，仅抗欠载能力变化

### Requirement: Master clock is arbitrated by MediaGraph
时钟 SHALL 由写入它的节点持有，而非由 facade 持有再注入节点。

`INode::ProvideClock()` SHALL 返回 `ClockOffer{clock, priority}`；不提供时基的节点返回空 offer。`MediaGraph` SHALL 在协商期收集全部 offer，选出优先级最高者作为主时钟（优先级相同时按拓扑序取先者），并 SHALL NOT 依据节点类型或名称推断适任度。

转码等非实时场景无任何时钟提供者，`MasterClock()` SHALL 返回 nullptr。

#### Scenario: Audio sink wins arbitration
- **WHEN** 图中同时存在 AudioSinkNode 与 VideoSyncNode
- **THEN** AudioSinkNode 的时钟优先级更高，`MasterClock()` 返回其时钟

#### Scenario: Video sink wins when no audio
- **WHEN** 图中只有 VideoSyncNode 提供时钟
- **THEN** `MasterClock()` 返回 VideoSyncNode 自身的时钟

#### Scenario: Transcode graph has no clock
- **WHEN** 转码图（Demux→Decoder→Encoder→Mux）完成协商
- **THEN** `MasterClock()` 返回 nullptr，无节点因缺少时钟而失败

### Requirement: Video sink syncs against external reference or free-runs
`VideoSyncNode` SHALL 在协商期取得 `MediaGraph::MasterClock()`，并据此选择走时策略：
- 主时钟不是自身时钟 → 从钟模式，按 frame_timer 累积算法向主时钟收敛
- 主时钟是自身时钟或为空 → 自由走时，基于帧间隔与系统时钟自驱动显示节奏

判据 SHALL 为"是否存在外部参考时基"，SHALL NOT 引入音频/视频主从的枚举。

#### Scenario: Slaved to audio clock
- **WHEN** 主时钟为 AudioSinkNode 提供的时钟
- **THEN** VideoSyncNode 按 `diff = pts - MasterClock()->Get()` 修正显示延迟

#### Scenario: Free-run when self is master
- **WHEN** `MasterClock()` 与 VideoSyncNode 自身时钟为同一对象
- **THEN** VideoSyncNode 按帧间隔自驱动，不读取任何外部时钟

#### Scenario: External clock takes over without node changes
- **WHEN** 未来接入优先级高于音频的外部时钟提供者
- **THEN** VideoSyncNode 与 AudioSinkNode 自动降为从钟，两个节点的代码无需改动
