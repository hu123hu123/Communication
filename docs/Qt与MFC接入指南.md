# QTCommunication 接口与集成指南（3.0.0）

本文是宿主的**唯一接入入口**：集成步骤、四种协议的完整使用示例、Qt 页面调用示例、
MFC 接入方式与限制。

---

## 一、集成

### 1.1 交付物

| 路径 | 内容 |
|---|---|
| `Public\Include\QTCommunication\CommLink.h` | 公共头（自包含，单文件） |
| `Public\Lib\QTCommunication.lib` | 导入库（动态库方式） |
| `Public\Bin\QTCommunication.dll` | 运行时可执行模块 |
| `Public\Include\QTCommunicationCtrl\CommConfigEditors.h` | 四个传输配置页控件（Qt 专用） |
| `Public\Include\QTCommunicationCtrl\LinkOptionsEditor.h` | 公共选项区控件（Qt 专用） |
| `Public\Lib\QTCommunicationCtrl.lib` / `Public\Bin\QTCommunicationCtrl.dll` | 控件程序集 |
| `Public\Include\asio.hpp` + `Public\Include\asio\` | 依赖包（standalone Asio，header-only）——**仅"源码内嵌"方式需要** |

### 1.2 三种集成方式

| 方式 | 做法 | 适用 |
|---|---|---|
| **动态库（默认，推荐）** | 链接 `QTCommunication.lib`，`QTCommunication.dll` 与 exe 同目录（或系统 PATH） | 常规宿主 |
| **静态库** | 宿主与库同时定义 `QTCOMMUNICATION_STATIC`，链接静态版 `QTCommunication.lib` | 不希望带 dll |
| **源码内嵌** | 把 `Public\Include\QTCommunication` + `Public\Include\asio*`（依赖包）与 `src/*` 加进自己的工程，定义 `QTCOMMUNICATION_STATIC`；include 路径加 `Public\Include` | 单模块交付、需裁剪 |

依赖的系统库只有 `ws2_32.lib` / `mswsock.lib`，导入库里已带上，宿主不用手加。

```cpp
#include <QTCommunication/CommLink.h>
#pragma comment(lib, "QTCommunication.lib")
```

公共头**不出现 Qt、不出现 MFC、不出现 windows.h**（只依赖 7 个标准头），
任何框架的编译单元都可以放心包含。

### 1.3 编译选项（必须）

| 选项 | 原因 |
|---|---|
| **C++17**（`/std:c++17`） | 公共头用到 `std::variant`、`if constexpr` |
| **`/utf-8`** | 源码是 UTF-8；不加会 C4819 连带 C4430（中文注释被按 GBK 解析、切断代码） |
| **`/MD`**（与库一致） | 跨 DLL 的 `unique_ptr` 析构要求两侧同一 CRT |

### 1.4 最小验证

```cpp
#include <QTCommunication/CommLink.h>
#include <cstdio>

int main() {
    std::printf("QTCommunication %s\n", comm::version());
    const auto ports = comm::availableSerialPorts();      // 串口枚举（无串口返回空）
    std::printf("serial ports: %zu\n", ports.size());
    return 0;
}
```

---

## 二、接口总览

### 2.1 对外暴露面

对外只有两类东西：**config 结构体**与**四个分型虚接口**。内部引擎、传输核全部在 DLL 内，
不出现在公共头里。

```
配置：LinkOptions + TcpClientConfig / TcpServerConfig / UdpConfig / SerialConfig
接口：ILink（公共能力）
        ├── ITcpClient    open(TcpClientConfig)  send/sendSync
        ├── ITcpServer    open(TcpServerConfig)  sendToSession/sendToSessionSync/sendToAll（+ SessionHandler）
        ├── IUdp          open(UdpConfig)        send/sendSync + sendToEndpoint/sendToEndpointSync
        └── ISerial       open(SerialConfig)     send/sendSync
自由函数：validateOptions / validateConfig×4 / parseConfig×4 / parseLinkKind
          configureRuntime / shutdownRuntime / version / availableSerialPorts
```

每个接口由 `static create()` 工厂创建，返回 `std::unique_ptr<接口>`；析构经虚析构回到 DLL 内释放。

### 2.2 ILink 公共能力（四种传输都有）

```cpp
void  close() noexcept;                        // 幂等；未 open 时无操作
bool  isOpen() const noexcept;
ConnectionState state() const noexcept;        // Disconnected / Connecting / Connected / Disconnecting
bool  receive(ReceiveView&, int timeoutMs, std::string& error);   // 与 setDataHandler 互斥
void  setDataHandler(DataHandler);             // 异步收数据
void  clearDataHandler() noexcept;
void  setConnectHandler(ConnectHandler);       // 连接建立（首次 open + 自动重连恢复）
void  setDisconnectHandler(DisconnectHandler); // 异常断开（主动 close 不报）
void  setDispatchHook(DispatchHook);           // 回调落地线程（GUI 事件循环）
int   dispatchCallbacks(int timeoutMs, std::string& error);  // 宿主泵：在调用线程上执行回调
Endpoint localEndpoint() const;
LinkStats stats() const;
std::size_t pendingSendBytes() const noexcept;
std::size_t pendingCallbacks() const noexcept;
```

### 2.3 各接口的能力差异

| 能力 | ITcpClient | ITcpServer | IUdp | ISerial |
|---|---|---|---|---|
| `open(对应 config)` | ✓ | ✓ | ✓ | ✓ |
| `config()` 读回当前配置 | ✓ | ✓ | ✓ | ✓ |
| `send` / `sendSync` | ✓ | — | ✓ | ✓ |
| `sendToSession(connectionId)` | — | ✓ | — | — |
| `sendToAll(queued)` 广播全部会话 | — | ✓ | — | — |
| `sendToEndpoint(target)` | — | — | ✓ | — |
| `setSessionHandler`（会话接入） | — | ✓ | — | — |
| 自动重连（`options.reconnect`） | ✓ | ✓ | **不适用** | ✓ |

跨类型方法在接口上不存在（`ITcpClient` 没有 `sendToSession`），写错编译期就报错。

### 2.4 回调模型

| 回调 | 触发时机 | 线程 |
|---|---|---|
| `DataHandler` | 收到完整帧 | 默认库串行线程；有 DispatchHook 则投递到宿主 |
| `ConnectHandler` | 首次 `open()` 成功、自动重连恢复成功 | 同上 |
| `SessionHandler` | 仅 `ITcpServer`：每个客户端 accept 成功 | 同上 |
| `DisconnectHandler` | 仅**异常**断开（对端关闭 / RST / 串口拔出 / 致命 I/O） | 同上 |

三条硬约定：

1. **回调必须先于 `open()` 挂上**——open 时才把调度器交给内核，之后挂会让首帧走默认线程。
2. **User 主动 `close()` 与 `open()` 失败都不触发任何回调**（前者自己发起，后者走返回值 + error）。
3. **析构不调用 `close()`**：析构不阻塞；要立即释放端口/socket 必须显式 `close()`。

GUI 宿主用 `setDispatchHook` 把回调切到 UI 线程：

```cpp
link->setDispatchHook([this](std::function<void()> task) {
    QMetaObject::invokeMethod(this, std::move(task), Qt::QueuedConnection);   // Qt
    // MFC：::PostMessage(m_hWnd, WM_COMM_CALLBACK, 0, (LPARAM)new std::function<void()>(std::move(task)));
});
```

> **回调落在哪条线程、泵在哪一行、谁算宿主线程、`dispatchCallbacks()` 返回 -1 的三种含义**，
> 详见 `docs/状态回调边界说明.md` 第二节。要点：
>
> - **不泵也完全合法**。什么都不写，回调落在库的串行回调线程（`dispatchThreads` 默认 1，
>   全局串行、多链路互不并发），代价是回调里不能直接碰界面，访问共享数据要自己加锁。
> - `dispatchCallbacks()` 的**一次调用就是一次泵**，库不会替你自动泵；注册回调的线程只是
>   "宿主线程"（有泵的资格），并不等于回调会落到这条线程上。
> - 选型只看一条：回调里要不要碰只能在某条线程碰的对象。要 → 泵（GUI 首选 `setDispatchHook`）；
>   不要 → 不泵。
> - `close()` 会让阻塞中的泵立刻以 `NotOpen` 返回，而**断线不会让泵退出**（配了自动重连时
>   泵继续空转等待恢复）。

---

## 三、四种协议的使用示例

以下示例都是完整生命周期：创建 → 挂回调 → open → 收发 → close。

### 3.1 TCP 客户端

```cpp
#include <QTCommunication/CommLink.h>

void tcpClientDemo() {
    auto link = comm::ITcpClient::create();

    link->setDataHandler([](const comm::Endpoint& from, const std::uint8_t* data,
                            std::size_t size) {
        // from.address / from.port：对端；数据在回调期间有效
    });
    link->setConnectHandler([](const comm::Endpoint& local) {
        // 连上了（含自动重连恢复）；local.port 是实际出口端口
    });
    link->setDisconnectHandler([](const comm::Endpoint& peer, comm::ErrorCode reason,
                                  const std::string& detail) {
        // 异常断开；重连已启用时 detail 末尾带"（将自动重连）"
    });

    comm::TcpClientConfig cfg;
    cfg.options.name = "plc-1";                       // 业务别名（进日志与断开 detail）
    cfg.options.frame.mode = comm::FrameConfig::Mode::Delimiter;
    cfg.options.frame.delimiter = '\n';
    cfg.options.reconnect.enabled = true;             // 异常断开后自动重连
    cfg.options.reconnect.intervalMs = 1000;
    cfg.options.reconnect.maxIntervalMs = 30000;
    cfg.options.reconnect.maxAttempts = 0;            // 0 = 无限
    cfg.remoteHost = "192.168.1.10";
    cfg.remotePort = 502;
    cfg.connectTimeoutMs = 3000;                      // 建议 3000~8000
    cfg.tcpNoDelay = true;

    std::string error;
    if (!link->open(cfg, error)) {
        // error 形如 "ConnectTimeout: ..."；规则与 validateConfig 同源
        return;
    }

    link->send("hello", error);                        // 异步：false 只代表"没入队"
    link->sendSync("hello", 1000, error);              // 同步：等写出完成

    comm::ReceiveView view;                            // 与 setDataHandler 二选一
    if (link->receive(view, 1000, error)) {
        // view.data / view.size：借用语义，下次 receive/close 前有效
    }

    link->close();
}
```

### 3.2 TCP 服务端

```cpp
void tcpServerDemo() {
    auto server = comm::ITcpServer::create();

    server->setSessionHandler([&](const comm::Endpoint& peer) {
        // 每个客户端 accept 成功即触发（不发数据也知道）
        // peer.address / peer.port / peer.connectionId 标识会话
        std::string err;
        server->sendToSession(peer.connectionId, "welcome", err);   // 定向：只发给这个会话
    });
    server->setDataHandler([](const comm::Endpoint& from, const std::uint8_t* data,
                              std::size_t size) {
        // from.connectionId：哪个会话发来的
    });
    server->setDisconnectHandler([](const comm::Endpoint& peer, comm::ErrorCode reason,
                                    const std::string& detail) {
        // peer.connectionId != 0 → 某个会话断了；== 0 → 监听本身出错
    });

    comm::TcpServerConfig cfg;
    cfg.options.name = "gateway";
    cfg.bindHost = "0.0.0.0";
    cfg.bindPort = 9000;                 // 0 = 系统分配
    cfg.backlog = 128;
    cfg.maxSessions = 64;                // 打满后拒绝新会话

    std::string error;
    if (!server->open(cfg, error)) {
        return;
    }

    const comm::Endpoint listen = server->localEndpoint();   // bindPort=0 时从这里取实际端口

    // 广播：发给当前全部已接入会话；queued 是实际入队的会话数
    std::size_t queued = 0;
    if (!server->sendToAll("broadcast to all", queued, error)) {
        // 走到这里通常是"此刻还没有会话接入"（不是链路错误），error 会写明
    }

    // 定向发给某个会话：id 来自 SessionHandler 的 peer.connectionId
    //   或数据回调的 from.connectionId
    // server->sendToSession(peerId, "hello client", error);
    // server->sendToSessionSync(peerId, "hello client", 1000, error);

    server->close();
}
```

服务端**没有** `send()`——多对端下"面向整条链路发送"没有语义，所以它的发送面就是上面两条：
`sendToSession*(id, ...)` 定向、`sendToAll(...)` 广播。

### 3.3 UDP

UDP 有两种用法：

| 模式 | 配置 | 发送 |
|---|---|---|
| **免连接（unconnected）** | 只填 `bindHost/bindPort` | `sendToEndpoint(target, ...)` 必须带目标 |
| **已连接（connected）** | 再填 `peerHost/peerPort` | `send(...)` 直发；也可继续用 `sendToEndpoint` |

```cpp
void udpDemo() {
    auto udp = comm::IUdp::create();
    udp->setDataHandler([](const comm::Endpoint& from, const std::uint8_t* data, std::size_t size) {
        // from 是数据来源（UDP 必读）
    });

    comm::UdpConfig cfg;
    cfg.options.name = "udp-a";
    cfg.bindHost = "0.0.0.0";
    cfg.bindPort = 9001;
    cfg.peerHost = "192.168.1.20";        // 非空 = connected 模式
    cfg.peerPort = 9001;
    cfg.enableBroadcast = false;
    cfg.maxDatagram = 65507;

    std::string error;
    if (!udp->open(cfg, error)) {
        return;
    }

    udp->send("connected send", error);                    // connected 模式下可用

    comm::Endpoint target;
    target.address = "192.168.1.21";
    target.port = 9001;
    udp->sendToEndpoint(target, "direct send", error);     // 免连接模式 / 定向发送
    udp->sendToEndpointSync(target, "sync send", 1000, error);

    udp->close();
}
```

**UDP 的两个"不生效"要记住**：

- `options.frame` 恒被忽略（一个报文即一帧，强制 Raw）
- `options.reconnect` **不适用**：UDP 没有"断开"事件（ICMP 端口不可达不会驱逐链路），
  自动重连没有触发点。需要"对端不可达"感知请做应用层心跳；需要重建本地绑定（换网卡等）
  时由宿主 `close()` + 重新 `open()`。

### 3.4 串口

```cpp
void serialDemo() {
    // 可用端口列表（真实调用库导出函数；Windows 下按 QueryDosDevice 枚举）
    const std::vector<std::string> ports = comm::availableSerialPorts();

    auto port = comm::ISerial::create();
    port->setDataHandler([](const comm::Endpoint&, const std::uint8_t* data, std::size_t size) {
        // 串口没有对端概念，Endpoint 可忽略
    });
    // 串口拔出会触发异常断开（reason = DeviceLost）
    port->setDisconnectHandler([](const comm::Endpoint&, comm::ErrorCode reason,
                                  const std::string& detail) { /* ... */ });

    comm::SerialConfig cfg;
    cfg.options.name = "com3";
    cfg.portName = "COM3";                  // 支持 COM10 及以上
    cfg.baudRate = 115200;
    cfg.dataBits = 8;                       // 5~8
    cfg.parity = comm::SerialConfig::Parity::None;
    cfg.stopBits = comm::SerialConfig::StopBits::One;
    cfg.flow = comm::SerialConfig::Flow::None;
    cfg.options.frame.mode = comm::FrameConfig::Mode::Delimiter;
    cfg.options.frame.delimiter = '\n';
    cfg.options.reconnect.enabled = true;   // 串口拔出后自动重开

    std::string error;
    if (!port->open(cfg, error)) {
        // 常见：PortNotFound（端口不存在）、PortBusy（被别的程序占用）
        return;
    }

    port->send("AT\r\n", error);
    port->sendSync("AT\r\n", 1000, error);
    port->close();
}
```

---

## 四、Qt 页面调用示例

控件程序集提供**四个传输配置页**（每页自带完整参数，含公共选项区）：

| 控件类 | 头文件 | 编辑的 config |
|---|---|---|
| `TcpClientEditor` | `CommConfigEditors.h` | `TcpClientConfig` |
| `TcpServerEditor` | `CommConfigEditors.h` | `TcpServerConfig` |
| `UdpEditor` | `CommConfigEditors.h` | `UdpConfig` |
| `SerialEditor` | `CommConfigEditors.h` | `SerialConfig` |
| `LinkOptionsEditor` | `LinkOptionsEditor.h` | `LinkOptions`（公共选项区，四页各自内嵌一份） |

### 4.1 在 Designer 里用

1. 拖一个 `QWidget` 到窗体（或直接放一个 `QWidget` 占位）
2. 右键 → **提升为...（Promote to）**
3. 提升的类名填 `SerialEditor`（或另外三种），头文件填 `CommConfigEditors.h`，**勾选"全局包含"**
4. 点"添加"→"提升"

### 4.2 页面 → 对象：同一份 config，无转换

页面的 `value()` 吐出的就是对象 `open()` 接收的结构：

```cpp
// 只做串口的宿主：一个页面 + 一个对象
SerialEditor* page = new SerialEditor(this);

