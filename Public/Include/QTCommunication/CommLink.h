#pragma once

/**
 * @brief QTCommunication 公共接口（单头文件，自包含）—— 版本 3.0.0
 *
 * 「分型配置模型」：一份 config 描述一条链路，一个分型虚接口对应一份 config。
 * 使用方只需要 #include <QTCommunication/CommLink.h>；本文件自包含，只依赖
 * 下方 7 个标准头，不含 Qt / MFC / windows.h / 任何内部头。
 *
 * 内容分区：
 *   一、导出宏与版本号
 *   二、基础类型（传输标签 / 连接状态 / 错误码 / 端点 / 统计 / 回调类型）
 *   三、分型配置（公共选项 LinkOptions + 四个传输配置）
 *   四、校验与解析
 *   五、分型虚接口（ILink 公共基类 + ITcpClient / ITcpServer / IUdp / ISerial）
 *   六、运行时（线程数 / 版本 / 关停 / 串口枚举）
 *
 * 三件套索引（每种传输 = 配置类 + 对象 + 配置页面，一一配对）：
 *   TCP 客户端：TcpClientConfig → ITcpClient → TcpClientEditor（控件程序集）
 *   TCP 服务端：TcpServerConfig → ITcpServer → TcpServerEditor
 *   UDP：UdpConfig → IUdp → UdpEditor
 *   串口：SerialConfig → ISerial → SerialEditor
 * 页面发布于 QTCommunicationCtrl（CommConfigEditors.h + LinkOptionsEditor.h）；
 * 页面 value() 吐出的 config 就是对象 open() 接收的 config，同一份结构无转换。
 *
 * @warning 改本文件必须先重建 QTCommunication——Public/Include 下是它的发布副本。
 */

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <variant>
#include <vector>

// 一、导出宏与版本号（动态库默认；静态库或源码内嵌时定义 QTCOMMUNICATION_STATIC）

#if defined(QTCOMMUNICATION_STATIC)
#  define QTC_API
#elif defined(QTCOMMUNICATION_EXPORTS)
#  define QTC_API __declspec(dllexport)
#else
#  define QTC_API __declspec(dllimport)
#endif

#define QTCOMMUNICATION_VERSION_MAJOR 3
#define QTCOMMUNICATION_VERSION_MINOR 0
#define QTCOMMUNICATION_VERSION_PATCH 0
#define QTCOMMUNICATION_VERSION_STRING "3.0.0"

namespace comm {

// 二、基础类型

/// 传输类型。**纯标签**：没有任何配置结构体以它为成员，它只用于三种场合 ——
/// ① 把一份配置写进文件再读回来时记住类型（parseLinkKind）；
/// ② 界面上的传输选择器（linkKindName 提供显示名）；
/// ③ 运行期选型（宿主自持 variant<unique_ptr<分型接口>>；库不再提供统一容器）。
///
/// 因为没有任何结构体含此字段，"kind=tcp 却填了串口字段"这种非法状态不再可构造。
enum class LinkKind {
    TcpClient,      ///< TCP 主动连接
    TcpServer,      ///< TCP 监听，支持多会话
    Udp,            ///< UDP，可连接或免连接
    Serial,         ///< 串口
};

/// 传输类型名，返回静态字符串，永不返回 nullptr。用于界面显示与日志。
inline const char* linkKindName(LinkKind kind) noexcept {
    switch (kind) {
    case LinkKind::TcpClient: return "tcp-client";
    case LinkKind::TcpServer: return "tcp-server";
    case LinkKind::Udp:       return "udp";
    case LinkKind::Serial:    return "serial";
    }
    return "unknown";
}

/// 对外只有 4 态。内部的故障态合并进 Disconnected + reason，
/// 因为调用方只关心“现在能不能收发”。
enum class ConnectionState {
    Disconnected,   ///< 未连接（含连接失败、对端断开、主动关闭完成）
    Connecting,     ///< 正在连接
    Connected,      ///< 可收发
    Disconnecting,  ///< 正在主动关闭
};

/// 状态名，返回静态字符串，永不返回 nullptr。仅用于日志。
inline const char* connectionStateName(ConnectionState state) noexcept {
    switch (state) {
    case ConnectionState::Disconnected:  return "Disconnected";
    case ConnectionState::Connecting:    return "Connecting";
    case ConnectionState::Connected:     return "Connected";
    case ConnectionState::Disconnecting: return "Disconnecting";
    }
    return "Unknown";
}

enum class ErrorCode : int {
    None = 0,

