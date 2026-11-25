# QTCommunication 接口与集成指南（4.0.0）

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
| `Public\Include\QTCommunicationCtrl\LinkEditorFactory.h` | 页面契约 + 页面工厂（Qt 专用） |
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
| **C++17**（`/std:c++17`） | 公共头用到 `[[maybe_unused]]` 等 C++17 特性 |
| **`/utf-8`** | 源码是 UTF-8；不加会 C4819 连带 C4430（中文注释被按 GBK 解析、切断代码） |
| **`/MD`**（与库一致） | 跨 DLL 的 `unique_ptr` 析构与 `LinkParams` 内部容器要求两侧同一 CRT |
| **`/GR`**（RTTI，默认开） | `link->as<ISender>()` 的能力查询依赖它 |

### 1.4 最小验证

```cpp
#include <QTCommunication/CommLink.h>
#include <cstdio>

int main() {
    std::printf("QTCommunication %s\n", comm::version());
    std::printf("available links: %zu\n", comm::LinkFactory::availableTypes().size());
    std::printf("serial ports: %zu\n", comm::availableSerialPorts().size());
    return 0;
}
```

---

## 二、接口总览

### 2.1 对外暴露面

对外只有四类东西：**一个基类**、**四个能力接口**、**参数载体**、**一个工厂**。
内部引擎、传输核全部在 DLL 内，不出现在公共头里。

```
参数：LinkParams（键值）  ＋  强类型视图（LinkOptions / TcpClientConfig / TcpServerConfig / UdpConfig / SerialConfig）
接口：ILink（唯一基类，7 个纯虚）
        ├── 能力 ISender          send / sendSync
        ├── 能力 IEndpointSender  sendToEndpoint / sendToEndpointSync
        ├── 能力 ISessionSender   sendToSession / sendToSessionSync
        └── 能力 IBroadcaster     sendToAll
工厂：LinkFactory::create(typeId) / hasType() / availableTypes()
自由函数：toParams / fromParams×4 / validateOptions / validateConfig×4 / parseConfig×4
          parseLinkKind / configureRuntime / shutdownRuntime / version / availableSerialPorts
```

链路对象一律经 `LinkFactory::create()` 创建，返回 `std::unique_ptr<ILink>`；
析构经虚析构回到 DLL 内释放。

### 2.2 ILink 公共能力（所有链路都有）

**必须实现的 7 个纯虚：**

```cpp
const char* typeId() const noexcept;                              // "tcp-client" / "can" / ...
bool  open(const LinkParams& params, std::string& error);
void  close() noexcept;                                           // 幂等；未 open 时无操作
bool  isOpen() const noexcept;
ConnectionState state() const noexcept;                           // Disconnected / Connecting / Connected / Disconnecting
bool  receive(ReceiveView&, int timeoutMs, std::string& error);   // 与 setDataHandler 互斥
LinkParams params() const;                                        // 当前参数（未 open 时为默认值）
```

**有默认实现的部分：**

```cpp
void  setDataHandler(DataHandler);             // 异步收数据
void  clearDataHandler() noexcept;
void  setConnectHandler(ConnectHandler);       // 连接建立（首次 open + 自动重连恢复）
void  setDisconnectHandler(DisconnectHandler); // 异常断开（主动 close 不报）
void  setSessionHandler(SessionHandler);       // 会话接入（服务端能力，其余链路永不触发）
void  setDispatchHook(DispatchHook);           // 回调落地线程（GUI 事件循环）
int   dispatchCallbacks(int timeoutMs, std::string& error);  // 宿主泵：在调用线程上执行回调
Endpoint localEndpoint() const;
LinkStats stats() const;
std::size_t pendingSendBytes() const noexcept;
std::size_t pendingCallbacks() const noexcept;

template <class T> T* as() noexcept;           // 能力查询，拿不到返回 nullptr
```

### 2.3 能力矩阵

