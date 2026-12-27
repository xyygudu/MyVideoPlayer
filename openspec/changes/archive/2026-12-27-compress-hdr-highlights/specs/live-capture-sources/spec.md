## ADDED Requirements

### Requirement: 压缩 HDR 高光
`VideoCaptureOptions::compress_highlights` 为真且显示器处于 HDR 模式时，GPU 屏幕源 SHALL 把比 SDR 白色更亮的内容压缩到白色以下，而不是截断：线性值不超过 SDR 白色 0.6 倍的像素 SHALL 与截断时完全相同；以上 SHALL 单调平滑地压缩，最亮的高光（显示器最高亮度与 1000 尼特中较大者）对应 sRGB 255；同一像素的各分量 SHALL 按同一比例缩放。默认 SHALL 为假。GDI 与内存屏幕源不受此选项影响。

#### Scenario: 高光保留层次
- **WHEN** SDR 白色为 240 尼特的 HDR 屏幕上显示白色 1、1.5、2、3 倍亮度的色带
- **THEN** 打开选项时录为依次变亮的四种灰度，SDR 白色约为 231；关闭时都录为 255

#### Scenario: 普通内容
- **WHEN** 打开选项，录制 sRGB 码值不超过 200 的内容
- **THEN** 颜色与关闭选项时完全相同

### Requirement: 查询 HDR 显示器
`CaptureDevices::HasHdrMonitor()` SHALL 返回调用时是否有显示器处于 HDR 模式。

#### Scenario: 开启 HDR 后查询
- **WHEN** 程序运行期间在 Windows 设置中为显示器打开 HDR，然后调用
- **THEN** 返回 true