    InvalidArgument, NotSupported, ModeConflict, AlreadyOpen, NotOpen,
    Timeout,        ///< 同步等待超时（sendSync / receive）
    Aborted,        ///< 等待被 close() 打断

    ConnectTimeout, ConnectRefused, DnsResolveFailed,
    PeerClosed, ConnectionReset, NetworkUnreachable, AddressInUse, AccessDenied,

    PortNotFound, PortBusy, DeviceLost,

    IoFailure, InternalError,
};

/// 错误码名，返回静态字符串，永不返回 nullptr。仅用于日志。
inline const char* errorCodeName(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::None:               return "None";
    case ErrorCode::InvalidArgument:    return "InvalidArgument";
    case ErrorCode::NotSupported:       return "NotSupported";
    case ErrorCode::ModeConflict:       return "ModeConflict";
    case ErrorCode::AlreadyOpen:        return "AlreadyOpen";
    case ErrorCode::NotOpen:            return "NotOpen";
    case ErrorCode::Timeout:            return "Timeout";
    case ErrorCode::Aborted:            return "Aborted";
    case ErrorCode::ConnectTimeout:     return "ConnectTimeout";
    case ErrorCode::ConnectRefused:     return "ConnectRefused";
    case ErrorCode::DnsResolveFailed:   return "DnsResolveFailed";
    case ErrorCode::PeerClosed:         return "PeerClosed";
    case ErrorCode::ConnectionReset:    return "ConnectionReset";
    case ErrorCode::NetworkUnreachable: return "NetworkUnreachable";
    case ErrorCode::AddressInUse:       return "AddressInUse";
    case ErrorCode::AccessDenied:       return "AccessDenied";
    case ErrorCode::PortNotFound:       return "PortNotFound";
    case ErrorCode::PortBusy:           return "PortBusy";
    case ErrorCode::DeviceLost:         return "DeviceLost";
    case ErrorCode::IoFailure:          return "IoFailure";
    case ErrorCode::InternalError:      return "InternalError";
    }
    return "Unknown";
}

/// 端点。TCP Server 场景下 connectionId 才是稳定标识，address:port 仅用于展示。
struct Endpoint {
    std::string address;              ///< "192.168.1.10" / "COM3"
    std::uint16_t port = 0;
    std::uint32_t connectionId = 0;   ///< 仅 TcpServer 有意义；其余为 0
};

inline bool operator==(const Endpoint& lhs, const Endpoint& rhs) noexcept {
    return lhs.port == rhs.port
        && lhs.connectionId == rhs.connectionId
        && lhs.address == rhs.address;
}
inline bool operator!=(const Endpoint& lhs, const Endpoint& rhs) noexcept { return !(lhs == rhs); }

/// 同步接收视图。不拥有内存。
/// 内存所有权：data 指向库内部队列缓冲，调用方不得 free/delete，不得改写内容。
/// 有效期：至下一次 receive()、close() 或对象析构。需长期保存请自行拷贝。
struct ReceiveView {
    const std::uint8_t* data = nullptr;   ///< 帧数据首地址
    std::size_t size = 0;                 ///< 帧字节数
    Endpoint from;                        ///< UDP 必读（数据来源）；TCP/串口可忽略
    std::uint64_t frameId = 0;            ///< 库内部递增，便于比对丢帧
};

/// 数据面统计。所有“不上报状态回调”的错误都在这里体现。
struct LinkStats {
    std::uint64_t bytesSent = 0;
    std::uint64_t bytesReceived = 0;
    std::uint64_t sendsQueued = 0;        ///< 成功入队的 send/sendSync 调用次数
    std::uint64_t framesReceived = 0;     ///< 解出的完整帧数
    std::uint64_t sendErrors = 0;         ///< 发送路径失败次数
    std::uint64_t recvErrors = 0;         ///< 接收路径错误次数
    std::uint64_t droppedFrames = 0;      ///< 队列溢出丢弃 + 分帧错误丢弃
    std::uint64_t reconnects = 0;         ///< 自动重连尝试次数（每次尝试发起时 +1，成功那次也计；
                                          ///< 跨重连累计，仅用户 open() 成功时清零）
    std::uint64_t callbackExceptions = 0; ///< 用户回调抛出异常被吞掉的次数
    std::uint64_t serverSessionsCurrent = 0;   ///< TcpServer 当前在册会话数（gauge，瞬时值；非 server 恒 0）
    std::uint64_t serverSessionsAccepted = 0;  ///< TcpServer 本次 open 以来的累计接入数（非 server 恒 0）
};

