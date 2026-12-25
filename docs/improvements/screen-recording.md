# 录屏待改进点

> 记录时间：2026-10-25
> 对标参考：OBS Studio（libobs audio/video 管线、win-capture、win-wasapi、obs-nvenc）、GStreamer（audiobasesrc、d3d11screencapturesrc、wasapi2src）、FFmpeg（ddagrab、movenc）
> 更新：2026-12-25，移除已由 `harden-recording-reliability`、`gpu-recording-pipeline`、`window-content-capture` 解决的四项，新增三项
> 背景：change `add-screen-recorder` 实现了 DXGI/GDI 屏幕采集、WASAPI 环回与麦克风、Media Foundation 摄像头、按时间戳混音与画中画合成

---

## 1. 音频设备时钟漂移只靠容差吸收

### 问题

`AudioMixTimeline` 以 20ms 容差把相邻音频包首尾相接，包的时间戳来自设备 QPC。声卡晶振与系统时钟存在漂移（典型 ±50ppm），相接的样本数与真实时间逐渐偏离，累计超过容差后时间线会插入一段静音（设备偏慢）或丢弃一段重叠（设备偏快）。

### 影响场景

- **长时间录制**：50ppm 时约 7 分钟累积 20ms，之后每隔几分钟出现一次约 20ms 的静音或跳音
- **两路声音同录**：系统声音与麦克风各自漂移，混音中两者的相对位置也会慢慢错开

### 改进建议（参考 GStreamer audiobasesrc 的 slave-method=resample、OBS 的时间戳平滑）

为每路输入估计"时间戳推进量 / 样本推进量"的比值（滑动窗口线性回归），用 `swr_set_compensation()` 以极小的比例补偿采样率，让写入位置始终贴合时间戳，而不是在超出容差时跳变：

```cpp
// 每秒更新一次
double drift = (pts_now - pts_start) * 48000.0 / samples_written - 1.0;  // 例如 +4e-5
swr_set_compensation(swr, static_cast<int>(drift * 48000), 48000);       // 每 48000 样本补偿 N 个
```

---

## 2. 摄像头预览在 GUI 线程同步打开设备

### 问题

`CameraPreview::Start()` 同步创建 Media Foundation 设备源、Source Reader 并设置媒体类型，部分摄像头需要 0.5~1 秒，期间界面无响应（勾选"叠加摄像头"或切到录屏页时）。

### 影响场景

- **USB 摄像头首次打开**：界面卡顿约 1 秒
- **摄像头被占用**：卡顿后才显示"无法打开摄像头"

### 改进建议（参考 OBS 在源自己的线程里激活设备、Qt 的异步模式）

`CameraSection` 在 `QThread` 中调用 `Start()`，完成后通过排队调用回到 GUI 线程更新预览状态；或给 `CameraPreview` 增加 `StartAsync(callback)`。注意 `Stop()` 必须等待正在进行的打开完成。

---

## 3. HDR 桌面只能录成 SDR

### 问题

HDR 屏的桌面以 SDR 白点归一化后录成 8 位 SDR。普通桌面内容颜色准确，但超过白点的 HDR 高光（HDR 视频、游戏）被截断为纯白。

### 改进建议（参考 OBS 的 HDR 录制）

输出 P010 + BT.2020/PQ，编码器换用 `hevc_nvenc` Main10 或 AV1，并写入 mastering display 元数据；`VideoConverter` 增加一种目标格式即可，采集端已经是 FP16。

---

## 4. Intel 编码器仍需读回

### 问题

QSV 不接受 D3D11 帧，`EncoderNode` 会把 NV12 读回内存再编码。

### 改进建议（参考 FFmpeg 的 QSV 设备派生、OBS obs-qsv11）

用 `av_hwdevice_ctx_create_derived` 从 D3D11 设备派生 QSV 设备，并映射 NV12 帧池。需要有 Intel 核显的机器验证。

---

## 5. 窗口录制不含弹出菜单

### 问题

窗口捕获得到的是窗口自己的画面。右键菜单、下拉框、对话框是独立的顶层窗口，不会出现在录像里（OBS 相同）。目前需要改选"桌面复制"或"GDI"，录窗口所在的屏幕区域。

### 改进建议

枚举目标窗口拥有的可见顶层窗口（`GetWindow(GW_OWNER)` 与 `#32768` 菜单类），各开一个捕获会话，在合成着色器中按 Z 序叠加。需要评估菜单频繁弹出时会话创建的延迟。
