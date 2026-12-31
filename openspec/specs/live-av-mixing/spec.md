# live-av-mixing Specification

## Purpose
Defines how live media streams are combined inside the graph: the
timestamp-aligned audio mixer (AudioMixTimeline, AudioMixerNode) and the
picture-in-picture video compositor (VideoCompositorNode).

## Requirements

### Requirement: AudioMixTimeline 按时间戳摆放音频
系统 SHALL 提供纯数据结构 `AudioMixTimeline(inputs, channels, tolerance)`，位置以绝对样本序号表示。`Write(input, planes, count, start)` SHALL：若 `start` 与该输入上次写入的结束位置相差不超过 `tolerance`，则紧接上次结束位置写入；否则大于结束位置时留出空洞（读出为静音），小于时丢弃重叠部分；早于 `ReadPosition()` 的样本 SHALL 丢弃。`BufferedEnd(input)` SHALL 返回该输入写入的结束位置（无数据时等于读位置）。

#### Scenario: 时间戳抖动
- **WHEN** 第二段写入比上一段结束晚 5 个样本，容差为 10
- **THEN** 第二段紧接第一段，没有空洞

#### Scenario: 空洞与重叠
- **WHEN** 写入 [0,50)，再写 [100,150)，再写起点为 120 的 50 个样本
- **THEN** [50,100) 读出为 0，第三段只保留 [150,170)

#### Scenario: 迟到
- **WHEN** 读位置已到 100 后写入 [80,130)
- **THEN** 只保留 [100,130)

### Requirement: AudioMixTimeline 混音
`MixNext(out, count, gains, peaks)` SHALL 输出从读位置起 `count` 个样本：各输入乘以各自增益后相加（缺失样本按 0），结果限制在 [-1, 1]；`peaks[i]` SHALL 为输入 i 在本块内乘增益后的绝对值峰值；之后读位置前进 `count`。

#### Scenario: 增益与削波
- **WHEN** 两路分别为 0.9（增益 2）与 -0.2（增益 1）
- **THEN** 输出为 1.0

### Requirement: AudioMixerNode 混合实时音频
`AudioMixerNode(inputs)`（Transform、Active）SHALL 每 5ms 用 `InputPort::TryPull` 取走所有输入上排队的数据，经各自的 `LiveAudioInput` 转为 48kHz、立体声、float planar 后写入时间线（位置 = pts × 48000），并输出 1024 样本的块，块的 pts 为其起始位置 / 48000。一个块 SHALL 在以下任一条件满足时输出：所有未结束的输入都已覆盖到块末；或主时钟已超过块末 150ms。输入格式 SHALL 不受限制（采样率/声道/样本格式可中途变化）。

#### Scenario: 静音的环回设备不阻塞混音
- **WHEN** 系统没有声音播放，环回设备不送任何数据，同时麦克风正常
- **THEN** 混音仍按时输出，环回部分为静音，延迟不超过约 150ms

#### Scenario: 暂停不制造数据
- **WHEN** 图暂停 1 秒
- **THEN** 暂停期间没有新块输出，恢复后时间线连续

### Requirement: AudioMixerNode 结束与电平
所有输入都收到 EOS 后，混音器 SHALL 冲刷重采样器残留，输出到 max(各输入写入末尾, 结束时主时钟位置) 为止（最后一块补静音），然后推送 EOS。`SetGain(input, gain)`（0..4）与 `TakeLevel(input)`（返回上次调用以来的峰值并清零）SHALL 可在任意线程调用。

#### Scenario: 静音环回的音轨与视频等长
- **WHEN** 只录系统声音且整段无声，录制 2 秒后停止
- **THEN** 输出的 AAC 音轨约 2 秒

### Requirement: VideoCompositorNode 画中画合成
`VideoCompositorNode(CameraOverlayOptions)`（Transform、Active，两个 BGRA 视频输入，主输入可以是图 GPU 设备上的硬件帧）SHALL 以主输入（输入 0）的帧决定输出节奏：每个主帧到达时，用 `TryPull` 取走叠加输入（输入 1）上排队的全部帧并只保留最新一帧，缩放到主画面宽度 × `width_ratio`（取偶、保持宽高比），按 `corner` 放在距边 max(8, 宽/50) 像素处，`mirror` 时水平镜像，外加 2 像素白色描边，然后输出主帧（时间戳、标志、世代不变）。叠加帧比主帧早 1 秒以上时 SHALL 不绘制。主输入 EOS 时 SHALL 转发 EOS 并结束。

#### Scenario: 摄像头在右下角
- **WHEN** 1280x720 屏幕叠加 640x480 摄像头，`width_ratio` 0.25、右下角
- **THEN** 摄像头画面为 320x240，右下角距边 25 像素

#### Scenario: 摄像头中途断开
- **WHEN** 摄像头停止送帧超过 1 秒
- **THEN** 画面中的摄像头窗口消失，屏幕画面照常输出

