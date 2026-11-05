#pragma once

#include <condition_variable>
#include <deque>
#include <thread>

#include "AsioPrefix.h"
#include "AsioRuntime.h"
#include "CoreConfig.h"
#include "ErrorMap.h"
#include "FrameDecoder.h"

namespace qtc {

/// 同步等待点。异步路径时为空指针。
struct Completion {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    bool ok = false;
    comm::ErrorCode code = comm::ErrorCode::None;
    std::size_t written = 0;
    std::string message;
};

struct PendingWrite {
    std::shared_ptr<const std::vector<std::uint8_t>> data;
    std::size_t offset = 0;
    comm::Endpoint target;
    bool hasTarget = false;
    std::uint32_t sessionId = 0;
    bool hasSession = false;
    std::shared_ptr<Completion> completion;
};

struct ReceivedFrame {
    std::shared_ptr<std::vector<std::uint8_t>> data;
    comm::Endpoint from;
    std::uint64_t id = 0;
};

enum class SendTarget { Connected, Endpoint, Session };

/**
 * @brief 三种传输共用的链路内核：队列、状态机、回调派发、同步桥接。
 *
 * 这是**内部**实现类，不出现在任何公共头里；调用方看到的是四个分型虚接口
 * （comm::ITcpClient / ITcpServer / IUdp / ISerial）。
 * 派生类只负责句柄层面的读写，全部在 io strand 上执行，不外泄任何虚函数。
 *
 * 线程模型：
 * - 所有 Asio 完成处理都跑在 m_ioStrand 上；
 * - 用户回调经 deliver() 投递到 Dispatch 上下文（或调用方注入的 DispatchHook）；
 * - 派生类只在 io strand 上操作句柄。
 *
 * 生命周期：所有异步 handler 都持有 shared_ptr<self>，因此 close() 之后对象
 * 仍然存活到最后一个 handler 结束，不存在 use-after-free。
 */
class LinkCore : public std::enable_shared_from_this<LinkCore> {
public:
    using Strand = asio::strand<asio::io_context::executor_type>;

    explicit LinkCore(comm::LinkKind kind);
    virtual ~LinkCore();

    bool open(const CoreConfig& config, std::string& error);
    void close() noexcept;

    comm::ConnectionState state() const noexcept;
    comm::LinkKind kind() const noexcept { return m_kind; }

    bool sendAsync(SendTarget target, const comm::Endpoint& endpoint, std::uint32_t sessionId,
                   const std::uint8_t* data, std::size_t size, std::string& error);
    bool sendSync(SendTarget target, const comm::Endpoint& endpoint, std::uint32_t sessionId,
                  const std::uint8_t* data, std::size_t size, int timeoutMs,
                  std::size_t& written, std::string& error);

    /// 向当前全部会话广播：取一次会话 id 快照，同一 payload 共享入队 N 份。
    /// 只有 TcpServerCore 有会话表；其余核心的 doSessionIds() 返回空 → error 报"没有已接入的会话"。
    bool sendToAll(const std::uint8_t* data, std::size_t size,
                   std::size_t& queued, std::string& error);
    bool receive(comm::ReceiveView& view, int timeoutMs, std::string& error);

    void setDataHandler(comm::DataHandler handler);
    void clearDataHandler() noexcept;
    void setSessionHandler(comm::SessionHandler handler);
    void clearSessionHandler() noexcept;
    void setConnectHandler(comm::ConnectHandler handler);
    void clearConnectHandler() noexcept;
    void setDisconnectHandler(comm::DisconnectHandler handler);
    void clearDisconnectHandler() noexcept;
    void setDispatchHook(comm::DispatchHook hook);
    void clearDispatchHook() noexcept;

    /// 绑定宿主线程（最后注册回调的线程；open 时由 detail::LinkEngine 按缓存值转发）。
    void setCallbackHost(std::thread::id host);
    /// 启用/关闭宿主泵投递（跨 close/open 重连由 detail::LinkEngine 保持）。
    void setPumpMode(bool enabled);
    /// 在宿主线程上等待并串行执行回调；语义见 detail::LinkEngine::dispatchCallbacks。
    int dispatchCallbacks(int timeoutMs, std::string& error);
    /// 宿主泵模式下邮箱中待执行的回调条数。
    std::size_t pendingCallbacks() const;

    /// 是否处于"自动重连待命"（armed）状态。供 LinkEngine::open 桥接：
    /// 旧核 armed 时先 close 旧核再建新核，避免定时器继续重试旧配置。
    bool reconnectPending() const noexcept {
        return m_reconnectArmed.load(std::memory_order_acquire);
    }

    comm::Endpoint localEndpoint() const;
    std::size_t pendingSendBytes() const noexcept;
    comm::LinkStats stats() const;

    const CoreConfig& config() const noexcept { return m_config; }

protected:
    /// 发起打开/连接。完成时经 finishOpen(done, ...) 写结果（成功内部应先 notifyConnected()）。
    virtual void startOpen(const std::shared_ptr<Completion>& done) = 0;
    virtual void doStartRead() = 0;
    virtual void doWrite(const std::shared_ptr<PendingWrite>& write) = 0;
    virtual void doCancel() = 0;
    virtual void doCloseHandle() = 0;
    virtual comm::Endpoint doLocalEndpoint() const = 0;
    virtual bool supportsTarget(SendTarget target) const;
    /// 当前已接入会话的 id 快照（仅 TcpServerCore 覆盖；须线程安全，调用方可能在任意线程）。
    virtual std::vector<std::uint32_t> doSessionIds() { return {}; }

