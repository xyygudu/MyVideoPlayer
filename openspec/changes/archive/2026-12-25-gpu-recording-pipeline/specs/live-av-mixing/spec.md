## MODIFIED Requirements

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
