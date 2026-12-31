# 错误、资源与并发

## 选择错误表达方式

原书主张用异常代替错误码，前提是语言和项目都以异常为常规机制。C++ 项目可能禁用异常，也可能跨越 C 接口或线程边界，所以**先跟随项目和模块的既有策略**，不要在同一层混用几套。

| 情况 | 表达方式 |
| --- | --- |
| 调用者违反前置条件，属于程序缺陷 | 断言或项目的契约检查，不当作可恢复错误 |
| 正常的“没有结果” | `std::optional`、空容器 |
| 可预期的失败，调用者需要知道原因 | 状态码、结果类型或 `std::expected`（C++23） |
| 无法就地处理的失败，且项目使用异常 | 异常 |
| 析构函数、移动操作、C 回调 | 不让异常逃出 |

原书反对错误码，主要因为它容易被忽略，还会让调用者陷入层层嵌套。用返回值表示失败时，每次调用都要检查结果，出错就提前返回。

```cpp
enum class LoadError { kNone, kNotFound, kCorrupted };

LoadError ReadHeader(const std::string& path);
LoadError ReadBody(const std::string& path);

LoadError LoadFile(const std::string& path) {
    if (const auto error = ReadHeader(path); error != LoadError::kNone) return error;
    return ReadBody(path);
}
```

## 错误处理保持清晰

- 把错误处理与正常逻辑分开。函数里有 `try` 时，让它几乎只负责处理错误，具体工作放进另一个函数。
- 按调用者的处理方式划分错误类型，不要按抛出位置划分。
- 错误信息写明哪个操作、哪个对象、什么原因。底层错误码保留下来。
- 一个错误只在一个地方处理。要么在本层记录并恢复，要么补充上下文后向上传递，不要每层都记录一遍。
- 不要用空的 `catch`、忽略的返回值或看似正常的默认值掩盖失败。确实可以忽略时，写明原因。
- 区分“暂时没有”“正常结束”“被取消”和“真的失败”，它们需要的处理不同。

## 空值与缺失

- 参数不可为空时用引用；可以为空时用指针，并在接口上说明。
- 返回集合时用空容器表示没有元素，不返回空指针。
- 可能没有值时用 `std::optional`，不要用 `-1`、`0` 或空字符串充当特殊标记，它们可能本来就是合法值。
- 多处调用都要写同样的空值分支时，考虑提供一个行为合理的默认对象。

```cpp
// 如果返回 int，0 既可能是合法偏移，也可能表示“没找到”
std::optional<int> FindOffset(const std::string& key);
```

## 资源与所有权

Java 用 `try/finally` 做清理，C++ 用 RAII。任何需要配对操作的东西都交给对象管理：内存、句柄、锁、事务、临时修改的状态。

```cpp
struct FileCloser {
    void operator()(std::FILE* file) const noexcept { std::fclose(file); }
};
using FilePtr = std::unique_ptr<std::FILE, FileCloser>;

// 接管 file；无论从哪里返回，文件都会关闭
bool HasContent(FilePtr file) { return file && std::fgetc(file.get()) != EOF; }
```

清理本身可能失败且结果重要时，例如写文件后的刷新和关闭，要提供显式操作并检查结果，析构函数只作兜底。

用类型写清所有权：

| 意图 | 参数类型 |
| --- | --- |
| 只在调用期间读取 | `const T&`、`std::string_view`，小对象按值 |
| 只在调用期间修改 | `T&` |
| 可为空的借用 | `T*` |
| 转移独占所有权 | 按值传递 `std::unique_ptr<T>` |
| 参与共享所有权 | 按值传递 `std::shared_ptr<T>` |
| 保留一份副本 | 按值传递 `T`，再 `std::move` 到成员 |

- 默认使用值和 `unique_ptr`。只有多个持有者的生命周期确实无法排序时才用 `shared_ptr`，并检查循环引用。
- 函数只使用对象时，不要要求传入智能指针。
- 与 C 接口交互时，在注释或封装中写明返回的是借用、转移还是新增的引用。
- `string_view`、指针、迭代器和 lambda 的引用捕获都不延长生命周期。需要保存或异步使用时，确认被引用对象活得足够久，否则保存副本。

## 异常安全

即使项目不主动抛异常，标准库仍可能抛出。至少保证失败后不泄漏资源，不变量仍成立。

需要“要么全部成功，要么保持原状”时，先在临时对象上完成可能失败的工作，再用 `swap` 等不会失败的操作提交。

移动构造、移动赋值和 `swap` 尽量标为 `noexcept`，否则 `std::vector` 扩容时可能退回拷贝。

## 并发

首选不共享：每个线程拥有自己的数据，通过队列或转移所有权传递。必须共享时：

- 把线程管理和业务逻辑分开。业务逻辑应该能在单线程下测试。
- 锁保护的是数据，不是代码。写明每个锁保护哪些成员，把锁和数据封装在同一个类里。
- 临界区尽量小，但必须覆盖完整的不变量。分成两次加锁的“检查”和“修改”就是竞态。
- 用 RAII 锁。同时获取多个锁时用 `std::scoped_lock`，或规定统一的顺序。
- 持锁时不调用外部回调，也不执行阻塞操作，避免死锁和长时间占用。
- 等待条件变量时必须带谓词，处理虚假唤醒和提前到达的通知。
- 原子变量适合独立的标志或计数。多个值需要保持一致时用锁。`volatile` 不是线程同步手段。
- 除非测量表明需要且有充分验证，不自行编写无锁结构。

```cpp
class Notifier {
  public:
    using Listener = std::function<void(int)>;

    void Subscribe(Listener listener) {
        std::lock_guard<std::mutex> lock(mutex_);
        listeners_.push_back(std::move(listener));
    }

    // 复制后在锁外调用，监听者可以在回调里再次订阅。
    // 代价是多一次拷贝，且并发订阅的监听者可能收不到本次通知。
    void Publish(int value) const {
        std::vector<Listener> snapshot;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot = listeners_;
        }
        for (const auto& listener : snapshot) listener(value);
    }

  private:
    mutable std::mutex mutex_;
    std::vector<Listener> listeners_;  // 由 mutex_ 保护
};
```

偶发失败先按线程问题调查，不要归因于环境后重跑了事。工具链支持时，用 ThreadSanitizer 和高负载重复运行来验证。

## 停止与关闭

停止路径与启动路径一起设计，至少回答：谁发出停止请求，阻塞中的线程如何醒来，剩余数据处理还是丢弃，谁负责 `join`。

线程必须在它访问的成员销毁之前结束：

- `std::thread` 析构时如果仍可 `join`，程序会终止。拥有它的类要在析构函数中先请求停止，再 `join`。
- `std::jthread`（C++20）析构时会自动请求停止并 `join`。成员按声明的逆序析构，因此把它声明在所访问的成员之后。
- 不要用 `detach` 回避生命周期问题。
