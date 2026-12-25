## ADDED Requirements

### Requirement: 按显示器创建独立设备
`GpuDevice::CreateForDisplay(display)` SHALL 在驱动该显示器（`MonitorInfo::id`）的显卡上创建新设备，供不经过渲染器的图（录屏）使用；没有这样的显卡、或设备不能渲染 NV12 时 SHALL 返回 nullptr，调用方改在内存中处理。

#### Scenario: 找不到显示器
- **WHEN** 显示器 id 不属于任何显卡输出
- **THEN** 返回 nullptr，录制走内存路径

### Requirement: BGRA 转 NV12
`CreateBgraConverter(width, height)` SHALL 返回把 BGRA 硬件帧转换为同尺寸 NV12 硬件帧的 `VideoConverter`：有限范围 BT.709，色度左对齐（水平 1:2:1、垂直平均）。其输出帧上下文 SHALL 在转换第一帧之前可用。转换会改变管线状态，SHALL NOT 用于与渲染器共享的设备。

#### Scenario: 与公式一致
- **WHEN** 转换一张每个像素颜色不同的 BGRA 图
- **THEN** 每个亮度样本与公式相差不超过 1，色度不超过 1.5

### Requirement: 向硬件帧写入像素
`WritePixels(image, x, y, target)` SHALL 把内存中的 BGRA 图写到 BGRA 硬件帧的指定位置，超出部分裁剪。

#### Scenario: 部分越界
- **WHEN** 写入位置使图的一部分落在帧外
- **THEN** 只更新帧内的像素，其余不变
