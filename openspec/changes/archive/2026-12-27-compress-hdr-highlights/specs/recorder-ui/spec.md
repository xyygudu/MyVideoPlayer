## ADDED Requirements

### Requirement: 保留高光层次选项
「画面」SHALL 提供「保留高光层次」复选框，默认不勾选，经 QSettings 持久化。页面显示时与捕获方式改变时 SHALL 更新其可用状态：没有显示器开启 HDR 或捕获方式为 GDI 时禁用，并在提示中说明原因；可用时提示 SHALL 说明接近白色的内容会稍微变暗。

#### Scenario: 没有 HDR 显示器
- **WHEN** 所有显示器都未开启 HDR，打开录屏页
- **THEN** 复选框禁用，提示为「没有显示器开启 HDR」

#### Scenario: 选择 GDI
- **WHEN** 显示器开启了 HDR，捕获方式改为 GDI
- **THEN** 复选框禁用，提示为「GDI 方式不支持」；改回自动后恢复可用，勾选状态不变