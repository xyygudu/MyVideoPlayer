# Proposal

## Why

当前管线在几处交接时无法可靠区分成功和失败：共享帧可能未真正变为可写，能力求交可能把冲突表示成无限制，预览可能交付未写完的画面。实时采集还可能在持有声卡缓冲时等待下游，或在切换输入格式后用旧滤波器的时延定位新音频；应在调整模块接口和命名之前把这些行为固定下来。

## What Changes

- 明确 `MediaFrame` 的只读借用和可写化失败语义。保留唯一引用的零拷贝路径；不能取得可写副本时，特效和画中画保留有效原帧，不写共享数据。
- 摄像头预览仅交付转换完整的 RGBA 帧，单帧失败不误报为设备打开失败。
- 让 `FormatCaps::Intersect()` 区分「无限制」和「没有交集」，与 `Compatible()` 使用同一规则。纠正旧图规格中把能力检查放在 `Connect()` 的描述，保持现有协商顺序。
- WASAPI 先复制数据并归还设备缓冲，再向下游交付。保留首样本 QPC 时间、静音包、设备切换和重试行为。
- 实时音频换格式时将旧滤波器的尾音留在旧段，新段按本次转换使用的时延定位。时延以输出样本为单位，不用它预测排空数量。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `media-frame`：限定原始帧借用权限，定义引用创建与可写化失败后的数据和所有权。
- `media-graph-core`：统一图级能力校验时机与现有端口协商约定。
- `port-format-negotiation`：明确求交的无解结果、通配约束和兼容判定的一致性。
- `live-capture-sources`：规定 WASAPI 缓冲归还与回调的先后关系及失败路径。
- `live-av-mixing`：规定实时换格式时的样本定位、尾音归属和画中画可写化失败回退。
- `screen-recorder`：限定摄像头预览交付完整帧的条件与恢复行为。

## Impact

涉及 `src/media/{base,graph,capture/win,audio,nodes,video}` 和 `tests/`。`RawFrame() const` 收紧返回类型，`Intersect()` 的结果显式表达无解，均为引擎内部变更。调用点和测试随对应任务迁移。

不修改 `include/mvp/`、UI、CLI、依赖、图线程模型和离线转码策略。第二阶段的载荷与接口整理、第三阶段的屏幕采集命名和文件归属调整另行提案，不作为本次验收条件。
