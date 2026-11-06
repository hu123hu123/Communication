# QTCommunication — Windows 通信组件（TCP / UDP / 串口）

面向 Qt 与 MFC 复用的通信库。三个程序集，各自独立：

| 程序集 | 产物 | 说明 |
|---|---|---|
| `QTCommunication` | `QTCommunication.dll` | 通信本体：一份 config 一条链路，四个分型虚接口（ILink 基类 + ITcpClient/ITcpServer/IUdp/ISerial） |
| `QTCommunicationCtrl` | `QTCommunicationCtrl.dll` | Qt 参数配置控件（**链接**通信库：串口枚举 + 即时校验） |
| `QTCommunicationTest` | `QTCommunicationTest.exe` | 图形化测试台 + 自动用例 + 回显服务 |

依赖方向是单向的：

```
QTCommunicationTest.exe
      │                     │
      ▼                     ▼
QTCommunication.dll ◄── QTCommunicationCtrl.dll
      │                     └── 调用 availableSerialPorts / validateConfig（两个纯查询函数）
      └── Asio（静态编进内部）、ws2_32 / mswsock
```

`QTCommunication` 不依赖任何 UI 框架（公共头里没有 Qt、没有 MFC、没有 windows.h）；
`QTCommunicationCtrl` 依赖 Qt5 Widgets，并且**链接** `QTCommunication.lib`（控件里有两个真实
调用点：串口端口枚举、配置即时校验）。**反向依赖禁止**：通信库任何时候都不 include 控件头。
页面只调无状态的纯查询函数，不持有链路对象，所以没有"谁先析构"的时序问题。

版本：**3.0.0**。相对 2.x 的变化是「分型配置模型」：那套「判别联合体 + 单一实现类」的形态
已整体删除，取而代之的是**四份分型配置 + 四个分型虚接口**——一份 config 只描述一种传输，
一个接口只提供该传输的能力（`ILink` 公共基类承载 close/receive/回调/统计等公共能力）。
内部实现（引擎、传输核）全部在 DLL 内，对外只暴露 config 结构体与接口。
迁移依据见 `docs/internal/分型配置模型设计.md` 与 `docs/internal/三元组组织与虚接口评审.md`。

## 集成

| 交付物 | 路径 |
|---|---|
| 公共头（自包含，单文件） | `Public\Include\QTCommunication\CommLink.h` |
| 导入库 | `Public\Lib\QTCommunication.lib` |
| 运行时 | `Public\Bin\QTCommunication.dll`（与 exe 同目录或系统 PATH） |
| Qt 配置页（可选） | `Public\Include\QTCommunicationCtrl\` + `Public\Bin\QTCommunicationCtrl.dll` |
| 依赖包 | `Public\Include\asio.hpp` + `Public\Include\asio\`（仅"源码内嵌"方式需要；dll/静态库方式用不到） |

```cpp
#include <QTCommunication/CommLink.h>
#pragma comment(lib, "QTCommunication.lib")
```

宿主工程必须开的三个编译选项：

| 选项 | 原因 |
|---|---|
| **C++17**（`/std:c++17`） | 公共头用 `std::variant` / `if constexpr` |
| **`/utf-8`** | 源码是 UTF-8；不加会 C4819 连带 C4430 |
| **`/MD`** | 跨 DLL 的 `unique_ptr` 析构要求两侧同一 CRT |

系统库只需 `ws2_32.lib` / `mswsock.lib`，导入库里已带上。静态库或源码内嵌方式见
[接入指南](docs/Qt与MFC接入指南.md)。

## 快速开始

```cpp
#include <cstdio>
#include <string>

#include <QTCommunication/CommLink.h>
#pragma comment(lib, "QTCommunication.lib")

