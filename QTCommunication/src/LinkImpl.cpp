#include "QTCommunication/CommLink.h"

#include <condition_variable>
#include <mutex>
#include <thread>

#include "CoreConfig.h"
#include "LinkCore.h"
#include "LinkRegistry.h"
#include "SerialCore.h"
#include "TcpCore.h"
#include "UdpCore.h"

namespace comm {
namespace detail {

constexpr const char* kNotInitialized = "InternalError: 链路引擎未初始化";

/// 按传输类型造内核。kind 只在内核内部使用（决定用哪个派生类），不来自公共配置。
std::shared_ptr<qtc::LinkCore> createCore(LinkKind kind) {
    switch (kind) {
    case LinkKind::TcpClient: return std::make_shared<qtc::TcpClientCore>();
    case LinkKind::TcpServer: return std::make_shared<qtc::TcpServerCore>();
    case LinkKind::Udp:       return std::make_shared<qtc::UdpCore>();
    case LinkKind::Serial:    return std::make_shared<qtc::SerialCore>();
    }
    return nullptr;
}

bool requireCore(const std::shared_ptr<qtc::LinkCore>& core, std::string& error) {
    if (!core) {
        error = "NotOpen: 链路尚未 open()";
        return false;
    }
    return true;
}

/// 共享内核：core / 回调缓存 / 泵状态 + 全部动作的实现。
/// 四个实现类各持有一个实例；open 由各实现类 toCore 后委托到这里。
class CoreEngine {
public:
    CoreEngine() = default;
    ~CoreEngine() noexcept = default;

    bool open(const qtc::CoreConfig& config, std::string& error) {
        if (core != nullptr) {
            const ConnectionState current = core->state();
            if (current == ConnectionState::Connected || current == ConnectionState::Connecting) {
                error = "AlreadyOpen: 链路已经打开，先 close()";
                return false;
            }
        }

        if (core && core->reconnectPending()) {
            core->close();
        }

        if (!qtc::validateCore(config, error)) {
            return false;
        }

        std::shared_ptr<qtc::LinkCore> next = createCore(config.kind);
        if (!next) {
            error = "InvalidArgument: 未知的传输类型";
            return false;
        }

        if (hostThread != std::thread::id()) {
            next->setCallbackHost(hostThread);
        }
        next->setPumpMode(pumpMode);
        next->setDispatchHook(hook);
        next->setDataHandler(dataHandler);
        next->setSessionHandler(sessionHandler);
        next->setConnectHandler(connectHandler);
        next->setDisconnectHandler(disconnectHandler);

        if (!next->open(config, error)) {
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(coreMutex);
            core = std::move(next);
        }
        coreCv.notify_all();
        return true;
    }

    void close() noexcept {
        if (core) {
            core->close();
        }
    }

    bool isOpen() const noexcept {
        return core && core->state() == ConnectionState::Connected;
    }

    ConnectionState state() const noexcept {
        return core ? core->state() : ConnectionState::Disconnected;
    }

    bool send(const std::uint8_t* data, std::size_t size, std::string& error) {
        if (!requireCore(core, error)) {
            return false;
        }
        return core->sendAsync(qtc::SendTarget::Connected, Endpoint{}, 0, data, size, error);
    }

    bool send(const std::string& text, std::string& error) {
        return send(reinterpret_cast<const std::uint8_t*>(text.data()), text.size(), error);
    }

    bool sendToEndpoint(const Endpoint& target, const std::uint8_t* data,
                        std::size_t size, std::string& error) {
        if (!requireCore(core, error)) {
            return false;
        }
        return core->sendAsync(qtc::SendTarget::Endpoint, target, 0, data, size, error);
    }

    bool sendToEndpoint(const Endpoint& target, const std::string& text,
                        std::string& error) {
        return sendToEndpoint(target, reinterpret_cast<const std::uint8_t*>(text.data()),
                              text.size(), error);
    }

    bool sendToSession(std::uint32_t connectionId, const std::uint8_t* data,
                       std::size_t size, std::string& error) {
        if (!requireCore(core, error)) {
            return false;
        }
        return core->sendAsync(qtc::SendTarget::Session, Endpoint{}, connectionId,
                               data, size, error);
    }

