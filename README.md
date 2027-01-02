# MyVideoPlayer

基于 FFmpeg + SDL3 + Qt 6 的 Windows 音视频工具箱：**播放器、转码器、录屏**，三者共用一套 MediaGraph 节点图引擎。

项目首要目标是学习音视频播放器架构（参考 FFplay / MPV / VLC）。早期的入门学习版本保留在 `archive/master-basics` 分支。

## 运行截图

| 主页 | 播放器 |
|:---:|:---:|
| ![主页](image/home.png) | ![播放器](image/player.png) |
| **录屏** | **转码器** |
| ![录屏](image/recorder.png) | ![转码器](image/transcoder.png) |
| **设置** | |
| ![设置](image/settings.png) | |

<sub>截图中的示例视频：[Big Buck Bunny](https://peach.blender.org/) © Blender Foundation，CC BY 3.0。</sub>

## 功能特性

**播放器**
- 支持 FFmpeg 可解码的常见音视频格式
- D3D11VA 硬件解码、硬件帧零拷贝呈现，可在设置页切换为软件路径
- 以音频时钟为主的音视频同步，支持播放 / 暂停 / Seek
- 拖动进度条时画面实时跟随（关键帧 seek），松手后精确定位；悬停显示该位置的预览图
- 实时特效：旋转、翻转、缩放、平移，亮度、对比度、饱和度（GPU 或 CPU 执行），暂停时调节同样即时显示

**转码器**
- 输出 MP4 / MKV；视频 H.264、H.265、VP9，音频 AAC、Opus、MP3（按容器筛选）
- 画质预设、CRF / 目标码率、GOP、B 帧、音频码率
- 显示进度、可取消；成功后才替换目标文件
- 提供命令行版本 `mvp_transcode_cli`

**录屏**
- 录制全屏、选定区域或单个窗口（单窗口捕获需 Windows 10 2004 及以上）
- 系统声音与麦克风混音、摄像头画中画
- H.264 硬件编码（NVENC / Quick Sync / AMF）或 x264，输出 MP4 / MKV
- 鼠标指针与点击高亮、HDR 高光保留、倒计时
- 暂停 / 继续，全局快捷键 `Ctrl+Shift+F9`（开始 / 停止）、`Ctrl+Shift+F10`（暂停 / 继续）

## 架构概览

![分层架构](image/architecture.svg)

上层依赖下层，禁止反向依赖。`include/mvp/` 中的公开头文件不暴露第三方库类型。

### 节点管线

每个功能是一张由节点组成的图（摄像头、声音等分支按选项启用）：

![节点管线](image/pipeline.svg)

- **节点图**：节点通过 Port + Link 连接，功能靠组合节点扩展
- **统一数据载体**：节点间传输 `MediaBuffer`（压缩包 `AVPacketPtr` 或帧 `MediaFrame`）
- **背压**：Link 按字节数和个数限定容量，队列满时生产者阻塞

## 构建与运行

### 环境要求

Windows 10 / 11 x64。

| 依赖 | 版本 | 说明 |
|---|---|---|
| Visual Studio | 2022 | 「使用 C++ 的桌面开发」工作负载，含 Windows SDK（用 `fxc.exe` 编译着色器） |
| CMake | >= 3.25 | |
| [FFmpeg](https://www.gyan.dev/ffmpeg/builds/) | **7.1.x** | shared 版本，需包含 libx264（GPL 版）；不支持 8.x |
| [SDL3](https://github.com/libsdl-org/SDL/releases) | >= 3.2 | `SDL3-devel-x.x.x-VC.zip` |
| [Qt](https://www.qt.io/download) | 6.7 | MSVC 2022 64-bit 组件（Widgets、Svg） |
| [spdlog](https://github.com/gabime/spdlog) | >= 1.12 | 需自行编译安装 |

spdlog 需要安装与项目相同的配置（Debug / Release），例如：

```bat
git clone https://github.com/gabime/spdlog.git
cmake -S spdlog -B spdlog/build -DCMAKE_INSTALL_PREFIX=C:/libs/spdlog
cmake --build spdlog/build --config Debug
cmake --install spdlog/build --config Debug
```

### 编译

在 **x64 Native Tools Command Prompt for VS 2022** 中执行，路径换成你的安装位置（使用 `/`）：

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug ^
  -DCMAKE_PREFIX_PATH=D:/Install/Qt/6.7.3/msvc2022_64 ^
  -DFFMPEG_ROOT=D:/Install/ffmpeg-7.1.1-full_build-shared ^
  -DSDL3_DIR=D:/Install/SDL3-3.2.16/cmake ^
  -Dspdlog_DIR=D:/Install/spdlog/lib/cmake/spdlog
cmake --build build
```

- 首次配置会下载 GoogleTest；不需要测试时加 `-DMVP_BUILD_TESTS=OFF`。
- `CMakePresets.json`（以及 `build.bat`、`build-vs.bat`）写的是作者本机路径。路径不同时，请用上面的命令，或在 `CMakeUserPresets.json` 中覆盖。
- 内置的 Visual Studio 解决方案 preset 为 `vs2026`，需要 Visual Studio 2026。

### 运行与测试

```bat
build\bin\mvp_app.exe
build\bin\mvp_transcode_cli.exe <输入> <输出> [视频编码器] [音频编码器]
ctest --test-dir build --output-on-failure
```

- 依赖的 DLL 会在构建时复制到 `build\bin`。
- 日志默认写入 `build\bin\logs\player.log`，可用环境变量 `MVP_LOG_TARGET`（`file` / `console` / `both`）和 `MVP_LOG_FILE` 调整。
- 部分测试共用输出文件，不要用 `ctest -j` 并行执行。

## 已知限制

- 仅支持 Windows。
- 转码器只用软件编码，处理单路视频和单路音频；宽或高为奇数的视频无法转成 H.264。

## 项目结构

```
include/mvp/          公开头文件
src/
├── media/            媒体引擎 mvp_core
│   ├── base/ sync/                          L0
│   ├── audio/ video/ gpu/ capture/ probe/   L1
│   ├── graph/                               L2 图引擎
│   ├── nodes/                               L3 节点
│   └── player/ transcoder/ recorder/        L4 外观类
├── app/              Qt 界面 mvp_app
└── tools/            命令行工具
tests/                GoogleTest 与 Qt 界面测试
cmake/                FindFFmpeg.cmake
docs/                 设计文档与改进记录
openspec/             模块规格与变更记录
```
