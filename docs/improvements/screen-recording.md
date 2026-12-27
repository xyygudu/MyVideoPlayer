# 录屏待改进点

> 记录时间：2026-10-25
> 对标参考：OBS Studio（libobs audio/video 管线、win-capture、win-wasapi、obs-nvenc）、GStreamer（audiobasesrc、d3d11screencapturesrc、wasapi2src）、FFmpeg（ddagrab、movenc）
> 更新：2026-12-27，移除已由 `harden-recording-reliability`、`gpu-recording-pipeline`、`window-content-capture`、`audio-clock-and-async-preview`、`prepare-recording-during-countdown` 解决的七项，新增四项
> 背景：change `add-screen-recorder` 实现了 DXGI/GDI 屏幕采集、WASAPI 环回与麦克风、Media Foundation 摄像头、按时间戳混音与画中画合成

---

## 1. 不能录成 HDR 文件

### 问题

HDR 屏的桌面以 SDR 白点归一化后录成 8 位 SDR，普通桌面内容颜色准确。超过白点的高光默认截断为纯白；`compress-hdr-highlights` 之后可以选择压缩高光来保留层次，但亮度与色域仍是 SDR 的，在 HDR 屏幕上回放时没有原来的亮度。

### 影响场景

- **收藏 HDR 游戏或视频画面**：需要 HDR 文件才能还原。日常分享用 SDR 更合适，因此优先级低

### 改进建议（参考 OBS 的 HDR 录制）

输出 P010 + BT.2020/PQ，编码器换用 `hevc_nvenc` Main10 或 AV1，并写入 mastering display 元数据；`VideoConverter` 增加一种目标格式即可，采集端已经是 FP16。

---

## 2. Intel 编码器仍需读回

### 问题

QSV 不接受 D3D11 帧，`EncoderNode` 会把 NV12 读回内存再编码。

### 改进建议（参考 FFmpeg 的 QSV 设备派生、OBS obs-qsv11）

用 `av_hwdevice_ctx_create_derived` 从 D3D11 设备派生 QSV 设备，并映射 NV12 帧池。需要有 Intel 核显的机器验证。

---

## 3. 窗口录制不含弹出菜单

### 问题

窗口捕获得到的是窗口自己的画面。右键菜单、下拉框、对话框是独立的顶层窗口，不会出现在录像里（OBS 相同）。目前需要改选"桌面复制"或"GDI"，录窗口所在的屏幕区域。

### 改进建议

枚举目标窗口拥有的可见顶层窗口（`GetWindow(GW_OWNER)` 与 `#32768` 菜单类），各开一个捕获会话，在合成着色器中按 Z 序叠加。需要评估菜单频繁弹出时会话创建的延迟。
