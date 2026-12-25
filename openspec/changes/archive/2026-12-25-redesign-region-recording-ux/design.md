## Context

当前录屏模块（`src/app/`）把桌面区域交互拆成了两个互不衔接的瞬态组件：
1. `CaptureAreaSection` 持有 `RegionSelector`，点击「选择区域…」后隐藏主窗口、抓取静态全屏截图供框选，松开鼠标瞬间关闭覆盖层并强制 `main_window->show(); raise(); activateWindow()`；
2. `RecordingController` 持有被动只读的 `RegionFrame`，仅在 `BeginRecording()`（倒计时结束后）才调用 `ShowAround()` 把边框画出来，停止录制即 `hide()`。

这造成了三个结构性缺陷：
- **准备期盲区**：从框选结束到倒计时结束之间，桌面上没有任何边界指示，用户无法看着录制框去摆放底层窗口或核对构图；
- **主窗口反客为主**：框选完主窗口立刻弹回屏幕中央遮挡待录目标；
- **调节闭环缺失**：没有任何拖拽移动或边缘缩放能力，微调 10 像素也必须重新走全屏冻结截图流程。

同时，底层采集引擎 `mvp::Recorder` / `WinScreenSource` 已经非常稳健（支持按物理像素 `DesktopRect` 进行单显示器 DXGI 桌面复制及自动偶对齐），本次重设计应严格收敛在 `src/app/` 应用层，零侵入 `mvp_core`。

## Goals / Non-Goals

**Goals:**
- 建立**「初选落位 → 准备态常驻可调（中空穿透 + 边框平移 + 八向缩放 + 伴随控制条）→ 倒计时/录制态原地锁定穿透 → 结束回归准备态」**的无断层闭环；
- 框选确认后主窗口保持最小化避让（保留任务栏入口），通过选区旁的 `RegionControlBar` 即可直接开录、重选或按需唤起主界面调参；
- 缩放与跨屏/单屏平移全程维护"选区完整落在单块物理显示器内且 >= 16×16 物理像素"的不变量，保障 DXGI 桌面复制零退化与混合 DPI 精确映射；
- 用单一声明式状态同步消除散落在多处的命令式 `show()/hide()`，彻底规避 Qt 主窗口最小化触发子控件 `hideEvent` 误隐藏悬浮框、以及顶层工具窗口阻塞进程退出的陷阱；
- 所有新增与修改函数严格控制在 50 行以内，纯几何夹紧与边缘避让逻辑独立可单测。

**Non-Goals:**
- 录制进行中动态平移或缩放选区（编码器分辨率在 `Open()` 期固定，且锁定穿透能防止录制操作底层软件时误触边框）；
- 录屏页新增 X/Y/宽/高数字微调输入框、预设分辨率下拉菜单或键盘方向键微调（保持界面精简，聚焦桌面直接操纵）；
- 像 OBS 那样在主窗口内做实时桌面画布合成预览（避免单屏无穷镜面递归与额外 GPU/CPU 采集开销）。

## Decisions

### D1 业界主流录屏选区交互方案对比与选型

传统播放器（FFplay、MPV、VLC）本身不提供交互式屏幕区域选择器（VLC `screen://` 仅接受命令行/表单填写的静态像素坐标）。业界主流录屏/截图工具在选区交互上分为三种架构模式：

| 维度 | ShareX / Snipaste（一次性模态快照） | OBS Studio（画布内预览裁剪） | Bandicam / ScreenToGif / CleanShot X（常驻中空边框 + 伴随条） | 本项目新方案 |
|---|---|---|---|---|
| 初选方式 | 全屏冻结截图拖拽 / 悬停吸附窗口 | 无桌面框选，靠数值滤镜或拖画布变换框 | 直接生成桌面矩形框，或先快速框选再落位为常驻框 | **保留全屏冻结快选/窗口吸附作为初选，松手即无缝落位为常驻框** |
| 准备期桌面可见性 | 松手即消失，无桌面边界 | 桌面上无边界，需看主窗口预览 | 桌面上常驻置顶中空框，边界所见即所得 | **桌面常驻置顶中空框（准备态蓝框 + 8 手柄）** |
| 底层窗口可操作性 | 覆盖层存在时全屏冻结阻塞 | 可操作，但单屏时主窗口遮挡目标且产生镜面递归 | 框内完全穿透，可自由点击/滚动底层窗口摆位 | **框内 `alpha=0` 原生穿透，主窗口最小化避让不挡视线** |
| 位置与尺寸调节 | 无法二次微调，必须重选 | 在预览画布内拖红框 | 桌面直接拖边框平移、拖八向手柄缩放 | **八向手柄缩放 + 边框线段/伴随条联动平移** |
| 录制期过渡 | 录制开始才另建被动边框 | 无桌面框 | 原边框锁定为穿透态并变色指示状态 | **同一 `RegionFrame` 原位切换 `WS_EX_TRANSPARENT` 锁定变色，零闪烁** |

