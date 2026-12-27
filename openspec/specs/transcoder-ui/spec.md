## Purpose

Defines the Transcoder page: file pickers, quality/parameter controls wired
to `mvp::TranscodeOptions`, and progress/completion reporting from
`mvp::Transcoder`, scoped to only the capabilities `Transcoder` currently
implements (no trim, passthrough, two-pass, or hardware encode entry
points).
## Requirements
### Requirement: Centered form column
`TranscoderPage` SHALL lay out its sections in one column that is at most
`kFormColumnMaxWidth` (720px) wide, centered in the page, with at least 24px
padding around it. The page SHALL scroll when the column is taller than the
page; controls SHALL NOT be squashed below their natural height. Fields of all
sections SHALL share the same left and right edges: file paths span the full
width, short fields sit two to a row at equal width. The mouse wheel SHALL
scroll the page instead of changing an unfocused field.

#### Scenario: Maximized window
- **WHEN** the window is maximized on a 1920px-wide screen
- **THEN** the column is 720px wide with equal space on both sides

#### Scenario: Advanced settings in the smallest window
- **WHEN** the window has its minimum size and "高级设置" is expanded
- **THEN** every control keeps its full height and none overlap

### Requirement: Source and output file selection
`TranscoderPage` SHALL provide a source area (`SourceDropZone`) that takes one
dropped local file or opens `QFileDialog::getOpenFileName`, and an output file
row (path display + a button opening `QFileDialog::getSaveFileName`,
defaulting to the source's directory with a "_transcoded" suffix and the
container extension chosen below).

#### Scenario: Selecting a source file populates the path
- **WHEN** the user picks a file via the source dialog or drops one
- **THEN** the source area shows its name and the "开始转码" button becomes
  enabled (previously disabled with no source selected)

#### Scenario: Source details appear
- **WHEN** a source has been selected
- **THEN** a picture of the video, its duration, size, resolution, frame rate
  and codecs appear once read on a background thread, without blocking the page

#### Scenario: Unusable drops are refused
- **WHEN** a folder, several files or a web link is dragged over the source area,
  or a transcode is running
- **THEN** the drop is not accepted and the current source stays selected

### Requirement: Basic parameter panel maps to TranscodeOptions
The always-visible basic panel SHALL offer: a container/format dropdown
(mp4, mkv — passed through as the output path's extension), an encoder
dropdown per media type (video/audio) populated from the selected
container's `ContainerCodecCaps` (see `container-codec-caps` capability),
and a quality preset dropdown ("高质量" / "均衡" / "快速") that maps to a
fixed `{crf, preset}` pair per option (e.g. 高质量→crf 18/slow, 均衡→crf
23/medium, 快速→crf 28/fast).

The encoder dropdowns SHALL default to the selected container's default
codec (`ContainerCodecCaps::default_video_codec` /
`default_audio_codec`). Changing the container dropdown SHALL refresh both
encoder dropdowns' available options and, if the currently selected
encoder is no longer valid for the new container, reset the selection to
the new container's default — a stale, no-longer-valid selection SHALL
NOT be silently kept.

#### Scenario: Selecting a quality preset sets crf/preset
- **WHEN** the user selects "高质量"
- **THEN** the resulting `TranscodeOptions.video.crf == 18` and
  `preset == "slow"`

#### Scenario: Changing container refreshes encoder options
- **WHEN** the user switches the container dropdown from "mp4" to "mkv"
- **THEN** both encoder dropdowns repopulate from mkv's `ContainerCodecCaps`

#### Scenario: Switching container resets an invalid encoder selection
- **WHEN** the currently selected video encoder is not present in the new
  container's supported codec list
- **THEN** the video encoder dropdown resets to the new container's
  default video codec

#### Scenario: Default encoder selected on first load
- **WHEN** `TranscoderPage` is first shown with the default container
- **THEN** both encoder dropdowns are pre-selected to that container's
  default video/audio codec

### Requirement: Advanced parameter panel (collapsed by default)
An "高级设置" collapsible section SHALL expose: rate-control mode (CRF vs
target bitrate) with the corresponding numeric field, GOP size, max B-frame
count, and audio bitrate — all mapping directly to `EncodeParams` fields.
No controls for trim range, stream passthrough/copy, two-pass encoding, or
hardware encode SHALL be present, matching `Transcoder`'s current
implementation scope.

#### Scenario: Advanced panel starts collapsed
- **WHEN** `TranscoderPage` is first shown
- **THEN** the advanced section is collapsed; basic panel is fully visible

#### Scenario: Switching rate-control mode changes the visible numeric field
- **WHEN** the user switches from "CRF" to "目标码率"
- **THEN** the CRF spin box is hidden and a bitrate (kbps) spin box is shown

### Requirement: Start/cancel and progress reporting
`TranscoderPage` SHALL provide a "开始转码" button that constructs
`TranscodeOptions` from the current controls and calls
`Transcoder::SetInput`/`SetOutput`/`Start`, in a status card with a headline,
a detail line and, once a run has started, a progress bar (0-100). While
running, the start button SHALL be replaced by a "取消" button calling
`Transcoder::Cancel()`. After a success the card SHALL show the output path and
offer "在文件夹中显示".

#### Scenario: Progress bar updates during transcode
- **WHEN** `Transcoder`'s progress callback reports 42.0
- **THEN** the progress bar shows 42% (see cross-thread requirement below)

#### Scenario: Completion shows success, cancellation or failure status
- **WHEN** the completion callback reports `TranscodeResult::kSucceeded`
- **THEN** the status label shows a success message and the button reverts
  to "开始转码"; `kCancelled` shows a cancelled message and `kFailed` a
  failure message instead

### Requirement: Transcoder callbacks are marshaled to the GUI thread
`TranscoderPage` SHALL NOT touch any `QWidget` directly inside the
`Transcoder` callback lambdas.
Each callback SHALL immediately hop to the GUI thread via
`QMetaObject::invokeMethod(this, [...]{ ... }, Qt::QueuedConnection)`
before updating any widget. Only callbacks for the current run SHALL update
the page. A new attempt SHALL reset the progress display; only a successfully
published output SHALL reach 100%.

#### Scenario: Callback invoked off the GUI thread still updates safely
- **WHEN** the `MuxNode` fan-in thread invokes the progress hook while a transcode is running
- **THEN** the resulting widget update executes on the GUI thread via the queued invocation, with no direct cross-thread widget access

#### Scenario: Final progress follows publication
- **WHEN** packet progress fires on the muxer thread and the event thread publishes the output
- **THEN** the final 100% and natural completion fire in order on the event thread and are displayed on the GUI thread

#### Scenario: Final progress and failure remain distinguishable
- **WHEN** a successful run is followed by a failed `Start()` or `Cancel()` whose completion callback fires on the calling thread
- **THEN** the new attempt does not display the old 100% or success status, and the start button is available again

#### Scenario: Delayed callback from a previous run
- **WHEN** a queued callback for an older attempt arrives after the next run has started
- **THEN** it does not change the new run's progress, status, controls or cancel action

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

