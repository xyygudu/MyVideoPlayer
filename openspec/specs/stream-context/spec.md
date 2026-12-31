# stream-context Specification

## Purpose

记录单路流的固定队列组合迁移到媒体图后的管理方式，区分已移除的聚合接口和现有的节点连接、队列及停止契约。

## 历史记录（非现行要求）

[媒体图架构变更](../../changes/archive/2026-06-20-media-graph-architecture/proposal.md)移除了 `StreamContext`。原接口如下：

> **StreamContext provides unified Abort**
> StreamContext SHALL 提供 Abort() 方法，依次调用 packet_queue_.Abort()、frame_queue_.Abort() 和 decoder_->Stop()。
>
> **StreamContext provides Reset**
> StreamContext SHALL 提供 Reset() 方法，将队列恢复到初始状态。
>
> **StreamContext provides Start and Stop**
> Start() SHALL 调用 decoder_->Start()，Stop() SHALL 调用 decoder_->Stop()。
>
> **StreamContext provides PopFrame**
> PopFrame() 从内部 frame_queue 弹出帧。
>
> **StreamContext provides CurrentSerial**
> CurrentSerial() 返回 packet_queue 的当前 serial 值。
>
> **StreamContext provides queue accessors for wiring**
> GetPacketQueue() 和 GetFrameQueue() 用于组件间连线。
>
> **StreamContext provides OpenDecoder**
> OpenDecoder 初始化解码器并注入回调。

## Requirements

### Requirement: 流分支由媒体图管理
播放分支 SHALL 依照 [media-graph-core](../media-graph-core/spec.md) 通过节点和端口连接，并由图控制生命周期，不依赖固定的 `StreamContext` 聚合。

#### Scenario: 在解码和显示之间插入特效
- **WHEN** 建立带特效的视频播放分支
- **THEN** 建图方连接解码、特效与显示节点的端口，无需获取旧包队列或帧队列
