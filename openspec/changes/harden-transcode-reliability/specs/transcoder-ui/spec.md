# Spec Delta

## ADDED Requirements

### Requirement: 输出路径与容器保持一致
转码页 SHALL 保证输出文件后缀、显示的容器、可选编码器与实际转码参数一致。切换容器只替换最后一个容器后缀，保留目录和主文件名。另存为时显式支持的后缀优先于筛选器；无后缀时使用选定筛选器的容器。取消选择 SHALL 保持原设置。

#### Scenario: 切换默认或自定义路径的容器
- **WHEN** 已有 `clip_transcoded.mp4` 或自定义的 `D:/out/clip.v2.mp4`，用户从 MP4 改为 MKV
- **THEN** 路径分别变为 `clip_transcoded.mkv` 或 `D:/out/clip.v2.mkv`，按 MKV 刷新编码器并只保留仍有效的选择

#### Scenario: 另存为不同容器
- **WHEN** 当前为 MP4，用户另存为 `movie.MKV`，或在 MKV 筛选器下输入无后缀的 `movie`
- **THEN** 目标使用 MKV 后缀且不重复附加，容器和编码器选项切换为 MKV

#### Scenario: 不支持的后缀
- **WHEN** 另存为提交了不支持的扩展名
- **THEN** 明确提示支持 MP4 和 MKV，保留之前的有效选择，不以不匹配的参数开始转码

### Requirement: 启动前保护输入和已有目标
转码页 SHALL 针对本次实际输出路径防止误覆盖。输入输出为同一文件时 SHALL 阻止启动并提示更换目标，不允许通过确认覆盖绕过。其他已存在的目标 SHALL 在本次启动前获得一次明确的替换确认，包括自动生成的路径。开始后 SHALL 保持本次路径和编码设置不变，直到任务结束。

#### Scenario: 误选源文件
- **WHEN** 用户把输入本身或它的硬链接选为输出并点击开始
- **THEN** 显示输入输出冲突，不进入运行态，不弹出允许覆盖源文件的确认

#### Scenario: 默认输出已存在
- **WHEN** 自动生成的 `_transcoded.mp4` 已存在，用户拒绝替换
- **THEN** 不启动任务，已有文件和当前选择均不变

#### Scenario: 确认后取消
- **WHEN** 用户确认替换已有目标，随后取消正在运行的转码
- **THEN** 显示已取消，旧目标仍然存在且内容不变，控件恢复可用

## MODIFIED Requirements

### Requirement: Transcoder callbacks are marshaled to the GUI thread
`TranscoderPage` SHALL NOT touch any `QWidget` directly inside the
`Transcoder` callback lambdas.
Each callback SHALL immediately hop to the GUI thread via
`QMetaObject::invokeMethod(this, [...]{ ... }, Qt::QueuedConnection)`
before updating any widget. Only callbacks for the current run SHALL update
the page. A new attempt SHALL reset the progress display; only a successfully
published output SHALL reach 100%.

#### Scenario: Final progress follows publication
- **WHEN** packet progress fires on the muxer thread and the event thread publishes the output
- **THEN** the final 100% and natural completion fire in order on the event thread and are displayed on the GUI thread

#### Scenario: Callback invoked off the GUI thread still updates safely
- **WHEN** the `MuxNode` fan-in thread invokes the progress hook while a transcode is running
- **THEN** the resulting widget update executes on the GUI thread via the queued invocation, with no direct cross-thread widget access

#### Scenario: Final progress and failure remain distinguishable
- **WHEN** a successful run is followed by a failed `Start()` or `Cancel()` whose completion callback fires on the calling thread
- **THEN** the new attempt does not display the old 100% or success status, and the start button is available again

#### Scenario: Delayed callback from a previous run
- **WHEN** a queued callback for an older attempt arrives after the next run has started
- **THEN** it does not change the new run's progress, status, controls or cancel action
