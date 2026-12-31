# Copilot Instructions

> 本项目首先是为了学习音视频播放器架构，其次才是完成功能。选择方案时，设计质量和可维护性优先于交付速度，不接受只掩盖症状的补丁式修改。

**约束优先级**：行为正确与线程安全 > 架构设计 > 可扩展性 > 依赖方向 > 代码风格

## 技术栈与构建

- C++17、FFmpeg 7.1、SDL3、Qt 6.7、spdlog；MSVC + CMake + Ninja。依赖路径以 [CMakePresets.json](../CMakePresets.json) 为准
- 修改 CMake 时，依赖缺失或版本不兼容必须给出明确的错误提示

```powershell
cmake --preset default                       # 首次配置
cmake --build --preset default
ctest --test-dir build --output-on-failure   # 不要加 -j，部分测试共用输出文件
```

## 模块分层

- 上层可依赖下层，禁止反向依赖（编译器不会报错，需要主动检查）。分层见 [README.md](../README.md) 的“项目结构”
- `src/app` 和 `src/tools` 只使用 `include/mvp` 的公共接口，这些头文件中不得出现第三方库类型

## 架构审查（编码前必做）

只需考虑与本次改动相关的条目：

1. **影响范围**：新代码属于哪一层？涉及哪些模块？是否跨越线程或层级边界？同时改动 3 个以上不相关的模块时，先重新审视抽象层次
2. **扩展方式**：优先通过新增来扩展，而不是修改已有实现。新增组件时评估：如果未来需要第二种实现，当前设计能否以架构最优的方式适配？
3. **一致与复用**：已有对称结构、并发原语、通信模式或抽象时优先沿用，不引入功能重叠的新机制
4. **业界做法**：涉及线程模型、音视频同步、缓冲、Seek、渲染等核心机制时，参考 FFplay、MPV、VLC。它们差异较大时，列出各方案与当前架构的对比

## 编码要求

修改或审查 C++ 代码前，先读取并遵循 [cpp-clean-code Skill](../.agents/skills/cpp-clean-code/SKILL.md)。这里只列项目特有的要求，两者冲突时以这里为准：

- 遵循 Google C++ Style Guide，每行不超过 150 字符
- 函数体不超过 60 行（含空行）。新增或修改函数后统计行数，超出的在同一轮改动中拆分，不留到以后
- 临时性 workaround 必须标注 `// TODO(workaround):`，并记录到 `docs/improvements/`
