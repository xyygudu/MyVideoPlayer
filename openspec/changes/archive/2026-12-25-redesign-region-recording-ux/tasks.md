## 1. 选区几何与窗口底层原语

- [x] 1.1 新增 `src/app/region_geometry.{h,cc}`：实现控制柄枚举与外环命中测试（四角 + 四边中点控制柄 + 边框平移线段，极小边长自动退化隐藏中点手柄）、八向缩放单屏夹紧（>= 16×16 物理像素）、平移与跨显示器迁移夹紧、历史持久化选区的有效显示器修正，以及伴随控制条三段式边缘避让定位（上方 → 下方 → 框内左上 + 水平夹紧）
- [x] 1.2 扩展 `src/app/shared_ui.{h,cc}`：新增 `SetClickThrough(QWidget* window, bool transparent)`（Windows 下通过 `GWL_EXSTYLE` 原位切换 `WS_EX_TRANSPARENT`，不重建窗口句柄），并为 `CountdownOverlay`、`RecordingToolbar` 等顶层辅助窗口统一设置 `Qt::WA_QuitOnClose = false`

## 2. 双模式常驻选区框与伴随控制条

- [x] 2.1 重构 `src/app/region_frame.{h,cc}`：支持 `kInteractive` 准备态（内部 `alpha=0` 完全穿透、外侧可命中环带、主题色描边、8 个缩放控制柄绘制与方向光标切换、拖拽缩放/边框线段平移及跨屏屏幕绑定，实时发射 `RegionEdited(mvp::DesktopRect)`）与 `kLocked` 锁定态（原位开启鼠标穿透、外侧 3px 描边、倒计时/录制红色与暂停琥珀橙色），并提供外部联动平移方法
- [x] 2.2 新增 `src/app/region_control_bar.{h,cc}` 并注册到 `src/app/CMakeLists.txt`：实现胶囊形置顶伴随控制条（设置 `WDA_EXCLUDEFROMCAPTURE` 与 `WA_QuitOnClose = false`），包含实时物理像素尺寸文本 `W × H`、「重选」、「主界面」、「开始录制」按钮，支持拖拽条身非按钮区联动平移选区，并随选区几何变更实时边缘避让定位

## 3. 控制器、录屏页与主窗口生命周期编排

- [x] 3.1 扩展 `src/app/recording_controller.{h,cc}`：统一持有并协调 `RegionFrame` 与 `RegionControlBar`；新增 `SetStagingRegion(std::optional<mvp::DesktopRect>)` 及准备态交互转发信号；在 `Start()` 进入 `kCountdown` 时即原地将 `RegionFrame` 切为锁定态并隐藏 `RegionControlBar`，停止或取消回到 `kIdle` 时原位恢复准备态
- [x] 3.2 更新 `src/app/capture_area_section.{h,cc}`：使「选择区域…」按钮在空闲态始终可点击；框选前记录主窗口是否已最小化并改用 `showMinimized()` 避让，确认选区后保持主窗口最小化并自动选中「选定区域」，取消框选时仅在进入前非最小化时恢复主窗口；新增 `PickingChanged`、`AreaChanged` 信号、`SetRegion` 外部同步入口及加载配置时的屏幕越界夹紧
- [x] 3.3 更新 `src/app/recorder_page.{h,cc}` 与 `src/app/main_window.{h,cc}`：实现单一声明式 `SyncStagingOverlay()`（区分 `QStackedWidget` 页面切换隐藏与主窗口最小化待录，非录屏页/非区域模式/初选中/窗口关闭时自动隐藏，切回时自动恢复）；打通伴随控制条「重选 / 主界面 / 开始录制」及选区拖拽回写链路；在 `MainWindow::closeEvent` 中确保顶层辅助窗口干净收尾

## 4. 测试、代码规范审查与验证

- [x] 4.1 在 `tests/` 中新增 `region_geometry` 单元测试，覆盖八向控制柄命中与小尺寸退化、单屏缩放最小尺寸夹紧、跨显示器平移归属切换、失效显示器历史选区修正，以及伴随控制条贴顶/贴边/全高三段式避让定位
- [x] 4.2 编译项目并运行测试套件确保全部通过；逐一统计所有新增与修改函数的行数（含空行与单行分支），确保全部 <= 50 行且无 `<windows.h>` 泄漏至头文件
- [x] 4.3 执行 GUI 端到端冒烟验证：初选后主窗口最小化避让且桌面常驻框与伴随条立即显示、框内点击/滚轮穿透底层应用、八向缩放与边框/伴随条拖拽平移实时同步、屏幕边缘避让翻转、伴随条直接开录经倒计时至停止全程无闪烁且录像无辅助 UI 残留、切换页面自动显隐、关闭主窗口进程干净退出