    bool sendToSession(std::uint32_t connectionId, const std::string& text,
                       std::string& error) {
        return sendToSession(connectionId, reinterpret_cast<const std::uint8_t*>(text.data()),
                             text.size(), error);
    }

    bool sendToAll(const std::uint8_t* data, std::size_t size,
                   std::size_t& queued, std::string& error) {
        queued = 0;
        if (!requireCore(core, error)) {
            return false;
        }
        return core->sendToAll(data, size, queued, error);
    }

    bool sendToAll(const std::string& text, std::size_t& queued, std::string& error) {
        return sendToAll(reinterpret_cast<const std::uint8_t*>(text.data()), text.size(),
                         queued, error);
    }

    bool sendSync(const std::uint8_t* data, std::size_t size, int timeoutMs,
                  std::size_t& written, std::string& error) {
        written = 0;
        if (!requireCore(core, error)) {
            return false;
        }
        return core->sendSync(qtc::SendTarget::Connected, Endpoint{}, 0, data, size,
                              timeoutMs, written, error);
    }

    bool sendSync(const std::string& text, int timeoutMs, std::string& error) {
        std::size_t written = 0;
        return sendSync(reinterpret_cast<const std::uint8_t*>(text.data()), text.size(),
                        timeoutMs, written, error);
    }

    bool sendToEndpointSync(const Endpoint& target, const std::uint8_t* data,
                            std::size_t size, int timeoutMs,
                            std::size_t& written, std::string& error) {
        written = 0;
        if (!requireCore(core, error)) {
            return false;
        }
        return core->sendSync(qtc::SendTarget::Endpoint, target, 0, data, size,
                              timeoutMs, written, error);
    }

    bool sendToSessionSync(std::uint32_t connectionId, const std::uint8_t* data,
                           std::size_t size, int timeoutMs,
                           std::size_t& written, std::string& error) {
        written = 0;
        if (!requireCore(core, error)) {
            return false;
        }
        return core->sendSync(qtc::SendTarget::Session, Endpoint{}, connectionId,
                              data, size, timeoutMs, written, error);
    }

    bool receive(ReceiveView& view, int timeoutMs, std::string& error) {
        if (!requireCore(core, error)) {
            return false;
        }
        return core->receive(view, timeoutMs, error);
    }

    void setDataHandler(DataHandler handler) {
        hostThread = std::this_thread::get_id();
        dataHandler = handler;
        std::lock_guard<std::mutex> lock(coreMutex);
        if (core) {
            core->setCallbackHost(hostThread);
            core->setDataHandler(std::move(handler));
        }
    }

    void clearDataHandler() noexcept {
        dataHandler = nullptr;
        std::lock_guard<std::mutex> lock(coreMutex);
        if (core) {
            core->clearDataHandler();
        }
    }

    void setSessionHandler(SessionHandler handler) {
        hostThread = std::this_thread::get_id();
        sessionHandler = handler;
        std::lock_guard<std::mutex> lock(coreMutex);
        if (core) {
            core->setCallbackHost(hostThread);
            core->setSessionHandler(std::move(handler));
        }
    }

    void clearSessionHandler() noexcept {
        sessionHandler = nullptr;
        std::lock_guard<std::mutex> lock(coreMutex);
        if (core) {
            core->clearSessionHandler();
        }
    }

    void setConnectHandler(ConnectHandler handler) {
        hostThread = std::this_thread::get_id();
        connectHandler = handler;
        std::lock_guard<std::mutex> lock(coreMutex);
        if (core) {
            core->setCallbackHost(hostThread);
            core->setConnectHandler(std::move(handler));
        }
    }

    void clearConnectHandler() noexcept {
        connectHandler = nullptr;
        std::lock_guard<std::mutex> lock(coreMutex);
        if (core) {
            core->clearConnectHandler();
        }
    }

    void setDisconnectHandler(DisconnectHandler handler) {
        hostThread = std::this_thread::get_id();
        disconnectHandler = handler;
        std::lock_guard<std::mutex> lock(coreMutex);
        if (core) {
            core->setCallbackHost(hostThread);
            core->setDisconnectHandler(std::move(handler));
        }
    }

    void clearDisconnectHandler() noexcept {
        disconnectHandler = nullptr;
        std::lock_guard<std::mutex> lock(coreMutex);
        if (core) {
            core->clearDisconnectHandler();
        }
    }