int main() {
    // 1) 一份 config 自带传输字段 + 公共选项，一次给全
    comm::TcpClientConfig cfg;
    cfg.options.name = "plc-1";                                  // 业务别名（进日志与断开 detail）
    cfg.remoteHost = "192.168.1.10";
    cfg.remotePort = 502;
    cfg.connectTimeoutMs = 3000;
    cfg.options.frame.mode = comm::FrameConfig::Mode::Delimiter;  // 公共选项：分帧
    cfg.options.frame.delimiter = '\n';

    // 2) 工厂创建接口对象：unique_ptr 持有，析构经虚析构回到 DLL 内（自动释放）
    auto link = comm::ITcpClient::create();
    link->setDataHandler([](const comm::Endpoint&, const std::uint8_t* data, std::size_t size) {
        // 异步接收（与 link->receive() 二选一）
    });

    std::string error;
    if (!link->open(cfg, error)) {
        std::printf("连接失败: %s\n", error.c_str());   // error 是 UTF-8
        return 1;
    }

    link->send("hello", error);      // 异步：返回 false 只代表"没入队"
    link->sendSync("hello", 1000, error);   // 同步：等写出完成

    comm::ReceiveView view;
    if (link->receive(view, 1000, error)) {   // 与 setDataHandler 互斥
        // view.data / view.size：借用语义，下次 receive 或 close 前有效
    }

    link->close();
    return 0;
}
```

## 四份传输配置一次给全

3.0.0 里"公共选项"不再是平铺在整份配置上的字段，而是内嵌在**每一份**传输配置里的
`comm::LinkOptions`。所以拿到任意一份 config，`options` 一定齐，不需要另带一个对象：

```cpp
comm::TcpClientConfig tcp;
tcp.options.name = "tcp-a";                       // 业务别名
tcp.options.frame.mode = comm::FrameConfig::Mode::LengthPrefix;   // 分帧
tcp.options.frame.lengthFieldBytes = 2;
tcp.options.frame.maxFrameBytes = 8u * 1024 * 1024;
tcp.options.reconnect.enabled = true;             // 异常断开后自动重连
tcp.options.reconnect.intervalMs = 1000;          // 首次重试延迟
tcp.options.reconnect.maxIntervalMs = 30000;      // 退避上限
tcp.options.reconnect.maxAttempts = 0;            // 0 = 不限次数
tcp.options.maxPendingFrames = 4096;              // 入站队列上限
tcp.options.overflow = comm::LinkOptions::Overflow::DropOldest;
tcp.remoteHost = "127.0.0.1";
tcp.remotePort = 502;

comm::TcpServerConfig server;
server.options.name = "tcp-server";
server.options.reconnect.enabled = false;         // 服务端通常不需要自动重连
server.bindHost = "0.0.0.0";
server.bindPort = 9000;

comm::UdpConfig udp;
udp.options.name = "udp-a";
// 注意：options.frame 对 UDP 恒被忽略（UdpCore 强制 Raw，一个报文即一帧），
// options.reconnect 对 UDP 也不适用（无连接语义、没有断开事件，重连没有触发点）：
// 字段仍在、值照常往返，只是不生效。
udp.bindHost = "0.0.0.0";
udp.peerHost = "192.168.1.20";
udp.peerPort = 9001;

comm::SerialConfig serial;
serial.options.name = "com3";
serial.options.frame.mode = comm::FrameConfig::Mode::Delimiter;
serial.portName = "COM3";
serial.baudRate = 115200;
```

公共选项的校验与文本解析也是分型的，规则只有一份来源：

```cpp
std::string error;
if (!comm::validateConfig(tcp, error)) { /* error 指出第一处不合法 */ }
if (!comm::validateOptions(tcp.options, error)) { /* 只校验公共项 */ }