| 能力 | tcp-client | tcp-server | udp | serial |
|---|---|---|---|---|
| `ILink`（生命周期 / 收 / 回调 / 统计） | ✓ | ✓ | ✓ | ✓ |
| `ISender`：`send` / `sendSync` | ✓ | — | ✓ | ✓ |
| `IEndpointSender`：`sendToEndpoint*` | — | — | ✓ | — |
| `ISessionSender`：`sendToSession*` | — | ✓ | — | — |
| `IBroadcaster`：`sendToAll` | — | ✓ | — | — |
| 自动重连（`options.reconnect`） | ✓ | ✓ | **不适用** | ✓ |

服务端没有 `ISender`：它有多个对端，"面向整条链路单播"没有语义。

宿主拿不到某能力时 `as<T>()` 返回 `nullptr`——这是运行期判断，**必须先判空**：

```cpp
if (comm::ISender* sender = link->as<comm::ISender>()) {
    sender->send(payload, size, error);
} else {
    // 这条链路不支持单播发送
}
```

### 2.4 回调模型

| 回调 | 触发时机 | 线程 |
|---|---|---|
| `DataHandler` | 收到完整帧 | 默认库串行线程；有 DispatchHook 则投递到宿主 |
| `ConnectHandler` | 首次 `open()` 成功、自动重连恢复成功 | 同上 |
| `SessionHandler` | 服务端：每个客户端 accept 成功 | 同上 |
| `DisconnectHandler` | 仅**异常**断开（对端关闭 / RST / 串口拔出 / 致命 I/O） | 同上 |

三条硬约定：

1. **回调必须先于 `open()` 挂上**——open 时才把调度器交给内核，之后挂会让首帧走默认线程。
2. **用户主动 `close()` 与 `open()` 失败都不触发任何回调**（前者自己发起，后者走返回值 + error）。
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
> - `dispatchCallbacks()` 的**一次调用就是一次泵**，库不会替你自动泵。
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

std::string error;

// 1) 造对象（返回唯一基类指针）
std::unique_ptr<comm::ILink> link = comm::LinkFactory::create("tcp-client", error);
if (!link) {
    // 只有 typeId 拼错才会走到这里
}

// 2) 先挂回调，再 open
link->setDispatchHook([this](std::function<void()> task) {
    QMetaObject::invokeMethod(this, std::move(task), Qt::QueuedConnection);
});
link->setDataHandler([this](const comm::Endpoint& from, const std::uint8_t* data,
                            std::size_t size) {
    // 已在 UI 线程
});
link->setConnectHandler([this](const comm::Endpoint& local) { /* 连上了（含重连恢复） */ });
link->setDisconnectHandler([this](const comm::Endpoint& peer, comm::ErrorCode reason,
                                  const std::string& detail) {
    // 仅异常断开
});

// 3) 配置 + open
comm::TcpClientConfig cfg;
cfg.options.name = "plc-1";
cfg.remoteHost = "192.168.1.10";
cfg.remotePort = 502;
cfg.connectTimeoutMs = 3000;
cfg.options.frame.mode = comm::FrameConfig::Mode::Delimiter;
cfg.options.frame.delimiter = '\n';
cfg.options.reconnect.enabled = true;

if (!link->open(comm::toParams(cfg), error)) {
    // error: ConnectRefused / ConnectTimeout / DnsResolveFailed / InvalidArgument ...
}

// 4) 发送（能力查询）
if (comm::ISender* sender = link->as<comm::ISender>()) {
    sender->send(std::string("hello\n"), error);                      // 异步入队
    std::size_t written = 0;
    sender->sendSync(std::string("hello\n"), 1000, written, error);   // 同步
}

// 5) 读回当前配置 / 统计
const comm::TcpClientConfig live = comm::paramsAs<comm::TcpClientConfig>(link->params());
const comm::LinkStats stats = link->stats();

link->close();
```

### 3.2 TCP 服务端

```cpp
std::string error;
std::unique_ptr<comm::ILink> server = comm::LinkFactory::create("tcp-server", error);

server->setSessionHandler([this](const comm::Endpoint& peer) {
    // 每个客户端 accept 成功触发一次；peer.connectionId 标识会话
});
server->setDataHandler([this](const comm::Endpoint& from, const std::uint8_t* data,
                              std::size_t size) {
    // from.connectionId 标识数据来自哪个会话
});

