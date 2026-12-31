# 命名、函数、注释与格式

示例使用 C++17。标识符风格只作示意，实际写法跟随项目约定。

## 命名

检验方法：遮住实现，只看声明和调用处，能否说出它做什么、单位是什么、会不会改变状态。

```cpp
// 避免：单位、含义和返回值都要靠猜
void Wait(int t);
bool Check(const std::string& s);
```

```cpp
// 推荐：类型带出单位，名字说明判断的内容
void WaitForReply(std::chrono::milliseconds timeout);
bool IsValidEmail(std::string_view address);
```

- 单位优先交给类型，例如 `std::chrono`；做不到时写进名字，例如 `size_bytes`、`angle_degrees`。
- 名字长度与作用域匹配：三行循环里的 `i` 没问题，类成员和全局常量需要完整的名字。
- `Manager`、`Helper`、`Data`、`Info`、`Process` 通常说明职责还没想清楚。先弄清它负责什么，再命名。
- 名字要包含副作用。会创建对象的查询叫 `GetOrCreateSession`，不叫 `GetSession`。
- 布尔量用肯定形式。`if (is_enabled)` 比 `if (!is_not_disabled)` 容易读。

复杂条件也值得命名：

```cpp
struct Account {
    bool verified = false;
    bool suspended = false;
    int failed_logins = 0;
};

constexpr int kMaxFailedLogins = 5;

// 调用处只需读 if (CanLogIn(account))，规则也只有这一份
bool CanLogIn(const Account& account) {
    return account.verified && !account.suspended && account.failed_logins < kMaxFailedLogins;
}
```

## 函数：只做一件事

检验方法：

- 用一句不含“并且”的话描述函数。
- 看能否再提取出一个函数，且它的名字不是在复述实现。
- 看函数体各行是否处在同一抽象层级。

```cpp
// 避免：文件读取、文本解析和业务规则混在一起；
// 文件打不开时返回 0，与“没有逾期订单”无法区分
int CountLateOrders(const std::string& path, int today) {
    std::ifstream file(path);
    std::string line;
    int late = 0;
    while (std::getline(file, line)) {
        const auto comma = line.find(',');
        if (comma == std::string::npos) continue;
        if (std::stoi(line.substr(comma + 1)) < today) ++late;
    }
    return late;
}
```

```cpp
// 推荐：业务规则不依赖文件，可以直接测试；读取失败由 ReadOrders 表达
struct Order {
    std::string id;
    int due_day = 0;
};

std::optional<std::vector<Order>> ReadOrders(const std::string& path);

bool IsLate(const Order& order, int today) { return order.due_day < today; }

std::ptrdiff_t CountLateOrders(const std::vector<Order>& orders, int today) {
    return std::count_if(orders.begin(), orders.end(),
                         [today](const Order& order) { return IsLate(order, today); });
}
```

文件内自上而下排列：先是高层步骤，紧接着是它调用的细节。前置检查提前返回，让正常路径保持在最外层缩进。

## 函数：参数

参数越少，越容易理解和测试。三个以上时，先看它们是不是同一个概念的几个部分。

```cpp
struct Document;

// 避免：调用处是 Save(doc, true, false)，看不出含义
void Save(const Document& document, bool overwrite, bool compress);
```

```cpp
struct Document;

enum class OnConflict { kFail, kOverwrite };

struct SaveOptions {
    OnConflict on_conflict = OnConflict::kFail;
    bool compress = false;
};

// 推荐：选项有名字，也有默认值
void Save(const Document& document, const SaveOptions& options);
```

如果布尔参数让函数走两条几乎无关的路径，直接拆成两个函数。`SetVisible(true)` 这类含义明确的单个布尔值不必改。

结果用返回值表达，多个结果合成一个 `struct`。编译器会省略拷贝或使用移动，通常不需要为性能改成输出参数。需要复用缓冲区或必须匹配既有接口时除外。

## 函数：副作用与调用顺序

函数要么改变状态，要么回答问题，尽量不同时做两件事。例外是必须原子完成的操作：`exchange`、`try_pop`、`insert` 把检查和修改合在一起是对的，拆开会产生竞态或重复查找。

调用有先后要求时，让类型表达顺序，不要依赖调用者记住“先 `Load`，再 `Sort`，最后 `Print`”。

```cpp
struct RawReport { std::vector<int> rows; };
struct SortedReport { std::vector<int> rows; };

// 推荐：上一步的结果是下一步的输入，顺序写错就无法编译
RawReport LoadReport(const std::string& path);
SortedReport SortReport(RawReport report);
void PrintReport(const SortedReport& report);
```

## 什么时候不要拆

短函数是职责清晰的结果，不是目标。下列情况拆分会让代码更差：

- 必须在同一临界区内完成的操作，拆开后读者看不出锁是否仍然持有。确实要拆时，在名字或注释里写明“调用者已持锁”。
- 新函数需要传入大量局部变量。这通常说明切分位置不对，或者缺少一个类型。
- 新函数的名字只是复述那一行代码，拆开只会让读者来回跳转。
- 已经用性能分析确认的热点。保留展开写法，并注明测量依据。

项目规定了函数行数上限时必须遵守，但要沿职责边界切分，不要拦腰截成 `DoPart1` 和 `DoPart2`。

## 注释

先尝试用名字、类型或更小的函数表达。剩下代码说不清的内容才写注释。

| 值得写 | 不要写 |
| --- | --- |
| 为什么选这种做法，为什么不用更直观的做法 | 复述下一行代码 |
| 前置条件、单位、有效范围、所有权、借用期限 | 类型和名字已经说明的信息 |
| 线程安全保证，哪个锁保护哪些数据 | 修改日志、作者、日期，这些由版本控制记录 |
| 外部系统的缺陷与规避方式，附链接 | 被注释掉的旧代码 |
| 可以追踪、写明完成条件的 TODO | 没有负责人和条件的“以后优化” |

```cpp
struct Connection;

// 推荐：说明代码看不出来的约束
// 服务端在握手后 50 ms 内会丢弃首个请求，因此首次发送失败不计入重试次数。
bool SendFirstRequest(Connection& connection);
```

修改代码时同步检查附近的注释。过期的注释比没有注释更糟。

## 格式

- 格式交给项目的格式化工具，不手工对齐，也不在审查中争论。
- 用空行分隔不同的思路，相关的语句放在一起。
- 变量在首次使用前声明并初始化，作用域尽量小，默认加 `const`。
- 调用者放在被调用者上方，相关函数彼此靠近。
- 格式化改动与逻辑改动分开提交，避免淹没真正的变化。