    void onBytesReceived(const std::uint8_t* data, std::size_t size, const comm::Endpoint& from);
    /// 直接用已切好的帧交付（供自带分帧器的多会话实现使用）
    void publishFrames(std::vector<std::vector<std::uint8_t>> frames, const comm::Endpoint& from);
    void onWriteCompleted(const std::shared_ptr<PendingWrite>& write,
                          const std::error_code& ec, std::size_t transferred);
    void onReceiveFailed(const std::error_code& ec);

    /// 连接建立：记录对端、置 Connected 并启动读循环（连接成功不派发事件，open 同步返回）
    void notifyConnected(const comm::Endpoint& peer);
    /// 链路异常断开：向 DisconnectHandler 投递断开事件（主动 close 不走这里）；
    /// 配置了自动重连时进入 armed 并按退避调度重试（detail 末尾追加标记）
    void notifyLost(comm::ErrorCode code, const std::string& detail);
    /// 投递异常断开事件（链路级或服务端会话级，由 peer 区分；须在 io strand 上调用）
    void emitConnect(const comm::Endpoint& local);
    void emitSessionAccepted(const comm::Endpoint& peer);
    void emitDisconnect(const comm::Endpoint& peer, comm::ErrorCode reason,
                        const std::string& detail);
    bool isClosing() const noexcept { return m_closing.load(); }
    /// 仅切换状态（不派发）
    void setStateSilently(comm::ConnectionState next);

    /// open 完成写入的基类收敛点（原三个 Core 各自的 settle 尾部"写 done"搬到这里）：
    /// 写 Completion + 驱动重连状态机（成功撤销 armed 并归零计数；armed 失败按退避重试）。
    /// 防重入判断（m_openSettled / m_settled 等）仍由派生类负责。
    void finishOpen(const std::shared_ptr<Completion>& done, bool ok,
                    comm::ErrorCode code, const std::string& message);

    /// 服务端会话统计更新（仅 TcpServerCore 调用，io strand 上）。
    /// current 为在册会话数（gauge），acceptedTotal 为本次 open 以来的累计接入数。
    void setServerSessions(std::uint64_t current, std::uint64_t acceptedTotal);

    void postIo(std::function<void()> task);
    Strand& ioStrand() { return m_ioStrand; }

    /// 内核侧的配置聚合（内部形态，见 CoreConfig.h）。
    /// 热路径只读 m_config.options.*（顶层权威副本），不读 m_config.xxx.options。
    CoreConfig m_config;

private:
    void pumpWrite();
    void failAllPending(comm::ErrorCode code);
    void deliver(std::function<void()> task);
    void dispatchFrames(std::vector<std::vector<std::uint8_t>> frames, const comm::Endpoint& from);
    void teardownOnStrand();
    void waitInflightCallbacks() noexcept;

    /// 按退避公式调度下一次重试：delay(n) = min(intervalMs × 2^(n-1), maxIntervalMs)。
    /// 仅在 armed 且未 closing 时生效；调用前先 cancel 旧定时器，绝不叠加。
    void scheduleNextReconnect();
    /// 退避定时器到期：核验 armed/maxAttempts 后发起一次重连尝试。
    void onReconnectTimer(const std::error_code& ec);
    /// 发起重连尝试：计数 +1、清双队列并 failAllPending(NotOpen)、置 Connecting、
    /// 复用 startOpen()（三个 Core 均会重建句柄对象，无句柄复用问题）。
    void beginReconnectAttempt();

    comm::LinkKind m_kind;

    Strand m_ioStrand;
    Strand m_dispatchStrand;

    /// 退避定时器：挂 io strand，handler 天然串行；close/teardown 均 cancel。
    asio::steady_timer m_reconnectTimer;
    /// 重连待命标志：io strand 写，其它线程原子读（reconnectPending 桥接用）。
    std::atomic<bool> m_reconnectArmed{false};
    /// 已发起的重连尝试数（io strand 专用；成功后归零）。
    int m_reconnectAttempt = 0;

    std::atomic<comm::ConnectionState> m_state{comm::ConnectionState::Disconnected};
    std::atomic<std::size_t> m_pendingBytes{0};
    std::atomic<bool> m_closing{false};

    mutable std::mutex m_mutex;
    std::deque<std::shared_ptr<PendingWrite>> m_outQueue;
    bool m_writing = false;
    std::deque<ReceivedFrame> m_recvQueue;
    std::shared_ptr<std::vector<std::uint8_t>> m_lastFrame;
    comm::LinkStats m_stats;
    std::uint64_t m_frameId = 0;

    mutable std::mutex m_handlerMutex;
    std::shared_ptr<comm::DataHandler> m_dataHandler;
    std::shared_ptr<comm::SessionHandler> m_sessionHandler;
    std::shared_ptr<comm::ConnectHandler> m_connHandler;
    std::shared_ptr<comm::DisconnectHandler> m_discoHandler;
    std::shared_ptr<comm::DispatchHook> m_hook;
    std::thread::id m_hostThread;   ///< 宿主线程（setCallbackHost 写，dispatchCallbacks 校验）

    std::mutex m_rxMutex;
    std::condition_variable m_rxCv;

    std::mutex m_callbackMutex;
    std::condition_variable m_callbackCv;
    int m_inflightCallbacks = 0;

    std::mutex m_closeMutex;
    std::condition_variable m_closeCv;
    bool m_teardownDone = false;

    mutable std::mutex m_mailMutex;
    std::condition_variable m_mailCv;
    std::deque<std::function<void()>> m_mailbox;
    std::atomic<bool> m_pumpMode{false};    ///< 用户泵已启用：回调只进邮箱
    std::atomic<bool> m_mailClosed{false};  ///< close 后置位：拒收新回调、唤醒阻塞的泵
    comm::Endpoint m_lastPeer;              ///< notifyConnected 记录；仅 io strand 访问

    std::unique_ptr<FrameDecoder> m_decoder;
};

}
