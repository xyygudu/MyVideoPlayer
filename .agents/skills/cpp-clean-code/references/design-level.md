# 类、抽象与边界

## 数据结构还是对象

数据结构公开数据，不带业务行为；对象隐藏数据，只公开行为。两者各有用途，问题出在混合：字段看似私有，却为每个字段配了读写函数。

判断依据是有没有不变量。字段可以任意组合时用 `struct`，字段之间有约束时用 `class` 守住约束。

```cpp
// 任意 x、y 都合法，公开字段即可
struct Point {
    double x = 0.0;
    double y = 0.0;
};

// 始终保证 first_day <= last_day，不提供会破坏它的 setter
class DateRange {
  public:
    static std::optional<DateRange> Create(int first_day, int last_day) {
        if (first_day > last_day) return std::nullopt;
        return DateRange(first_day, last_day);
    }

    bool Contains(int day) const { return first_day_ <= day && day <= last_day_; }

  private:
    DateRange(int first_day, int last_day) : first_day_(first_day), last_day_(last_day) {}

    int first_day_;
    int last_day_;
};
```

对象构造完成后就应当可用。避免“先构造，再调用 `Init`，否则行为未定义”的两段式接口；构造可能失败时，用工厂函数返回结果，或在允许异常的项目中抛出异常。

## 单一职责与内聚

职责指“变化的理由”，不是“只有一个方法”。检查方法：

- 列出最近几次修改这个类的原因。原因来自不同需求方，就说明职责混在一起。
- 看成员变量的使用情况。一组方法只用其中几个字段，另一组只用其余字段，通常可以拆成两个类。
- 用一句话描述类。需要写成“负责 A、B 和 C”时，考虑拆分。

拆分后优先用组合把它们接起来。继承只用于可替换关系：凡是使用基类的地方，换成派生类都应该仍然正确。只为复用代码时，用组合或自由函数。

## 只和直接协作者打交道

```cpp
struct Address { std::string city; };
struct Customer { Address address; };

class Order {
  public:
    explicit Order(Customer customer) : customer_(std::move(customer)) {}

    // 避免：调用者写 order.customer().address.city，依赖了整条结构
    const Customer& customer() const { return customer_; }

    // 推荐：直接提供调用者需要的结果
    bool ShipsTo(std::string_view city) const { return customer_.address.city == city; }

  private:
    Customer customer_;
};
```

这条规则约束的是对象。逐层访问纯数据结构，或使用链式构建器，都不算违反。也不要为此给每一层添加只做转发的函数，应该问“调用者拿到它之后要做什么”，再把那个行为移过去。

## 分支、多态还是 variant

原书倾向用多态代替 `switch`。C++ 有更多选择，取决于哪个方向会变化：

| 情况 | 选择 |
| --- | --- |
| 种类固定，操作经常增加 | `enum class` 加 `switch`，或 `std::variant` 加 `std::visit` |
| 种类经常增加，或由外部扩展，操作固定 | 虚函数接口 |
| 编译期就能确定种类，且性能敏感 | 模板 |
| 只有一处判断，分支很短 | 保留 `if` 或 `switch` |

真正需要消除的，是同一组条件在多处重复出现。对种类固定的枚举，`switch` 里不写 `default`，并打开相应警告，让编译器在新增种类时提示遗漏。

```cpp
struct Circle { double radius = 0.0; };
struct Rectangle { double width = 0.0; double height = 0.0; };
using Shape = std::variant<Circle, Rectangle>;

constexpr double kPi = 3.14159265358979323846;

struct AreaOf {
    double operator()(const Circle& c) const { return kPi * c.radius * c.radius; }
    double operator()(const Rectangle& r) const { return r.width * r.height; }
};

// 新增一种 Shape 而未处理时，这里无法编译
double Area(const Shape& shape) { return std::visit(AreaOf{}, shape); }
```

## 构造与使用分离

业务代码不自己寻找或创建依赖，由外部传入。这样依赖关系写在接口上，测试时也能替换。单例和可变全局变量会隐藏依赖，只在确有必要时使用。

```cpp
class Clock {
  public:
    virtual ~Clock() = default;
    virtual std::chrono::system_clock::time_point Now() const = 0;
};

class Session {
  public:
    // clock 由调用者持有，必须比 Session 活得更久
    Session(const Clock& clock, std::chrono::seconds lifetime)
        : clock_(clock), expires_at_(clock.Now() + lifetime) {}

    bool IsExpired() const { return clock_.Now() >= expires_at_; }

  private:
    const Clock& clock_;
    std::chrono::system_clock::time_point expires_at_;
};
```

只需替换一个操作时，传入 `std::function` 或模板参数可能比定义接口更简单。对象的组装集中放在 `main`、工厂或模块入口。

## 隔离第三方代码

- 第三方类型不扩散到整个代码库。用一个薄封装提供本项目需要的操作，转换错误码、单位和所有权语义。
- 封装按自己的需求设计，不要逐一照搬对方的接口。
- 公共头文件只包含必要的内容。优先前向声明；需要彻底隐藏实现时使用 Pimpl。
- 对不熟悉的库写少量学习性测试，确认自己的理解，升级版本时也能发现行为变化。

```cpp
// 头文件里不出现任何第三方类型
class ImageDecoder {
  public:
    ImageDecoder();
    ~ImageDecoder();  // 在源文件中、Impl 定义之后实现

    bool Open(const std::string& path);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
```

Pimpl 会带来一次分配和间接访问。内部小类型不需要它。

## 特殊成员函数

- 默认遵循零法则：成员自己管理资源，类不写析构、拷贝和移动函数。
- 直接管理资源的类只管理一个资源，并明确处理全部五个特殊成员函数。
- 通过基类指针删除的类型，基类析构函数必须是 `virtual`；不允许这样删除时，设为 `protected` 且非虚。
- 覆盖虚函数时写 `override`。单参数构造函数默认写 `explicit`。
- 不在构造和析构函数中调用虚函数，此时不会分派到派生类。

## 什么时候不要抽象

抽象也有成本：多一层跳转，多一个需要维护的契约。下列理由都不充分：

- “以后可能会有第二种实现。”等它出现，或已经能说清变化方向时再抽取。
- “看起来有点像。”两段代码变化的原因不同时，合并会让它们互相牵制。
- “接口更规范。”每个类都配一个只有单一实现的接口，只会增加噪音。

合理的理由是：已有多个实现，需要隔离不稳定的外部依赖，测试需要替换慢速或不确定的部分，或者要打破依赖环。项目对扩展性另有要求时，以项目要求为准。
