# Tasks

## 1. 载荷计量与队列背压

- [x] 1.1 记录实施开始时的工作区差异和基线：构建 `mvp_tests`，运行现有帧、图、采集、混音、缩略图和预览用例，区分已有失败和环境跳过。不要把第一阶段未提交的改动当成本阶段新增内容。
- [x] 1.2 在 `media_frame_test.cc` 和图测试中固定计量口径，覆盖多平面共用一块内存、超过 8 个缓冲引用的音频、压缩包、空值、移出对象和 EOS；用实际引用长度断言结果。在 `gpu_recording_test.cc` 验证查询不下载或改变硬件帧，没有 GPU 时记录跳过。
- [x] 1.3 在 `MediaFrame`、`MediaBuffer` 实现并注明 `ByteSize() const`，将 1.2 的用例迁到新入口。检查重复查询前后载荷地址和所有权不变，所有计量用例通过。
- [x] 1.4 移除 `LinkCapacity::ByteSize`，入队与两种出队共用载荷计量。用带超时和中止清理的队列测试验证超大首包可进入、下一包阻塞、出队与 Flush 后恢复、世代不被重写；检查 `link.h` 不再解析 FFmpeg 结构。

## 2. 音频采集所有权

- [x] 2.1 扩展 `wasapi_packet_test.cc`、`audio_capture_node_test.cc` 的设备替身，覆盖归还后原内存被改写、回调结束后再消费、负时间差和默认设备切换。断言新旧帧各自的样本、采样率、格式、布局与 PTS，不依赖真实声卡。
- [x] 2.2 同步迁移 `AudioSource` 回调、设备格式查询、WASAPI 读包、`AudioCaptureNode` 和 `recording_worker_test.cc` 等替身，更新借用期限及所有权注释。构建全部测试，确认接口不再要求 `AVFrame*` 或 FFmpeg 格式编号。
- [x] 2.3 验证从设备交付到图出队的帧描述符和样本地址不变，复制与归还失败都不交付，静音、阻塞、设备重开及时间差截限仍正确。运行 WASAPI、采集节点和录制工作线程测试并记录结果。

## 3. 混音输入只读借用

- [x] 3.1 在 `live_audio_input_test.cc` 固定输入释放后仍可排空的行为；补充在两次有效输入之间插入无效帧的对照用例，验证结果与未插入时相同，未提前结束或清空滤波器。
- [x] 3.2 迁移 `LiveAudioInput::Write`、`AudioMixerNode::PullInputs` 及全部调用方，更新只读借用与显式结束说明。编译验证没有旧指针重载，混音节点交付输入时不再调用 `RawFrame()`，L1 不依赖图类型。
- [x] 3.3 运行 `LiveAudioInputTest`、`AudioMixTimelineTest`、`AudioResamplerTest` 与离线音频测试；确认换格式、短段、完全覆盖、只保留有效尾音、真实空洞与 ±300 ppm 漂移均通过。

## 4. 包与帧的端口协商

- [x] 4.1 先用图级测试复现同媒体类型的压缩包错接原始帧端口。分别验证声明期可判断的冲突和只有上游发布具体格式后才能判断的错误，能区分拒绝发生在能力校验还是节点协商。
- [x] 4.2 引入受约束的 `FormatCaps` 构造与查询，统一 `Accepts`、`Intersect`、`Compatible` 的种类判断，更新声明说明。同批迁移直接访问旧字段的节点和测试以保持可编译；验证双向求交、通配、未知媒体类型、尺寸、编码器、头位置及硬件域约束，交集函数不超过 50 行。
- [x] 4.3 迁移解复用、解码、编码、封装及实时源的能力声明与查询，移除解码音频的虚假固定格式。验证仅音频时端口 0 正确、反向声明不读取未发布格式、合法转码及容器不兼容用例通过。
- [x] 4.4 补齐特效、画中画、混音、预览、音视频播放端的声明和格式检查；删除播放端以编码参数替代 PCM 的路径。更新测试源使其发布实际帧格式。验证 4.1、错误特效连接、双输入错接和带完整编码参数的压缩音频均在预期阶段被拒绝；采样率和声道数有效但样本格式暂未知的原始音频仍可协商。
- [x] 4.5 运行图原语、播放、特效、转码、封装、录制和 GPU 合成回归，检查正确的软硬件管线均能协商，既有暂停、Seek、EOS、时钟仲裁和逐帧格式切换行为未变。

## 5. RGBA 转换复用

