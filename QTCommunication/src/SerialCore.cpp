#include "SerialCore.h"

#include <windows.h>

namespace qtc {

using qtc::Completion;
using qtc::LinkCore;
using qtc::PendingWrite;

namespace {

comm::ErrorCode classifyOpenError(const std::error_code& ec) {
    const int raw = ec.value();
    if (raw == 2 || raw == 3 || ec == std::errc::no_such_file_or_directory) {
        return comm::ErrorCode::PortNotFound;
    }
    if (raw == 5 || ec == asio::error::access_denied || ec == std::errc::permission_denied) {
        return comm::ErrorCode::PortBusy;
    }
    return qtc::mapAsioError(ec);
}

}

SerialCore::SerialCore() : LinkCore(comm::LinkKind::Serial) {}
SerialCore::~SerialCore() = default;

comm::Endpoint SerialCore::doLocalEndpoint() const {
    comm::Endpoint result;
    result.address = m_portName;
    return result;
}

void SerialCore::settle(const std::shared_ptr<Completion>& done, bool ok,
                        comm::ErrorCode code, const std::string& message) {
    if (m_settled) {
        return;
    }
    m_settled = true;
    finishOpen(done, ok, code, message);
}

void SerialCore::applyOptions() {
    std::error_code ec;
    m_port->set_option(asio::serial_port_base::baud_rate(m_config.serial.baudRate), ec);
    m_port->set_option(asio::serial_port_base::character_size(m_config.serial.dataBits), ec);
    m_port->set_option(asio::serial_port_base::stop_bits(
        m_config.serial.stopBits == comm::SerialConfig::StopBits::Two
            ? asio::serial_port_base::stop_bits::two
            : (m_config.serial.stopBits == comm::SerialConfig::StopBits::OnePointFive
                   ? asio::serial_port_base::stop_bits::onepointfive
                   : asio::serial_port_base::stop_bits::one)), ec);

    asio::serial_port_base::parity::type parity = asio::serial_port_base::parity::none;
    switch (m_config.serial.parity) {
    case comm::SerialConfig::Parity::Odd:   parity = asio::serial_port_base::parity::odd; break;
    case comm::SerialConfig::Parity::Even:  parity = asio::serial_port_base::parity::even; break;
    case comm::SerialConfig::Parity::Mark:
    case comm::SerialConfig::Parity::Space:
    case comm::SerialConfig::Parity::None:
    default: break;
    }
    m_port->set_option(asio::serial_port_base::parity(parity), ec);

    asio::serial_port_base::flow_control::type flow = asio::serial_port_base::flow_control::none;
    switch (m_config.serial.flow) {
    case comm::SerialConfig::Flow::RtsCts:  flow = asio::serial_port_base::flow_control::hardware; break;
    case comm::SerialConfig::Flow::XonXoff: flow = asio::serial_port_base::flow_control::software; break;
    case comm::SerialConfig::Flow::None:
    default: break;
    }
    m_port->set_option(asio::serial_port_base::flow_control(flow), ec);
}

void SerialCore::startOpen(const std::shared_ptr<Completion>& done) {
    m_settled = false;
    m_portName = m_config.serial.portName;
    m_port = std::make_unique<asio::serial_port>(ioStrand());

    std::error_code ec;
    m_port->open(m_portName, ec);
    if (ec) {
        settle(done, false, classifyOpenError(ec),
               "打开串口失败: " + m_portName + " " + qtc::describeError(ec));
        return;
    }
    applyOptions();

    notifyConnected(doLocalEndpoint());
    settle(done, true, comm::ErrorCode::None, std::string());
}

void SerialCore::doStartRead() {
    if (!m_port || !m_port->is_open()) {
        return;
    }
    auto self = std::static_pointer_cast<SerialCore>(shared_from_this());
    m_port->async_read_some(asio::buffer(m_buffer),
        [self](const std::error_code& ec, std::size_t transferred) {
            if (ec == asio::error::operation_aborted) {
                return;
            }
            if (ec) {
                HANDLE handle = reinterpret_cast<HANDLE>(self->m_port->native_handle());
                COMSTAT status{};
                DWORD errors = 0;
                if (!::ClearCommError(handle, &errors, &status)) {
                    self->notifyLost(comm::ErrorCode::DeviceLost, "串口设备已断开");
                    self->doCancel();
                    return;
                }
                self->onReceiveFailed(ec);
                return;
            }
            comm::Endpoint from;
            from.address = self->m_portName;
            self->onBytesReceived(self->m_buffer.data(), transferred, from);
            if (self->state() == comm::ConnectionState::Connected) {
                self->doStartRead();
            }
        });
}

void SerialCore::doWrite(const std::shared_ptr<PendingWrite>& write) {
    if (!m_port || !m_port->is_open()) {
        onWriteCompleted(write, asio::error::bad_descriptor, 0);
        return;
    }
    auto self = std::static_pointer_cast<SerialCore>(shared_from_this());
    const std::uint8_t* begin = write->data->data() + write->offset;
    const std::size_t remain = write->data->size() - write->offset;
    asio::async_write(*m_port, asio::buffer(begin, remain),
        [self, write](const std::error_code& ec, std::size_t transferred) {
            self->onWriteCompleted(write, ec, transferred);
        });
}

void SerialCore::doCancel() {
    try {
        if (m_port && m_port->is_open()) {
            m_port->cancel();
        }
    } catch (...) {
    }
}

void SerialCore::doCloseHandle() {
    std::error_code ignored;
    if (m_port) {
        m_port->close(ignored);
    }
}

}