comm::TcpClientConfig parsed;
if (comm::parseConfig("remote=127.0.0.1:502;timeout=3000;reconnect=true", parsed, error)) {
    // 解析 + 校验都通过；出现不属于本类型的键（比如给 TCP 写 baud=9600）会直接失败
}
comm::LinkKind kind = comm::LinkKind::TcpClient;
comm::parseLinkKind("kind=udp;bind=0.0.0.0:9001", kind, error);   // 只读 kind=
```

## 接口一览：四个分型接口的能力矩阵

一个接口一条链路，**跨类型的方法在接口上不存在**（`ITcpClient` 没有 `sendToSession`——想调直接编不过；`ILink*` 基类指针只有公共能力）。

| 接口 | 工厂 | open(config) | 专属发送面 |
|---|---|---|---|
| `ITcpClient` | `ITcpClient::create()` | `TcpClientConfig` | `send` / `sendSync` |
| `ITcpServer` | `ITcpServer::create()` | `TcpServerConfig` | `sendToSession` / `sendToSessionSync` / `sendToAll`（广播） |
| `IUdp` | `IUdp::create()` | `UdpConfig` | `send` / `sendSync` / `sendToEndpoint` / `sendToEndpointSync` |
| `ISerial` | `ISerial::create()` | `SerialConfig` | `send` / `sendSync` |

| 能力 | `ITcpClient` | `ITcpServer` | `IUdp` | `ISerial` |
|---|:--:|:--:|:--:|:--:|
| `open(对应类型 config, error)` | ✓ | ✓ | ✓ | ✓ |
| `config()` 读回生效配置 | ✓ | ✓ | ✓ | ✓ |
| `send()` / `sendSync()` | ✓ | — | ✓ | ✓ |
| `sendToEndpoint()` / `sendToEndpointSync()` | — | — | ✓ | — |
| `sendToSession()` / `sendToSessionSync()` / `sendToAll()` | — | ✓ | — | — |
| `receive(view, timeoutMs, error)` | ✓ | ✓ | ✓ | ✓ |
| `setDataHandler()` / `clearDataHandler()` | ✓ | ✓ | ✓ | ✓ |
| `setConnectHandler()` / `clearConnectHandler()` | ✓ | ✓ | ✓ | ✓ |
| `setSessionHandler()` / `clearSessionHandler()` | — | ✓ | — | — |
| `setDisconnectHandler()` / `clearDisconnectHandler()` | ✓ | ✓ | ✓ | ✓ |
| `setDispatchHook()` / `clearDispatchHook()` | ✓ | ✓ | ✓ | ✓ |
| `dispatchCallbacks()` / `pendingCallbacks()` | ✓ | ✓ | ✓ | ✓ |
| `close()` / `isOpen()` / `state()` | ✓ | ✓ | ✓ | ✓ |
| `localEndpoint()` / `pendingSendBytes()` / `stats()` | ✓ | ✓ | ✓ | ✓ |

签名细节（只列 `ITcpClient`，其余接口同构）：

| 需求 | 方法 |
|---|---|
| 建链 | `bool open(const TcpClientConfig&, std::string& error)` |
| 异步发送 | `bool send(const std::uint8_t*, std::size_t, std::string&)` / `bool send(const std::string&, std::string&)` |
| 同步发送 | `bool sendSync(const std::uint8_t*, std::size_t, int timeoutMs, std::size_t& written, std::string&)` / `bool sendSync(const std::string&, int timeoutMs, std::string&)` |
| 同步接收 | `bool receive(ReceiveView&, int timeoutMs, std::string&)` |
| 连接建立回调 | `setConnectHandler(fn)`（首次 `open()` 成功、以及**自动重连恢复**成功时各触发一次，带回本地端点） |
| 会话接入回调 | `setSessionHandler(fn)`（仅 `ITcpServer`：每个客户端 accept 成功即触发，`peer.connectionId` 标识会话；客户端连上不发数据也能知道） |
| 异常断开回调 | `setDisconnectHandler(fn)`（**仅**异常断开；主动 `close()` 与 `open()` 失败都不触发） |
| 回调落地线程 | 默认库串行回调线程（免锁）；`dispatchCallbacks()` **一次调用即一次泵**，回调落到调用它的那条线程（库不会自动泵；语义见 `docs/状态回调边界说明.md`）；`setDispatchHook(fn)`（GUI 事件循环） |
| 排障 | `localEndpoint()` / `stats()` / `pendingSendBytes()` / `config()` |

`TcpServer` 的发送有两种目标：

- **定向**（带会话号 `std::uint32_t connectionId`，来自 `SessionHandler` 的 `peer.connectionId`
  或数据回调的 `from.connectionId`）：`sendToSession(id, data, size, error)` /
  `sendToSession(id, text, error)` / `sendToSessionSync(id, data, size, timeoutMs, written, error)` /
  `sendToSessionSync(id, text, timeoutMs, error)`
- **广播**（发给当前全部已接入会话）：`sendToAll(data, size, queued, error)` /
  `sendToAll(text, queued, error)`——`queued` 输出实际入队的会话数；会话快照取自家调用时刻，
  之后新接入的会话收不到本次广播；一个会话都没有时返回 `false` 且 error 指明原因。

`IUdp` 的定向发送：`sendToEndpoint(target, data, size, error)` /
`sendToEndpoint(target, text, error)` / `sendToEndpointSync(target, data, size, timeoutMs, written, error)`。

## 运行期选传输

界面上让用户选"TCP / UDP / 串口"是真实需求。3.0.0 的接口是分型的（每个接口只有自己的
open），统一容器由**宿主自持**——测试台 `MainWindow` 演示的标准写法：

```cpp
// 宿主自持的槽位（库不提供这个别名，名字随意；测试台里就叫 LinkSlot）
using LinkSlot = std::variant<std::monostate,
                             std::unique_ptr<comm::ITcpClient>,
                             std::unique_ptr<comm::ITcpServer>,
                             std::unique_ptr<comm::IUdp>,
                             std::unique_ptr<comm::ISerial>>;
