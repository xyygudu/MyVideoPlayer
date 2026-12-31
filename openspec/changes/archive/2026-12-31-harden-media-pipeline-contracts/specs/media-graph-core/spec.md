# Spec Delta

## MODIFIED Requirements

### Requirement: Port represents a typed connection point
系统 SHALL 定义 `InputPort` 和 `OutputPort` 类，作为节点的类型化连接端点。每个 Port 携带：
- `FormatCaps` 能力描述
- `MediaFormat` 协商后格式
- `Link` 底层队列引用（Active 节点绑定）

`OutputPort::Connect()` SHALL 建立连接，SHALL NOT 在建图期检查能力交集。`MediaGraph::Negotiate()` SHALL 在所有节点完成能力声明后、主时钟仲裁和各节点协商前检查连接的能力兼容性。

OutputPort::Push() 的调度规则：
- **Passive 下游**：同步调用下游 Process()，数据不经过 Link
- **Active 下游**：Push 到 Link 队列，由下游线程异步取走

#### Scenario: Passive downstream processes on caller's thread
- **WHEN** Active 节点 Push 到 Passive 节点的输入端口
- **THEN** 不经过 Link，同步调用 Passive 节点的 Process(MediaBuffer, emit)

#### Scenario: 建图后声明的能力发生冲突
- **WHEN** 两个端口在建图时成功连接，随后声明互斥的像素格式
- **THEN** 图在校验时拒绝这条连接并记录两端节点，协商返回失败，不进入时钟仲裁或节点协商