/// 收到一帧数据。
/// @param from 数据来源，UDP 必读；TCP/串口可忽略。
/// @param data 库内部缓冲，仅在回调期间有效，不得 free/delete，不得改写。
using DataHandler =
    std::function<void(const Endpoint& from, const std::uint8_t* data, std::size_t size)>;

/// 异常断开（控制面，低频）。仅在链路或（TCP 服务端的）会话**异常**断开时触发：
/// 对端关闭、连接被重置、串口设备拔出、致命 I/O 错误等。
/// 用户主动 close() 与 open() 失败**不**触发——前者自己发起，后者走返回值 + error。
/// peer：断的是谁。服务端会话断开时 peer.connectionId 标识具体会话，其余场景为 0。
/// detail：人类可读原因（UTF-8）；当自动重连已启用且本次将发起重连时，
/// detail 末尾追加"（将自动重连）"标记（仅文本，语义不变）。
using DisconnectHandler = std::function<void(const Endpoint& peer,
                                             ErrorCode reason,
                                             const std::string& detail)>;

/// 连接建立（控制面）。在**每一次真正连上**时触发：
/// 首次 open() 成功、以及自动重连恢复成功（重连期间 state() 为 Connecting）。
/// 用户主动 close() 不触发；open() 失败不触发（走返回值 + error）。
/// local：本地端点（TCP 客户端为实际出口地址，服务端为监听地址，串口/UDP 为对应端点）。
/// 与 DisconnectHandler 对称——前者报"异常断开"，本回调报"连上了"，
/// 宿主据此维护连接状态显示（尤其自动重连恢复时不必轮询 state()）。
using ConnectHandler = std::function<void(const Endpoint& local)>;

using SessionHandler = std::function<void(const Endpoint& peer)>;

/// 会话接入（TcpServer 专属，控制面）——见 SessionHandler。
/// peer.connectionId 标识该会话（"每条连接一个 id"，断开会话的回调里同值）。
/// 会话**断开**走 DisconnectHandler（peer.connectionId 同源）。

/// 回调调度器：把「要执行的用户回调」交给调用方决定在哪个线程落地。
/// Qt 传 QMetaObject::invokeMethod，MFC 传 PostMessage 即可。
using DispatchHook = std::function<void(std::function<void()> task)>;

// 三、分型配置：一份 config 描述一条链路，公共选项内嵌为 options 成员

/// 分帧参数。TCP 与串口是字节流：Raw 模式下 onData 的 size 边界无保证。
struct FrameConfig {
    enum class Mode { Raw, LengthPrefix, Delimiter } mode = Mode::Raw;
    int lengthFieldBytes = 4;                ///< LengthPrefix：1/2/4，大端
    bool lengthIncludesHeader = false;
    std::uint8_t delimiter = '\n';           ///< Delimiter 模式，自动剥离
    std::size_t maxFrameBytes = 8u * 1024 * 1024;  ///< 超长帧视为分帧错误
};

