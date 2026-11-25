# QTCommunication — Windows 通信组件（TCP / UDP / 串口）

面向 Qt 与 MFC 复用的通信库。**一个程序集、一个导出头、一个基类**，新增链路类型不需要改库。

| 程序集 | 产物 | 说明 |
|---|---|---|
| `QTCommunication` | `QTCommunication.dll` | 通信本体。对外只有 `CommLink.h` 一个头：`ILink` 基类 + 四个发送能力接口 + 键值参数 + 自注册工厂 |
| `QTCommunicationCtrl` | `QTCommunicationCtrl.dll` | Qt 参数配置页（**链接**通信库：串口枚举 + 即时校验）。页面按 typeId 自注册，与链路一一对应但互不依赖 |
| `QTCommunicationTest` | `QTCommunicationTest.exe` | 图形化测试台 + 自动用例 + 回显服务 |

依赖方向是单向的：

```
QTCommunicationTest.exe
      │                     │
      ▼                     ▼
QTCommunication.dll ◄── QTCommunicationCtrl.dll
      │                     └── 调用 availableSerialPorts / validateConfig / toParams（三个纯函数）
      └── Asio（静态编进内部）、ws2_32 / mswsock
```

`QTCommunication` 不依赖任何 UI 框架（公共头里没有 Qt、没有 MFC、没有 windows.h）；
`QTCommunicationCtrl` 依赖 Qt5 Widgets，并且**链接** `QTCommunication.lib`，但只调无状态的纯函数、
不持有任何链路对象。**反向依赖禁止**：通信库任何时候都不 include 控件头。

版本：**4.0.0**。

## 集成

| 交付物 | 路径 |
|---|---|
| 公共头（自包含，单文件） | `Public\Include\QTCommunication\CommLink.h` |
| 导入库 | `Public\Lib\QTCommunication.lib` |
| 运行时 | `Public\Bin\QTCommunication.dll`（与 exe 同目录或系统 PATH） |
| Qt 配置页（可选） | `Public\Include\QTCommunicationCtrl\` + `Public\Bin\QTCommunicationCtrl.dll` |
| 依赖包 | `Public\Include\asio.hpp` + `Public\Include\asio\`（仅"源码内嵌"方式需要） |

```cpp
#include <QTCommunication/CommLink.h>
#pragma comment(lib, "QTCommunication.lib")
```

宿主工程必须开的三个编译选项：

| 选项 | 原因 |
|---|---|
| **C++17**（`/std:c++17`） | 公共头用 `[[maybe_unused]]` 等 C++17 特性 |
| **`/utf-8`** | 源码是 UTF-8；不加会 C4819 连带 C4430 |
| **`/MD`** | 跨 DLL 的 `unique_ptr` 析构与 `LinkParams` 内部容器要求两侧同一 CRT |

`/GR`（RTTI）必须保持默认开启——`link->as<ISender>()` 用它做能力查询。

系统库只需 `ws2_32.lib` / `mswsock.lib`，导入库里已带上。静态库或源码内嵌方式见
[接入指南](docs/Qt与MFC接入指南.md)。

## 快速开始

```cpp
#include <cstdio>
#include <string>

#include <QTCommunication/CommLink.h>
#pragma comment(lib, "QTCommunication.lib")

