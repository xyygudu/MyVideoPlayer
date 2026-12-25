## ADDED Requirements

### Requirement: LiveAudioInput 跟随设备时钟
`LiveAudioInput` SHALL 把一路实时音频重采样到时间线的采样率与声道后按时间戳写入。它 SHALL 每约 1 秒取一次"时间戳位置 − 实际写入位置"的平均值，并据此连续调整重采样比例，使该差值收敛到 0；调整幅度 SHALL 不超过 ±0.1%。差值超过时间线容差时 SHALL 按时间戳跳转，并保留已估计的设备偏差。`Drift()` SHALL 返回估计的设备偏差。

#### Scenario: 设备时钟有偏差
- **WHEN** 设备实际采样率比标称值快或慢 300 ppm，连续录制 3 分钟
- **THEN** 混音输出没有静音、丢弃或跳变，末尾与真实时间相差不超过 0.1 ms，估计偏差与实际相差不超过 2 ppm

#### Scenario: 真实空洞
- **WHEN** 环回设备在 0.1 秒后停止送数据，0.5 秒时恢复
- **THEN** 恢复的声音位于 0.5 秒处，中间为静音

## MODIFIED Requirements
### Requirement: AudioMixerNode 混合实时音频
`AudioMixerNode(inputs)`（Transform、Active）SHALL 每 5ms 用 `InputPort::TryPull` 取走所有输入上排队的数据，经各自的 `LiveAudioInput` 转为 48kHz、立体声、float planar 后写入时间线（位置 = pts × 48000），并输出 1024 样本的块，块的 pts 为其起始位置 / 48000。一个块 SHALL 在以下任一条件满足时输出：所有未结束的输入都已覆盖到块末；或主时钟已超过块末 150ms。输入格式 SHALL 不受限制（采样率/声道/样本格式可中途变化）。

#### Scenario: 静音的环回设备不阻塞混音
- **WHEN** 系统没有声音播放，环回设备不送任何数据，同时麦克风正常
- **THEN** 混音仍按时输出，环回部分为静音，延迟不超过约 150ms

#### Scenario: 暂停不制造数据
- **WHEN** 图暂停 1 秒
- **THEN** 暂停期间没有新块输出，恢复后时间线连续
