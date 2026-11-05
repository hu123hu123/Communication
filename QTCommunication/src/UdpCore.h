#pragma once

#include <array>

#include "AsioPrefix.h"
#include "LinkCore.h"

namespace qtc {

/// UDP：可连接（配置了 peer）也可免连接，免连接时必须用 sendToEndpoint。
class UdpCore final : public qtc::LinkCore {
public:
    UdpCore();
    ~UdpCore() override;

    comm::Endpoint doLocalEndpoint() const override;

protected:
    void startOpen(const std::shared_ptr<qtc::Completion>& done) override;
    void doStartRead() override;
    void doWrite(const std::shared_ptr<qtc::PendingWrite>& write) override;
    void doCancel() override;
    void doCloseHandle() override;
    bool supportsTarget(qtc::SendTarget target) const override;

private:
    void settle(const std::shared_ptr<qtc::Completion>& done, bool ok,
                comm::ErrorCode code, const std::string& message);
    void disableIcmpReset() noexcept;

    std::unique_ptr<asio::ip::udp::socket> m_socket;
    std::unique_ptr<asio::ip::udp::resolver> m_resolver;
    std::array<std::uint8_t, 65536> m_buffer{};
    asio::ip::udp::endpoint m_peer;
    bool m_connected = false;
    bool m_settled = false;
};

}