LinkSlot m_link;                       // monostate = 尚未选类型

// 选 TCP 时：工厂创建 → 挂回调 → open（回调必须早于 open，见下文 DispatchHook）
std::get<std::unique_ptr<comm::ITcpClient>>(m_link) = comm::ITcpClient::create();
auto* link = std::get<std::unique_ptr<comm::ITcpClient>>(m_link).get();
link->setDispatchHook(...);
if (!link->open(tcpCfg, error)) { /* ... */ }

// 跨类型读状态 / 关闭：visit + 判空
std::visit([&](auto& slot) {
    using T = std::decay_t<decltype(slot)>;
    if constexpr (!std::is_same_v<T, std::monostate>) {
        if (slot) slot->close();
    }
}, m_link);
```

把这段写进库里的诱惑很大，但统一容器需要知道"所有可能的接口"——而接口是分型的，
容器形态会随接口增减而变；留在宿主侧，宿主只装自己关心的那几个接口，更稳。

## 四种协议的连接方式

快速开始演示了 TCP 客户端。其余三种只是"换接口 + 换 config"，回调方式完全一致
（完整示例见 [接入指南](docs/Qt与MFC接入指南.md) 第三章）。

**TCP 服务端**（多会话：定向发送带 `connectionId`，群发用 `sendToAll`）

```cpp
auto server = comm::ITcpServer::create();

std::string error;
server->setSessionHandler([&](const comm::Endpoint& peer) {
    // 每个客户端 accept 成功即触发；peer.connectionId 就是定向发送要的那个 id
    std::string err;
    server->sendToSession(peer.connectionId, "welcome", err);   // 只发给刚接入的这个
});
server->setDataHandler([](const comm::Endpoint& from, const std::uint8_t* d, std::size_t n) {
    // from.connectionId：哪个会话发来的（要回谁就用它 sendToSession）
});

comm::TcpServerConfig cfg;
cfg.bindHost = "0.0.0.0";
cfg.bindPort = 9000;
cfg.maxSessions = 64;