- [x] 5.1 在迁移前补齐两种转换策略的特征测试：奇数尺寸取整、不放大、紧密 RGBA、同尺寸不同 YUV 色彩标记、预览连续帧 PTS 和失败后恢复。分别记录截图/缩略图与摄像头预览基线。
- [x] 5.2 在 `video/frame_capture` 收拢转换上下文、输出存储、步长和整帧校验，保留截图和缩略图入口。通过 `VideoThumbnailTest`、`MediaPlayerTest.CaptureKeepsTheSourceColors` 及 5.1 的尺寸与色彩用例，确认硬件读回点和 PTS 归属不变。
- [x] 5.3 将预览转换移至同一实现并保留每实例缓存和可控短写测试入口。运行 `FrameCallbackSinkTest`、`CameraPreviewWorkerTest`，验证负值、零行、部分行均不交付，下一完整帧可恢复，停止后释放上下文；确认节点不再自建另一套缩放逻辑。

## 6. 整体验收

- [x] 6.1 对照 1.1 的基线检查变更范围与依赖方向，确认公开头、`EncodeParams`、预览宽度与回调等待语义未变。统计新增或修改的 C++ 函数体不超过 60 行、单行不超过 150 字符，运行 `git diff --check` 并检查新文件。
- [x] 6.2 运行 `cmake --build --preset default`、`ctest --test-dir build --output-on-failure`（串行）及 `openspec validate encapsulate-media-payloads --strict`；记录通过、失败和跳过的测试，列明未验证的硬件路径。

## 验证记录

- 基线 `3e75afaa`：已有 22 个受跟踪的源码/测试文件被修改、5 个新增文件未跟踪，另有第一阶段归档和主规格变更。默认预设构建 `mvp_tests` 成功，16 个测试套件中的 57 项基线用例全部通过，无跳过。
- 采集所有权（2.1–2.3）：`WasapiPacketTest`、`AudioCaptureNodeTest`、`DefaultEndpointListenerTest`、`RecordingWorkerTest` 共 16 项通过；验证从设备交付到图出队复用同一 `AVFrame` 描述符与样本缓冲地址，无额外 `av_frame_ref` 或样本拷贝。
- 混音借用与端口协商（3.1–4.5）：音频套件 34 项全部通过；图原语、播放、特效、转码、封装、录制与 GPU 合成串行回归 67 项（66 通过、0 失败、1 项 `RecorderTest.OverlaysTheCamera` 因无实体摄像头跳过）。
- RGBA 特征基线（5.1）：截图/缩略图基线（`VideoThumbnailTest` 5 项、`FrameCaptureTest` 2 项、`MediaPlayerTest.CaptureKeepsTheSourceColors` 1 项，共 8 项）与摄像头预览基线（`FrameCallbackSinkTest` 2 项、`CameraPreviewWorkerTest` 4 项，共 6 项）合计 14 项全部通过。
- 截图转换收拢（5.2）：`ConvertToRgba` 改为经一次性 `RgbaConverter`（快照策略）转换；硬件帧仍在该入口显式下载，转换器不改写 PTS。`VideoThumbnailTest` 5 项、`FrameCaptureTest` 2 项、`MediaPlayerTest.CaptureKeepsTheSourceColors` 1 项全部通过。
- 预览转换复用（5.3）：`FrameCallbackSinkNode` 持有预览策略的 `RgbaConverter`，停止并 join 后 `Reset()`；短写测试入口仍通过 `ScaleToRgba` 注入。`FrameCallbackSinkTest` 2 项、`CameraPreviewWorkerTest` 4 项全部通过。节点内已无独立的 `sws_scale` / 偶数尺寸计算。
- 范围与风格（6.1）：相对基线 `3e75afaa`，本阶段改动落在 `src/media/{base,graph,capture,audio,nodes,video}` 与对应测试；`include/mvp/` 与 `EncodeParams` 无差异。预览宽度下限仍为 16，`Stop()` 仍先 join 再返回。L1 `video`/`audio`/`capture` 与 L0 `base` 未反向依赖图或节点；`link.h` 不再解析 FFmpeg 结构。新增或修改的 C++ 函数体均不超过 60 行、单行不超过 150 字符。`git diff --check` 无告警。新文件：`wasapi_packet.h`、`format_caps_test.cc`、`frame_callback_sink_node_test.cc`、`media_frame_test.cc`、`wasapi_packet_test.cc`。
- 全量验收（6.2）：锁屏期间的首轮串行 CTest 有 15 项 DXGI/录屏失败；解锁后复测光标对照、HDR 高光和桌面复制录制均通过。随后 `cmake --build --preset default` 无新编译，`openspec validate encapsulate-media-payloads --strict` 通过。串行 CTest 213 项：211 通过、0 失败、2 跳过（123.70 秒）。跳过 `UserMediaTest.PlaysEveryFileInTheFolder`（未设置 `MVP_USER_MEDIA_DIR`）和 `RecorderTest.OverlaysTheCamera`（未检测到摄像头）。GPU 合成、DXGI/GDI 录屏、HDR 高光、NVENC 录制色彩对照均已跑通。未验证路径：用户自备视频目录播放、实体摄像头叠加录制。