auto port = comm::ISerial::create();

// 回调先挂（早于 open）
port->setDispatchHook([this](std::function<void()> task) {
    QMetaObject::invokeMethod(this, std::move(task), Qt::QueuedConnection);
});
port->setDataHandler([this](const comm::Endpoint&, const std::uint8_t* data, std::size_t size) {
    logEdit->appendPlainText(QString::fromUtf8(reinterpret_cast<const char*>(data), int(size)));
});
port->setConnectHandler([this](const comm::Endpoint&) { statusLabel->setText("已连接"); });
port->setDisconnectHandler([this](const comm::Endpoint&, comm::ErrorCode reason,
                                  const std::string& detail) {
    statusLabel->setText("已断开：" + QString::fromUtf8(comm::errorCodeName(reason)));
});

// 连接：页面配置 → open
void onConnect() {
    QString reason;
    if (!page->isConfigValid(&reason)) {         // 提交前即时校验（规则来自库）
        QMessageBox::warning(this, "参数不合法", reason);
        return;
    }
    comm::SerialConfig cfg = page->value();       // 完整参数：串口字段 + options
    std::string error;
    if (!port->open(cfg, error)) {
        QMessageBox::warning(this, "打开失败",
                             QString::fromUtf8(error.data(), int(error.size())));
    }
}

