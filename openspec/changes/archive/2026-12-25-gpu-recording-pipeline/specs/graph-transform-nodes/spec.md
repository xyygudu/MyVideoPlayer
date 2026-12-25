## ADDED Requirements

### Requirement: EncoderNode 编码显存中的 BGRA 帧
输入为硬件域且 `hw_sw_format` 为 `kRGB32` 时，EncoderNode SHALL 用图的 GPU 设备把每帧转换为 NV12，并写入 BT.709 有限范围色彩标记。编码器接受该硬件域且能在该设备上打开时 SHALL 直接编码硬件帧；否则 SHALL 读回 NV12 编码。转换失败 SHALL 上报 kError。视频包的时长 SHALL 为一个标称帧间隔。

#### Scenario: NVENC
- **WHEN** 屏幕由 NVIDIA 显卡驱动，编码器为 h264_nvenc
- **THEN** 日志显示 "encoding frames in GPU memory"，画面不经过内存

#### Scenario: 软件编码器或另一张显卡的编码器
- **WHEN** 编码器为 libx264，或硬件编码器不能在该设备上打开
- **THEN** 日志显示 "reading frames back as NV12"，录制正常进行