    void setDispatchHook(DispatchHook hookIn) {
        hook = hookIn;
        if (core) {
            core->setDispatchHook(std::move(hookIn));
        }
    }

    void clearDispatchHook() noexcept {
        hook = nullptr;
        if (core) {
            core->clearDispatchHook();
        }
    }

    int dispatchCallbacks(int timeoutMs, std::string& error) {
        if (hostThread == std::thread::id()) {
            error = "NotRegistered: 尚未注册任何回调，没有宿主线程";
            return -1;
        }
        if (hostThread != std::this_thread::get_id()) {
            error = "InvalidThread: 仅注册回调所在的宿主线程可以驱动回调";
            return -1;
        }
        {
            std::unique_lock<std::mutex> lock(coreMutex);
            if (timeoutMs < 0) {
                coreCv.wait(lock, [&] { return core != nullptr; });
            } else if (timeoutMs > 0) {
                coreCv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                                [&] { return core != nullptr; });
            }
            if (!core) {
                error = "NotOpen: 链路尚未 open()";
                return -1;
            }
        }
        const int n = core->dispatchCallbacks(timeoutMs, error);
        if (n >= 0) {
            pumpMode = true;
        }
        return n;
    }

    std::size_t pendingCallbacks() const noexcept {
        std::lock_guard<std::mutex> lock(coreMutex);
        return core ? core->pendingCallbacks() : 0;
    }

    Endpoint localEndpoint() const {
        return core ? core->localEndpoint() : Endpoint{};
    }

    std::size_t pendingSendBytes() const noexcept {
        return core ? core->pendingSendBytes() : 0;
    }

    LinkStats stats() const {
        return core ? core->stats() : LinkStats{};
    }

    TcpClientConfig tcpClientConfig() const {
        return (core && core->kind() == LinkKind::TcpClient)
                   ? core->config().tcpClient : TcpClientConfig{};
    }

    TcpServerConfig tcpServerConfig() const {
        return (core && core->kind() == LinkKind::TcpServer)
                   ? core->config().tcpServer : TcpServerConfig{};
    }

    UdpConfig udpConfig() const {
        return (core && core->kind() == LinkKind::Udp) ? core->config().udp : UdpConfig{};
    }

    SerialConfig serialConfig() const {
        return (core && core->kind() == LinkKind::Serial)
                   ? core->config().serial : SerialConfig{};
    }

private:
    std::shared_ptr<qtc::LinkCore> core;   ///< open() 前为空

    DataHandler dataHandler;
    SessionHandler sessionHandler;
    ConnectHandler connectHandler;
    DisconnectHandler disconnectHandler;
    DispatchHook hook;
    std::thread::id hostThread;   ///< 最后一次注册回调的线程（宿主）
    bool pumpMode = false;        ///< 用户泵已启用（跨 close/open 重连保持）

    mutable std::mutex coreMutex;
    std::condition_variable coreCv;
};


/// 基类：把 ILink 的全部通用动作转发给 CoreEngine（写一次，四个实现共用）。
/// 这里不含 open / params / typeId —— 那三个跟"具体链路"绑定，由派生类实现。
class LinkBase : public ILink {
public:
    void close() noexcept override { engine_.close(); }
    bool isOpen() const noexcept override { return engine_.isOpen(); }
    ConnectionState state() const noexcept override { return engine_.state(); }
    bool receive(ReceiveView& view, int timeoutMs, std::string& error) override {
        return engine_.receive(view, timeoutMs, error);
    }
    void setDataHandler(DataHandler handler) override { engine_.setDataHandler(std::move(handler)); }
    void clearDataHandler() noexcept override { engine_.clearDataHandler(); }
    void setConnectHandler(ConnectHandler handler) override {
        engine_.setConnectHandler(std::move(handler));
    }
    void clearConnectHandler() noexcept override { engine_.clearConnectHandler(); }
    void setDisconnectHandler(DisconnectHandler handler) override {
        engine_.setDisconnectHandler(std::move(handler));
    }
    void clearDisconnectHandler() noexcept override { engine_.clearDisconnectHandler(); }
    void setSessionHandler(SessionHandler handler) override {
        engine_.setSessionHandler(std::move(handler));
    }
    void clearSessionHandler() noexcept override { engine_.clearSessionHandler(); }
    void setDispatchHook(DispatchHook hook) override { engine_.setDispatchHook(std::move(hook)); }
    void clearDispatchHook() noexcept override { engine_.clearDispatchHook(); }
    int dispatchCallbacks(int timeoutMs, std::string& error) override {
        return engine_.dispatchCallbacks(timeoutMs, error);
    }
    std::size_t pendingCallbacks() const noexcept override { return engine_.pendingCallbacks(); }
    Endpoint localEndpoint() const override { return engine_.localEndpoint(); }
    std::size_t pendingSendBytes() const noexcept override { return engine_.pendingSendBytes(); }
    LinkStats stats() const override { return engine_.stats(); }

protected:
    LinkBase() = default;
    ~LinkBase() noexcept override = default;

