## ADDED Requirements

### Requirement: MuxNode 防损坏写入
`MuxOptions{crash_safe}`（默认 false）为真时，MuxNode SHALL 在每个包写入后刷新输出，并对 MP4/MOV 使用 `movflags=hybrid_fragmented+frag_keyframe`：写入过程中文件为可播放的分段 MP4，正常写尾后为普通 MP4（顶层不含 moof）。

#### Scenario: 写入中途进程消失
- **WHEN** 以 2 秒 GOP 写入 5.5 秒后进程被强制结束
- **THEN** 留下的 MP4 可以播放，至少包含前 3 秒

#### Scenario: 正常结束
- **WHEN** 所有输入到达 EOS 并写尾成功
- **THEN** 文件为普通 MP4，顶层只有 ftyp、free、mdat、moov