**选择依据**：融合 ShareX 的"初选极速吸附窗口/拉框"与 Bandicam / CleanShot X 的"落位后常驻中空可调选区框 + 伴随控制条"，既保留单击选窗口区域的高效入口，又彻底解决选后框消失、主窗口遮挡和二次微调难的问题。

### D2 单一 `RegionFrame` 双模式与 Win32 原位穿透切换（零句柄重建、零闪烁）

- **备选方案 A**：准备态用一个可交互 `PreviewRegionFrame`，开始录制时隐藏它、再显示 `RecordingController` 的只读 `RegionFrame`。
  - *否决原因*：两套窗口切换存在必现的隐藏/显示闪烁，且坐标映射与排除捕获逻辑重复。
- **备选方案 B**：复用同一个 `RegionFrame`，通过 `QWidget::setWindowFlag(Qt::WindowTransparentForInput, locked)` 切换穿透。
  - *否决原因*：Qt 在已创建的顶层窗口上修改 `WindowFlags` 会销毁并重建底层 `HWND`，不仅引发肉眼可见的闪烁，还会导致先前设置的 `SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)` 随旧句柄失效。
- **最终方案**：全局唯一 `RegionFrame` 实例（由 `RecordingController` 统一持有），支持 `Mode::kInteractive` 与 `Mode::kLocked`：
  - **准备态（`kInteractive`）**：利用 Windows 分层窗口（`WA_TranslucentBackground` → `UpdateLayeredWindow`）的原生命中规则——**`alpha == 0` 的像素由操作系统直接穿透到底层窗口，`alpha >= 1` 的像素由本窗口接收鼠标事件**。框内录制区域保持完全透明（`alpha == 0`），框外扩展 `kInteractiveMargin`（如 8px 逻辑像素）环带填充极低透明度底色（`QColor(0, 0, 0, 1)`，因窗口设有 `WDA_EXCLUDEFROMCAPTURE` 对录制与肉眼均完全不可见），在其上绘制 2px 主题色边框与 8 个控制柄。用户无需在 2px 细线上"像素级瞄准"，在 8px 外环带内即可轻松抓取，而框内 100% 穿透无阻。
  - **锁定态（`kLocked`）**：在 `shared_ui` 中封装 `SetClickThrough(QWidget*, bool)`，Windows 下直接通过 `GetWindowLongPtr` / `SetWindowLongPtr(GWL_EXSTYLE, ... | WS_EX_TRANSPARENT)` 原位增删 `WS_EX_TRANSPARENT` 样式位（非 Windows 平台回退 `setWindowFlag`）。切换耗时为微秒级、不重建 `HWND`、`WDA_EXCLUDEFROMCAPTURE` 持续有效，从准备态 → 倒计时 → 录制中 → 暂停 → 停止回归准备态全程零闪烁。

### D3 八向控制柄与边框平移分区 + 单屏/跨屏几何约束纯函数化

- **命中分区冲突消解**：若四条边全部映射为单边缩放，用户将无法通过拖拽边框来平移选区。因此将外环带明确划分为两类热区：
  1. **8 个控制柄热区**（四角 + 四边中点，视觉尺寸 `8×8` 逻辑像素白底蓝边方块，命中热区 `14×14` 逻辑像素）：触发对应方向的缩放光标（`SizeFDiagCursor` / `SizeBDiagCursor` / `SizeHorCursor` / `SizeVerCursor`）与边角缩放；当某条边长度小于 `3 * kHandleHitSize` 时，自动隐藏该边中点手柄（四角优先），防止极小选区时手柄拥挤重叠；
  2. **控制柄之间的边框线段热区**：显示四向移动光标（`Qt::SizeAllCursor`），拖拽时保持宽高不变、平移整个选区。
