## MODIFIED Requirements

### Requirement: AudioCaptureNode 采集环回或麦克风
`AudioCaptureNode(kind, device_id)` SHALL 以设备混音格式输出音频帧（float/s16/s32 交错），每 10ms 读取一次设备缓冲。`kOutput` SHALL 以 WASAPI 环回采集该输出设备正在播放的声音，`kInput` 采集麦克风；`device_id` 为空时使用系统默认设备，并 SHALL 在系统切换默认设备（控制台角色）时立即关闭并打开新的默认设备。每个包的 pts SHALL 为 `Now() − age`，`age` 由设备给出的首样本 QPC 时间戳计算（限制在 −1..1 秒）；环回的时间戳是样本将被播放的时刻，`age` SHALL 可以为负。设备失效（拔出、禁用）时 SHALL 关闭并每秒重试打开，期间不产生数据、不上报错误。

#### Scenario: 拔出耳机
- **WHEN** 录制中默认输出设备被拔出
- **THEN** 录制继续，该段音频为静音；设备恢复（或默认设备切换后重开）后继续采集

#### Scenario: 录制中插上耳机
- **WHEN** 以系统默认设备录制系统声音时，Windows 把默认输出切换到刚插上的耳机
- **THEN** 节点不等待重试间隔，立即改为采集耳机正在播放的声音

#### Scenario: 环回时间戳晚于读取时刻
- **WHEN** 环回设备给出的时间戳比读取时刻晚 5 ms
- **THEN** 该包的 pts 为 `Now() + 5 ms`，不受读取线程何时醒来的影响