# 录屏待改进点

> 记录时间：2026-10-25
> 对标参考：OBS Studio（libobs audio/video 管线、win-capture、win-wasapi、obs-nvenc）、GStreamer（audiobasesrc、d3d11screencapturesrc、wasapi2src）、FFmpeg（ddagrab、movenc）
> 更新：2026-12-25，移除已由 `harden-recording-reliability`、`gpu-recording-pipeline`、`window-content-capture`、`audio-clock-and-async-preview` 解决的六项，新增四项
> 背景：change `add-screen-recorder` 实现了 DXGI/GDI 屏幕采集、WASAPI 环回与麦克风、Media Foundation 摄像头、按时间戳混音与画中画合成

---

## 1. HDR 桌面只能录成 SDR

### 问题

HDR 屏的桌面以 SDR 白点归一化后录成 8 位 SDR。普通桌面内容颜色准确，但超过白点的 HDR 高光（HDR 视频、游戏）被截断为纯白。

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

---

## 4. 开始录制时在界面线程打开设备

### 问题

`Recorder::Start()` 在调用它的界面线程上等待所有设备打开（屏幕、声卡、摄像头、编码器），返回后界面才显示"录制中"。启用摄像头叠加时，等待时间取决于摄像头驱动。摄像头预览已经改为后台打开，录制还没有。

### 影响场景

- **叠加 USB 摄像头**：倒计时结束到开始录制之间，界面停顿到摄像头打开为止

### 改进建议（参考 OBS 的 obs_output_start 与 starting/started 信号）

`Recorder` 在内部线程构建并打开图，状态增加 `kStarting`，通过回调报告开始或失败；`RecordingController` 相应增加"正在启动"阶段，期间可以取消。