- **多显示器与混合 DPI 几何不变量**：
  - `WinScreenSource` 仅在 `Contains(monitor.bounds, rect_)` 成立时启用高性能 DXGI 桌面复制；同时跨不同缩放比显示器的单个 `QWidget` 会受限于单一 DPI 缩放。因此交互调节严格维护**"选区完整位于单块物理显示器内，且物理尺寸 >= 16×16"**的不变量：
  - **缩放夹紧**：锚定对侧边/角，被拖拽边夹紧在当前所属显示器的边界与对侧边 ± 最小尺寸之间；
  - **平移与跨屏迁移**：平移时根据当前鼠标全局坐标定位目标 `ScreenMonitor`（光标移入副屏时调用 `windowHandle()->setScreen(target.screen)` 切换所属屏幕并将选区夹紧在目标屏幕内；若目标屏幕比原选区更小则按屏幕宽高自适应收缩）。
- **可测试性**：将手柄命中判定、缩放夹紧、跨屏平移夹紧、以及加载持久化配置时的屏幕边界修正抽离为不依赖 `QWidget` 实例的纯几何辅助模块 `region_geometry.{h,cc}`，可直接编写确定性单元测试。

### D4 选区伴随控制条 `RegionControlBar` 的职责边界与三段式边缘避让

- **为什么独立为 `RegionControlBar`（而非合并进 `RegionFrame` 或 `RecordingToolbar`）**：
  1. **不合并进 `RegionFrame`**：若与选区框共用一个透明顶层 `QWidget`，控制条高度会撑大整个分层窗口纹理面积，且在小选区（例如宽 60px）时控制条比选区框更宽，会导致几何裁剪与外环命中区耦合混乱；拆为两个独立顶层窗口后，二者几何各自紧凑清晰。
  2. **不合并进 `RecordingToolbar`**：准备态伴随条关注的是"空间对位与启动决策"（`W × H` 物理像素尺寸、重选、唤起主界面、开始录制，紧贴选区框边缘避让跟随）；录制态工具条关注的是"时间进度与流控"（红/橙状态灯、计时器、暂停/继续、停止，固定在录制屏幕顶部居中并允许自由拖离）。符合单一职责与反补丁原则，避免在一个工具条内堆叠双状态控件显隐分支。
- **三段式边缘避让算法（`ComputeControlBarPosition`）**：
  给定选区逻辑外框 `frame_outer`、控制条尺寸 `bar_size` 与所在屏幕可用区域 `screen_avail`（留 `kGap = 6px`）：
  1. **上方优先**：若 `frame_outer.top() - kGap - bar_size.height() >= screen_avail.top()`，置于 `y = frame_outer.top() - kGap - bar_size.height()`；
  2. **贴顶下翻**：否则若 `frame_outer.bottom() + kGap + bar_size.height() <= screen_avail.bottom()`，置于 `y = frame_outer.bottom() + kGap`；
  3. **全高内嵌**：否则（选区几乎占满屏幕全高）置于选区框内部左上角 `y = inner.top() + kGap`（因设有 `WDA_EXCLUDEFROMCAPTURE` 且开录即隐藏，绝不会进入录像）；
  4. **水平夹紧**：默认左对齐 `inner.left()`，并夹紧到 `[screen_avail.left() + 4, screen_avail.right() - bar_size.width() - 4]`。
- **联动平移**：拖拽 `RegionControlBar` 的非按钮背景/尺寸文字区时，通过信号把鼠标全局位移委托给选区平移逻辑，`RegionFrame` 与 `RegionControlBar` 同步移动并实时保持边缘避让关系。

### D5 声明式覆盖层状态同步与 Qt 窗口生命周期陷阱处理