int main() {
    // 1) 强类型配置（只是键值参数的便捷视图）
    comm::TcpClientConfig cfg;
    cfg.options.name = "plc-1";
    cfg.remoteHost = "192.168.1.10";
    cfg.remotePort = 502;
    cfg.connectTimeoutMs = 3000;
    cfg.options.frame.mode = comm::FrameConfig::Mode::Delimiter;
    cfg.options.frame.delimiter = '\n';

    std::string error;

    // 2) 工厂按 typeId 造对象；返回唯一基类指针
    std::unique_ptr<comm::ILink> link = comm::LinkFactory::create("tcp-client", error);
    if (!link) {
        std::printf("创建失败: %s\n", error.c_str());
        return 1;
    }

    link->setDataHandler([](const comm::Endpoint&, const std::uint8_t* data, std::size_t size) {
        // 异步接收（与 link->receive() 二选一）
    });

    // 3) open() 收的是键值参数；强类型配置经 toParams() 转一道
    if (!link->open(comm::toParams(cfg), error)) {
        std::printf("连接失败: %s\n", error.c_str());   // error 是 UTF-8
        return 1;
    }

    // 4) 发送能力按需查询：拿到才调
    if (comm::ISender* sender = link->as<comm::ISender>()) {
        sender->send(std::string("hello"), error);             // 异步：false 只代表没入队
        sender->sendSync(std::string("hello"), 1000, error);   // 同步：等写出完成
    }

    comm::ReceiveView view;
    if (link->receive(view, 1000, error)) {   // 与 setDataHandler 互斥
        // view.data / view.size：借用语义，下次 receive 或 close 前有效
    }

    link->close();
    return 0;
}
```

## 唯一基类：ILink

`ILink` 是全库唯一的链路基类。**必须实现 7 个纯虚**，其余都有默认实现：

| 方法 | 作用 |
|---|---|
| `typeId()` | 稳定类型标识（`"tcp-client"` / `"can"` / …），持久化依赖它 |
| `open(const LinkParams&, std::string& error)` | 按参数打开；已打开返回 `AlreadyOpen` |
| `close()` | 幂等关闭 |
| `isOpen()` / `state()` | 当前是否可收发 / 四态状态机 |
| `receive(ReceiveView&, int timeoutMs, std::string& error)` | 同步取一帧 |
| `params()` | 当前参数（未 open 时返回该类型默认值） |

有默认实现的部分：`setDataHandler` / `setConnectHandler` / `setDisconnectHandler` /
`setSessionHandler`（空操作）、`dispatchCallbacks`（返回 `NotSupported`）、`pendingCallbacks` /
`localEndpoint` / `pendingSendBytes` / `stats`（返回零值）。

`link->as<T>()` 做能力查询，拿不到返回 `nullptr`。

## 能力接口：链路有什么能力，就继承什么

发送面不在基类上，而是四个独立的能力接口。实现类按需多继承，宿主按需查询：

| 能力 | 方法 | 具备该能力的链路 |
|---|---|---|
| `ISender` | `send` × 2、`sendSync` × 2 | TCP 客户端 / UDP / 串口 |
| `IEndpointSender` | `sendToEndpoint` × 2、`sendToEndpointSync` × 2 | UDP（免连接定向发送） |
| `ISessionSender` | `sendToSession` × 2、`sendToSessionSync` × 2 | TCP 服务端 |
| `IBroadcaster` | `sendToAll` × 2 | TCP 服务端 |

```cpp
// 宿主按能力分支，不需要认识具体链路类型
if (auto* b = link->as<comm::IBroadcaster>()) {
    std::size_t queued = 0;
    b->sendToAll(payload, size, queued, error);
}
```

能力矩阵（内置四种）：

| 链路 | `ILink` | `ISender` | `IEndpointSender` | `ISessionSender` | `IBroadcaster` |
|---|---|---|---|---|---|
| `tcp-client` | ✔ | ✔ | — | — | — |
| `tcp-server` | ✔ | — | — | ✔ | ✔ |
| `udp` | ✔ | ✔ | ✔ | — | — |
| `serial` | ✔ | ✔ | — | — | — |

服务端没有 `ISender`：它有多个对端，"整条链路单播"没有语义。

## 配置：强类型结构 + 键值参数

`ILink::open()` 只认 `comm::LinkParams`（有序键值对）。内置四种的强类型结构仍然保留，
提供两个方向的转换，**键名与配置文件文本完全一致**：

```cpp
comm::LinkParams p = comm::toParams(cfg);                                // 结构 → 键值
comm::TcpClientConfig back = comm::paramsAs<comm::TcpClientConfig>(p);   // 键值 → 结构
```

`LinkParams` 可以直接序列化成库既有的配置文本格式：

```cpp
const std::string text = p.toText();     // "kind=tcp-client;remote=192.168.1.10:502;..."
comm::LinkParams parsed;
std::string error;
comm::LinkParams::fromText(text, parsed, error);
```

因此磁盘上的旧工程文件（`remote=...;baud=...`）仍然可直接加载：

```cpp
comm::TcpClientConfig cfg;
if (!comm::parseConfig(text, cfg, error)) { ... }   // 解析 + 校验（含未知键拒绝）
```

公共选项（`name` / `frame` / `maxframe` / `delimiter` / `len-header` / `reconnect*` /
`maxpending` / `overflow`）内嵌在每一份传输配置的 `options` 成员里，拿到任意一份 config
`options` 一定齐。

## 新增一种链路

库侧只需要一个 `.cpp`，公共头、工厂、其它实现文件都不用改：

```cpp
// src/CanImpl.cpp —— 唯一需要新增的文件
#include "QTCommunication/CommLink.h"

