## 1. GPU 层

- [x] 1.1 `GpuDevice::CreateForDisplay`、`CreateBgraConverter`、`WritePixels`
- [x] 1.2 `d3d11_render`（按显示器建设备、渲染帧池、全屏绘制），`D3D11VideoPass` 复用帧池创建
- [x] 1.3 `bgra_to_nv12_ps.hlsl` 与 `D3D11BgraConverter`

## 2. 采集

- [x] 2.1 抽出 `CaptureTarget`、`DesktopDuplicator`、`CursorReader`，内存路径改用它们
- [x] 2.2 `ScreenSource` 产出 `MediaFrame`；`GpuScreenSource` 与 `desktop_compose_ps.hlsl`
- [x] 2.3 跳过没有桌面内容的首图

## 3. 节点与外观

- [x] 3.1 `VideoCompositorNode` 支持硬件帧
- [x] 3.2 `EncoderNode` 接收显存 BGRA：直接编码或读回 NV12
- [x] 3.3 `Recorder` 选择设备与自动回退

## 4. 验证

- [x] 4.1 单元测试：转换公式逐像素、写入裁剪、画中画 CPU/GPU 逐像素一致、光标与 GDI 一致
- [x] 4.2 集成测试：五条路径的每一帧颜色与屏幕一致；窗口模式跟随移动
- [x] 4.3 实测 1440p60：NVENC 60.0% → 6.1% 个核心，x264 175.6% → 150.5%，无丢帧；连续 90 秒内存与句柄稳定
- [x] 4.4 真实界面 35 项检查与强杀进程检查在 GPU 路径上通过