// 断开
void onDisconnect() { port->close(); }
```

### 4.3 页面常用 API

```cpp
SerialEditor* page = new SerialEditor(this);   // 换成 TcpClientEditor 等，用法同构

page->setValue(cfg);              // 刷入（不发 edited）
comm::SerialConfig cfg = page->value();   // 类型与页面绑定：串口页吐 SerialConfig，
                                          // TCP 客户端页吐 TcpClientConfig，以此类推
page->setEditable(false);         // 连接中锁住
page->setOptionsVisible(false);   // 隐藏公共选项区（值仍往返，value() 照样吐出）
page->isConfigValid(&reason);     // 即时校验，reason 可直接展示
connect(page, &SerialEditor::edited, this, [] { /* 用户改了某个字段 */ });
```

四个页面同构，各自 `value()` 的类型就是对应对象 `open()` 接收的那份 config——中间没有任何
转换。UDP 页会把**分帧区**与**自动重连区**置灰并给出提示（这两项对 UDP 不生效）。

**要在一个窗口里切换传输类型**：放一个 `QTabWidget`，四页各**提升**（Promote to）为一个
Editor（`TcpClientEditor` / `TcpServerEditor` / `UdpEditor` / `SerialEditor`，头文件
`CommConfigEditors.h`，勾"全局包含"）。测试台 `MainWindow.ui` 就是完整范例：

```cpp
// 页签只决定"用哪一页的参数"，四页各自独立持有自己的 config
ui->tabs->setCurrentIndex(static_cast<int>(comm::LinkKind::TcpClient));
auto link = comm::ITcpClient::create();
std::string error;
if (!link->open(ui->tcpClientEditor->value(), error)) { /* ... */ }