namespace comm {
namespace detail {

class CanImpl final : public ILink, public ISender {
public:
    // ---- 7 个纯虚 ----
    const char* typeId() const noexcept override { return "can"; }

    bool open(const LinkParams& in, std::string& error) override {
        // 自己解释自己的键，框架不知道有哪些键
        m_channel = in.get("channel", "can0");
        const int bitrate = in.getInt("bitrate", 500000);
        if (bitrate <= 0) {
            error = "InvalidArgument: bitrate 必须为正";
            return false;
        }
        // ... 真正打开设备 ...
        m_open = true;
        return true;
    }

    void close() noexcept override { m_open = false; }
    bool isOpen() const noexcept override { return m_open; }
    ConnectionState state() const noexcept override {
        return m_open ? ConnectionState::Connected : ConnectionState::Disconnected;
    }
    bool receive(ReceiveView& view, int timeoutMs, std::string& error) override { /* ... */ }
    LinkParams params() const override {
        LinkParams out;
        out.set("channel", m_channel);
        return out;
    }

    // ---- ISender ----
    bool send(const std::uint8_t*, std::size_t, std::string&) override;
    bool send(const std::string&, std::string&) override;
    bool sendSync(const std::uint8_t*, std::size_t, int, std::size_t&, std::string&) override;
    bool sendSync(const std::string&, int, std::string&) override;

private:
    bool m_open = false;
    std::string m_channel;
};

} // namespace detail
} // namespace comm

// 同一个文件末尾登记一行
QTC_REGISTER_LINK(detail::CanImpl, "can", "CAN 总线")
```

然后在 `QTCommunication.vcxproj` 里把 `CanImpl.cpp` 加入编译列表即可。
`LinkFactory::availableTypes()` 会自动多出一项，`create("can")` 立即可用。

**唯一约束**：注册宏必须写在实现类所在的 `.cpp` 里——同一编译单元才能保证静态初始化器
不被链接器丢弃（`/OPT:REF` 已验证）。

## 运行期选传输

宿主只需要一个指针，不需要 `std::variant`：

```cpp
std::string error;
std::unique_ptr<comm::ILink> link = comm::LinkFactory::create(typeId, error);   // typeId 来自界面
if (!link->open(params, error)) { ... }
```

枚举全部可用类型（做界面下拉框）：

```cpp
for (const comm::LinkTypeInfo& info : comm::LinkFactory::availableTypes()) {
    combo->addItem(QString::fromUtf8(info.displayName.data(), int(info.displayName.size())),
                   QString::fromStdString(info.id));
}
```

## 四种协议的连接方式

```cpp
// TCP 客户端：连不上返回 false，error 里有 ConnectRefused / ConnectTimeout / DnsResolveFailed
comm::TcpClientConfig tcp;
tcp.remoteHost = "127.0.0.1";
tcp.remotePort = 9000;

// TCP 服务端：bindPort = 0 表示系统分配，实际端口用 localEndpoint() 取
comm::TcpServerConfig srv;
srv.bindHost = "0.0.0.0";
srv.bindPort = 9001;

// UDP：peerHost 非空即 connected 模式，send() 直发；为空则用 sendToEndpoint 定向
comm::UdpConfig udp;
udp.bindHost = "0.0.0.0";
udp.bindPort = 9002;

// 串口：端口名可用 availableSerialPorts() 枚举
comm::SerialConfig serial;
serial.portName = "COM3";
serial.baudRate = 115200;
```

## 配置页面（Qt 控件）

页面与链路**一一对应但互不依赖**：页面只认 `comm::LinkParams`，链路不知道界面存在。

```cpp
#include <QTCommunicationCtrl/LinkEditorFactory.h>

