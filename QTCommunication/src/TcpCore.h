#pragma once

#include <array>
#include <map>
#include <mutex>
#include <vector>

#include "AsioPrefix.h"
#include "LinkCore.h"

namespace qtc {

/// TCP 主动连接。
class TcpClientCore final : public qtc::LinkCore {
public:
    TcpClientCore();
    ~TcpClientCore() override;

    comm::Endpoint doLocalEndpoint() const override;

protected:
    void startOpen(const std::shared_ptr<qtc::Completion>& done) override;
    void doStartRead() override;
    void doWrite(const std::shared_ptr<qtc::PendingWrite>& write) override;
    void doCancel() override;
    void doCloseHandle() override;

private:
    void settleOpen(const std::shared_ptr<qtc::Completion>& done, bool ok,
                    comm::ErrorCode code, const std::string& message);

    std::unique_ptr<asio::ip::tcp::socket> m_socket;
    std::unique_ptr<asio::ip::tcp::resolver> m_resolver;
    std::unique_ptr<asio::steady_timer> m_timer;
    std::array<std::uint8_t, 65536> m_readBuffer{};
    comm::Endpoint m_peer;
    bool m_openSettled = false;
};

/// TCP 监听，支持多会话。发送用 sendToSession（定向）或 sendToAll（广播）；
/// 没有面向"整条链路"的 send（send() 返回 NotSupported）——多对端时它没有语义。
class TcpServerCore final : public qtc::LinkCore {
public:
    TcpServerCore();
    ~TcpServerCore() override;

    comm::Endpoint doLocalEndpoint() const override;
    bool supportsTarget(qtc::SendTarget target) const override;
    std::vector<std::uint32_t> doSessionIds() override;

protected:
    void startOpen(const std::shared_ptr<qtc::Completion>& done) override;
    void doStartRead() override;
    void doWrite(const std::shared_ptr<qtc::PendingWrite>& write) override;
    void doCancel() override;
    void doCloseHandle() override;

private:
    struct Session {
        std::uint32_t id = 0;
        std::unique_ptr<asio::ip::tcp::socket> socket;
        std::unique_ptr<qtc::FrameDecoder> decoder;
        std::array<std::uint8_t, 65536> buffer{};
        comm::Endpoint peer;
        bool closing = false;
    };

    void startAccept();
    void startSessionRead(const std::shared_ptr<Session>& session);
    void closeSession(const std::shared_ptr<Session>& session,
                      comm::ErrorCode reason = comm::ErrorCode::PeerClosed,
                      const std::string& detail = std::string());

    std::unique_ptr<asio::ip::tcp::acceptor> m_acceptor;
    std::map<std::uint32_t, std::shared_ptr<Session>> m_sessions;
    /// 会话 id 的线程安全副本（广播要从调用方线程取快照；m_sessions 本身只在 io 线程动）。
    mutable std::mutex m_idMutex;
    std::vector<std::uint32_t> m_liveIds;
    std::uint32_t m_nextSessionId = 1;
    std::uint16_t m_boundPort = 0;
    std::uint64_t m_acceptedSessions = 0;   ///< 本次 open 以来的累计接入数（io strand 专用）
};

}
