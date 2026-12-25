## Why

录屏画面在 GPU 与内存之间往返：DXGI 桌面复制得到的纹理读回内存，在 CPU 上画光标、叠加摄像头、用单线程 swscale 转 YUV，再上传给 NVENC。1440p60 时占用约 60% 个核心，4K60 单是色彩转换就要 12 ms/帧，接近 16.7 ms 的帧间隔。HDR 屏还只能用更慢的 GDI。

## What Changes

- 录屏图使用自己的 `GpuDevice`，创建在驱动目标显示器的显卡上；画面从桌面复制到编码器全程留在显存
- `ScreenSource::Grab` 改为产出 `MediaFrame`（内存或硬件帧）；新增 GPU 屏幕源：一次着色器绘制完成 HDR→SDR、点击光圈与光标
- `VideoCompositorNode` 直接把摄像头画面写入硬件帧
- `EncoderNode` 在 GPU 上把 BGRA 转为 NV12：编码器在同一显卡时直接编码纹理；否则只读回 NV12（数据量为 BGRA 的 37.5%）
- `RecordOptions::gpu_processing`（默认开启）与 `RecordingSources::gpu_processing`；任何一步不可用时自动退回内存路径
- 修复：桌面复制每次建立后的第一张图是黑的，不再使用
- 重构：目标解析、桌面复制、光标读取抽成两条路径共用的部件

## Capabilities

### New Capabilities

### Modified Capabilities
- `gpu-device`：按显示器创建设备、BGRA→NV12 转换器、写入像素
- `live-capture-sources`：屏幕源的硬件帧输出、首图处理、GPU 绘制光标
- `live-av-mixing`：硬件帧上的画中画
- `graph-transform-nodes`：EncoderNode 接收显存中的 BGRA 帧
- `screen-recorder`：GPU 路径的选择与回退

## Impact

- 公共头文件：`record_options.h`、`recorder.h` 各新增一个字段
- 代码：`gpu/`（`d3d11_render`、`d3d11_bgra_converter`、`video_converter.h`、两个着色器）、`capture/win/`（`gpu_screen_source`、`desktop_duplicator`、`capture_target`、`cursor`）、相关节点与 `recorder.cc`
- 播放与转码链路不受影响
