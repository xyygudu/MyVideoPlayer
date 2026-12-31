## Purpose

Defines the MediaFrame class, MediaType enum, and associated PixelFormat/
SampleFormat enums used throughout the media pipeline.
## Requirements
### Requirement: MediaFrame 作为管线传输的帧类型
`MediaFrame` SHALL 是**纯数据载体**：持有 `AVFrame` 的所有权（RAII、move-only），并提供像素/采样访问（`width` / `height` / `format` / `PlaneData` / `PlaneLinesize` / `RawFrame` / `IsValid` / `MakeWritable`）。作为 `MediaBuffer` 的 variant 成员之一在 Link 中传输。

`MediaFrame` SHALL NOT 持有时间戳或媒体类型 —— 二者是传输层元数据，由 `MediaBuffer` 唯一承载。同一事实 SHALL NOT 在两层各存一份。

`AVFrame::pts` SHALL 仅在进出 FFmpeg 的边界上被视为有效（解码输出、编码输入）。管线中段 SHALL 以 `MediaBuffer::timestamp()` 为准 —— 由帧池新建的中间帧其 `AVFrame::pts` 为 `AV_NOPTS_VALUE`。

#### Scenario: 裸帧接口不需要时间
- **WHEN** 渲染器、像素运算、格式转换接收一个 `MediaFrame`
- **THEN** 它们只访问像素数据与尺寸/格式，不需要也无法从帧上取得 pts

#### Scenario: 一帧产出多帧时各自带时间
- **WHEN** 某变换节点从 1 个输入帧产出 N 个输出帧（如反交错输出两场）
- **THEN** 节点构造 N 个 `MediaBuffer`，各自携带独立的 `Timestamp`，无需在帧上维护第二份时间

#### Scenario: 中间帧的 AVFrame pts 不可信
- **WHEN** 读取效果节点输出帧的 `RawFrame()->pts`
- **THEN** 其值为 `AV_NOPTS_VALUE`，调用方 SHALL 改用所属 `MediaBuffer` 的 timestamp

### Requirement: MediaType 枚举
系统 SHALL 定义 `enum class MediaType { kUnknown, kAudio, kVideo, kSubtitle }`。

#### Scenario: MediaType supports subtitle extension
- **WHEN** 未来需要字幕流支持
- **THEN** 可直接使用 MediaType::kSubtitle，无需修改现有枚举

### Requirement: PixelFormat 和 SampleFormat 枚举
系统 SHALL 在 media_frame.h 中定义 `PixelFormat` 和 `SampleFormat` 枚举，供 media_format.h（VideoFormat/AudioFormat/FormatCaps）和 decoder_node.cc 使用。

PixelFormat SHALL 区分两类取值:软件格式(kYUV420P/kYUV422P/kYUV444P/kNV12/kRGB32,像素数据在系统内存)与硬件帧域(kD3D11/kCuda/kQsv/kVAAPI/kVideoToolbox,像素数据在 GPU 内存,镜像 FFmpeg 的硬件 AVPixelFormat 变体)。硬件帧域命名的是持有数据的设备,节点对全部硬件域统一按"硬件帧"处理。

```cpp
enum class PixelFormat {
    kUnknown = 0, kYUV420P, kYUV422P, kYUV444P, kNV12, kRGB32,
    kD3D11, kCuda, kQsv, kVAAPI, kVideoToolbox,
};
enum class SampleFormat {
    kUnknown = 0, kS16, kS32, kFloat, kS16Planar, kFloatPlanar,
};
```

#### Scenario: media_format.h 引用无额外依赖
- **WHEN** media_format.h 使用 PixelFormat/SampleFormat
- **THEN** 仅需 `#include "base/media_frame.h"`

#### Scenario: 硬件域参与格式协商
- **WHEN** 端口 caps 的 pixel_formats 包含硬件域枚举值
- **THEN** 该端口可接受/生产对应设备的硬件帧,与软格式在同一维度参与兼容性判断

### Requirement: MediaFrame 硬件感知访问
MediaFrame SHALL 提供 `IsHardware()`(帧数据在 GPU 内存时为真)与 `HwSwFormat()`(硬件帧底下的软件格式,非硬件帧返回 -1)。

系统 SHALL 提供 `TransferToSoftware(const MediaFrame&)`,将硬件帧显式下载为系统内存帧(av_hwframe_transfer_data),失败返回无效帧。域转换 SHALL 只发生在显式调用点(特效节点边界、渲染器回退路径),不存在隐式转换。

#### Scenario: 硬件帧识别
- **WHEN** 解码器输出 D3D11VA 帧
- **THEN** 对应 MediaFrame 的 IsHardware() 为真,HwSwFormat() 为 NV12/P010 等实际布局

#### Scenario: 下载失败返回无效帧
- **WHEN** av_hwframe_transfer_data 失败
- **THEN** TransferToSoftware 返回 IsValid() 为假的 MediaFrame,调用方保持原帧不变

### Requirement: 原始帧描述符的借用权限
只读媒体帧 SHALL 仅提供只读的原始帧描述符借用。可变媒体帧 SHALL 保留可变描述符访问。借用不转移所有权，也不代表底层像素或采样缓冲已经独占可写。

#### Scenario: 只读调用方访问帧
- **WHEN** 调用方从 `const MediaFrame&` 获取原始帧
- **THEN** 返回类型为 `const AVFrame*`，通过该指针修改描述符字段不能通过编译

#### Scenario: 写入新建帧的描述信息
- **WHEN** 调用方从可变 `MediaFrame&` 获取原始帧
- **THEN** 返回类型为 `AVFrame*`，无需移除常量限定即可设置描述符字段

### Requirement: 可写副本只在成功时交付
创建引用或可写副本失败时，媒体帧 SHALL 以 `IsValid() == false` 表示失败，不得返回仍共享数据的可写结果。对有效原帧申请可写副本失败时，即使通过右值调用，原帧也 SHALL 保持有效、内容不变，可供调用方透传。无效输入 SHALL NOT 产生有效结果。

#### Scenario: 唯一引用与共享引用
- **WHEN** 对有效右值帧申请可写结果并成功
- **THEN** 已可写的帧直接移交原缓冲；共享帧得到独立副本，写入不改变其他持有者的数据

#### Scenario: 左值保留原始数据
- **WHEN** 从有效左值帧取得可写结果并修改其内容
- **THEN** 原帧保持原有内容，即使申请前它是唯一持有者

#### Scenario: 创建副本任一步失败
- **WHEN** 分配帧描述符、创建缓冲引用或复制共享缓冲失败
- **THEN** 结果无效，临时资源被释放，原有持有者仍能读取未修改的数据

#### Scenario: 特效节点不能安全写入
- **WHEN** 对有效软件帧处理颜色特效时无法取得可写帧
- **THEN** 本帧不应用特效，原始像素、时间戳、标志和世代不变，后续帧仍可处理

