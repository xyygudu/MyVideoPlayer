# SVG 图标设计规范

> 适用于 MyVideoPlayer 项目中的所有功能图标。2026-12-27 重绘定稿，取代 2026-07-26 版。

## 文件位置

- 图标与 logo：`src/app/resources/icons/`，资源列表 `src/app/resources/icons.qrc`
- 运行时路径：`:/icons/<文件名>.svg`
- 全套预览：用浏览器打开 `src/app/resources/icons/icon_set_showcase.html`

## 网格与线条

| 规则 | 值 |
|------|-----|
| 画布 | `viewBox="0 0 24 24"`，无例外 |
| 绘制区 | 含描边在内 2 ~ 22，四周各留 2；主要图形占满其中一个方向 |
| 描边 | 宽 **2**，`stroke-linecap="round"`、`stroke-linejoin="round"` |
| 外框圆角 | 半径 **3** |
| 实心图形 | `play`、`pause`、`stop` 等播放控制用实心；三角形用同色描边做出圆角 |
| 颜色 | 只用 `currentColor` |

所有图标的留白相同，所以同样的尺寸看起来就一样大；不要为单个图标改 `viewBox` 来放大。

## 尺寸

图形占画布的 5/6，因此 20px 的图标与 13 ~ 15px 的文字看起来一样高。

| 用途 | 尺寸 | 来源 |
|------|------|------|
| 工具按钮（文件夹、播放等） | 20 | `ui_theme::kIconSize` |
| 导航栏 | 20 | `ui_theme::kNavIconSize` |
| 窗口按钮、主按钮内、录制工具条 | 18 | 各文件内常量 |
| 录制区域选项、缩略图占位 | 28 | 各文件内常量 |
| 左上角 logo | 38 | `ui_theme::kLogoIconSize` |

## 加载方式

- `shared_ui::LoadSvgIcon(path[, color])` 返回按矢量绘制的 `QIcon`，任何尺寸和缩放比例下都清晰，禁用态自动变淡。
- 按钮用 `IconButton(path, icon_size, parent[, style])`，图标严格按 `icon_size` 绘制，与按钮大小无关。
- 需要随选中状态变色的控件（`NavItem`、`ModeTile`）用不同颜色各加载一份。

## 样式表专用图标

QSpinBox 与 QComboBox 的箭头由样式表加载，不能使用 `currentColor`，单独存为 `spin_<名称>.svg`，颜色写死为 `#1F2329`，禁用态 `spin_<名称>_disabled.svg` 为 `#A9AEB8`。箭头很小，画布裁剪为 `viewBox="4 4 16 16"`，显示为 12px。

## Logo

`app_logo.svg`：蓝色渐变圆角方块上的白色工具箱，中间是播放键，对应「音视频工具箱」。画布 `0 0 100 100`，颜色固定。同时用作窗口与任务栏图标。

## 新增图标步骤

1. 按上述网格创建 `src/app/resources/icons/<name>.svg`
2. 追加到 `src/app/resources/icons.qrc` 与展示页
3. 运行 `IconTest`，它会检查每个图标是否超出绘制区
