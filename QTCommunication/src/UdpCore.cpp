#include "UdpCore.h"

#include <mstcpip.h>

namespace qtc {

using qtc::Completion;
using qtc::LinkCore;
using qtc::PendingWrite;
using qtc::SendTarget;

UdpCore::UdpCore() : LinkCore(comm::LinkKind::Udp) {}
UdpCore::~UdpCore() = default;

comm::Endpoint UdpCore::doLocalEndpoint() const {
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

bool UdpCore::supportsTarget(SendTarget target) const {
    return target == SendTarget::Connected || target == SendTarget::Endpoint;
}

void UdpCore::disableIcmpReset() noexcept {
    try {
        BOOL disable = FALSE;
        DWORD returned = 0;
        ::WSAIoctl(static_cast<SOCKET>(m_socket->native_handle()), SIO_UDP_CONNRESET,
                   &disable, sizeof(disable), nullptr, 0, &returned, nullptr, nullptr);
    } catch (...) {
    }
}

void UdpCore::settle(const std::shared_ptr<Completion>& done, bool ok,
                     comm::ErrorCode code, const std::string& message) {
    if (m_settled) {
        return;
    }
    m_settled = true;
    finishOpen(done, ok, code, message);
}

void UdpCore::startOpen(const std::shared_ptr<Completion>& done) {
    m_settled = false;
    m_connected = false;

    std::error_code ec;
    const std::string bindHost = m_config.udp.bindHost.empty() ? "0.0.0.0" : m_config.udp.bindHost;
    const auto bindAddress = asio::ip::make_address(bindHost, ec);
    if (ec) {
        settle(done, false, comm::ErrorCode::InvalidArgument, "绑定地址非法: " + bindHost);
        return;
    }

    m_socket = std::make_unique<asio::ip::udp::socket>(ioStrand());
    const asio::ip::udp::endpoint bindEndpoint(bindAddress, m_config.udp.bindPort);
    m_socket->open(bindEndpoint.protocol(), ec);
    if (!ec) {
        m_socket->set_option(asio::socket_base::reuse_address(true), ec);
    }
    if (!ec && m_config.udp.enableBroadcast) {
        m_socket->set_option(asio::socket_base::broadcast(true), ec);
    }
    if (!ec) {
        m_socket->bind(bindEndpoint, ec);
    }
    if (ec) {
        settle(done, false, qtc::mapAsioError(ec), "UDP 绑定失败: " + qtc::describeError(ec));
        return;
    }

    disableIcmpReset();

    m_config.options.frame.mode = comm::FrameConfig::Mode::Raw;
    m_config.udp.options.frame.mode = comm::FrameConfig::Mode::Raw;

    std::error_code ignored;
    comm::Endpoint local;
    local.address = bindHost;
    local.port = m_socket->local_endpoint(ignored).port();

    if (m_config.udp.peerHost.empty()) {
        notifyConnected(local);
        settle(done, true, comm::ErrorCode::None, std::string());
        return;
    }

    m_resolver = std::make_unique<asio::ip::udp::resolver>(ioStrand());
    auto self = std::static_pointer_cast<UdpCore>(shared_from_this());
    const std::string peerHost = m_config.udp.peerHost;
    const std::string peerPort = std::to_string(m_config.udp.peerPort);

    m_resolver->async_resolve(peerHost, peerPort,
        [self, done, local](const std::error_code& resolveEc,
                            asio::ip::udp::resolver::results_type results) {
            if (resolveEc || results.empty()) {
                self->settle(done, false, comm::ErrorCode::DnsResolveFailed,
                             "UDP 对端解析失败: " + qtc::describeError(resolveEc));
                return;
            }
            std::error_code connectEc;
            self->m_peer = results.begin()->endpoint();
            self->m_socket->connect(self->m_peer, connectEc);
            if (connectEc) {
                self->settle(done, false, qtc::mapAsioError(connectEc),
                             "UDP connect 失败: " + qtc::describeError(connectEc));
                return;
            }
            self->m_connected = true;
            self->notifyConnected(local);
            self->settle(done, true, comm::ErrorCode::None, std::string());
        });
}

void UdpCore::doStartRead() {
    if (!m_socket || !m_socket->is_open()) {
        return;
    }
    auto self = std::static_pointer_cast<UdpCore>(shared_from_this());
    m_socket->async_receive_from(asio::buffer(m_buffer), m_peer,
        [self](const std::error_code& ec, std::size_t transferred) {
            const bool icmpReset = (ec == asio::error::connection_reset
                                    || ec == asio::error::connection_refused);
            if (icmpReset) {
                if (self->state() == comm::ConnectionState::Connected) {
                    self->doStartRead();
                }
                return;
            }
            const bool truncated = (ec == asio::error::message_size);
            if (ec && !truncated) {
                self->onReceiveFailed(ec);
                return;
            }

            comm::Endpoint from;
            std::error_code ignored;
            from.address = self->m_peer.address().to_string();
            from.port = self->m_peer.port();

            self->onBytesReceived(self->m_buffer.data(), transferred, from);
            if (self->state() == comm::ConnectionState::Connected) {
                self->doStartRead();
            }
        });
}

void UdpCore::doWrite(const std::shared_ptr<PendingWrite>& write) {
    if (!m_socket || !m_socket->is_open()) {
        onWriteCompleted(write, asio::error::bad_descriptor, 0);
        return;
    }
    auto self = std::static_pointer_cast<UdpCore>(shared_from_this());
    const std::uint8_t* begin = write->data->data() + write->offset;
    const std::size_t remain = write->data->size() - write->offset;

    if (write->hasTarget) {
        std::error_code ec;
        const auto address = asio::ip::make_address(write->target.address, ec);
        if (ec) {
            onWriteCompleted(write, asio::error::invalid_argument, 0);
            return;
        }
        const asio::ip::udp::endpoint target(address, write->target.port);
        m_socket->async_send_to(asio::buffer(begin, remain), target,
            [self, write](const std::error_code& ec2, std::size_t transferred) {
                self->onWriteCompleted(write, ec2, transferred);
            });
        return;
    }

    if (!m_connected) {
        onWriteCompleted(write, asio::error::not_connected, 0);
        return;
    }
    m_socket->async_send(asio::buffer(begin, remain),
        [self, write](const std::error_code& ec2, std::size_t transferred) {
            self->onWriteCompleted(write, ec2, transferred);
        });
}

void UdpCore::doCancel() {
    try {
        if (m_socket && m_socket->is_open()) {
            m_socket->cancel();
        }
    } catch (...) {
    }
}

void UdpCore::doCloseHandle() {
    std::error_code ignored;
    if (m_socket) {
        m_socket->close(ignored);
    }
}

}