    CoreEngine engine_;
};

// -----------------------------------------------------------------------------
// 四种内置链路：每个只声明两件事 —— "我的键怎么解析"（open / params）与
// "我具备哪些能力"（额外继承哪个能力接口）。通用动作全部来自 LinkBase，
// 发送面全部来自能力接口，整条链路上没有一个 switch。
//
// 新增一种链路时照抄任意一个类的骨架即可，本文件其他部分不需要动。
// -----------------------------------------------------------------------------

/// TCP 主动连接：ILink + 单播发送。
class TcpClientImpl final : public LinkBase, public ISender {
public:
    const char* typeId() const noexcept override { return linkKindName(LinkKind::TcpClient); }

    bool open(const LinkParams& in, std::string& error) override {
        TcpClientConfig config;
        if (!parseConfig(in.toText(), config, error)) {
            return false;
        }
        return engine_.open(qtc::toCore(config), error);
    }

    LinkParams params() const override { return toParams(engine_.tcpClientConfig()); }

    bool send(const std::uint8_t* data, std::size_t size, std::string& error) override {
        return engine_.send(data, size, error);
    }
    bool send(const std::string& text, std::string& error) override {
        return engine_.send(text, error);
    }
    bool sendSync(const std::uint8_t* data, std::size_t size, int timeoutMs,
                  std::size_t& written, std::string& error) override {
        return engine_.sendSync(data, size, timeoutMs, written, error);
    }
    bool sendSync(const std::string& text, int timeoutMs, std::string& error) override {
        return engine_.sendSync(text, timeoutMs, error);
    }
};

/// TCP 监听（多会话）：ILink + 会话定向发送 + 广播。
/// 没有 ISender —— 服务端有多个对端，"整条链路单播"没有语义。
class TcpServerImpl final : public LinkBase, public ISessionSender, public IBroadcaster {
public:
    const char* typeId() const noexcept override { return linkKindName(LinkKind::TcpServer); }

    bool open(const LinkParams& in, std::string& error) override {
        TcpServerConfig config;
        if (!parseConfig(in.toText(), config, error)) {
            return false;
        }
        return engine_.open(qtc::toCore(config), error);
    }

    LinkParams params() const override { return toParams(engine_.tcpServerConfig()); }

    bool sendToSession(std::uint32_t connectionId, const std::uint8_t* data,
                       std::size_t size, std::string& error) override {
        return engine_.sendToSession(connectionId, data, size, error);
    }
    bool sendToSession(std::uint32_t connectionId, const std::string& text,
                       std::string& error) override {
        return engine_.sendToSession(connectionId, text, error);
    }
    bool sendToSessionSync(std::uint32_t connectionId, const std::uint8_t* data,
                           std::size_t size, int timeoutMs,
                           std::size_t& written, std::string& error) override {
        return engine_.sendToSessionSync(connectionId, data, size, timeoutMs, written, error);
    }
    bool sendToSessionSync(std::uint32_t connectionId, const std::string& text,
                           int timeoutMs, std::string& error) override {
        std::size_t written = 0;
        return engine_.sendToSessionSync(connectionId,
                                         reinterpret_cast<const std::uint8_t*>(text.data()),
                                         text.size(), timeoutMs, written, error);
    }