if (server->open(cfg, error)) {
    std::size_t queued = 0;
    server->sendToAll("hello all", queued, error);  // 广播：当前有几个会话就入队几份
    // 返回 false 说明当时一个会话都没有（不是链路错误），error 会写明原因
}
```

> 服务端**没有** `send()`：多对端下"面向整条链路发送"没有语义。要发给某一个用
> `sendToSession(id, ...)`（id 从 `SessionHandler` 或数据回调的 `from.connectionId` 拿），
> 要群发用 `sendToAll(...)`。

**UDP**（免连接 / connected 两种模式）

```cpp
auto udp = comm::IUdp::create();

comm::UdpConfig cfg;
cfg.bindPort = 9001;
cfg.peerHost = "192.168.1.20";      // 非空 = connected 模式，send() 可直发
cfg.peerPort = 9001;

std::string error;
if (udp->open(cfg, error)) {
    udp->send("connected", error);
    comm::Endpoint target{"192.168.1.21", 9001, 0};
    udp->sendToEndpoint(target, "unconnected", error);   // 免连接时用这个
}
```

> UDP 的 `options.frame` 恒被忽略（一个报文即一帧），`options.reconnect` 也不适用
> （无连接语义、没有断开事件）。对端可达性请用应用层心跳。

**串口**

```cpp
const auto ports = comm::availableSerialPorts();    // 真实枚举（无串口返回空）

auto port = comm::ISerial::create();
comm::SerialConfig cfg;
cfg.portName = "COM3";
cfg.baudRate = 115200;
cfg.options.reconnect.enabled = true;               // 拔出后自动重开

std::string error;
if (port->open(cfg, error)) {
    port->send("AT\r\n", error);
}
// 失败常见：PortNotFound（端口不存在）/ PortBusy（被别的程序占用）
```

## 配置页面（Qt 控件）

控件程序集提供四个传输配置页，**每页自带完整参数（含公共选项区）**，页面读出的
`value()` 就是对象 `open()` 接收的那份 config——同一份结构，无转换：

```cpp
SerialEditor* page = new SerialEditor(this);        // Designer 提升为 SerialEditor