// 连接期间锁页签 + 锁参数，避免"链路已建好、界面还在改"的误解
ui->tabs->tabBar()->setEnabled(false);
ui->tcpClientEditor->setEditable(false);
```

库**不提供**组合控件（没有"选择器 + 页栈"这种类）——拼装留给宿主，页签、分组、单页、
对话框都是宿主自己的界面决策。

### 4.4 运行期选传输（宿主自持 variant）

库不提供统一容器——接口是分型的，容器形态由宿主决定：

```cpp
using LinkSlot = std::variant<std::monostate,
                              std::unique_ptr<comm::ITcpClient>,
                              std::unique_ptr<comm::ITcpServer>,
                              std::unique_ptr<comm::IUdp>,
                              std::unique_ptr<comm::ISerial>>;
LinkSlot m_link;

template <typename Interface, typename Config>
bool openTyped(const Config& cfg, std::string& error) {
    using Ptr = std::unique_ptr<Interface>;
    if (!std::holds_alternative<Ptr>(m_link)) {
        m_link = Ptr{};                       // 切到目标 alternative（旧链路析构）
    }
    auto& slot = std::get<Ptr>(m_link);
    slot.reset();
    slot = Interface::create();
    Interface* link = slot.get();
    // 挂回调（DispatchHook 等）→ 再 open
    return link->open(cfg, error);
}

