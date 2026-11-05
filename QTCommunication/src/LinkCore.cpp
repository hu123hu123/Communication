#include "LinkCore.h"

#include <algorithm>

namespace qtc {
namespace {

thread_local bool t_inCallback = false;

constexpr int kCloseTimeoutMs = 5000;
constexpr int kDetachTimeoutMs = 2000;
constexpr int kOpenSafetyMarginMs = 3000;

bool validateSendParams(bool connected, bool targetSupported, SendTarget target,
                        const comm::Endpoint& endpoint,
                        std::uint32_t sessionId, const std::uint8_t* data,
                        std::size_t size, std::string& error) {
    if (data == nullptr || size == 0) {
        error = "发送数据为空";
        return false;
    }
    if (!connected) {
        error = "链路未连接";
        return false;
    }
    if (!targetSupported) {
        error = "该链路不支持此发送目标";
        return false;
    }
    if (target == SendTarget::Endpoint && endpoint.port == 0) {
        error = "目标端口为 0";
        return false;
    }
    if (target == SendTarget::Session && sessionId == 0) {
        error = "会话号无效";
        return false;
    }
    return true;
}

}

LinkCore::LinkCore(comm::LinkKind kind)
    : m_kind(kind),
      m_ioStrand(asio::make_strand(AsioRuntime::instance().io())),
      m_dispatchStrand(asio::make_strand(AsioRuntime::instance().dispatch())),
      m_reconnectTimer(m_ioStrand) {}

LinkCore::~LinkCore() = default;

comm::ConnectionState LinkCore::state() const noexcept {
    return m_state.load();
}

bool LinkCore::open(const CoreConfig& config, std::string& error) {
    const comm::ConnectionState current = m_state.load();
    if (current == comm::ConnectionState::Connected
        || current == comm::ConnectionState::Connecting) {
        error = "链路已经打开";
        return false;
    }
    if (!qtc::validateCore(config, error)) {
        return false;
    }

    m_config = config;
    m_decoder = std::make_unique<FrameDecoder>(m_config.options.frame);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_outQueue.clear();
        m_writing = false;
        m_stats = comm::LinkStats{};
        m_frameId = 0;
    }
    {
        std::lock_guard<std::mutex> lock(m_rxMutex);
        m_recvQueue.clear();
        m_lastFrame.reset();
    }
    m_pendingBytes = 0;
    m_closing = false;
    m_reconnectArmed.store(false, std::memory_order_release);
    m_reconnectAttempt = 0;
    {
        std::lock_guard<std::mutex> lock(m_mailMutex);
        m_mailbox.clear();
        m_mailClosed.store(false, std::memory_order_release);
    }
    {
        std::lock_guard<std::mutex> lock(m_closeMutex);
        m_teardownDone = false;
    }
    m_state = comm::ConnectionState::Connecting;

    auto done = std::make_shared<Completion>();
    auto self = shared_from_this();
    postIo([self, done] { self->startOpen(done); });

    int waitMs = kCloseTimeoutMs;
    if (config.kind == comm::LinkKind::TcpClient) {
        waitMs = config.tcpClient.connectTimeoutMs;
    }
    waitMs += kOpenSafetyMarginMs;

    std::unique_lock<std::mutex> lock(done->mutex);
    const bool finished = done->cv.wait_for(lock, std::chrono::milliseconds(waitMs),
                                           [&done] { return done->done; });
    lock.unlock();

    if (!finished) {
        m_state = comm::ConnectionState::Disconnected;
        error = "打开超时";
        return false;
    }
    if (!done->ok) {
        m_state = comm::ConnectionState::Disconnected;
        error = std::string(comm::errorCodeName(done->code));
        if (!done->message.empty()) {
            error += ": ";
            error += done->message;
        }
        return false;
    }
    return true;
}