comm::SerialConfig cfg = page->value();             // 完整参数：串口字段 + options
if (page->isConfigValid(&reason)) {                 // 提交前即时校验（规则来自库）
    port->open(cfg, error);
}
page->setEditable(false);                           // 连接中锁住
page->setOptionsVisible(false);                     // 隐藏公共选项区（值仍往返）
connect(page, &SerialEditor::edited, this, [] { /* 用户改了某个字段 */ });
```

| 控件 | 头文件 | 编辑的 config |
|---|---|---|
| `TcpClientEditor` / `TcpServerEditor` / `UdpEditor` / `SerialEditor` | `CommConfigEditors.h` | 对应的四份分型 config |
| `LinkOptionsEditor` | `LinkOptionsEditor.h` | `LinkOptions`（四页各自内嵌一份） |

> **MFC 宿主：页面需自行设计。** 本库不提供 MFC 版配置页，也不提供 Qt/MFC 控件互操作层。
> MFC 用 `CDialog` 自己画参数界面，按下表把控件值逐字段填进 config 即可（config 是纯数据，
> 可直接赋值，不需要封装）；通信库本身在 MFC 下完全可用（公共头零 Qt/MFC 依赖）。
> 完整示例见 [接入指南](docs/Qt与MFC接入指南.md) 第五章。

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
| `Public\Include\QTCommunication\` | **1 个头** `CommLink.h`（自包含，517 行，只依赖 7 个标准头） | xcopy 自 `QTCommunication\include` |
| `Public\Include\QTCommunicationCtrl\` | **2 个头** `CommConfigEditors.h` / `LinkOptionsEditor.h`（没有任何组合控件：测试台用 widget 提升自己拼页面） | xcopy 自 `QTCommunicationCtrl` |
| `Public\Include\asio.hpp` + `Public\Include\asio\` | 依赖包（header-only，7.5 MB）——宿主"源码内嵌"集成时需要 | xcopy 自 `third_party\asio\include` |

> **依赖包约定**：新增第三方依赖放 `third_party\<name>\`，并在
> `QTCommunication.vcxproj` 的生成后事件里同步到 `Public\Include\`——对外交付**只从
> `Public\Include` 拿依赖**（宿主源码内嵌时 include 路径只需加 `Public\Include` 这一条）。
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

只想单独编通信库，就在 VS 里只生成 `QTCommunication` 工程，或：

```bat
msbuild QTCommunication/QTCommunication.vcxproj /p:Configuration=Release /p:Platform=x64
```

## 测试

```bat
cd bin
QTCommunicationTest.exe --selftest        :: 401 条断言，返回码 0 = 全过
QTCommunicationTest.exe --loopback        :: 当前进程当回显服务器（TCP 19001 / UDP 19002）
QTCommunicationTest.exe                   :: 图形界面（双击不弹控制台）
```

> 测试台是 **Windows 子系统**（双击不弹黑框）。带参数运行时它会附着到当前控制台，
> 所以在 cmd 里取退出码要用 `start /wait QTCommunicationTest.exe --selftest`；
> 直接把输出重定向到文件（`--selftest > log.txt`）同样有效。

`--selftest` 覆盖：

- 接口语义：未 open 就发/收、`close` 幂等、非法配置、`parseConfig` / `parseLinkKind`、跨类型键被拒
- 分型校验边界：四份 `validateConfig` + `validateOptions` 的可构造非法值与默认值
- TCP：同步收发、异步接收、`sendSync`、**8 线程 × 200 条发送保序逐帧校验**、接收超时精度、连接拒绝
- UDP：收发、connected 模式同步发送、**ICMP 复位不断链**
- 串口：无设备时的错误映射（`PortNotFound` / `PortBusy`）、可用端口枚举
- 多实例并存：2 客户端 + 1 服务端 + 1 UDP 互不干扰、会话 id 不串线、单实例故障隔离
- 自动重连六组：踢断后恢复、`maxAttempts` 上限、等待期 `close()` 撤销、等待期宿主 `open()` 换核、
  泵模式存活、退避序列（±50% 容差）
- 会话统计：`serverSessionsCurrent` / `serverSessionsAccepted` 的增删与归零
- 健壮性：回调抛异常被隔离并计数、`close()` 后同类型重开
- 控件：四页各自的 config 往返、页间隔离、`setOptionsVisible` 不丢值、`setEditable`
- 运行期选型：宿主自持 `std::variant<std::unique_ptr<分型接口>...>`（库不再提供统一容器，测试台 MainWindow 演示标准写法）
- **`DispatchHook` 实测回调线程 == UI 线程**
- 主窗口可构建并显示

## 文档

`docs/` 放**对外交付**的文档（随版本更新，可直接给宿主看）；
`docs/internal/` 放**设计过程档案**（决策依据与历史，内部留存，不随交付发布）。

使用方文档（`docs/`，集成 / 使用前必读）：

| 文档 | 内容 |
|---|---|
| [`docs/Qt与MFC接入指南.md`](docs/Qt与MFC接入指南.md) | **接入入口**：集成方式、四种协议完整示例、Qt 页面调用示例、MFC 接入（页面需自行设计） |
| [`docs/通信模块设计说明.md`](docs/通信模块设计说明.md) | 对外接口形态、内部分层、线程模型、发送/接收路径、分帧语义 |
| [`docs/状态回调边界说明.md`](docs/状态回调边界说明.md) | 四类回调（数据 / 连接 / 会话 / 断开）、**回调落地线程三选一 + 泵/不泵选型对比**（泵在哪一行、谁算宿主线程、`-1` 的退出条件、误用清单）、上报白名单与不上报清单 |
| [`docs/参数配置控件说明.md`](docs/参数配置控件说明.md) | Qt 配置页的 API、校验与部署依赖 |

设计过程档案（`docs/internal/`，内部留存，不上传、不随交付）：

| 文档 | 内容 |
|---|---|
| [`docs/internal/分型配置模型设计.md`](docs/internal/分型配置模型设计.md) | 分型模型的完整设计（含附录：实施偏离、评审决议） |
| [`docs/internal/三元组组织与虚接口评审.md`](docs/internal/三元组组织与虚接口评审.md) | 三元组组织、虚接口、组合壳归属的评审记录 |
| [`docs/internal/system_design.md`](docs/internal/system_design.md) / [`docs/internal/增量设计-2026-11-03.md`](docs/internal/增量设计-2026-11-03.md) | 2.x 时代的设计与增量记录（历史） |
| [`docs/internal/抽象接口工厂适用性评估.md`](docs/internal/抽象接口工厂适用性评估.md) / [`docs/internal/参数配置面板精简评估.md`](docs/internal/参数配置面板精简评估.md) | 历史技术评估（结论已被 3.0.0 部分推翻，文内有横幅） |

## 目录

```
QTCommunication/              通信库（dll）
  include/QTCommunication/   对外只有 1 个头，自包含（7 个标准头，零框架依赖）
    CommLink.h               导出宏 + 基础类型 + 分型配置 + 校验解析 + 分型虚接口 + 运行时
  src/                        内部实现（不发布）
    CoreConfig.h / .cpp       内核配置聚合：toCore() / validateCore()
    LinkImpl.cpp              四接口的实现类（DLL 内部，不导出）
    CommConfig.cpp            validateOptions / validateConfig×4 / parseConfig×4 / parseLinkKind
    LinkCore.h / .cpp         状态机 + 收发队列 + 回调派发（内部基类）
    TcpCore / UdpCore / SerialCore        四种传输的句柄层
    CommRuntime.cpp / SerialEnum.cpp      运行时函数 / 串口枚举
    AsioRuntime / ErrorMap / FrameDecoder Asio 线程池 / 错误映射 / 分帧
