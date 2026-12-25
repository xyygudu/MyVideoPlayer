## MODIFIED Requirements

### Requirement: Recorder 停止与完成回调
`Stop()` SHALL 立即返回并进入 `kStopping`：广播 `kEndOfStream`，各源推 EOS，编码器冲刷，MuxNode 写尾后经总线上报 kEos，此时完成回调以 `kSucceeded`（因磁盘空间不足提前停止时为 `kDiskFull`）调用一次并回到 `kIdle`。任何节点上报 kError，或停止后 15 秒仍未完成，SHALL 以 `kFailed` 完成（MuxNode 中止时仍写尾，已编码的内容可播放）。完成回调 SHALL 在内部线程调用，可在回调中销毁 Recorder 或开始新录制。析构 SHALL 中止录制且不调用回调。

#### Scenario: 正常停止
- **WHEN** 录制中调用 `Stop()`
- **THEN** `State()` 立即为 `kStopping` 或 `kIdle`，随后回调收到 `kSucceeded`，`State()` 为 `kIdle`

## ADDED Requirements

### Requirement: Recorder 磁盘空间保护
Recorder SHALL 以防损坏方式写文件（`MuxOptions::crash_safe`）。输出所在磁盘可用空间低于 `RecordOptions::min_free_bytes`（默认 200 MB）时 `Start()` SHALL 返回 false；录制中 SHALL 每秒检查一次，低于该值时 SHALL 按 `Stop()` 的流程结束，得到完整文件并以 `RecordResult::kDiskFull` 完成。

#### Scenario: 录制中磁盘将满
- **WHEN** 录制期间其他程序占用空间，使可用空间低于 `min_free_bytes`
- **THEN** 录制自动结束，回调收到 `kDiskFull`，文件可正常播放