void LinkCore::close() noexcept {
    const comm::ConnectionState current = m_state.load();
    if ((current == comm::ConnectionState::Disconnected
             && !m_reconnectArmed.load(std::memory_order_acquire))
        || current == comm::ConnectionState::Disconnecting) {
        return;
    }

    m_closing = true;
    m_reconnectArmed.store(false, std::memory_order_release);
    m_state = comm::ConnectionState::Disconnecting;
    failAllPending(comm::ErrorCode::Aborted);
    {
        std::lock_guard<std::mutex> lock(m_rxMutex);
        m_recvQueue.clear();
    }
    m_rxCv.notify_all();

    {
        std::lock_guard<std::mutex> lock(m_mailMutex);
        m_mailbox.clear();
        m_mailClosed.store(true, std::memory_order_release);
    }
    m_mailCv.notify_all();

    auto self = shared_from_this();
    postIo([self] { self->teardownOnStrand(); });

    {
        std::unique_lock<std::mutex> lock(m_closeMutex);
        m_closeCv.wait_for(lock, std::chrono::milliseconds(kCloseTimeoutMs),
                           [this] { return m_teardownDone; });
    }

    m_state = comm::ConnectionState::Disconnected;
    m_lastFrame.reset();
}

void LinkCore::teardownOnStrand() {
    m_reconnectTimer.cancel();
    m_reconnectArmed.store(false, std::memory_order_release);
    doCancel();
    doCloseHandle();
    failAllPending(comm::ErrorCode::Aborted);
    m_state = comm::ConnectionState::Disconnected;

    {
        std::lock_guard<std::mutex> lock(m_closeMutex);
        m_teardownDone = true;
    }
    m_closeCv.notify_all();
}

bool LinkCore::supportsTarget(SendTarget target) const {
    return target == SendTarget::Connected;
}

bool LinkCore::sendAsync(SendTarget target, const comm::Endpoint& endpoint,
                             std::uint32_t sessionId, const std::uint8_t* data,
                             std::size_t size, std::string& error) {
    if (!validateSendParams(m_state.load() == comm::ConnectionState::Connected,
                            supportsTarget(target), target, endpoint, sessionId,
                            data, size, error)) {
        return false;
    }

    auto write = std::make_shared<PendingWrite>();
    write->data = std::make_shared<const std::vector<std::uint8_t>>(data, data + size);
    write->target = endpoint;
    write->hasTarget = (target == SendTarget::Endpoint);
    write->sessionId = sessionId;
    write->hasSession = (target == SendTarget::Session);

    bool needPump = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_outQueue.push_back(write);
        ++m_stats.sendsQueued;
        if (!m_writing) {
            m_writing = true;
            needPump = true;
        }
    }
    m_pendingBytes += size;

    if (needPump) {
        auto self = shared_from_this();
        postIo([self] { self->pumpWrite(); });
    }
    return true;
}

bool LinkCore::sendToAll(const std::uint8_t* data, std::size_t size,
                         std::size_t& queued, std::string& error) {
    queued = 0;
    if (data == nullptr || size == 0) {
        error = "发送数据为空";
        return false;
    }
    if (m_state.load() != comm::ConnectionState::Connected) {
        error = "链路未连接";
        return false;
    }

    const std::vector<std::uint32_t> ids = doSessionIds();
    if (ids.empty()) {
        error = "没有已接入的会话，无法广播";
        return false;
    }

    // 一份 payload 共享给 N 条写：广播的内存开销是 O(1) 而不是 O(N)。
    auto payload = std::make_shared<const std::vector<std::uint8_t>>(data, data + size);

    bool needPump = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const std::uint32_t id : ids) {
            auto write = std::make_shared<PendingWrite>();
            write->data = payload;
            write->sessionId = id;
            write->hasSession = true;
            m_outQueue.push_back(write);
            ++m_stats.sendsQueued;
        }
        queued = ids.size();
        if (!m_writing) {
            m_writing = true;
            needPump = true;
        }
    }
    m_pendingBytes += size * ids.size();

    if (needPump) {
        auto self = shared_from_this();
        postIo([self] { self->pumpWrite(); });
    }
    return true;
}