// 枚举可用页面（按 typeId 与链路对齐）
for (const LinkEditorInfo& info : LinkEditorFactory::availableTypes()) {
    combo->addItem(info.displayName, info.typeId);
}

// 按 typeId 建页面，回填现有参数
ILinkEditor* editor = LinkEditorFactory::create(QStringLiteral("tcp-client"), parent);
if (editor) {
    editor->setParams(link->params());
    layout->addWidget(editor->widget());
}

// 页面 → 参数 → open
QString reason;
if (editor->isConfigValid(&reason)) {
    link->open(editor->params(), error);
}
```

`editor->widget()` 加入布局后，页面生命周期归 Qt 父对象；**不要 delete `ILinkEditor*`**。

新增页面的做法与链路侧对称：写一个类同时继承 `QWidget`（第一个基类）和 `ILinkEditor`，
在 `.cpp` 末尾写一行：

```cpp
QTC_REGISTER_LINK_EDITOR(CanEditor, "can", "CAN 总线")
```

## 构建

三个工程都在 `QTCommunition.sln` 里，用 Visual Studio 打开直接「生成解决方案」即可。

- **Visual Studio 2022**（v143）+ **Qt VS Tools 插件** + Qt 5.14.2 msvc2017_64（公司统一环境）
- Qt 版本在插件里注册为 `5.14.2_msvc2017_64`（见 扩展 → Qt VS Tools → Qt Versions）
- 只有 `Release|x64` 一个配置，`/MD` 运行库
- 输出目录就是 `bin\`：exe、dll、lib 都生成在这里，同时它就是运行目录

构建产物会由**生成后事件**复制一份到 `Public\`：

| 目录 | 内容 | 来源 |
|---|---|---|
| `bin\` | exe / dll / lib / Qt 运行库 | 直接生成（OutDir） |
| `Public\Include\QTCommunication\` | **1 个头** `CommLink.h`（自包含，只依赖 7 个标准头） | xcopy 自 `QTCommunication\include` |
| `Public\Include\QTCommunicationCtrl\` | **3 个头** `LinkEditorFactory.h` / `CommConfigEditors.h` / `LinkOptionsEditor.h` | xcopy 自 `QTCommunicationCtrl` |
| `Public\Include\asio.hpp` + `Public\Include\asio\` | 依赖包（header-only）——宿主"源码内嵌"集成时需要 | xcopy 自 `third_party\asio\include` |
| `Public\Lib\` | 两个导入库 | xcopy 自 `bin` |
| `Public\Bin\` | 两个 dll | xcopy 自 `bin` |

三个工程全部从 `Public\` 取头文件和 lib，所以外部宿主（MFC / Qt）照抄这些路径就能接上。

> **改了公共头一定要先重新生成 `QTCommunication`**：`Public\Include` 在三个工程的
> include 路径里排在源码目录**之前**，生成后事件才会把新头刷过去。跳过这步的典型症状
> 是"报错的行号指向源码里不存在的成员"——那是在编 `Public\` 下的旧头。

命令行等价写法（三个工程会一起构建）：

```bat
msbuild QTCommunition.sln /p:Configuration=Release /p:Platform=x64 /m
```

## 测试

```bat
cd bin
QTCommunicationTest.exe --selftest        :: 自动用例，返回码 0 = 全过
QTCommunicationTest.exe --loopback        :: 当前进程当回显服务器（TCP 19001 / UDP 19002）
QTCommunicationTest.exe                   :: 图形界面（双击不弹控制台）
```

## 文档

| 文档 | 内容 |
|---|---|
| [Qt 与 MFC 接入指南](docs/Qt与MFC接入指南.md) | 交付物、编译选项、四种协议完整示例、MFC 接入 |
| [通信模块设计说明](docs/通信模块设计说明.md) | 程序集划分、接口设计、内部分层、线程模型 |
| [参数配置控件说明](docs/参数配置控件说明.md) | `ILinkEditor` 契约、页面工厂、新增页面步骤 |
| [回调与线程模型](docs/状态回调边界说明.md) | 四类回调、三种派发方式、泵语义、断开上报白名单 |

## 目录

```
QTCommunication/              通信库（dll）
  include/QTCommunication/   对外只有 1 个头，自包含（7 个标准头，零框架依赖）
    CommLink.h               导出宏 + 基础类型 + LinkParams + 配置 + ILink + 能力接口 + 工厂
  src/                        内部实现（不发布）
    LinkRegistry.h            类型注册表（id → 构造器）
    LinkFactory.cpp           registerLinkFactory + LinkFactory 实现（零 switch）
    LinkImpl.cpp              四个内置实现类（ILink + 能力接口）+ 四行自注册
    CoreConfig.h / .cpp       内核配置聚合：toCore() / validateCore()
    CommConfig.cpp            validate/parse ×4 + parseLinkKind + toParams/fromParams ×4
    LinkCore.h / .cpp         状态机 + 收发队列 + 回调派发（内部基类）
    TcpCore / UdpCore / SerialCore        四种传输的句柄层
    CommRuntime.cpp / SerialEnum.cpp      运行时函数 / 串口枚举
    AsioRuntime / ErrorMap / FrameDecoder Asio 线程池 / 错误映射 / 分帧