comm::TcpServerConfig cfg;
cfg.options.name = "server-1";
cfg.bindHost = "0.0.0.0";
cfg.bindPort = 9001;          // 0 = 系统分配，实际端口用 localEndpoint() 取
cfg.backlog = 128;
cfg.maxSessions = 64;
cfg.options.frame.mode = comm::FrameConfig::Mode::Delimiter;

if (!server->open(comm::toParams(cfg), error)) { /* AddressInUse / InvalidArgument ... */ }

const std::uint16_t actualPort = server->localEndpoint().port;

// 定向发送（按会话）
if (comm::ISessionSender* session = server->as<comm::ISessionSender>()) {
    session->sendToSession(connectionId, std::string("pong\n"), error);
    std::size_t written = 0;
    session->sendToSessionSync(connectionId, std::string("pong\n"), 2000, written, error);
}

// 广播（快照语义）
if (comm::IBroadcaster* broadcaster = server->as<comm::IBroadcaster>()) {
    std::size_t queued = 0;
    broadcaster->sendToAll(std::string("notify\n"), queued, error);   // queued = 入队的会话数
}

server->close();
```

### 3.3 UDP

```cpp
std::string error;
std::unique_ptr<comm::ILink> link = comm::LinkFactory::create("udp", error);

comm::UdpConfig cfg;
cfg.bindHost = "0.0.0.0";
cfg.bindPort = 9002;
cfg.peerHost = "192.168.1.20";   // 非空 = connected 模式，send() 直发
cfg.peerPort = 9001;
cfg.enableBroadcast = false;
cfg.maxDatagram = 65507;

if (!link->open(comm::toParams(cfg), error)) { /* PortBusy / AccessDenied ... */ }

if (comm::ISender* sender = link->as<comm::ISender>()) {
    sender->send(std::string("hello"), error);      // 发给 peerHost:peerPort
}

// 免连接定向发送（peerHost 为空时用这个）
if (comm::IEndpointSender* endpointSender = link->as<comm::IEndpointSender>()) {
    comm::Endpoint target;
    target.address = "192.168.1.30";
    target.port = 9003;
    endpointSender->sendToEndpoint(target, std::string("hello"), error);
}

// 收：from 带来源地址（UDP 必读）
comm::ReceiveView view;
if (link->receive(view, 1000, error)) {
    const comm::Endpoint from = view.from;
}

link->close();
```

注意：UDP 的分帧恒为 `Raw`（一个报文一帧，`options.frame` 设置会被忽略）；
UDP 无连接语义，`options.reconnect` 不适用。

### 3.4 串口

```cpp
std::string error;
std::unique_ptr<comm::ILink> link = comm::LinkFactory::create("serial", error);

comm::SerialConfig cfg;
cfg.options.name = "scanner";
cfg.portName = "COM3";
cfg.baudRate = 115200;
cfg.dataBits = 8;
cfg.parity = comm::SerialConfig::Parity::None;
cfg.stopBits = comm::SerialConfig::StopBits::One;
cfg.flow = comm::SerialConfig::Flow::None;

if (!link->open(comm::toParams(cfg), error)) {
    // PortNotFound / PortBusy / AccessDenied
}

if (comm::ISender* sender = link->as<comm::ISender>()) {
    sender->send(std::string("TRIGGER\r\n"), error);
}

link->close();
```

可用端口枚举：

```cpp
for (const std::string& port : comm::availableSerialPorts()) {
    combo->addItem(QString::fromStdString(port));
}
```

---

## 四、Qt 页面调用示例

### 4.1 在 Designer 里用

- 提升为 `TcpClientEditor` / `TcpServerEditor` / `UdpEditor` / `SerialEditor`，
  头文件 `CommConfigEditors.h`，勾"全局包含"
- 只要公共选项区：提升为 `LinkOptionsEditor`，头文件 `LinkOptionsEditor.h`

四个传输页是同构的，末尾都内嵌一个 `LinkOptionsEditor`（名称 / 分帧 / 重连 / 队列）。

### 4.2 页面 → 对象：键值参数直通

页面与链路之间只有 `comm::LinkParams` 一种数据，没有类型转换，也不需要页面认识链路：

```cpp
#include "CommConfigEditors.h"