// 调用：openTyped<comm::ITcpClient>(page->value(), error);
// 跨类型关闭：visit + 判空后 ->close()
```

### 4.5 编码（中文必读）

- 库的字符串契约是 **UTF-8**：`QString::fromUtf8(s.data(), int(s.size()))`、`QString::toUtf8()`。
  不要用 `fromStdString` / `toLocal8Bit`。
- **数据面是透明字节**，库不解释 payload；中文显示取决于两端约定（详见测试台的编码下拉：
  自动 / UTF-8 / GB18030 / HEX）。与 NetAssist 这类默认 ANSI 的工具对测时选 GB18030。

---

## 五、MFC 接入

### 5.1 能复用什么、不能复用什么

| 项 | MFC 宿主 |
|---|---|
| 通信库（config + 四接口） | ✅ 直接用（公共头零 Qt/MFC 依赖） |
| `QTCommunicationCtrl` 的配置页（`TcpClientEditor` 等） | ❌ **不可用**（Qt Widgets 控件） |
| 配置页面 | **由 MFC 宿主自行设计**（见 5.2） |

> **明确声明**：本库**不提供 MFC 版配置页面**，也不提供 MFC 与 Qt 控件的互操作层。
> MFC 宿主需要自己用 `CDialog` / 对话框资源设计参数界面，再按字段填入对应的 config
> 结构体。config 是纯数据结构（公开成员、可 `=` 赋值），这个映射是一对一的直译，
> 不需要任何封装。原因是页面属于"宿主自己的交互风格"（MFC 用 DDX、公司有统一的界面规范），
> 硬塞一套 Qt 控件反而增加依赖与维护面。

### 5.2 MFC 自行设计页面的最小示例

资源里放三个 Edit（`IDC_EDIT_HOST` / `IDC_EDIT_PORT` / `IDC_EDIT_NAME`）与"连接"按钮：

```cpp
// 头文件
#include <QTCommunication/CommLink.h>

