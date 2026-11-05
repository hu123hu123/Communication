#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

namespace testbed {

/// TCP 回显：把收到的字节原样发回。每个连接一个线程。
class TcpEchoServer {
public:
    ~TcpEchoServer() { stop(); }

    /// port = 0 表示由系统分配，实际端口用 port() 取。
    bool start(unsigned short port = 0) {
        m_listen = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (m_listen == INVALID_SOCKET) {
            return false;
        }
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
        addr.sin_port = ::htons(port);
        if (::bind(m_listen, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
            return false;
        }
        int length = sizeof(addr);
        ::getsockname(m_listen, reinterpret_cast<sockaddr*>(&addr), &length);
        m_port = ::ntohs(addr.sin_port);
        if (::listen(m_listen, 16) == SOCKET_ERROR) {
            return false;
        }
        m_thread = std::thread([this] { acceptLoop(); });
        return true;
    }

    void stop() {
        m_stop = true;
        if (m_listen != INVALID_SOCKET) {
            ::closesocket(m_listen);
            m_listen = INVALID_SOCKET;
        }
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    unsigned short port() const { return m_port; }

    /// 强制断开所有已接入的客户端（模拟对端异常断开，触发 PeerClosed）。
    void dropClients() {
        std::lock_guard<std::mutex> lock(m_clientMutex);
        for (SOCKET s : m_clients) {
            ::shutdown(s, SD_BOTH);
            ::closesocket(s);
        }
        m_clients.clear();
    }

    /// kickAll 语义别名：踢掉全部客户端，供自动重连用例使用。
    void kickAll() { dropClients(); }

private:
    void acceptLoop() {
        while (!m_stop) {
            SOCKET client = ::accept(m_listen, nullptr, nullptr);
            if (client == INVALID_SOCKET) {
                return;
            }
            {
                std::lock_guard<std::mutex> lock(m_clientMutex);
                m_clients.push_back(client);
            }
            std::thread([this, client] {
                char buffer[4096];
                while (true) {
                    const int received = ::recv(client, buffer, sizeof(buffer), 0);
                    if (received <= 0) {
                        break;
                    }
                    int sent = 0;
                    while (sent < received) {
                        const int chunk = ::send(client, buffer + sent, received - sent, 0);
                        if (chunk <= 0) {
                            break;
                        }
                        sent += chunk;
                    }
                    if (sent < received) {
                        break;
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(m_clientMutex);
                    m_clients.erase(std::remove(m_clients.begin(), m_clients.end(), client),
                                    m_clients.end());
                }
                ::closesocket(client);
            }).detach();
        }
    }

    SOCKET m_listen = INVALID_SOCKET;
    unsigned short m_port = 0;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
    std::mutex m_clientMutex;
    std::vector<SOCKET> m_clients;
};

/// UDP 回显：收到一个报文就原样发回。
class UdpEchoServer {
public:
    ~UdpEchoServer() { stop(); }

    bool start(unsigned short port = 0) {
        m_sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (m_sock == INVALID_SOCKET) {
            return false;
        }
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
        addr.sin_port = ::htons(port);
        if (::bind(m_sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
            return false;
        }
        int length = sizeof(addr);
        ::getsockname(m_sock, reinterpret_cast<sockaddr*>(&addr), &length);
        m_port = ::ntohs(addr.sin_port);
        m_thread = std::thread([this] {
            std::vector<char> buffer(65536);
            while (!m_stop) {
                sockaddr_in from{};
                int fromLength = sizeof(from);
                const int received = ::recvfrom(m_sock, buffer.data(), static_cast<int>(buffer.size()),
                                                0, reinterpret_cast<sockaddr*>(&from), &fromLength);
                if (received <= 0) {
                    continue;
                }
                ::sendto(m_sock, buffer.data(), received, 0,
                         reinterpret_cast<sockaddr*>(&from), fromLength);
            }
        });
        return true;
    }

    void stop() {
        m_stop = true;
        if (m_sock != INVALID_SOCKET) {
            ::closesocket(m_sock);
            m_sock = INVALID_SOCKET;
        }
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    unsigned short port() const { return m_port; }

private:
    SOCKET m_sock = INVALID_SOCKET;
    unsigned short m_port = 0;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

}