QTCommunicationCtrl/          Qt 参数配置控件（dll，8 个 .ui）
  CommConfigEditors           四个传输配置页 + 分帧/重连/队列子块（三元组的"页面"层）
  LinkOptionsEditor           公共选项区（每页内嵌一个：名称/分帧/重连/队列）
QTCommunicationTest/          测试台（exe，界面 + 用例 + 回显）
  MainWindow.ui               左栏 QTabWidget + 四个提升的 Editor（一页一种传输）
third_party/asio/             standalone Asio 1.38.2（纯头文件，7.5 MB）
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

## 已知限制

- 串口只在"无设备"路径上验证过；拔插、流控、高波特率需要真实硬件复验
- 自动重连**运行期已启用**（`SelfTest` 有六组用例覆盖恢复、上限、撤销、换核、泵存活、退避），
  但只有 TCP / 串口在真实链路上跑过；UDP 的自动重连语义弱（UDP 无连接，只在致命 I/O 错误后触发）
- `TcpClientConfig() / TcpServerConfig() / UdpConfig() / SerialConfig()` 默认构造后
  `TcpClientConfig` **必然校验失败**（`remotePort` 默认 0，与 2.3.0 的整份配置默认值一致）；
  其余三份默认构造即合法
- 未做 ASan 抽查与长时间（8 小时）稳定性测试
- TCP 服务端功能完整（`sendToSession` 定向 + `sendToAll` 广播，测试台可直接开服务端页验证），
  但**慢客户端 / 高并发会话**（数百条同时在线、对端不读导致发送队列堆积）未做长跑验证
- `sendToAll()` 是**快照语义**：广播发出后新接入的会话收不到这一条；需要"谁来都给"就在
  `SessionHandler` 里补发给新会话
- `TcpClientConfig::keepAliveIdleMs` 目前既无校验也无读取点（保留字段，等真实需求再实现）