bool LinkCore::sendSync(SendTarget target, const comm::Endpoint& endpoint,
                            std::uint32_t sessionId, const std::uint8_t* data,
                            std::size_t size, int timeoutMs, std::size_t& written,
                            std::string& error) {
    if (timeoutMs <= 0) {
        written = 0;
        const bool queued = sendAsync(target, endpoint, sessionId, data, size, error);
        if (queued) {
            written = size;
        }
        return queued;
    }

    auto completion = std::make_shared<Completion>();
    auto write = std::make_shared<PendingWrite>();
    write->data = std::make_shared<const std::vector<std::uint8_t>>(data, data + size);
    write->target = endpoint;
    write->hasTarget = (target == SendTarget::Endpoint);
    write->sessionId = sessionId;
    write->hasSession = (target == SendTarget::Session);
    write->completion = completion;

    if (validateSendParams(m_state.load() == comm::ConnectionState::Connected,
                           supportsTarget(target), target, endpoint, sessionId,
                           data, size, error) == false) {
        return false;
    }

    bool needPump = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_outQueue.push_back(write);
        ++m_stats.sendsQueued;
        if (!m_writing) {
            m_writing = true;
            needPump = true;
        }
    }
    m_pendingBytes += size;

    if (needPump) {
        auto self = shared_from_this();
        postIo([self] { self->pumpWrite(); });
    }

    std::unique_lock<std::mutex> lock(completion->mutex);
    const bool finished = completion->cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                                                 [&completion] { return completion->done; });
    lock.unlock();

    if (!finished) {
        error = "发送等待超时";
        written = 0;
        return false;
    }
    if (!completion->ok) {
        error = comm::errorCodeName(completion->code);
        written = completion->written;
        return false;
    }
    written = completion->written;
    return true;
}

void LinkCore::pumpWrite() {
    std::shared_ptr<PendingWrite> write;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_outQueue.empty()) {
            m_writing = false;
            return;
        }
        write = m_outQueue.front();
    }
    if (m_state.load() != comm::ConnectionState::Connected) {
        failAllPending(comm::ErrorCode::NotOpen);
        return;
    }
    doWrite(write);
}

void LinkCore::onWriteCompleted(const std::shared_ptr<PendingWrite>& write,
                                    const std::error_code& ec, std::size_t transferred) {
    if (ec) {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            ++m_stats.sendErrors;
        }
        const comm::ErrorCode code = mapAsioError(ec);
        if (write->completion) {
            std::lock_guard<std::mutex> lock(write->completion->mutex);
            write->completion->ok = false;
            write->completion->code = code;
            write->completion->written = write->offset;
            write->completion->done = true;
            write->completion->cv.notify_all();
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_outQueue.empty() && m_outQueue.front() == write) {
                const std::size_t remain = write->data->size() - write->offset;
                m_pendingBytes = m_pendingBytes.load() >= remain
                                     ? m_pendingBytes.load() - remain
                                     : 0;
                m_outQueue.pop_front();
            }
        }
        if (isFatalIoError(ec)) {
            notifyLost(code, describeError(ec));
            failAllPending(code);
            return;
        }
        pumpWrite();
        return;
    }

    write->offset += transferred;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stats.bytesSent += transferred;
    }
    const std::size_t pending = m_pendingBytes.load();
    m_pendingBytes = pending >= transferred ? pending - transferred : 0;

    if (write->offset < write->data->size()) {
        doWrite(write);
        return;
    }

    if (write->completion) {
        std::lock_guard<std::mutex> lock(write->completion->mutex);
        write->completion->ok = true;
        write->completion->code = comm::ErrorCode::None;
        write->completion->written = write->offset;
        write->completion->done = true;
        write->completion->cv.notify_all();
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_outQueue.empty() && m_outQueue.front() == write) {
            m_outQueue.pop_front();
        }
    }
    pumpWrite();
}

void LinkCore::failAllPending(comm::ErrorCode code) {
    std::deque<std::shared_ptr<PendingWrite>> pending;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        pending.swap(m_outQueue);
        m_writing = false;
        m_pendingBytes = 0;
    }
    for (const auto& write : pending) {
        if (write->completion) {
            std::lock_guard<std::mutex> lock(write->completion->mutex);
            write->completion->ok = false;
            write->completion->code = code;
            write->completion->written = write->offset;
            write->completion->done = true;
            write->completion->cv.notify_all();
        }
    }
}

void LinkCore::onBytesReceived(const std::uint8_t* data, std::size_t size,
                                   const comm::Endpoint& from) {
    if (data == nullptr || size == 0) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stats.bytesReceived += size;
    }

    std::vector<std::vector<std::uint8_t>> frames;
    bool errorFrame = false;
    m_decoder->feed(data, size, frames, errorFrame);
    if (errorFrame) {
        std::lock_guard<std::mutex> lock(m_mutex);
        ++m_stats.droppedFrames;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stats.framesReceived += frames.size();
    }
    dispatchFrames(std::move(frames), from);
}