- **Qt `showMinimized()` 的 `hideEvent` 陷阱**：
  在 Qt 中，调用 `MainWindow::showMinimized()` 会向所有子控件派发自发 `QHideEvent`（使 `RecorderPage::isVisible()` 变为 `false`）。若简单在 `RecorderPage::hideEvent` 中隐藏选区框，框选完主窗口最小化的瞬间选区框就会被误隐藏！
  **解法**：区分"页面在 `QStackedWidget` 中被切走"与"主窗口最小化"：
  - `QStackedWidget` 切换页面会显式对旧页面调用 `setVisible(false)`，此时 `!recorder_page->isHidden()` 为 `false`；
  - 主窗口最小化时未对 `recorder_page` 调用 `hide()`，`!recorder_page->isHidden()` 仍为 `true`（而摄像头预览 `camera_section_->SetPreviewAllowed` 仍跟 `showEvent/hideEvent` 启停，最小化时自动停预览省资源）。
  - 配合 `MainWindow::closeEvent` 显式通知录屏页进入关闭态（加上所有顶层辅助窗口统一设置 `Qt::WA_QuitOnClose = false`），定义唯一的纯计算函数 `RecorderPage::SyncStagingOverlay()`：
    ```
    staging_region = (app_alive && !isHidden() && mode == kRegion && !is_picking && region.has_value())
                     ? region : std::nullopt;
    controller_->SetStagingRegion(staging_region);
    ```
  任何输入源变化（切换页面、切换单选框、开始/结束初选、拖拽选区、加载设置、关闭主窗口）只需调用同一个 `SyncStagingOverlay()`，彻底杜绝状态遗漏或分支打架。
- **`RecordingController` 全阶段桌面图层编排**：
  - `kIdle`：若有 `staging_region_`，显示 `RegionFrame(kInteractive)` + `RegionControlBar`；否则隐藏二者；
  - `kCountdown`：隐藏 `RegionControlBar`，若 `presentation_.outline` 为真则立即将 `RegionFrame` 切为 `kLocked`（红色穿透）并显示，同时启动 `CountdownOverlay`；
  - `kRecording` / `kPaused`：`RegionFrame` 保持 `kLocked`（红/橙，窗口模式跟随窗口），显示 `RecordingToolbar`；
  - `kStopping` → `OnCompleted` → `kIdle`：隐藏 `RecordingToolbar`，回调 `UpdateIdleOverlay()` 原位切回准备态。

### D6 线程安全、依赖方向与代码风格约束

- **线程安全**：`RegionFrame`、`RegionControlBar`、`RegionSelector`、`CaptureAreaSection`、`RecordingController`、`RecorderPage` 全部严格运行在 Qt GUI 主线程；`RecordingController::OnCompleted` 继续沿用 `Qt::QueuedConnection` 切回 GUI 线程，不引入任何新的跨线程共享可变状态或锁。
- **依赖方向**：所有改动位于 `src/app/`（及 `tests/` 单测）；`src/app/` 单向依赖 `include/mvp/`，公共头文件与 `src/media/` 零改动；`<windows.h>` 仅出现在 `src/app/shared_ui.cc` 内部实现中，绝不污染任何 `.h` 头文件。
- **50 行函数体红线**：将几何运算拆入 `region_geometry.{h,cc}`，绘制逻辑按边框、手柄、状态色拆分为短小私有函数，确保每个新增与修改函数均不超过 50 行。

## Risks / Trade-offs

- **[Risk] 外接显示器拔出或分辨率调小导致 `QSettings` 持久化的历史选区落在屏幕外** → **Mitigation**：`CaptureAreaSection::LoadSettings` 及显示前经 `region_geometry::ClampToAvailableMonitors` 校验，若原位置无匹配屏幕则自动平移/夹紧至主显示器可见区域并同步更新坐标。
- **[Risk] 极小选区（如 16×16 像素）下 8 个缩放控制柄相互挤压重叠** → **Mitigation**：当水平或垂直边长不足以容纳中点手柄（`< 3 * kHandleHitSize`）时，仅渲染并响应 4 个角控制柄，保留四角对角缩放与伴随控制条拖拽平移能力。
- **[Risk] 旧版 Windows（低于 Win10 2004）不支持 `WDA_EXCLUDEFROMCAPTURE`** → **Mitigation**：`RegionFrame` 所有可视像素严格绘制在录制区域外侧（外扩偏移），`RegionControlBar` 在进入倒计时/录制前即已隐藏，即使排除捕获 API 失败也不会污染录制画面。
- **[Trade-off] 录制中锁定选区位置不可拖动** → **Mitigation**：换取了录制期间零误触风险（框边与框内全部鼠标穿透）以及全程稳定的单显示器 DXGI 硬件桌面复制性能；如需换位置，停止后选区框原地即处于可拖动态。