/// 自动重连参数。enabled 时，链路**异常断开**（notifyLost 路径：对端关闭、连接
/// 重置、串口拔出、致命 I/O 错误）后由库内状态机自动重连；用户 close() 与
/// open() 失败**不**触发。
///
/// 行为定稿（3.0.0 未改语义，只从"平铺在 LinkConfig 上"搬进 LinkOptions）：
/// - 重连期间不产生任何回调——每次链路丢失仍恰好 1 次断开回调（detail 末尾带
///   "（将自动重连）"标记），重连尝试的成败与复连成功均静默；
/// - state() 重连期间保持 Disconnected，尝试进行中为 Connecting，恢复即 Connected；
/// - 重连期间 send()/sendSync() 返回 NotOpen（不做发送暂存重发，应由上层协议
///   决定是否重发）；receive() 返回 false；邮箱/泵完全不受影响；
/// - armed（重连待命）期间 close() 撤销重连；open() 取消旧核并按新配置重建；
/// - 退避：delay(n) = min(intervalMs × 2^(n-1), maxIntervalMs)，n 从 1 起，
///   成功后归零重来；maxAttempts = 0 表示无限重试；
/// - stats 跨重连不清零（仅用户 open() 成功清零）；reconnects 每次尝试 +1。
///
/// 注意：TcpServer 配置 bindPort = 0 时重连会重新绑定，端口可能漂移——
/// 此类配置建议固定 bindPort，或重连后重新读取 localEndpoint()。
struct ReconnectConfig {
    bool enabled = false;                    ///< 是否启用自动重连
    int intervalMs = 1000;                   ///< 首次重试延迟（毫秒）；启用时须 1 ≤ intervalMs ≤ maxIntervalMs
    int maxIntervalMs = 30000;               ///< 退避上限（毫秒）
    int maxAttempts = 0;                     ///< 最大尝试次数；0 = 无限
};

/// 四种传输共有的选项。内嵌进每种传输配置，保证"一份 config 就是一条完整链路"。
struct LinkOptions {
    std::string name;                        ///< 业务别名，进日志与断开 detail

    FrameConfig frame;                       ///< 分帧方式（UDP 恒为 Raw，见 UdpConfig）
    ReconnectConfig reconnect;               ///< 异常断开后自动重连

    std::size_t maxPendingFrames = 4096;     ///< 入站队列上限
    enum class Overflow { DropOldest, DropNewest, CloseLink };
    Overflow overflow = Overflow::DropOldest;
};

/// TCP 主动连接。
/// 三件套：配置类 TcpClientConfig → 对象 ITcpClient（分区五）→ 页面 TcpClientEditor（控件程序集）。
struct TcpClientConfig {
    std::string remoteHost;                  ///< 主机名或 IP，支持 DNS
    std::uint16_t remotePort = 0;
    std::string localHost;                   ///< 为空表示由系统分配
    std::uint16_t localPort = 0;             ///< 0 表示由系统分配
    int connectTimeoutMs = 3000;
    bool tcpNoDelay = true;
    bool keepAlive = false;
    int keepAliveIdleMs = 30000;

    LinkOptions options;                     ///< 公共选项（唯一副本）
};

/// TCP 监听（多会话）。
/// 三件套：配置类 TcpServerConfig → 对象 ITcpServer（分区五）→ 页面 TcpServerEditor（控件程序集）。
struct TcpServerConfig {
    std::string bindHost = "0.0.0.0";
    std::uint16_t bindPort = 0;              ///< 0 表示由系统分配，实际端口用 localEndpoint() 取
    int backlog = 128;
    int maxSessions = 64;                    ///< 打满后拒绝新会话

    LinkOptions options;                     ///< 公共选项（唯一副本）
};

/// UDP。注意：options.frame 对 UDP **恒被忽略**（UdpCore 强制 Raw，一个报文一帧）。
/// 保留该字段是为了"四个 config 形状一致"，让页面与校验代码只写一份；
/// 不为此单独引入 UdpOptions（会多一套结构 + 一套校验分支，收益为零）。
///
/// options.reconnect 对 UDP 同样**不适用**：UDP 无连接语义，不存在"断开"事件
/// （ICMP 端口不可达不会驱逐链路，见 testUdpIcmpKeepsLink），自动重连没有触发点。
/// 需要"对端不可达"感知时用应用层心跳；需要重建本地绑定（如换网卡）时由宿主
/// close() + 重新 open()。字段保留只为形状一致，设置后不会生效。
/// 三件套：配置类 UdpConfig → 对象 IUdp（分区五）→ 页面 UdpEditor（控件程序集）。
struct UdpConfig {
    std::string bindHost;                    ///< 空 = 0.0.0.0
    std::uint16_t bindPort = 0;
    std::string peerHost;                    ///< 非空则视为 connected UDP，send() 可直发
    std::uint16_t peerPort = 0;
    bool enableBroadcast = false;
    std::size_t maxDatagram = 65507;