SerialEditor* editor = new SerialEditor(this);
layout->addWidget(editor);

// 页面 → 参数 → open
std::string error;
std::unique_ptr<comm::ILink> link = comm::LinkFactory::create("serial", error);
if (link->open(editor->params(), error)) {
    // 打开成功
}

// 参数 → 页面（例如从工程文件恢复）
link->close();
editor->setParams(link->params());
```

页面原来的强类型接口仍然保留，内部就是这两个方法的包装：

```cpp
comm::SerialConfig cfg = editor->value();   // 等价于 paramsAs<SerialConfig>(editor->params())
editor->setValue(cfg);                      // 等价于 setParams(toParams(cfg))
```

### 4.3 页面常用 API

| 方法 | 说明 |
|---|---|
| `QWidget* widget()` | 页面本体，宿主 addWidget 用 |
| `void setParams(const comm::LinkParams&)` | 参数 → 页面 |
| `comm::LinkParams params() const` | 页面 → 参数，可直接喂 `ILink::open()` |
| `bool isConfigValid(QString* reason = nullptr) const` | 即时校验（内部调 `comm::validateConfig`） |
| `void setEditable(bool)` | 整页只读 |
| `void setOptionsVisible(bool)` | 公共选项区是否露出（隐藏后值照常往返） |
| `void edited()` | 用户改动任意字段后发出（`setParams` 不触发） |
| `void setValue(const comm::TcpClientConfig&)` 等 ×4 | 强类型便捷入口 |
| `comm::TcpClientConfig value() const` 等 ×4 | 强类型便捷出口 |

### 4.4 运行期选传输（按 typeId 取页面）

4.0.0 不需要 `std::variant`：链路只有一个基类指针，页面由工厂按同一个 `typeId` 取。

```cpp
#include "LinkEditorFactory.h"

// 界面下拉框：链路类型与页面类型来自同一份注册表
for (const comm::LinkTypeInfo& info : comm::LinkFactory::availableTypes()) {
    combo->addItem(QString::fromUtf8(info.displayName.data(), int(info.displayName.size())),
                   QString::fromStdString(info.id));
}

// 用户切换类型
const QString typeId = combo->currentData().toString();
std::string error;
std::unique_ptr<comm::ILink> link = comm::LinkFactory::create(typeId.toStdString(), error);

ILinkEditor* editor = LinkEditorFactory::create(typeId, this);
if (editor != nullptr) {
    editor->setParams(link->params());     // 回填该类型的默认/现有参数
    pageLayout->addWidget(editor->widget());
}

// 提交
QString reason;
if (!editor->isConfigValid(&reason)) {
    QMessageBox::warning(this, QStringLiteral("参数不对"), reason);
} else if (!link->open(editor->params(), error)) {
    // 打开失败
}
```

只要"一种传输一个固定页面"（例如只做串口），直接 `new SerialEditor` 即可，不必走工厂。

### 4.5 编码（中文必读）

接口里所有 `std::string` 都是 **UTF-8**。Qt5 侧必须用长度明确的转换：

```cpp
QString s = QString::fromUtf8(text.data(), static_cast<int>(text.size()));   // 对
QString bad = QString::fromStdString(text);                                  // 错：按 Latin-1 解释
std::string back = s.toUtf8().toStdString();                                 // 对
```

---

## 五、MFC 接入

### 5.1 能复用什么、不能复用什么

| 项 | MFC 宿主 |
|---|---|
| 通信库（`ILink` + 能力接口 + 参数结构） | ✅ 直接用（公共头零 Qt/MFC 依赖） |
| `QTCommunicationCtrl` 的配置页 | ❌ **不可用**（Qt Widgets 控件） |
| 配置页面 | **由 MFC 宿主自行设计**（见 5.2） |

> **明确声明**：本库**不提供 MFC 版配置页面**，也不提供 MFC 与 Qt 控件的互操作层。
> MFC 宿主需要自己用 `CDialog` / 对话框资源设计参数界面，再按字段填入对应的 config
> 结构体。config 是纯数据结构（公开成员、可 `=` 赋值），这个映射是一对一的直译。
> 原因是页面属于"宿主自己的交互风格"（MFC 用 DDX、公司有统一的界面规范），
> 硬塞一套 Qt 控件反而增加依赖与维护面。

### 5.2 MFC 自行设计页面的最小示例

资源里放三个 Edit（`IDC_EDIT_HOST` / `IDC_EDIT_PORT` / `IDC_EDIT_NAME`）与"连接"按钮：

```cpp
// 头文件
#include <QTCommunication/CommLink.h>