#### Scenario: 屏幕画面在显存中
- **WHEN** 主输入为硬件帧
- **THEN** 输出仍为硬件帧，画面与内存中合成的逐像素相同

### Requirement: LiveAudioInput 跟随设备时钟
`LiveAudioInput` SHALL 把一路实时音频重采样到时间线的采样率与声道后按时间戳写入。它 SHALL 每约 1 秒取一次"时间戳位置 − 实际写入位置"的平均值，并据此连续调整重采样比例，使该差值收敛到 0；调整幅度 SHALL 不超过 ±0.1%。差值超过时间线容差时 SHALL 按时间戳跳转，并保留已估计的设备偏差。`Drift()` SHALL 返回估计的设备偏差。

#### Scenario: 设备时钟有偏差
- **WHEN** 设备实际采样率比标称值快或慢 300 ppm，连续录制 3 分钟
- **THEN** 混音输出没有静音、丢弃或跳变，末尾与真实时间相差不超过 0.1 ms，估计偏差与实际相差不超过 2 ppm

#### Scenario: 真实空洞
- **WHEN** 环回设备在 0.1 秒后停止送数据，0.5 秒时恢复
- **THEN** 恢复的声音位于 0.5 秒处，中间为静音

### Requirement: 实时音频使用本次转换的时延
实时音频输入 SHALL 以本次实际使用的滤波器在接收该帧之前的时延修正输出起点。时延以输出采样率下每声道的样本数表示。写入时间线的长度 SHALL 使用实际输出样本数，不得将时延当作待排空的样本数。转换暂未产生样本时不得写入空块或推进写入位置。

#### Scenario: 连续输入
- **WHEN** 输入首样本位置换算为输出样本序号 4800，本次转换前的时延为 17 个输出样本
- **THEN** 交给时间线进行抖动、空洞和重叠处理的起点为 4783，写入长度等于本次实际产出

#### Scenario: 首次输入很短
- **WHEN** 新音频段的第一包尚未产生输出，随后又收到同格式输入
- **THEN** 第一包不产生空块，后续首批输出仍按新段的时间定位，不移到第二包的首样本时刻

### Requirement: 实时音频换格式时分段交接
输入采样率、样本格式或声道布局改变时，实时混音 SHALL 将仍可输出的旧段尾音按旧段的位置排空一次，再使用新段的时延和输入时间戳定位新段。已过读位置的样本仍按原迟到规则处理。新旧段之间的真实空洞 SHALL 保持静音，不能由旧段尾音填到新段起点。

#### Scenario: 连续换采样率
- **WHEN** 同一输入先以 44.1 kHz 送入一段音频，再紧接着以 48 kHz 送入下一段，旧段仍有尾音
- **THEN** 旧段可输出的尾音紧随已写入的旧段，新段不扣除旧滤波器时延，结束时没有重复尾音

#### Scenario: 换格式与真实空洞同时出现
- **WHEN** 旧段结束后经过超过时间线容差的空洞才收到新声道布局或新样本格式的数据
- **THEN** 新段起点与用全新滤波器处理同一段的起点一致，空洞中不出现两段的声音

### Requirement: 画中画无法取得可写帧时保留主画面
当主帧有效但无法获得可写副本时，画中画合成 SHALL 跳过本帧绘制并转发原主帧，保留其时间戳、标志、世代和内存域。不得修改共享数据或将无效副本交给编码器。

#### Scenario: 共享主帧复制失败后恢复
- **WHEN** 有摄像头叠加图像，某一主帧的可写副本创建失败，下一主帧可正常写入
- **THEN** 首帧原样输出且其他持有者的像素不变，下一帧正常合成，主输入结束时照常转发 EOS

### Requirement: 实时输入只读借用音频帧
实时混音输入 SHALL 通过只读项目帧和独立的秒制时间戳接收数据。调用方不应解包第三方描述符，输入处理器 SHALL NOT 取得该帧的所有权、在调用结束后保留借用或修改输入样本。显式结束和输入格式切换仍按已有规则处理尾音。

#### Scenario: 同步消费与释放
- **WHEN** 混音器提交一个有效音频帧，调用返回后立即释放输入缓冲
- **THEN** 输入帧在调用过程中未被修改，时间线及后续排空结果不依赖已经释放的存储

#### Scenario: 无效帧不是结束信号
- **WHEN** 一路输入在两帧有效数据之间收到无效帧
- **THEN** 不写入该帧、不排空或重置已有滤波器，也不标记该路结束；后续同格式输入仍可正常转换

#### Scenario: 迟到的换格式包
- **WHEN** 已有音频完全覆盖迟到包的主体，排空时仅最后一部分样本超出已缓冲范围
- **THEN** 仅写入未覆盖的尾音；全部被覆盖时不延长轨道，真实静音区不出现迟到的声音