class CCommDlg : public CDialogEx {
    std::unique_ptr<comm::ITcpClient> m_link = comm::ITcpClient::create();
    static const UINT WM_COMM_CALLBACK = WM_APP + 1;
    afx_msg void OnBnClickedConnect();
    afx_msg LRESULT OnCommCallback(WPARAM, LPARAM);
    DECLARE_MESSAGE_MAP()
};
```

```cpp
BOOL CCommDlg::OnInitDialog() {
    CDialogEx::OnInitDialog();

    // 回调投递到窗口线程（必须先于 open）
    m_link->setDispatchHook([this](std::function<void()> task) {
        auto holder = new std::function<void()>(std::move(task));
        ::PostMessage(m_hWnd, WM_COMM_CALLBACK, 0, reinterpret_cast<LPARAM>(holder));
    });
    m_link->setDataHandler([this](const comm::Endpoint&, const std::uint8_t* data,
                                  std::size_t size) {
        // 已在 UI 线程；UTF-8 → CString
        const CString text(CA2W(std::string(reinterpret_cast<const char*>(data), size).c_str(),
                                CP_UTF8));
        m_log.AddString(text);
    });
    m_link->setDisconnectHandler([this](const comm::Endpoint&, comm::ErrorCode reason,
                                        const std::string& detail) {
        SetDlgItemText(IDC_STATUS, CString(CA2W(comm::errorCodeName(reason), CP_UTF8)));
    });
    return TRUE;
}

// 连接按钮：控件值 → config → open（页面与数据的映射就在这几行）
void CCommDlg::OnBnClickedConnect() {
    CString host, name;
    GetDlgItemText(IDC_EDIT_HOST, host);
    GetDlgItemText(IDC_EDIT_NAME, name);

    comm::TcpClientConfig cfg;
    cfg.options.name = std::string(CW2A(name, CP_UTF8));       // 全程 UTF-8
    cfg.options.reconnect.enabled = true;
    cfg.options.reconnect.intervalMs = 1000;
    cfg.remoteHost = std::string(CW2A(host, CP_UTF8));
    cfg.remotePort = static_cast<std::uint16_t>(GetDlgItemInt(IDC_EDIT_PORT));
    cfg.connectTimeoutMs = 5000;

    std::string error;
    if (!m_link->open(cfg, error)) {
        AfxMessageBox(CString(CA2W(error.c_str(), CP_UTF8)));
    }
}

