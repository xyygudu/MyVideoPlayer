# link-capacity Specification

## Purpose

定义主动节点之间的有界队列如何按条目和系统内存占用施加背压，以及建图方、队列和端口在容量选择、清空和中止时的分工。

## Requirements

### Requirement: Link 支持双维度容量约束

Link SHALL 支持同时按字节数和条目数限制队列容量，Push 时任一维度达到上限则阻塞。

字节统计 SHALL 对所有载荷类型如实反映其占用的**系统内存**：包按 `AVPacket::size`，帧按其持有的全部缓冲区引用（含超过 8 平面时的扩展引用）之和。硬件帧因不占系统内存而自然计为近似 0。SHALL NOT 对任何载荷类型返回占位值 —— 把不变量寄托在"调用方通常会禁用该维度"上，等于让兜底阀失效且无人察觉。

判满 SHALL 基于**当前占用**而非放入后的占用，使单个超过上限的载荷仍能进入空队列（效果为深度退化至 1），SHALL NOT 死锁。

#### Scenario: Packet 链路达到字节上限时阻塞

- **WHEN** 向 Link 中 Push 包，累计字节数达到上限
- **THEN** Push 阻塞，直到 Pop 释放空间后降至上限以下

#### Scenario: Packet 链路达到条目上限时阻塞

- **WHEN** 向 Link 中 Push 包，条目数达到上限
- **THEN** Push 阻塞，直到 Pop 释放一个条目

#### Scenario: 帧链路的字节维度真实生效

- **WHEN** 帧链路以帧数为主控，同时设有字节兜底上限
- **THEN** 常规分辨率下由帧数先触发；极端分辨率下字节维度先触发，缓冲深度自动退化而非耗尽内存

#### Scenario: 单帧超过字节上限不死锁

- **WHEN** 单个帧的字节数已超过链路的字节上限，且队列为空
- **THEN** 该帧仍被放入，下一次 Push 才阻塞

#### Scenario: 硬件帧不计入系统内存

- **WHEN** 链路中传输的是 D3D11 硬件帧
- **THEN** 其字节贡献接近 0，字节上限不会因显存中的画面而误触发

### Requirement: Link 去模板化

Link SHALL 不再使用 `template<typename CapacityPolicy>`，移除 `PacketLink` / `FrameLink` 类型别名。

#### Scenario: 统一 Link 类型

- **WHEN** 创建 Link 实例
- **THEN** 类型为 `Link` 而非 `Link<ByteCapacity>` 或 `Link<CountCapacity>`

### Requirement: Link 只负责有界排队
`Link` SHALL 只承担两项职责：按双维度容量约束的阻塞排队，以及 flush / abort 时唤醒等待方。`Link` SHALL NOT 持有 seek 世代号 —— 世代是图级概念，由 `MediaGraph` 持有。

`Link::Flush()` SHALL 清空队列并唤醒两侧等待者，SHALL NOT 修改任何世代状态。

#### Scenario: Flush 不再递增世代
- **WHEN** 调用 Link::Flush()
- **THEN** 队列清空、两侧条件变量被唤醒，Link 内部不存在任何世代计数

#### Scenario: 陈旧数据的判定不依赖 Link
- **WHEN** 消费者判断一个 buffer 是否过期
- **THEN** 依据是图级世代，而非该 buffer 所经过的 Link 的状态

### Requirement: 链路容量必须显式声明且不可为无界

建立连接时 SHALL 显式声明容量，SHALL NOT 提供容量参数的默认值 —— 遗漏时应当编译失败，而非静默失去背压。

`LinkCapacity` SHALL 只能经具名工厂创建（按包链路或按帧链路及其深度），其构造 SHALL NOT 允许直接指定任意数值组合。**"无界"SHALL 是不可表达的状态** —— 对 Active 下游而言无界永远是错的，让它无法写出比让它容易避开更可靠。

#### Scenario: 遗漏容量导致编译失败

- **WHEN** 建立一条连接时未提供容量参数
- **THEN** 编译失败，SHALL NOT 退化为无限缓冲

#### Scenario: 无界容量无法构造

- **WHEN** 试图构造一个不设上限的容量
- **THEN** 类型系统不提供该途径

#### Scenario: 容量取值有出处

- **WHEN** 阅读某条链路的容量声明
- **THEN** 可从具名常量与其注释追溯到取值依据，SHALL NOT 出现无说明的字面量

### Requirement: 缓冲深度归属建图方

各链路的缓冲深度 SHALL 由构建该管线的 facade 决定并具名，SHALL NOT 硬编码在 Link 层 —— "本管线要缓冲多深"是用例决策：播放链路的深度服务于 A/V 同步前瞻，转码链路的深度只需避免编码器饥饿。

#### Scenario: 播放与转码采用不同深度

- **WHEN** 分别构建播放图与转码图
- **THEN** 二者的帧链路深度各自独立取值，依据各自的用途而非沿用同一个数字

#### Scenario: 转码链路不因深度不足而饥饿

- **WHEN** 编码耗时显著高于解码耗时
- **THEN** 少量缓冲即可保证编码器不空转；继续加深不带来收益，因为编码器自身已持有更大的前瞻缓冲
