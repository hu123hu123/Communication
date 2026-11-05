#include "TcpCore.h"

#include <algorithm>

#include <asio/connect.hpp>

namespace qtc {

using qtc::Completion;
using qtc::FrameDecoder;
using qtc::LinkCore;
using qtc::PendingWrite;
using qtc::SendTarget;

TcpClientCore::TcpClientCore() : LinkCore(comm::LinkKind::TcpClient) {}
TcpClientCore::~TcpClientCore() = default;

comm::Endpoint TcpClientCore::doLocalEndpoint() const {
    comm::Endpoint result;
    if (!m_socket || !m_socket->is_open()) {
        return result;
    }
    std::error_code ec;
    const auto endpoint = m_socket->local_endpoint(ec);
    if (ec) {
        return result;
    }
    result.address = endpoint.address().to_string();
    result.port = endpoint.port();
    return result;
}

void TcpClientCore::settleOpen(const std::shared_ptr<Completion>& done, bool ok,
                               comm::ErrorCode code, const std::string& message) {
    if (m_openSettled) {
        return;
    }
    m_openSettled = true;
    finishOpen(done, ok, code, message);
}

void TcpClientCore::startOpen(const std::shared_ptr<Completion>& done) {
    m_openSettled = false;
    m_socket = std::make_unique<asio::ip::tcp::socket>(ioStrand());
    m_resolver = std::make_unique<asio::ip::tcp::resolver>(ioStrand());
    m_timer = std::make_unique<asio::steady_timer>(ioStrand());
    m_peer = comm::Endpoint{};

    auto self = std::static_pointer_cast<TcpClientCore>(shared_from_this());

    const int timeoutMs = m_config.tcpClient.connectTimeoutMs;
    if (timeoutMs > 0) {
        m_timer->expires_after(std::chrono::milliseconds(timeoutMs));
        m_timer->async_wait([self, done](const std::error_code& ec) {
            if (ec) {
                return;
            }
            std::error_code ignored;
            if (self->m_socket) {
                self->m_socket->close(ignored);
            }
            self->settleOpen(done, false, comm::ErrorCode::ConnectTimeout, "连接超时");
            self->setStateSilently(comm::ConnectionState::Disconnected);
        });
    }

    const std::string host = m_config.tcpClient.remoteHost;
    const std::string port = std::to_string(m_config.tcpClient.remotePort);

    m_resolver->async_resolve(host, port,
        [self, done](const std::error_code& ec, asio::ip::tcp::resolver::results_type results) {
            if (ec) {
                self->settleOpen(done, false, comm::ErrorCode::DnsResolveFailed,
                                 "解析失败: " + qtc::describeError(ec));
                return;
            }
            asio::async_connect(*self->m_socket, results,
                [self, done](const std::error_code& connectEc,
                             const asio::ip::tcp::endpoint& peer) {
                    if (connectEc) {
                        self->settleOpen(done, false, qtc::mapAsioError(connectEc),
                                         "连接失败: " + qtc::describeError(connectEc));
                        return;
                    }
                    std::error_code ignored;
                    try {
                        self->m_timer->cancel();
                    } catch (...) {
                    }
                    self->m_peer.address = peer.address().to_string();
                    self->m_peer.port = peer.port();
                    if (self->m_config.tcpClient.tcpNoDelay) {
                        self->m_socket->set_option(asio::ip::tcp::no_delay(true), ignored);
                    }
                    if (self->m_config.tcpClient.keepAlive) {
                        self->m_socket->set_option(asio::socket_base::keep_alive(true), ignored);
                    }
                    self->notifyConnected(self->m_peer);
                    self->settleOpen(done, true, comm::ErrorCode::None, std::string());
                });
        });
}

void TcpClientCore::doStartRead() {
    if (!m_socket || !m_socket->is_open()) {
        return;
    }
    auto self = std::static_pointer_cast<TcpClientCore>(shared_from_this());
    m_socket->async_read_some(asio::buffer(m_readBuffer),
        [self](const std::error_code& ec, std::size_t transferred) {
            if (ec) {
                self->onReceiveFailed(ec);
                return;
            }
            self->onBytesReceived(self->m_readBuffer.data(), transferred, self->m_peer);
            if (self->state() == comm::ConnectionState::Connected) {
                self->doStartRead();
            }
        });
}

void TcpClientCore::doWrite(const std::shared_ptr<PendingWrite>& write) {
    if (!m_socket || !m_socket->is_open()) {
        onWriteCompleted(write, asio::error::bad_descriptor, 0);
        return;
    }
    auto self = std::static_pointer_cast<TcpClientCore>(shared_from_this());
    const std::uint8_t* begin = write->data->data() + write->offset;
    const std::size_t remain = write->data->size() - write->offset;
    asio::async_write(*m_socket, asio::buffer(begin, remain),
        [self, write](const std::error_code& ec, std::size_t transferred) {
            self->onWriteCompleted(write, ec, transferred);
        });
}

void TcpClientCore::doCancel() {
    try {
        if (m_timer) {
            m_timer->cancel();
        }
        if (m_socket && m_socket->is_open()) {
            m_socket->cancel();
            std::error_code ignored;
            m_socket->shutdown(asio::socket_base::shutdown_both, ignored);
        }
    } catch (...) {
    }
}

void TcpClientCore::doCloseHandle() {
    std::error_code ignored;
    if (m_socket) {
        m_socket->close(ignored);
    }
}

TcpServerCore::TcpServerCore() : LinkCore(comm::LinkKind::TcpServer) {}
TcpServerCore::~TcpServerCore() = default;

comm::Endpoint TcpServerCore::doLocalEndpoint() const {
    comm::Endpoint result;
    if (!m_acceptor || !m_acceptor->is_open()) {
        return result;
    }
    std::error_code ec;
    const auto endpoint = m_acceptor->local_endpoint(ec);
    if (ec) {
        return result;
    }
    result.address = endpoint.address().to_string();
    result.port = endpoint.port();
    return result;
}

bool TcpServerCore::supportsTarget(SendTarget target) const {
    return target == SendTarget::Session;
}

void TcpServerCore::startOpen(const std::shared_ptr<Completion>& done) {
    auto self = std::static_pointer_cast<TcpServerCore>(shared_from_this());
    m_acceptor = std::make_unique<asio::ip::tcp::acceptor>(ioStrand());

    std::error_code ec;
    const std::string host = m_config.tcpServer.bindHost.empty()
                                 ? std::string("0.0.0.0")
                                 : m_config.tcpServer.bindHost;
    const auto address = asio::ip::make_address(host, ec);
    if (ec) {
        std::lock_guard<std::mutex> lock(done->mutex);
        done->ok = false;
        done->code = comm::ErrorCode::InvalidArgument;
        done->message = "监听地址非法: " + host;
        done->done = true;
        done->cv.notify_all();
        return;
    }

    const asio::ip::tcp::endpoint endpoint(address, m_config.tcpServer.bindPort);
    m_acceptor->open(endpoint.protocol(), ec);
    if (!ec) {
        m_acceptor->set_option(asio::socket_base::reuse_address(true), ec);
    }
    if (!ec) {
        m_acceptor->bind(endpoint, ec);
    }
    if (!ec) {
        m_acceptor->listen(m_config.tcpServer.backlog, ec);
    }
    if (ec) {
        std::lock_guard<std::mutex> lock(done->mutex);
        done->ok = false;
        done->code = qtc::mapAsioError(ec);
        done->message = "监听失败: " + qtc::describeError(ec);
        done->done = true;
        done->cv.notify_all();
        return;
    }

    std::error_code ignored;
    m_boundPort = m_acceptor->local_endpoint(ignored).port();

    comm::Endpoint local;
    local.address = host;
    local.port = m_boundPort;

    notifyConnected(local);

    std::lock_guard<std::mutex> lock(done->mutex);
    done->ok = true;
    done->done = true;
    done->cv.notify_all();
}

void TcpServerCore::doStartRead() {
    startAccept();
}

void TcpServerCore::startAccept() {
    if (!m_acceptor || !m_acceptor->is_open()) {
        return;
    }
    if (static_cast<int>(m_sessions.size()) >= m_config.tcpServer.maxSessions) {
        return;
    }

    auto session = std::make_shared<Session>();
    session->id = m_nextSessionId++;
    session->socket = std::make_unique<asio::ip::tcp::socket>(ioStrand());
    session->decoder = std::make_unique<FrameDecoder>(m_config.options.frame);

    auto self = std::static_pointer_cast<TcpServerCore>(shared_from_this());
    m_acceptor->async_accept(*session->socket,
        [self, session](const std::error_code& ec) {
            if (ec) {
                if (ec != asio::error::operation_aborted) {
                    self->startAccept();
                }
                return;
            }
            std::error_code ignored;
            const auto peer = session->socket->remote_endpoint(ignored);
            session->peer.address = peer.address().to_string();
            session->peer.port = peer.port();
            session->peer.connectionId = session->id;

            self->m_sessions[session->id] = session;
            {
                std::lock_guard<std::mutex> lock(self->m_idMutex);
                self->m_liveIds.push_back(session->id);
            }
            ++self->m_acceptedSessions;
            self->setServerSessions(self->m_sessions.size(), self->m_acceptedSessions);
            self->emitSessionAccepted(session->peer);
            self->startSessionRead(session);
            self->startAccept();
        });
}

void TcpServerCore::startSessionRead(const std::shared_ptr<Session>& session) {
    if (session->closing || !session->socket || !session->socket->is_open()) {
        return;
    }
    auto self = std::static_pointer_cast<TcpServerCore>(shared_from_this());
    session->socket->async_read_some(asio::buffer(session->buffer),
        [self, session](const std::error_code& ec, std::size_t transferred) {
            if (ec) {
                if (ec == asio::error::operation_aborted) {
                    self->closeSession(session, comm::ErrorCode::Aborted, std::string());
                } else {
                    self->closeSession(session, qtc::mapAsioError(ec),
                                       qtc::describeError(ec));
                }
                return;
            }
            std::vector<std::vector<std::uint8_t>> frames;
            bool errorFrame = false;
            session->decoder->feed(session->buffer.data(), transferred, frames, errorFrame);
            if (errorFrame) {
                self->closeSession(session, comm::ErrorCode::IoFailure, "分帧错误");
                return;
            }
            self->publishFrames(std::move(frames), session->peer);
            self->startSessionRead(session);
        });
}

void TcpServerCore::closeSession(const std::shared_ptr<Session>& session,
                                 comm::ErrorCode reason, const std::string& detail) {
    if (session->closing) {
        return;
    }
    session->closing = true;
    std::error_code ignored;
    if (session->socket) {
        session->socket->shutdown(asio::socket_base::shutdown_both, ignored);
        session->socket->close(ignored);
    }
    m_sessions.erase(session->id);
    {
        std::lock_guard<std::mutex> lock(m_idMutex);
        m_liveIds.erase(std::remove(m_liveIds.begin(), m_liveIds.end(), session->id),
                        m_liveIds.end());
    }
    setServerSessions(m_sessions.size(), m_acceptedSessions);
    if (!isClosing() && reason != comm::ErrorCode::Aborted) {
        emitDisconnect(session->peer, reason, detail);
    }
    startAccept();
}

void TcpServerCore::doWrite(const std::shared_ptr<PendingWrite>& write) {
    if (!write->hasSession) {
        onWriteCompleted(write, asio::error::bad_descriptor, 0);
        return;
    }
    const auto it = m_sessions.find(write->sessionId);
    if (it == m_sessions.end() || !it->second->socket || !it->second->socket->is_open()) {
        onWriteCompleted(write, asio::error::bad_descriptor, 0);
        return;
    }
    auto session = it->second;
    auto self = std::static_pointer_cast<TcpServerCore>(shared_from_this());
    const std::uint8_t* begin = write->data->data() + write->offset;
    const std::size_t remain = write->data->size() - write->offset;
    asio::async_write(*session->socket, asio::buffer(begin, remain),
        [self, write](const std::error_code& ec, std::size_t transferred) {
            self->onWriteCompleted(write, ec, transferred);
        });
}

void TcpServerCore::doCancel() {
    try {
        if (m_acceptor && m_acceptor->is_open()) {
            m_acceptor->cancel();
        }
        for (auto& entry : m_sessions) {
            if (entry.second->socket && entry.second->socket->is_open()) {
                entry.second->socket->cancel();
            }
        }
    } catch (...) {
    }
}

void TcpServerCore::doCloseHandle() {
    std::error_code ignored;
    if (m_acceptor) {
        m_acceptor->close(ignored);
    }
    for (auto& entry : m_sessions) {
        entry.second->closing = true;
        if (entry.second->socket) {
            entry.second->socket->close(ignored);
        }
    }
    m_sessions.clear();
    {
        std::lock_guard<std::mutex> lock(m_idMutex);
        m_liveIds.clear();
    }
    setServerSessions(0, m_acceptedSessions);
}

std::vector<std::uint32_t> TcpServerCore::doSessionIds() {
    std::lock_guard<std::mutex> lock(m_idMutex);
    return m_liveIds;
}

}