class CCommDlg : public CDialogEx {
    std::unique_ptr<comm::ILink> m_link;
    static const UINT WM_COMM_CALLBACK = WM_APP + 1;
    afx_msg void OnBnClickedConnect();
    afx_msg void OnBnClickedSend();
    afx_msg LRESULT OnCommCallback(WPARAM, LPARAM);
    DECLARE_MESSAGE_MAP()
};
```

```cpp
BOOL CCommDlg::OnInitDialog() {
    CDialogEx::OnInitDialog();

    std::string error;
    m_link = comm::LinkFactory::create("tcp-client", error);
    if (!m_link) {
        AfxMessageBox(CString(CA2W(error.c_str(), CP_UTF8)));
        return TRUE;
    }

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

// 连接按钮：控件值 → config → toParams → open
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
    if (!m_link->open(comm::toParams(cfg), error)) {
        AfxMessageBox(CString(CA2W(error.c_str(), CP_UTF8)));
    }
}

// 发送按钮：能力查询后再发
void CCommDlg::OnBnClickedSend() {
    if (comm::ISender* sender = m_link->as<comm::ISender>()) {
        std::string error;
        sender->send(std::string("PING\r\n"), error);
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
（`SessionHandler` 负责新增行、`DisconnectHandler` 负责标灰/删除）。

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
| `create()` 返回空 | `typeId` 拼错或该类型没注册 | `LinkFactory::availableTypes()` 打印一遍实际可用的 id |
| `send()` 调不到 | 只拿到了 `ILink`，没做能力查询 | `auto* s = link->as<comm::ISender>()`，先判空 |
| `open` 返回 `ConnectTimeout` 而非 `ConnectRefused` | `connectTimeoutMs` 太小（关闭端口的 RST 可能要 ~2s） | 超时给到 3000~8000 |
| 退出时崩溃 | 回调还挂着，对象先死了 | `clearXxxHandler()` → `close()` → 再析构 |
| `receive()` 返回 `ModeConflict` | 已经设置了 `DataHandler` | 二选一，或先 `clearDataHandler()` |
| `open()` 报 `AlreadyOpen` | 同一对象已连接 | 先 `close()`；换配置要重开 |
| `options.reconnect.enabled = true` 没生效 | 只对**异常断开**生效（UDP 无此事件） | 连不上自动重试要在 `open()` 失败后自己循环 |
| 服务端不知道客户端连上 | 没挂 `SessionHandler` | `setSessionHandler`，accept 即触发 |
| 服务端想推送给所有客户端 | 逐个 `sendToSession` 太麻烦 | `as<IBroadcaster>()->sendToAll(...)`；`queued==0` 说明当时没有会话 |
| 自动重连恢复了但 UI 没更新 | 没挂 `ConnectHandler` | 重连恢复也走 `ConnectHandler` |
| `LNK2019` 找不到 `Ixxx::create` | 宿主还在按 3.x 的分型接口写 | 4.0.0 已改为 `LinkFactory::create(typeId)` + 能力接口 |
| `as<T>()` 一直返回空 | 没开 `/GR`，或该链路确实不具备此能力 | 确认编译选项；用能力矩阵核对 |
| `dumpbin` 看不到 `QTCommunication.dll` 依赖 | 只加了 `AdditionalDependencies` 而没调任何导出函数 | 调用 `availableSerialPorts` / `validateConfig` 等才会产生导入项 |