QTCommunicationCtrl/          Qt 参数配置页（dll，8 个 .ui）
  LinkEditorFactory.h/.cpp    ILinkEditor 契约 + 页面工厂 + 自注册
  CommConfigEditors           四个传输页 + 分帧/重连/队列子块
  LinkOptionsEditor           公共选项区（每页内嵌一个：名称/分帧/重连/队列）
QTCommunicationTest/          测试台（exe，界面 + 用例 + 回显）
  MainWindow.ui               左栏 QTabWidget + 四个提升的 Editor（一页一种传输）
third_party/asio/             standalone Asio 1.38.2（纯头文件）
docs/                          对外文档：接入指南 / 设计说明 / 回调边界 / 控件说明
  internal/                   设计过程档案（内部留存，不上传）
bin/                          输出目录：exe / dll / lib
Public/                       对外交付：Include（含依赖包 asio） / Lib / Bin
temp/                         中间文件
```

## 几条硬约定

1. **不抛异常**：所有公开接口用返回值 + `error` 字符串报错，Qt/MFC 调用方不需要 try/catch。
2. **UTF-8**：接口里所有 `std::string` 都是 UTF-8。Qt5 必须用
   `QString::fromUtf8(s.data(), int(s.size()))`，`fromStdString` 会按 Latin-1 解释。
3. **回调不碰 UI**：除非注入了 `DispatchHook`。库自带线程，宿主有没有消息循环都不影响收发。
4. **`send()` 返回 false 不等于发送失败**：只代表没入队。要"确认发出去了"用 `sendSync()`。
5. **接收二选一**：设了 `DataHandler` 后 `receive()` 返回 `ModeConflict`，切换前先 `clearDataHandler()`。
6. **接口对象析构不调用 `close()`**：析构不会阻塞（`close()` 最多会等一下收尾），socket 句柄随内核
   对象析构关闭。要优雅断开、要保证"断开再重开"的时序，就显式 `close()`。
7. **能力查询先判空**：`link->as<ISender>()` 返回 `nullptr` 表示这条链路不支持单播发送，
   不要直接解引用。

## 已知限制

- 串口只在"无设备"路径上验证过；拔插、流控、高波特率需要真实硬件复验
- 自动重连运行期已启用（`SelfTest` 覆盖恢复、上限、撤销、换核、泵存活、退避），
  但只有 TCP / 串口在真实链路上跑过；UDP 的自动重连语义弱（UDP 无连接，只在致命 I/O 错误后触发）
- `TcpClientConfig` 默认构造后**必然校验失败**（`remotePort` 默认 0）；其余三份默认构造即合法
- 未做 ASan 抽查与长时间（8 小时）稳定性测试
- TCP 服务端功能完整（`sendToSession` 定向 + `sendToAll` 广播），但**慢客户端 / 高并发会话**
  未做长跑验证
- `sendToAll()` 是**快照语义**：广播发出后新接入的会话收不到这一条；需要"谁来都给"就在
  `SessionHandler` 里补发给新会话
- `TcpClientConfig::keepAliveIdleMs` 目前既无校验也无读取点（保留字段，等真实需求再实现）