// 消息处理：执行投递过来的回调
BEGIN_MESSAGE_MAP(CCommDlg, CDialogEx)
    ON_BN_CLICKED(IDC_BTN_CONNECT, &CCommDlg::OnBnClickedConnect)
    ON_MESSAGE(WM_COMM_CALLBACK, &CCommDlg::OnCommCallback)
END_MESSAGE_MAP()

LRESULT CCommDlg::OnCommCallback(WPARAM, LPARAM lParam) {
    std::unique_ptr<std::function<void()>> holder(
        reinterpret_cast<std::function<void()>*>(lParam));
    if (holder && *holder) {
        (*holder)();
    }
    return 0;
}

// 退出前：先摘回调，再 close
void CCommDlg::OnDestroy() {
    m_link->clearDataHandler();
    m_link->clearConnectHandler();
    m_link->clearDisconnectHandler();
    m_link->close();
    CDialogEx::OnDestroy();
}
```

MFC 的扩展写法：用 `DDX_Text` 把控件绑到成员变量，点击"连接"时把成员变量逐字段填进 config；
服务端页放"会话列表"用 `CListCtrl`，数据回调里按 `from.connectionId` 更新行即可
（行数据即会话状态，`SessionHandler` 负责新增行、`DisconnectHandler` 负责标灰/删除）。

### 5.3 字符串转换

`CString` ↔ `std::string` 全程 `CP_UTF8`：

```cpp
#include <atlconv.h>   // ATL 转换宏（CA2W / CW2A），MFC 工程通常已间接包含

CString s = CA2W(utf8String.c_str(), CP_UTF8);       // std::string(UTF-8) → CString
CStringA a = CW2A(cstring, CP_UTF8);                 // CString(Unicode) → UTF-8 字节
std::string utf8(a.GetString(), a.GetLength());
```

Unicode 工程里 `CString` 即 `CStringW`；**必须显式给 `CP_UTF8`**，不带时用系统 ANSI 代码页，
中文照样乱码。

---

## 六、常见问题

| 现象 | 原因 | 处理 |
|---|---|---|
| 回调里碰控件崩溃 | 没注入 `DispatchHook`，或注入晚于 `open()` | 在 `open()` **之前**注入 |
| 中文错误消息乱码 | 用了 `fromStdString` / `toLocal8Bit` | 全程 `fromUtf8` / `toUtf8` |
| C4819 + 一串 C4430 | 工程没开 `/utf-8` | 「C/C++ → 命令行 → 其他选项」加 `/utf-8` |
| `open` 返回 `ConnectTimeout` 而非 `ConnectRefused` | `connectTimeoutMs` 太小（关闭端口的 RST 可能要 ~2s） | 超时给到 3000~8000 |
| 退出时崩溃 | 回调还挂着，对象先死了 | `clearXxxHandler()` → `close()` → 再析构 |
| `receive()` 返回 `ModeConflict` | 已经设置了 `DataHandler` | 二选一，或先 `clearDataHandler()` |
| `open()` 报 `AlreadyOpen` | 同一对象已连接 | 先 `close()`；换配置要重开 |
| `options.reconnect.enabled = true` 没生效 | 只对**异常断开**生效（UDP 无此事件） | 连不上自动重试要在 `open()` 失败后自己循环 |
| 服务端不知道客户端连上 | 没挂 `SessionHandler` | `ITcpServer::setSessionHandler`，accept 即触发 |
| 服务端想推送给所有客户端 | 逐个 `sendToSession` 太麻烦 | `sendToAll(text, queued, error)`；`queued==0` 或 false 说明当时没有会话 |
| 自动重连恢复了但 UI 没更新 | 没挂 `ConnectHandler` | 重连恢复也走 `ConnectHandler` |
| `LNK2019` 找不到 2.x 的链路类符号 | 宿主还在按 2.x 的「判别联合体 + 抽象接口」写 | 3.0.0 已删那些类型，改成 `Ixxx::create()` + config |
| `dumpbin` 看不到 `QTCommunication.dll` 依赖 | 只加了 `AdditionalDependencies` 而没调任何导出函数 | 调用 `availableSerialPorts` / `validateConfig` 等才会产生导入项 |