    LinkOptions options;                     ///< 公共选项（唯一副本，frame 恒被忽略）
};

/// 串口。
/// 三件套：配置类 SerialConfig → 对象 ISerial（分区五）→ 页面 SerialEditor（控件程序集）。
struct SerialConfig {
    std::string portName = "COM1";           ///< 支持 "COM10" 及以上
    std::uint32_t baudRate = 115200;
    std::uint8_t dataBits = 8;
    enum class Parity { None, Odd, Even, Mark, Space } parity = Parity::None;
    enum class StopBits { One, OnePointFive, Two } stopBits = StopBits::One;
    enum class Flow { None, RtsCts, XonXoff } flow = Flow::None;

    LinkOptions options;                     ///< 公共选项（唯一副本）
};

// 四、校验与解析

/** @brief 校验公共选项（分帧 / 重连 / 队列）。
 *
 * @param options 待校验选项，调用方拥有，函数只读不修改。
 * @param error   调用方拥有；仅在返回 false 时写入首个不合法项的说明（UTF-8）。
 * @return true 通过；false 取值越界或组合非法（error 说明原因）。不抛异常。
 */
QTC_API bool validateOptions(const LinkOptions& options, std::string& error);

/** @brief 校验一份 TCP 客户端配置：先 validateOptions(config.options)，再校验传输字段。
 *
 * 具体规则：公共项（intervalMs ≤ maxIntervalMs、lengthFieldBytes ∈ {1,2,4}、
 * maxFrameBytes > 0、maxPendingFrames > 0）+ remoteHost 非空 + remotePort 非 0 +
 * connectTimeoutMs ≥ 0。
 *
 * @param config 待校验配置，调用方拥有，函数只读不修改。
 * @param error  调用方拥有；仅在返回 false 时写入首个不合法项的说明（UTF-8）。
 * @return true 通过；false 配置不完整或取值越界（error 说明原因）。不抛异常。
 */
QTC_API bool validateConfig(const TcpClientConfig& config, std::string& error);
QTC_API bool validateConfig(const TcpServerConfig& config, std::string& error);
QTC_API bool validateConfig(const UdpConfig& config, std::string& error);
QTC_API bool validateConfig(const SerialConfig& config, std::string& error);

/** @brief 解析 "key=value;..." 文本为一份 TCP 客户端配置。
 *
 * 认公共键（name/frame/maxframe/reconnect/reconnect-interval/reconnect-max-interval/
 * reconnect-attempts/maxpending/overflow）与本类型键（remote/local/timeout/nodelay/keepalive）。
 * `kind=` 可省略；若出现则必须与本函数类型一致，否则返回 false。
 * 出现**不属于本类型**的键（如给 TCP 客户端写了 baud）→ false，error 指名该键。
 * 解析通过后内部再做一次 validateConfig，两者都通过才返回 true。
 *
 * @param text  配置文本，调用方拥有，函数只读。
 * @param out   输出配置，调用方拥有；仅返回 true 时内容有效。
 * @param error 调用方拥有；仅在返回 false 时写入原因（UTF-8），此时 out 内容未定义。
 * @return true 解析并校验通过；false 文本或字段非法（error 说明原因）。不抛异常。
 */
QTC_API bool parseConfig(const std::string& text, TcpClientConfig& out, std::string& error);
QTC_API bool parseConfig(const std::string& text, TcpServerConfig& out, std::string& error);
QTC_API bool parseConfig(const std::string& text, UdpConfig& out, std::string& error);
QTC_API bool parseConfig(const std::string& text, SerialConfig& out, std::string& error);

/** @brief 只从文本里取出 `kind=`，用于"先知道是什么链路，再调对应 parseConfig"。
 *
 * @param text  配置文本，调用方拥有，函数只读。
 * @param out   输出传输类型；仅返回 true 时有效。
 * @param error 调用方拥有；仅在返回 false 时写入原因（UTF-8）：缺 kind 项或取值未知。
 * @return true 文本里存在且能识别 kind=；false 缺失或未知。不抛异常。
 */
QTC_API bool parseLinkKind(const std::string& text, LinkKind& out, std::string& error);

// 五、分型虚接口：ILink 公共基类 + 四个传输接口（唯一公开入口）

