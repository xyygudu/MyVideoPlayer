## Context

播放器已有图级 `GpuDevice`、硬件帧域与 HLSL 构建步骤，但录屏图从未设置设备，编码器也不接受硬件帧。

## Goals / Non-Goals

**Goals:** 1440p60/4K60 录制几乎不占 CPU；颜色与内存路径一致；任何机器上都能录（回退）。

**Non-Goals:** HDR10 输出；Windows Graphics Capture；QSV 的纹理直送（需要 D3D11→QSV 设备派生，手头没有硬件可验证，走 NV12 读回）。

## Decisions

### D1 与主流方案对照

| | 采集 | 合成与色彩转换 | 硬件编码 | 软件编码 |
|---|---|---|---|---|
| OBS | DXGI/WGC 纹理 | GPU 着色器 | 纹理直送 | GPU 转 NV12 后读回 |
| GStreamer | d3d11screencapturesrc | d3d11compositor / d3d11convert | nvd3d11h264enc | d3d11download |
| FFmpeg | ddagrab | 编码器内部或 hwdownload 后转换 | d3d11 帧 | hwdownload |
| 原实现 | DXGI→读回 | CPU、swscale | 内存帧再上传 | 内存帧 |
| **本方案** | DXGI 纹理 | GPU 着色器 | 纹理直送 | GPU 转 NV12 后读回 |

播放器 FFplay、mpv、VLC 没有对应的录制链路（VLC 的 `screen://` 是 GDI 截屏），不作对照。

### D2 着色器转换，而不是 VideoProcessor 或让 NVENC 直接吃 BGRA
实测 NVENC 直接输入 BGRA 时输出 BT.601（`bt470bg`），请求 BT.709 无效；`ID3D11VideoProcessor` 的矩阵与色度位置由驱动决定。着色器结果确定，可以逐像素测试，并能与内存路径保持一致。色度按 H.264 默认的左对齐位置取样。

### D3 HDR→SDR
HDR 屏用 `DuplicateOutput1` 取 FP16 线性图像，除以"SDR 内容亮度"再做 sRGB 编码。SDR 内容的码值被精确还原，超过白点的高光截断。不用 Reinhard 一类的整体压缩：它会让普通桌面整体变暗。

### D4 光标
GDI 画光标的三种方式（alpha、掩码、反色）对背景都是线性的，所以把同一形状画在黑底和白底上各一次，任意背景上的结果就是两者按背景值插值。一次采样覆盖所有光标类型，不必分类处理。

### D5 摄像头叠加不用着色器
缩放、镜像、描边仍在 CPU 上按摄像头帧率做一次（画面小），结果用 `UpdateSubresource` 写入每个屏幕帧。CPU 与 GPU 路径共用同一张贴图，结果逐像素相同。

### D6 设备与回退
桌面复制只能使用驱动该显示器的显卡，因此设备按显示器创建。录屏设备不与 SDL 共享，绘制时不必保存和恢复管线状态。双显卡笔记本上编码器可能属于另一张卡，此时纹理编码打开失败，退回 NV12 读回；图的任何一步失败，Recorder 不带设备重建整张图。

## Risks / Trade-offs

- [只在 RTX 4060 上验证过] → AMF 走同样的通用逻辑，打不开时读回；`gpu_processing=false` 或选择 GDI 可强制内存路径
- [录制中显卡驱动重置] → 编码器上报错误，录制结束，已录内容可播放
- [HDR 屏的内存路径使用 GDI，1440p60 约 55 fps] → 仅作回退
