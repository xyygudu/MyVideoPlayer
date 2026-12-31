# Spec Delta

## ADDED Requirements

### Requirement: 载荷自行报告链路计量字节数
传输缓冲 SHALL 提供只读的系统内存字节数查询，按 `link-capacity` 的既有口径对包和帧计量。查询 SHALL NOT 修改或复制载荷、下载硬件画面或要求调用方了解底层缓冲布局。计量按每个排队条目计算，不是全局物理内存去重统计。

#### Scenario: 压缩包和无载荷标记
- **WHEN** 查询有效压缩包、空缓冲、已移出的缓冲和仅含 EOS 的标记
- **THEN** 压缩包按有效数据长度计量，其余字节数为零；EOS 入队仍占一个条目

#### Scenario: 帧持有多份缓冲引用
- **WHEN** 音频帧的缓冲引用超出固定数组，或一块视频缓冲承载多个平面
- **THEN** 计入所有固定及扩展缓冲引用的长度，不因同一缓冲存在多个平面指针而重复计量

#### Scenario: 硬件画面保持在设备上
- **WHEN** 对显存中的画面查询计量字节数
- **THEN** 只计持有的系统内存缓冲，帧仍可在原设备上使用，不以分辨率估算显存为系统内存

## MODIFIED Requirements

### Requirement: Link connects nodes with bounded async queue
系统 SHALL 使用统一的非模板 `Link` 为主动下游提供异步队列，同时按条目数与载荷报告的字节数限制容量。判满与容量来源遵循 `link-capacity`。

Link SHALL 提供：
- `Push(MediaBuffer buf)`：容量不足时阻塞或因中止而退出；保留生产者写入的世代
- `Pop()`：阻塞直到数据可用或链路中止，返回 `std::optional<MediaBuffer>`
- `TryPop()`：非阻塞出队，与 `Pop()` 按相同口径扣减占用
- `Flush()`：清空队列、清零占用并唤醒等待者，不自行改变图的世代
- `Abort()` / `Reset()`：异常终止与恢复
- 内部同步：`std::mutex` + 条件变量（cond_push / cond_pop）

#### Scenario: Back-pressure blocks producer on full queue
- **WHEN** Link 达到最大帧容量
- **THEN** Push() 阻塞调用线程，直到消费者 Pop 释放容量

#### Scenario: Flush discards stale data and bumps serial
- **WHEN** Seek 导致图级 Flush，当前 serial=3
- **THEN** 图先将世代递增为 4，再清空链路；随后到达的旧世代数据由输入端口过滤，链路不重写 serial

#### Scenario: 字节容量可重复释放
- **WHEN** 单个大包使空队列达到字节上限，随后消费者出队或控制线程清空队列
- **THEN** 等待容量的生产者能继续写入；重复出入队后不残留占用