    bool sendToAll(const std::uint8_t* data, std::size_t size,
                   std::size_t& queued, std::string& error) override {
        return engine_.sendToAll(data, size, queued, error);
    }
    bool sendToAll(const std::string& text, std::size_t& queued,
                   std::string& error) override {
        return engine_.sendToAll(text, queued, error);
    }
};

/// UDP：ILink + 单播发送 + 定向端点发送。
class UdpImpl final : public LinkBase, public ISender, public IEndpointSender {
public:
    const char* typeId() const noexcept override { return linkKindName(LinkKind::Udp); }

    bool open(const LinkParams& in, std::string& error) override {
        UdpConfig config;
        if (!parseConfig(in.toText(), config, error)) {
            return false;
        }
        return engine_.open(qtc::toCore(config), error);
    }

    LinkParams params() const override { return toParams(engine_.udpConfig()); }

    bool send(const std::uint8_t* data, std::size_t size, std::string& error) override {
        return engine_.send(data, size, error);
    }
    bool send(const std::string& text, std::string& error) override {
        return engine_.send(text, error);
    }
    bool sendSync(const std::uint8_t* data, std::size_t size, int timeoutMs,
                  std::size_t& written, std::string& error) override {
        return engine_.sendSync(data, size, timeoutMs, written, error);
    }
    bool sendSync(const std::string& text, int timeoutMs, std::string& error) override {
        return engine_.sendSync(text, timeoutMs, error);
    }
    bool sendToEndpoint(const Endpoint& target, const std::uint8_t* data,
                        std::size_t size, std::string& error) override {
        return engine_.sendToEndpoint(target, data, size, error);
    }
    bool sendToEndpoint(const Endpoint& target, const std::string& text,
                        std::string& error) override {
        return engine_.sendToEndpoint(target, text, error);
    }
    bool sendToEndpointSync(const Endpoint& target, const std::uint8_t* data,
                            std::size_t size, int timeoutMs,
                            std::size_t& written, std::string& error) override {
        return engine_.sendToEndpointSync(target, data, size, timeoutMs, written, error);
    }
    bool sendToEndpointSync(const Endpoint& target, const std::string& text,
                            int timeoutMs, std::string& error) override {
        std::size_t written = 0;
        return engine_.sendToEndpointSync(target,
                                          reinterpret_cast<const std::uint8_t*>(text.data()),
                                          text.size(), timeoutMs, written, error);
    }
};

/// 串口：ILink + 单播发送。
class SerialImpl final : public LinkBase, public ISender {
public:
    const char* typeId() const noexcept override { return linkKindName(LinkKind::Serial); }

    bool open(const LinkParams& in, std::string& error) override {
        SerialConfig config;
        if (!parseConfig(in.toText(), config, error)) {
            return false;
        }
        return engine_.open(qtc::toCore(config), error);
    }

    LinkParams params() const override { return toParams(engine_.serialConfig()); }

    bool send(const std::uint8_t* data, std::size_t size, std::string& error) override {
        return engine_.send(data, size, error);
    }
    bool send(const std::string& text, std::string& error) override {
        return engine_.send(text, error);
    }
    bool sendSync(const std::uint8_t* data, std::size_t size, int timeoutMs,
                  std::size_t& written, std::string& error) override {
        return engine_.sendSync(data, size, timeoutMs, written, error);
    }
    bool sendSync(const std::string& text, int timeoutMs, std::string& error) override {
        return engine_.sendSync(text, timeoutMs, error);
    }
};

} // namespace detail

// -----------------------------------------------------------------------------
// 各传输类型自注册。
// 必须与实现类同处一个 .cpp：obj 只要参与链接，其静态初始化器就不会被丢弃，
// 因此不需要任何集中清单、也不需要 C 导出符号（那是跨 DLL 才需要的）。
// 新增传输类型：新建 XxxImpl.cpp，写完实现后按同样写法加一行即可。
// -----------------------------------------------------------------------------

QTC_REGISTER_LINK(detail::TcpClientImpl, "tcp-client", "TCP 客户端")
QTC_REGISTER_LINK(detail::TcpServerImpl, "tcp-server", "TCP 服务端")
QTC_REGISTER_LINK(detail::UdpImpl,       "udp",        "UDP")
QTC_REGISTER_LINK(detail::SerialImpl,    "serial",     "串口")

} // namespace comm