void LinkCore::publishFrames(std::vector<std::vector<std::uint8_t>> frames,
                                 const comm::Endpoint& from) {
    if (frames.empty()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stats.framesReceived += frames.size();
    }
    dispatchFrames(std::move(frames), from);
}

void LinkCore::onReceiveFailed(const std::error_code& ec) {
    if (ec == asio::error::operation_aborted) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ++m_stats.recvErrors;
    }
    const comm::ErrorCode code = mapAsioError(ec);
    if (code == comm::ErrorCode::Aborted || code == comm::ErrorCode::NotOpen) {
        return;
    }
    notifyLost(code, describeError(ec));
    doCancel();
}

void LinkCore::dispatchFrames(std::vector<std::vector<std::uint8_t>> frames,
                              const comm::Endpoint& from) {
    if (frames.empty()) {
        return;
    }

    std::shared_ptr<comm::DataHandler> handler;
    {
        std::lock_guard<std::mutex> lock(m_handlerMutex);
        handler = m_dataHandler;
    }

    if (handler && *handler) {
        for (auto& raw : frames) {
            if (m_pumpMode.load(std::memory_order_acquire)
                && m_config.options.maxPendingFrames > 0) {
                bool dropNewest = false;
                {
                    std::lock_guard<std::mutex> lock(m_mailMutex);
                    if (m_mailbox.size() >= m_config.options.maxPendingFrames) {
                        switch (m_config.options.overflow) {
                        case comm::LinkOptions::Overflow::DropOldest:
                            if (!m_mailbox.empty()) {
                                m_mailbox.pop_front();
                                std::lock_guard<std::mutex> statsLock(m_mutex);
                                ++m_stats.droppedFrames;
                            }
                            break;
                        case comm::LinkOptions::Overflow::DropNewest:
                        case comm::LinkOptions::Overflow::CloseLink:
                        default:
                            dropNewest = true;
                            {
                                std::lock_guard<std::mutex> statsLock(m_mutex);
                                ++m_stats.droppedFrames;
                            }
                            break;
                        }
                    }
                }
                if (dropNewest) {
                    continue;
                }
            }
            auto buffer = std::make_shared<std::vector<std::uint8_t>>(std::move(raw));
            auto self = shared_from_this();
            auto callback = *handler;
            deliver([self, callback, buffer, from] {
                callback(from, buffer->data(), buffer->size());
            });
        }
    } else {
        std::lock_guard<std::mutex> lock(m_rxMutex);
        for (auto& raw : frames) {
            if (m_config.options.maxPendingFrames > 0 && m_recvQueue.size() >= m_config.options.maxPendingFrames) {
                switch (m_config.options.overflow) {
                case comm::LinkOptions::Overflow::DropOldest:
                    m_recvQueue.pop_front();
                    {
                        std::lock_guard<std::mutex> statsLock(m_mutex);
                        ++m_stats.droppedFrames;
                    }
                    break;
                case comm::LinkOptions::Overflow::DropNewest:
                    {
                        std::lock_guard<std::mutex> statsLock(m_mutex);
                        ++m_stats.droppedFrames;
                    }
                    continue;
                case comm::LinkOptions::Overflow::CloseLink:
                    {
                        std::lock_guard<std::mutex> statsLock(m_mutex);
                        ++m_stats.droppedFrames;
                    }
                    continue;
                }
            }
            ReceivedFrame frame;
            frame.data = std::make_shared<std::vector<std::uint8_t>>(std::move(raw));
            frame.from = from;
            {
                std::lock_guard<std::mutex> statsLock(m_mutex);
                frame.id = ++m_frameId;
            }
            m_recvQueue.push_back(std::move(frame));
        }
    }
    m_rxCv.notify_all();
}

