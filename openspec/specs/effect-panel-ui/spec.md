## Purpose

Defines the right-side `EffectPanel` UI: layout, per-parameter control
selection, real-time interaction, and reset behavior on open/close. Reads
and writes effect state exclusively through `MediaPlayer`'s public API
(`EffectInfos`/`SetEffectParam`/`SetEffectEnabled`) — it has no knowledge of
the graph, `IEffectNode`, or `EffectManager`.
## Requirements
### Requirement: 特效 tab 按特效分组展示参数，控件类型跟随参数类型
右侧 `EffectPanel` 的「特效」tab SHALL 为每个已注册的特效（当前为「画面变换」与「颜色调整」两个，来自 `MediaPlayer::EffectInfos()` 返回的 `EffectInfo`）渲染一张卡片（`Card`），标题使用 `EffectInfo::display_name`，标题行右侧 SHALL 附带一个启用开关（`ToggleSwitch`）绑定 `EffectInfo::enabled`。卡片内按 `EffectInfo::params` 的顺序为每个 `EffectParam` 生成对应控件：`kFloat`/`kInt` 用 `ParamSlider`，参数名与数值在滑块上方；`kBool` 用 `ToggleSwitch`，点击整行均可切换；`kEnum` 用 `QComboBox`（选项文案取自 `enum_labels`）。内容超出面板高度时 SHALL 可滚动，滚轮 SHALL NOT 改变未获焦点的控件。

#### Scenario: 打开视频后面板显示两个分组
- **WHEN** 用户打开一个视频文件，`MediaPlayer::Open()` 成功
- **THEN** EffectPanel 显示「画面变换」和「颜色调整」两张卡片，每张卡片内控件数量与对应 `EffectInfo::params` 数量一致，标题行有一个启用开关

#### Scenario: 控件类型由参数类型决定
- **WHEN** 面板渲染「画面变换」分组中 `flip_h`（`kBool`）与 `rotate_deg`（`kFloat`）两个参数
- **THEN** `flip_h` 渲染为开关，`rotate_deg` 渲染为滑块

#### Scenario: 控件初始值来自参数默认值
- **WHEN** 面板首次渲染某个参数控件
- **THEN** 控件初始状态对应 `EffectParam::default_value`

#### Scenario: 没有打开视频
- **WHEN** 应用启动后尚未打开文件，或打开失败
- **THEN** 面板显示「打开视频后，可以在这里调整画面特效」

### Requirement: 滑块以默认值为起点
`ParamSlider` SHALL 从参数默认值的位置向当前值填充，处于默认值时不显示填充，使调整过的参数可以一眼看出。双击滑块 SHALL 恢复默认值；滑块位于默认档位时 SHALL 写入精确的 `default_value`，而不是由档位换算的近似值。

#### Scenario: 向左平移
- **WHEN** 把「水平平移」从 0 拖到 -0.40
- **THEN** 填充从滑轨中点向左延伸到手柄

#### Scenario: 双击恢复缩放
- **WHEN** 「水平缩放」为 3.5 时双击滑块
- **THEN** `scale_x` 恰好为 1.0

### Requirement: 拖动/切换控件实时调节参数与启用状态
用户调整某个参数控件时，SHALL 立即调用 `MediaPlayer::SetEffectParam(effect_id, param_id, value)`，无需等待松开鼠标或点击确认按钮；切换分组标题旁的启用开关时，SHALL 立即调用 `MediaPlayer::SetEffectEnabled(effect_id, enabled)`。

#### Scenario: 拖动亮度滑块
- **WHEN** 用户拖动「颜色调整」分组下的「亮度」滑块到新位置
- **THEN** 面板立即调用 `SetEffectParam("color", "brightness", <新值>)`，后续渲染帧体现新的亮度效果

#### Scenario: 关闭开关禁用某特效
- **WHEN** 用户关闭「画面变换」分组标题旁的启用开关
- **THEN** 面板立即调用 `SetEffectEnabled("transform", false)`，后续渲染帧不再体现几何变换效果，该分组下的参数控件 SHALL 置灰但仍显示当前值

### Requirement: 面板在关闭/重新打开源时重置
当 `MediaPlayer::Close()` 或重新 `Open()` 新文件后，EffectPanel SHALL 重新拉取 `EffectInfos()` 并将所有控件重置为返回结果中的 `default_value`/启用状态，不保留上一个源的参数状态。

#### Scenario: 打开新文件后面板重置为默认值
- **WHEN** 用户在调整过特效参数后，通过菜单打开另一个视频文件
- **THEN** EffectPanel 中所有控件恢复到各自的默认值和启用状态

### Requirement: 右侧面板由 TabWidget 承载，当前仅含特效 tab
`EffectPanel` SHALL 以 `QTabWidget` 作为顶层容器，当前仅注册一个名为「特效」的 tab；后续新增 Info/Playlist 等 tab 时 SHALL 能够以增量方式追加，不需要改动特效 tab 内部实现。

#### Scenario: 面板仅展示一个 tab
- **WHEN** 主窗口启动
- **THEN** 右侧面板的 QTabWidget 只包含一个「特效」tab 页

### Requirement: 每个特效组提供「重置」按钮
每个特效分组 SHALL 在标题行提供「重置」按钮，点击后 SHALL 调用 `MediaPlayer::ResetEffectParams(effect_id)`，并在当前槽函数返回后（排队调用）按 `EffectInfos()` 重建全部控件，使滑块/复选框/下拉框回到默认值。特效关闭时按钮随参数控件一起禁用。

#### Scenario: 重置后控件回到默认值
- **WHEN** 拖动亮度、对比度滑块后点击「颜色调整」的「重置」
- **THEN** 两个滑块回到默认位置，暂停中的画面同步恢复