/// 公共能力基类：四种传输共有的动作。open 属于各分型接口（配置形态不同），
/// 本基类不含 open——这是与 2.x 单接口 ICommLink 的本质区别。
class QTC_API ILink {
public:
    virtual ~ILink() noexcept = 0;            ///< 虚析构在 DLL 内执行（unique_ptr 跨界安全）
    virtual void close() noexcept = 0;        ///< 幂等；未 open 时无操作
    virtual bool isOpen() const noexcept = 0;
    virtual ConnectionState state() const noexcept = 0;
    virtual bool receive(ReceiveView& view, int timeoutMs, std::string& error) = 0;
    virtual void setDataHandler(DataHandler handler) = 0;
    virtual void clearDataHandler() noexcept = 0;
    virtual void setConnectHandler(ConnectHandler handler) = 0;
    virtual void clearConnectHandler() noexcept = 0;
    virtual void setDisconnectHandler(DisconnectHandler handler) = 0;
    virtual void clearDisconnectHandler() noexcept = 0;
    virtual void setDispatchHook(DispatchHook hook) = 0;
    virtual void clearDispatchHook() noexcept = 0;
    virtual int dispatchCallbacks(int timeoutMs, std::string& error) = 0;
    virtual std::size_t pendingCallbacks() const noexcept = 0;
    virtual Endpoint localEndpoint() const = 0;
    virtual std::size_t pendingSendBytes() const noexcept = 0;
    virtual LinkStats stats() const = 0;

protected:
    ILink() = default;
    ILink(const ILink&) = delete;             ///< 一条链路不能被两个对象持有
    ILink& operator=(const ILink&) = delete;
};

/// TCP 主动连接接口。发送面只有 send / sendSync——没有 sendToEndpoint 与 sendToSession。
class QTC_API ITcpClient : public ILink {
public:
    /// DLL 内 new；调用方以 unique_ptr 持有，析构经虚析构回到 DLL 内释放。
    static std::unique_ptr<ITcpClient> create();

    virtual bool open(const TcpClientConfig& config, std::string& error) = 0;
    /// 当前生效配置（未 open 时为默认值）。
    virtual TcpClientConfig config() const = 0;

    virtual bool send(const std::uint8_t* data, std::size_t size, std::string& error) = 0;
    virtual bool send(const std::string& text, std::string& error) = 0;
    virtual bool sendSync(const std::uint8_t* data, std::size_t size, int timeoutMs,
                          std::size_t& written, std::string& error) = 0;
    virtual bool sendSync(const std::string& text, int timeoutMs, std::string& error) = 0;
};

/// TCP 监听（多会话）接口。发送面：sendToSession / sendToSessionSync（定向到某个会话，
/// connectionId 来自 SessionHandler 或数据回调的 from.connectionId）与 sendToAll（广播到
/// 当前全部会话）。没有面向"整条链路"的 send —— 服务端有多个对端，单条链路没有意义。
class QTC_API ITcpServer : public ILink {
public:
    static std::unique_ptr<ITcpServer> create();

    virtual void setSessionHandler(SessionHandler handler) = 0;
    virtual void clearSessionHandler() noexcept = 0;

    virtual bool open(const TcpServerConfig& config, std::string& error) = 0;
    virtual TcpServerConfig config() const = 0;

    virtual bool sendToSession(std::uint32_t connectionId, const std::uint8_t* data,
                               std::size_t size, std::string& error) = 0;
    virtual bool sendToSession(std::uint32_t connectionId, const std::string& text,
                               std::string& error) = 0;
    virtual bool sendToSessionSync(std::uint32_t connectionId, const std::uint8_t* data,
                                   std::size_t size, int timeoutMs,
                                   std::size_t& written, std::string& error) = 0;
    virtual bool sendToSessionSync(std::uint32_t connectionId, const std::string& text,
                                   int timeoutMs, std::string& error) = 0;