bool LinkCore::receive(comm::ReceiveView& view, int timeoutMs, std::string& error) {
    {
        std::lock_guard<std::mutex> lock(m_handlerMutex);
        if (m_dataHandler && *m_dataHandler) {
            error = "已设置数据回调，只能走异步接收（先 clearDataHandler）";
            return false;
        }
    }

    std::unique_lock<std::mutex> lock(m_rxMutex);
    auto ready = [this] {
        return !m_recvQueue.empty()
            || m_closing.load()
            || m_state.load() == comm::ConnectionState::Disconnected;
    };

    if (timeoutMs < 0) {
        m_rxCv.wait(lock, ready);
    } else if (timeoutMs == 0) {
        if (!ready()) {
            error = "接收超时";
            return false;
        }
    } else {
        m_rxCv.wait_for(lock, std::chrono::milliseconds(timeoutMs), ready);
    }

    if (m_recvQueue.empty()) {
        if (m_closing.load()) {
            error = "链路正在关闭";
        } else if (m_state.load() == comm::ConnectionState::Disconnected) {
            error = "链路未连接";
        } else {
            error = "接收超时";
        }
        return false;
    }

    ReceivedFrame frame = std::move(m_recvQueue.front());
    m_recvQueue.pop_front();

    m_lastFrame = frame.data;
    view.data = frame.data->data();
    view.size = frame.data->size();
    view.from = frame.from;
    view.frameId = frame.id;
    return true;
}

void LinkCore::deliver(std::function<void()> task) {
    std::shared_ptr<comm::DispatchHook> hook;
    {
        std::lock_guard<std::mutex> lock(m_handlerMutex);
        hook = m_hook;
    }

    auto self = shared_from_this();
    auto wrapped = [self, task = std::move(task)]() mutable {
        {
            std::lock_guard<std::mutex> lock(self->m_callbackMutex);
            ++self->m_inflightCallbacks;
        }
        t_inCallback = true;
        try {
            task();
        } catch (...) {
            std::lock_guard<std::mutex> lock(self->m_mutex);
            ++self->m_stats.callbackExceptions;
        }
        t_inCallback = false;
        {
            std::lock_guard<std::mutex> lock(self->m_callbackMutex);
            if (--self->m_inflightCallbacks == 0) {
                self->m_callbackCv.notify_all();
            }
        }
    };

    if (hook) {
        try {
            (*hook)(std::move(wrapped));
        } catch (...) {
            std::lock_guard<std::mutex> lock(m_mutex);
            ++m_stats.callbackExceptions;
        }
        return;
    }

    if (m_pumpMode.load(std::memory_order_acquire)) {
        bool queued = false;
        {
            std::lock_guard<std::mutex> lock(m_mailMutex);
            if (!m_mailClosed.load(std::memory_order_acquire)) {
                m_mailbox.push_back(std::move(wrapped));
                queued = true;
            }
        }
        if (queued) {
            m_mailCv.notify_all();
        }
        return;
    }

    asio::post(m_dispatchStrand, std::move(wrapped));
}

void LinkCore::emitSessionAccepted(const comm::Endpoint& peer) {
    std::shared_ptr<comm::SessionHandler> handler;
    {
        std::lock_guard<std::mutex> lock(m_handlerMutex);
        handler = m_sessionHandler;
    }
    if (!handler || !*handler) {
        return;
    }

    comm::Endpoint snapshot = peer;
    auto self = shared_from_this();
    auto callback = *handler;
    deliver([self, callback, snapshot] { callback(snapshot); });
}

void LinkCore::emitConnect(const comm::Endpoint& local) {
    std::shared_ptr<comm::ConnectHandler> handler;
    {
        std::lock_guard<std::mutex> lock(m_handlerMutex);
        handler = m_connHandler;
    }
    if (!handler || !*handler) {
        return;
    }

    comm::Endpoint snapshot = local;
    auto self = shared_from_this();
    auto callback = *handler;
    deliver([self, callback, snapshot] { callback(snapshot); });
}

void LinkCore::emitDisconnect(const comm::Endpoint& peer, comm::ErrorCode reason,
                              const std::string& detail) {
    std::shared_ptr<comm::DisconnectHandler> handler;
    {
        std::lock_guard<std::mutex> lock(m_handlerMutex);
        handler = m_discoHandler;
    }
    if (!handler || !*handler) {
        return;
    }

    comm::Endpoint snapshot = peer;
    std::string text = detail;
    auto self = shared_from_this();
    auto callback = *handler;
    deliver([self, callback, snapshot, reason, text] {
        callback(snapshot, reason, text);
    });
}

void LinkCore::notifyConnected(const comm::Endpoint& peer) {
    m_lastPeer = peer;
    m_state = comm::ConnectionState::Connected;
    doStartRead();
    emitConnect(doLocalEndpoint());
}

