#pragma once

#include <array>

#include "AsioPrefix.h"
#include "LinkCore.h"

namespace qtc {

class SerialCore final : public qtc::LinkCore {
public:
    SerialCore();
    ~SerialCore() override;

    comm::Endpoint doLocalEndpoint() const override;

protected:
    void startOpen(const std::shared_ptr<qtc::Completion>& done) override;
    void doStartRead() override;
    void doWrite(const std::shared_ptr<qtc::PendingWrite>& write) override;
    void doCancel() override;
    void doCloseHandle() override;

private:
    void settle(const std::shared_ptr<qtc::Completion>& done, bool ok,
                comm::ErrorCode code, const std::string& message);
    void applyOptions();

    std::unique_ptr<asio::serial_port> m_port;
    std::array<std::uint8_t, 4096> m_buffer{};
    std::string m_portName;
    bool m_settled = false;
};

}