    /// 向当前**全部已接入会话**广播（异步，单个 payload 入队 N 份）。
    /// @param queued 输出成功入队的会话数；快照取自家调用时刻，之后新接入的会话收不到本次广播。
    /// @retval true  表示至少向一个会话入队；@retval false 见 error（NotOpen / NoSession / InvalidArgument）。
    /// 已断开的会话在快照之后掉线时，该份写入按正常发送失败计入 sendErrors，不影响其余会话。
    /// **不提供 Sync 版本**：广播是 N 条独立写，"全部完成"没有清晰的超时语义；
    /// 需要确认某会话送达请用 sendToSessionSync 定向发送。
    virtual bool sendToAll(const std::uint8_t* data, std::size_t size,
                           std::size_t& queued, std::string& error) = 0;
    virtual bool sendToAll(const std::string& text, std::size_t& queued,
                           std::string& error) = 0;
};

/// UDP 接口。peerHost 非空（connected 模式）时 send() 可直发；sendToEndpoint 用于
/// 免连接定向发送。分帧恒为 Raw：UdpCore 在 open 时强制覆盖 options.frame.mode。
class QTC_API IUdp : public ILink {
public:
    static std::unique_ptr<IUdp> create();

    virtual bool open(const UdpConfig& config, std::string& error) = 0;
    virtual UdpConfig config() const = 0;

    virtual bool send(const std::uint8_t* data, std::size_t size, std::string& error) = 0;
    virtual bool send(const std::string& text, std::string& error) = 0;
    virtual bool sendSync(const std::uint8_t* data, std::size_t size, int timeoutMs,
                          std::size_t& written, std::string& error) = 0;
    virtual bool sendSync(const std::string& text, int timeoutMs, std::string& error) = 0;
    virtual bool sendToEndpoint(const Endpoint& target, const std::uint8_t* data,
                                std::size_t size, std::string& error) = 0;
    virtual bool sendToEndpoint(const Endpoint& target, const std::string& text,
                                std::string& error) = 0;
    virtual bool sendToEndpointSync(const Endpoint& target, const std::uint8_t* data,
                                    std::size_t size, int timeoutMs,
                                    std::size_t& written, std::string& error) = 0;
    virtual bool sendToEndpointSync(const Endpoint& target, const std::string& text,
                                    int timeoutMs, std::string& error) = 0;
};

/// 串口接口。发送面与 TcpClient 相同（send / sendSync）。
class QTC_API ISerial : public ILink {
public:
    static std::unique_ptr<ISerial> create();

    virtual bool open(const SerialConfig& config, std::string& error) = 0;
    virtual SerialConfig config() const = 0;

    virtual bool send(const std::uint8_t* data, std::size_t size, std::string& error) = 0;
    virtual bool send(const std::string& text, std::string& error) = 0;
    virtual bool sendSync(const std::uint8_t* data, std::size_t size, int timeoutMs,
                          std::size_t& written, std::string& error) = 0;
    virtual bool sendSync(const std::string& text, int timeoutMs, std::string& error) = 0;
};

// 六、运行时
// 六、运行时

/// 运行时参数。整个进程只有一套 I/O 线程池，首次 open() 时启动。
/// 3.0.0 未改：它描述的是进程级资源，与传输类型正交（四种链路共用同一套线程池）。
struct RuntimeOptions {
    int ioThreads = 0;        ///< I/O 线程数；0 = 按 CPU 核数自动取一半（夹在 2~4）
    int dispatchThreads = 1;  ///< 默认模式的回调线程数；回调经 strand 派发，任意取值下均串行
};

/** @brief 配置线程数。必须在第一次 open() 之前调用，之后再调用无效。
 *
 * @param options 只读引用，调用方拥有；函数复制其中的数值，返回后可销毁。不抛异常。
 */
QTC_API void configureRuntime(const RuntimeOptions& options);

/**
 * @brief 停止所有 I/O 线程。
 *
 * 进程退出前可选调用。调用前必须保证所有链路对象（四个接口的实现）都已析构或 close()，
 * 否则在途 handler 会落到已停止的上下文上。函数幂等，不抛异常。
 */
QTC_API void shutdownRuntime() noexcept;

/// 枚举本机可用串口名（如 "COM3"），按端口号数值升序（COM2 < COM10）。
/// 无串口返回空表。纯查询函数，与任何链路实例无关，不抛异常（失败返回空表）。
QTC_API std::vector<std::string> availableSerialPorts();

/// 库版本号字符串，形如 "3.0.0"（与 QTCOMMUNICATION_VERSION_STRING 同源）。
QTC_API const char* version() noexcept;

}