void LinkCore::notifyLost(comm::ErrorCode code, const std::string& detail) {
    m_state = comm::ConnectionState::Disconnected;
    std::string text = detail;
    if (m_config.options.reconnect.enabled && !m_closing.load()) {
        m_reconnectArmed.store(true, std::memory_order_release);
        m_reconnectAttempt = 0;
        text += "（将自动重连）";
        scheduleNextReconnect();
    }
    emitDisconnect(m_lastPeer, code, text);
    m_rxCv.notify_all();
}

void LinkCore::scheduleNextReconnect() {
    if (!m_reconnectArmed.load(std::memory_order_acquire) || m_closing.load()) {
        return;
    }
    int delay = m_config.options.reconnect.intervalMs;
    if (delay < 1) {
        delay = 1;
    }
    for (int i = 0; i < m_reconnectAttempt && delay < m_config.options.reconnect.maxIntervalMs; ++i) {
        delay = (delay > m_config.options.reconnect.maxIntervalMs / 2)
                    ? m_config.options.reconnect.maxIntervalMs
                    : delay * 2;
    }
    if (delay > m_config.options.reconnect.maxIntervalMs) {
        delay = m_config.options.reconnect.maxIntervalMs;
    }
    m_reconnectTimer.cancel();
    m_reconnectTimer.expires_after(std::chrono::milliseconds(delay));
    auto self = shared_from_this();
    m_reconnectTimer.async_wait([self](const std::error_code& ec) {
        self->onReconnectTimer(ec);
    });
}

void LinkCore::onReconnectTimer(const std::error_code& ec) {
    if (ec || m_closing.load()
        || !m_reconnectArmed.load(std::memory_order_acquire)) {
        return;
    }
    if (m_config.options.reconnect.maxAttempts > 0
        && m_reconnectAttempt >= m_config.options.reconnect.maxAttempts) {
        m_reconnectArmed.store(false, std::memory_order_release);
        return;
    }
    beginReconnectAttempt();
}

void LinkCore::beginReconnectAttempt() {
    ++m_reconnectAttempt;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ++m_stats.reconnects;
    }

    doCancel();
    doCloseHandle();
    m_decoder = std::make_unique<FrameDecoder>(m_config.options.frame);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_outQueue.clear();
        m_writing = false;
    }
    {
        std::lock_guard<std::mutex> lock(m_rxMutex);
        m_recvQueue.clear();
        m_lastFrame.reset();
    }
    m_pendingBytes = 0;
    failAllPending(comm::ErrorCode::NotOpen);
    m_rxCv.notify_all();

    m_state = comm::ConnectionState::Connecting;
    auto done = std::make_shared<Completion>();
    startOpen(done);
}

void LinkCore::finishOpen(const std::shared_ptr<Completion>& done, bool ok,
                          comm::ErrorCode code, const std::string& message) {
    {
        std::lock_guard<std::mutex> lock(done->mutex);
        done->ok = ok;
        done->code = code;
        done->message = message;
        done->done = true;
    }
    done->cv.notify_all();

    if (ok) {
        m_reconnectArmed.store(false, std::memory_order_release);
        m_reconnectAttempt = 0;
        return;
    }
    setStateSilently(comm::ConnectionState::Disconnected);
    scheduleNextReconnect();
}

void LinkCore::setServerSessions(std::uint64_t current, std::uint64_t acceptedTotal) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stats.serverSessionsCurrent = current;
    m_stats.serverSessionsAccepted = acceptedTotal;
}

void LinkCore::setStateSilently(comm::ConnectionState next) {
    m_state = next;
}

void LinkCore::postIo(std::function<void()> task) {
    asio::post(m_ioStrand, std::move(task));
}

void LinkCore::setDataHandler(comm::DataHandler handler) {
    auto holder = handler ? std::make_shared<comm::DataHandler>(std::move(handler)) : nullptr;
    std::lock_guard<std::mutex> lock(m_handlerMutex);
    m_dataHandler = std::move(holder);
}

void LinkCore::clearDataHandler() noexcept {
    {
        std::lock_guard<std::mutex> lock(m_handlerMutex);
        m_dataHandler.reset();
    }
    waitInflightCallbacks();
}

void LinkCore::setSessionHandler(comm::SessionHandler handler) {
    auto holder = handler ? std::make_shared<comm::SessionHandler>(std::move(handler)) : nullptr;
    std::lock_guard<std::mutex> lock(m_handlerMutex);
    m_sessionHandler = std::move(holder);
}

void LinkCore::clearSessionHandler() noexcept {
    {
        std::lock_guard<std::mutex> lock(m_handlerMutex);
        m_sessionHandler.reset();
    }
    waitInflightCallbacks();
}

void LinkCore::setConnectHandler(comm::ConnectHandler handler) {
    auto holder = handler ? std::make_shared<comm::ConnectHandler>(std::move(handler)) : nullptr;
    std::lock_guard<std::mutex> lock(m_handlerMutex);
    m_connHandler = std::move(holder);
}

void LinkCore::clearConnectHandler() noexcept {
    {
        std::lock_guard<std::mutex> lock(m_handlerMutex);
        m_connHandler.reset();
    }
    waitInflightCallbacks();
}

void LinkCore::setDisconnectHandler(comm::DisconnectHandler handler) {
    auto holder = handler ? std::make_shared<comm::DisconnectHandler>(std::move(handler)) : nullptr;
    std::lock_guard<std::mutex> lock(m_handlerMutex);
    m_discoHandler = std::move(holder);
}

void LinkCore::clearDisconnectHandler() noexcept {
    {
        std::lock_guard<std::mutex> lock(m_handlerMutex);
        m_discoHandler.reset();
    }
    waitInflightCallbacks();
}

void LinkCore::setCallbackHost(std::thread::id host) {
    std::lock_guard<std::mutex> lock(m_handlerMutex);
    m_hostThread = host;
}

void LinkCore::setPumpMode(bool enabled) {
    m_pumpMode.store(enabled, std::memory_order_release);
}

std::size_t LinkCore::pendingCallbacks() const {
    std::lock_guard<std::mutex> lock(m_mailMutex);
    return m_mailbox.size();
}

int LinkCore::dispatchCallbacks(int timeoutMs, std::string& error) {
    {
        std::lock_guard<std::mutex> lock(m_handlerMutex);
        if (m_hostThread == std::thread::id()) {
            error = "NotRegistered: 尚未注册任何回调，没有宿主线程";
            return -1;
        }
        if (m_hostThread != std::this_thread::get_id()) {
            error = "InvalidThread: 仅注册回调所在的宿主线程可以驱动回调";
            return -1;
        }
    }
    m_pumpMode.store(true, std::memory_order_release);

    std::unique_lock<std::mutex> lock(m_mailMutex);
    const auto ready = [this] {
        return !m_mailbox.empty() || m_mailClosed.load(std::memory_order_acquire);
    };
    if (timeoutMs < 0) {
        m_mailCv.wait(lock, ready);
    } else if (timeoutMs > 0) {
        m_mailCv.wait_for(lock, std::chrono::milliseconds(timeoutMs), ready);
    }
    if (m_mailClosed.load(std::memory_order_acquire)) {
        lock.unlock();
        error = "NotOpen: 链路已关闭，泵退出";
        return -1;
    }
    if (m_mailbox.empty()) {
        return 0;
    }

    std::deque<std::function<void()>> batch;
    batch.swap(m_mailbox);
    lock.unlock();

    int executed = 0;
    while (!batch.empty()) {
        if (m_mailClosed.load(std::memory_order_acquire)) {
            break;
        }
        auto task = std::move(batch.front());
        batch.pop_front();
        task();
        ++executed;
    }
    return executed;
}

void LinkCore::setDispatchHook(comm::DispatchHook hook) {
    auto holder = hook ? std::make_shared<comm::DispatchHook>(std::move(hook)) : nullptr;
    std::lock_guard<std::mutex> lock(m_handlerMutex);
    m_hook = std::move(holder);
}

void LinkCore::clearDispatchHook() noexcept {
    std::lock_guard<std::mutex> lock(m_handlerMutex);
    m_hook.reset();
}

void LinkCore::waitInflightCallbacks() noexcept {
    if (t_inCallback) {
        return;
    }
    std::unique_lock<std::mutex> lock(m_callbackMutex);
    m_callbackCv.wait_for(lock, std::chrono::milliseconds(kDetachTimeoutMs),
                          [this] { return m_inflightCallbacks == 0; });
}

comm::Endpoint LinkCore::localEndpoint() const {
    return doLocalEndpoint();
}

std::size_t LinkCore::pendingSendBytes() const noexcept {
    return m_pendingBytes.load();
}

comm::LinkStats LinkCore::stats() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_stats;
}

}
