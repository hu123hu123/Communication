#include "SelfTest.h"

#include <QApplication>
#include <QComboBox>
#include <QTabWidget>
#include <QThread>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <type_traits>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "CommConfigEditors.h"
#include "EchoServer.h"
#include "MainWindow.h"
#include "QTCommunication/CommLink.h"

namespace testbed {
namespace {

int g_passed = 0;
int g_failed = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) {                                                              \
            ++g_passed;                                                          \
        } else {                                                                 \
            ++g_failed;                                                          \
            std::printf("  [FAIL] %s:%d  %s\n", __FILE__, __LINE__, #cond);       \
        }                                                                        \
    } while (0)

#define CHECK_MSG(cond, msg)                                                     \
    do {                                                                         \
        if (cond) {                                                              \
            ++g_passed;                                                          \
        } else {                                                                 \
            ++g_failed;                                                          \
            std::printf("  [FAIL] %s:%d  %s  (%s)\n", __FILE__, __LINE__, #cond,  \
                        std::string(msg).c_str());                                \
        }                                                                        \
    } while (0)

void section(const char* name) {
    std::printf("\n--- %s ---\n", name);
}

// -----------------------------------------------------------------------------
// 4.0.0 测试台适配层。
//
// 库里只剩 ILink 一个基类，发送面拆成能力接口；这些函数把「取能力 → 调用」收在一处，
// 用例主体因此保持与 3.x 相同的写法，只换掉"构造"和"open"两处。
// 能力缺失时返回 false（而不是崩），正好可以用来断言"这条链路不该具备该能力"。
// -----------------------------------------------------------------------------

std::unique_ptr<comm::ILink> makeLink(const char* typeId) {
    std::string error;
    std::unique_ptr<comm::ILink> link = comm::LinkFactory::create(typeId, error);
    if (!link) {
        std::printf("  [FAIL] create(\"%s\"): %s\n", typeId, error.c_str());
    }
    return link;
}

template <class Config>
bool openLink(comm::ILink& link, const Config& config, std::string& error) {
    return link.open(comm::toParams(config), error);
}

template <class... Args>
bool sendLink(comm::ILink& link, Args&&... args) {
    comm::ISender* sender = link.as<comm::ISender>();
    return (sender != nullptr) && sender->send(std::forward<Args>(args)...);
}

template <class... Args>
bool sendSyncLink(comm::ILink& link, Args&&... args) {
    comm::ISender* sender = link.as<comm::ISender>();
    return (sender != nullptr) && sender->sendSync(std::forward<Args>(args)...);
}

template <class... Args>
bool sendToEndpointLink(comm::ILink& link, Args&&... args) {
    comm::IEndpointSender* sender = link.as<comm::IEndpointSender>();
    return (sender != nullptr) && sender->sendToEndpoint(std::forward<Args>(args)...);
}

template <class... Args>
bool sendToEndpointSyncLink(comm::ILink& link, Args&&... args) {
    comm::IEndpointSender* sender = link.as<comm::IEndpointSender>();
    return (sender != nullptr) && sender->sendToEndpointSync(std::forward<Args>(args)...);
}

template <class... Args>
bool sendToSessionLink(comm::ILink& link, Args&&... args) {
    comm::ISessionSender* sender = link.as<comm::ISessionSender>();
    return (sender != nullptr) && sender->sendToSession(std::forward<Args>(args)...);
}

template <class... Args>
bool sendToSessionSyncLink(comm::ILink& link, Args&&... args) {
    comm::ISessionSender* sender = link.as<comm::ISessionSender>();
    return (sender != nullptr) && sender->sendToSessionSync(std::forward<Args>(args)...);
}

template <class... Args>
bool sendToAllLink(comm::ILink& link, Args&&... args) {
    comm::IBroadcaster* broadcaster = link.as<comm::IBroadcaster>();
    return (broadcaster != nullptr) && broadcaster->sendToAll(std::forward<Args>(args)...);
}

/// 记录断开回调。attach 是模板：四个接口都继承 ILink，都有 setDisconnectHandler，
/// 模板化之后每个用例按自己的传输类型传对应接口指针。
class DisconnectRecorder {
public:
    template <typename Link>
    void attach(Link& link) {
        link->setDisconnectHandler([this](const comm::Endpoint& peer, comm::ErrorCode reason,
                                        const std::string& detail) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                ++m_count;
                m_lastPeer = peer;
                m_lastReason = reason;
                m_lastDetail = detail;
            }
            m_cv.notify_all();
        });
    }

    void waitCount(int expected, int timeoutMs) {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                      [&] { return m_count >= expected; });
    }

    int count() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_count;
    }

    comm::Endpoint lastPeer() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_lastPeer;
    }

    comm::ErrorCode lastReason() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_lastReason;
    }

    std::string lastDetail() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_lastDetail;
    }

private:
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    int m_count = 0;
    comm::Endpoint m_lastPeer;
    comm::ErrorCode m_lastReason = comm::ErrorCode::None;
    std::string m_lastDetail;
};

/// 收数据的桶：既能按字节等，也能按帧等。
class DataBucket {
public:
    template <typename Link>
    void attach(Link& link) {
        link->setDataHandler([this](const comm::Endpoint& from, const std::uint8_t* data,
                                   std::size_t size) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_bytes.append(reinterpret_cast<const char*>(data), size);
                m_frames.push_back(std::string(reinterpret_cast<const char*>(data), size));
                m_from = from;
            }
            m_cv.notify_all();
        });
    }

    std::size_t waitBytes(std::size_t expected, int timeoutMs) {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                      [&] { return m_bytes.size() >= expected; });
        return m_bytes.size();
    }

    std::size_t waitFrames(std::size_t expected, int timeoutMs) {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                      [&] { return m_frames.size() >= expected; });
        return m_frames.size();
    }

    std::string takeBytes() {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::string out;
        out.swap(m_bytes);
        return out;
    }

    std::vector<std::string> takeFrames() {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<std::string> out;
        out.swap(m_frames);
        m_bytes.clear();
        return out;
    }

    comm::Endpoint lastFrom() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_from;
    }

private:
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::string m_bytes;
    std::vector<std::string> m_frames;
    comm::Endpoint m_from;
};

comm::TcpClientConfig makeTcpClient(unsigned short port) {
    comm::TcpClientConfig config;
    config.options.name = "selftest-tcp";
    config.remoteHost = "127.0.0.1";
    config.remotePort = port;
    config.connectTimeoutMs = 4000;
    return config;
}

comm::UdpConfig makeUdp(unsigned short peerPort = 0) {
    comm::UdpConfig config;
    config.bindHost = "127.0.0.1";
    config.bindPort = 0;
    if (peerPort != 0) {
        config.peerHost = "127.0.0.1";
        config.peerPort = peerPort;
    }
    return config;
}

void testBasics() {
    section("接口基础语义");

    CHECK_MSG(std::string(comm::version()) == "3.0.0", comm::version());

    auto link = makeLink("tcp-client");
    CHECK(link->state() == comm::ConnectionState::Disconnected);
    CHECK(!link->isOpen());
    CHECK(link->pendingSendBytes() == 0);
    CHECK(link->localEndpoint().port == 0);

    std::string error;
    CHECK(!sendLink(*link, "x", error));
    CHECK_MSG(error.find("NotOpen") != std::string::npos, error);

    comm::ReceiveView view;
    CHECK(!link->receive(view, 10, error));
    CHECK_MSG(error.find("NotOpen") != std::string::npos, error);

    link->close();
    link->close();
    CHECK(link->state() == comm::ConnectionState::Disconnected);

    comm::TcpClientConfig bad;
    CHECK(!openLink(*link, bad, error));
    CHECK_MSG(error.find("remoteHost") != std::string::npos, error);

    comm::LinkKind parsedKind = comm::LinkKind::Serial;
    CHECK(comm::parseLinkKind("kind=tcp-client;remote=127.0.0.1:502", parsedKind, error));
    CHECK(parsedKind == comm::LinkKind::TcpClient);

    comm::TcpClientConfig parsed;
    CHECK(comm::parseConfig("kind=tcp-client;remote=127.0.0.1:502;timeout=2500",
                            parsed, error));
    CHECK_MSG(parsed.remoteHost == "127.0.0.1", parsed.remoteHost);
    CHECK(parsed.remotePort == 502);
    CHECK(parsed.connectTimeoutMs == 2500);

    comm::TcpClientConfig invalid;
    CHECK(!comm::parseConfig("kind=no-such-kind", invalid, error));
    CHECK_MSG(!error.empty(), "解析失败应给出原因");

    comm::TcpClientConfig crossTyped;
    CHECK(!comm::parseConfig("remote=127.0.0.1:502;baud=9600", crossTyped, error));
    CHECK_MSG(error.find("baud") != std::string::npos, error);

    comm::SerialConfig wrongSerial;
    wrongSerial.portName.clear();
    CHECK(!comm::validateConfig(wrongSerial, error));
}

void testTcpSyncEcho(unsigned short port) {
    section("TCP 同步收发");

    auto link = makeLink("tcp-client");
    DisconnectRecorder recorder;
    recorder.attach(link);

    std::string error;
    CHECK_MSG(openLink(*link, makeTcpClient(port), error), error);
    CHECK(link->state() == comm::ConnectionState::Connected);
    CHECK(link->isOpen());
    CHECK(link->localEndpoint().port != 0);

    const std::string payload = "hello-comm-1234567890";
    CHECK(sendLink(*link, payload, error));

    comm::ReceiveView view;
    const bool got = link->receive(view, 2000, error);
    CHECK_MSG(got, error);
    if (got) {
        const std::string echoed(reinterpret_cast<const char*>(view.data), view.size);
        CHECK_MSG(echoed.size() == payload.size(), "长度不一致");
        CHECK(echoed == payload);
    }

    CHECK_MSG(recorder.count() == 0, "连接成功不应触发断开回调");

    link->close();
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    CHECK_MSG(recorder.count() == 0, "主动 close 不应触发断开回调");
    CHECK(!link->isOpen());
    link->clearDisconnectHandler();
}

void testTcpAsyncEcho(unsigned short port) {
    section("TCP 异步接收（回调）");

    auto link = makeLink("tcp-client");
    DataBucket bucket;
    bucket.attach(link);

    std::string error;
    CHECK_MSG(openLink(*link, makeTcpClient(port), error), error);

    const std::string payload = "async-echo-payload";
    CHECK(sendLink(*link, payload, error));
    CHECK_MSG(bucket.waitBytes(payload.size(), 2000) == payload.size(), "异步接收字节数不符");
    CHECK_MSG(bucket.takeBytes() == payload, "内容不一致");

    comm::ReceiveView view;
    CHECK(!link->receive(view, 50, error));
    CHECK_MSG(error.find("数据回调") != std::string::npos, error);

    link->close();
    link->clearDataHandler();
}

void testTcpSendSync(unsigned short port) {
    section("TCP 同步发送 sendSync");

    auto link = makeLink("tcp-client");
    std::string error;
    CHECK_MSG(openLink(*link, makeTcpClient(port), error), error);

    const std::string payload = "sync-send-payload";
    const auto begin = std::chrono::steady_clock::now();
    CHECK_MSG(sendSyncLink(*link, payload, 2000, error), error);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - begin).count();
    CHECK_MSG(elapsed < 1000, "sendSync 耗时异常：" + std::to_string(elapsed));

    comm::ReceiveView view;
    CHECK(link->receive(view, 2000, error));
    if (view.size == payload.size()) {
        CHECK(std::string(reinterpret_cast<const char*>(view.data), view.size) == payload);
    }
    CHECK(link->stats().bytesSent >= payload.size());

    std::size_t written = 0;
    CHECK(sendSyncLink(*link, reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size(),
                        2000, written, error));
    CHECK(written == payload.size());
    link->close();
}

constexpr int kSendThreads = 8;
constexpr int kPerThread = 200;

void testTcpMultiThreadSend(unsigned short port) {
    section("TCP 多线程发送保序");

    auto link = makeLink("tcp-client");
    comm::TcpClientConfig config = makeTcpClient(port);
    config.options.frame.mode = comm::FrameConfig::Mode::Delimiter;
    config.options.frame.delimiter = '\n';

    std::string error;
    CHECK_MSG(openLink(*link, config, error), error);

    DataBucket bucket;
    bucket.attach(link);

    std::vector<std::thread> senders;
    std::atomic<int> enqueueFailures{0};
    for (int t = 0; t < kSendThreads; ++t) {
        senders.emplace_back([&link, &enqueueFailures, t] {
            std::string threadError;
            for (int i = 0; i < kPerThread; ++i) {
                char line[64];
                const int length = std::snprintf(line, sizeof(line), "T%d:%d\n", t, i);
                if (!sendLink(*link, reinterpret_cast<const std::uint8_t*>(line),
                               static_cast<std::size_t>(length), threadError)) {
                    enqueueFailures.fetch_add(1);
                }
            }
        });
    }
    for (std::thread& thread : senders) {
        thread.join();
    }
    CHECK_MSG(enqueueFailures.load() == 0, "入队失败 " + std::to_string(enqueueFailures.load()));

    const std::size_t expected = static_cast<std::size_t>(kSendThreads)
                               * static_cast<std::size_t>(kPerThread);
    const std::size_t got = bucket.waitFrames(expected, 8000);
    const comm::LinkStats stats = link->stats();
    std::printf("  期望帧=%zu 收到帧=%zu | queued=%llu sent=%llu recv=%llu dropped=%llu sendErr=%llu\n",
                expected, got,
                static_cast<unsigned long long>(stats.sendsQueued),
                static_cast<unsigned long long>(stats.bytesSent),
                static_cast<unsigned long long>(stats.bytesReceived),
                static_cast<unsigned long long>(stats.droppedFrames),
                static_cast<unsigned long long>(stats.sendErrors));
    CHECK_MSG(got == expected, "帧数不符：" + std::to_string(got) + "/" + std::to_string(expected));

    const std::vector<std::string> frames = bucket.takeFrames();
    std::vector<int> lastSeq(kSendThreads, -1);
    int badOrder = 0;
    int parsed = 0;
    for (const std::string& frame : frames) {
        int t = -1;
        int seq = -1;
        if (std::sscanf(frame.c_str(), "T%d:%d", &t, &seq) == 2 && t >= 0 && t < kSendThreads) {
            ++parsed;
            if (seq != lastSeq[t] + 1) {
                ++badOrder;
            }
            lastSeq[t] = seq;
        }
    }
    CHECK_MSG(parsed == static_cast<int>(expected), "可解析帧数不符：" + std::to_string(parsed));
    CHECK_MSG(badOrder == 0, "存在乱序或丢帧：" + std::to_string(badOrder));

    link->close();
    link->clearDataHandler();
}

void testReceiveTimeout(unsigned short port) {
    section("接收超时精度");

    auto link = makeLink("tcp-client");
    std::string error;
    CHECK_MSG(openLink(*link, makeTcpClient(port), error), error);

    comm::ReceiveView view;
    const auto begin = std::chrono::steady_clock::now();
    const bool got = link->receive(view, 200, error);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - begin).count();
    CHECK(!got);
    CHECK_MSG(elapsed >= 150 && elapsed < 1200, "超时精度异常：" + std::to_string(elapsed) + "ms");

    const auto begin2 = std::chrono::steady_clock::now();
    link->receive(view, 0, error);
    const auto elapsed2 = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - begin2).count();
    CHECK_MSG(elapsed2 < 50, "timeout=0 应立刻返回");

    link->close();
}

void testTcpOpenFailure() {
    section("TCP 连接失败语义");

    unsigned short closedPort = 0;
    {
        TcpEchoServer temp;
        if (temp.start()) {
            closedPort = temp.port();
        }
        temp.stop();
    }
    if (closedPort == 0) {
        std::printf("  跳过：无法准备关闭端口\n");
        return;
    }

    auto link = makeLink("tcp-client");
    DisconnectRecorder recorder;
    recorder.attach(link);

    comm::TcpClientConfig config = makeTcpClient(closedPort);
    config.connectTimeoutMs = 8000;

    std::string error;
    const bool ok = openLink(*link, config, error);
    std::printf("  open(端口 %u) = %d, error = %s\n", closedPort, ok ? 1 : 0, error.c_str());
    CHECK(!ok);
    CHECK_MSG(error.find("ConnectRefused") != std::string::npos, "应返回 ConnectRefused：" + error);
    CHECK_MSG(recorder.count() == 0, "open 失败不得触发断开回调");
    CHECK(link->state() == comm::ConnectionState::Disconnected);
    link->clearDisconnectHandler();
}

void testUdpEcho(unsigned short port) {
    section("UDP 收发");

    auto link = makeLink("udp");
    std::string error;
    CHECK_MSG(openLink(*link, makeUdp(), error), error);
    CHECK(link->localEndpoint().port != 0);

    const std::string payload = "udp-payload";
    comm::Endpoint target;
    target.address = "127.0.0.1";
    target.port = port;
    CHECK(sendToEndpointLink(*link, target, payload, error));

    comm::ReceiveView view;
    CHECK_MSG(link->receive(view, 2000, error), error);
    if (view.data != nullptr) {
        CHECK(std::string(reinterpret_cast<const char*>(view.data), view.size) == payload);
        CHECK_MSG(view.from.port == port, "来源端口不符");
    }
    link->close();
}

void testUdpIcmpKeepsLink() {
    section("UDP 对端未开端口不应断开链路");

    auto link = makeLink("udp");
    std::string error;
    CHECK_MSG(openLink(*link, makeUdp(), error), error);

    comm::Endpoint target;
    target.address = "127.0.0.1";
    target.port = 9;
    for (int i = 0; i < 20; ++i) {
        sendToEndpointLink(*link, target, "x", error);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    CHECK_MSG(link->state() == comm::ConnectionState::Connected,
              std::string("ICMP 复位不应导致断开，当前状态=")
                  + comm::connectionStateName(link->state()));
    link->close();
}

void testUdpConnectedSync() {
    section("UDP 连接模式 + 同步发送");

    UdpEchoServer server;
    CHECK(server.start());

    auto link = makeLink("udp");
    std::string error;
    CHECK_MSG(openLink(*link, makeUdp(server.port()), error), error);

    const std::string payload = "udp-connected";
    std::size_t written = 0;
    CHECK_MSG(sendSyncLink(*link, reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size(),
                            2000, written, error), error);
    CHECK(written == payload.size());

    comm::ReceiveView view;
    CHECK_MSG(link->receive(view, 2000, error), error);
    if (view.data != nullptr) {
        CHECK(std::string(reinterpret_cast<const char*>(view.data), view.size) == payload);
    }
    link->close();
    server.stop();
}

void testSerialAbsent() {
    section("串口打开失败");

    auto link = makeLink("serial");
    DisconnectRecorder recorder;
    recorder.attach(link);

    comm::SerialConfig config;
    config.portName = "COM250";
    config.baudRate = 115200;

    std::string error;
    const bool ok = openLink(*link, config, error);
    std::printf("  open(COM250) = %d, error = %s\n", ok ? 1 : 0, error.c_str());
    CHECK(!ok);
    CHECK_MSG(error.find("PortNotFound") != std::string::npos
                  || error.find("PortBusy") != std::string::npos, error);
    CHECK_MSG(recorder.count() == 0, "串口打开失败不得触发断开回调");
    link->clearDisconnectHandler();
}

void testCallbackException(unsigned short port) {
    section("回调抛异常不影响收发");

    auto link = makeLink("tcp-client");
    link->setDataHandler([](const comm::Endpoint&, const std::uint8_t*, std::size_t) {
        throw std::runtime_error("我在回调里抛异常");
    });

    std::string error;
    CHECK_MSG(openLink(*link, makeTcpClient(port), error), error);
    CHECK(sendLink(*link, "trigger", error));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    CHECK_MSG(link->stats().callbackExceptions >= 1, "异常未被计数");
    CHECK_MSG(link->state() == comm::ConnectionState::Connected, "回调异常不应影响链路");

    link->close();
    link->clearDataHandler();
}

/// close() 之后用同一对象、同类型重新 open：配置与端点都应换成新的。
///
/// 2.3.0 的这个用例原本叫"同一对象换传输重开"，验证的是判别联合体唯一的技术理由
/// （一个对象 close 后换 kind）。owner 已确认该特性不需要，判别联合体随之删除，
/// 因此这里保留"重开"能力（同类型），跨类型的运行期选型由宿主自持 variant 实现（测试台 MainWindow 演示）。
void testCloseAndReopen(unsigned short port) {
    section("close 后同类型重开");

    // 4.0.0 起四条链路都从同一个基类派生；类型安全改由能力接口在运行期查询。
    static_assert(std::is_base_of_v<comm::ILink, comm::ILink>, "ILink 自派生恒真");

    auto link = makeLink("tcp-client");
    std::string error;
    comm::TcpClientConfig first = makeTcpClient(port);
    first.connectTimeoutMs = 1234;
    CHECK_MSG(openLink(*link, first, error), error);
    CHECK(comm::paramsAs<comm::TcpClientConfig>(link->params()).connectTimeoutMs == 1234);
    CHECK(link->localEndpoint().port != 0);
    link->close();

    comm::TcpClientConfig second = makeTcpClient(port);
    second.connectTimeoutMs = 4321;
    CHECK_MSG(openLink(*link, second, error), error);
    CHECK(link->state() == comm::ConnectionState::Connected);
    CHECK(comm::paramsAs<comm::TcpClientConfig>(link->params()).connectTimeoutMs == 4321);
    CHECK(link->localEndpoint().port != 0);
    link->close();
}

/// 多实例并存：2 个 TCP 客户端 + 1 个 TCP 服务器 + 1 条 UDP 同时存活。
/// 证明各实例的队列 / 统计 / 状态 / 故障完全隔离——
/// 一个实例 close 或出问题，其余实例照常收发。
void testMultiInstance(unsigned short udpEchoPort) {
    section("多实例并存：2 客户端 + 1 服务器 + 1 UDP");

    auto server = makeLink("tcp-server");
    auto clientA = makeLink("tcp-client");
    auto clientB = makeLink("tcp-client");
    auto udpLink = makeLink("udp");

    comm::TcpServerConfig serverCfg;
    serverCfg.options.name = "selftest-server";
    serverCfg.bindHost = "127.0.0.1";
    serverCfg.bindPort = 0;
    serverCfg.options.frame.mode = comm::FrameConfig::Mode::Delimiter;
    serverCfg.options.frame.delimiter = '\n';

    DataBucket serverIn;
    serverIn.attach(server);

    DisconnectRecorder serverLost;
    serverLost.attach(server);

    std::string error;
    CHECK_MSG(openLink(*server, serverCfg, error), error);
    const unsigned short listenPort = server->localEndpoint().port;
    CHECK_MSG(listenPort != 0, "服务器应拿到监听端口");

    DataBucket inA;
    DataBucket inB;
    inA.attach(clientA);
    inB.attach(clientB);
    CHECK_MSG(openLink(*clientA, makeTcpClient(listenPort), error), error);
    CHECK_MSG(openLink(*clientB, makeTcpClient(listenPort), error), error);
    CHECK(clientA->state() == comm::ConnectionState::Connected);
    CHECK(clientB->state() == comm::ConnectionState::Connected);
    CHECK(server->state() == comm::ConnectionState::Connected);

    CHECK_MSG(openLink(*udpLink, makeUdp(udpEchoPort), error), error);
    DataBucket inUdp;
    inUdp.attach(udpLink);
    const std::string udpPayload = "udp-alive";
    CHECK(sendLink(*udpLink, udpPayload, error));
    CHECK_MSG(inUdp.waitBytes(udpPayload.size(), 2000) == udpPayload.size(),
              "UDP 链路与 TCP 链路并存时应正常回显");
    CHECK(inUdp.takeBytes() == udpPayload);

    CHECK(sendLink(*clientA, "ping-A\n", error));
    CHECK_MSG(serverIn.waitFrames(1, 2000) == 1, "服务器应收到 A 的 1 帧");
    const comm::Endpoint fromA = serverIn.lastFrom();
    CHECK_MSG(fromA.connectionId != 0, "服务器数据回调应带会话 id");
    std::size_t written = 0;
    CHECK_MSG(sendToSessionSyncLink(*server, fromA.connectionId,
             reinterpret_cast<const std::uint8_t*>("pong-A"), 6, 2000, written, error), error);
    CHECK(written == 6);
    CHECK_MSG(inA.waitBytes(6, 2000) == 6, "A 应收到属于自己的回包");
    CHECK(inA.takeBytes() == "pong-A");
    CHECK_MSG(inB.takeBytes().empty(), "B 不应收到 A 的数据");

    CHECK(sendLink(*clientB, "ping-B\n", error));
    CHECK_MSG(serverIn.waitFrames(2, 2000) == 2, "服务器应收到 B 的帧");
    const comm::Endpoint fromB = serverIn.lastFrom();
    CHECK_MSG(fromB.connectionId != fromA.connectionId, "两个客户端应得到不同会话 id");
    CHECK_MSG(sendToSessionSyncLink(*server, fromB.connectionId,
             reinterpret_cast<const std::uint8_t*>("pong-B"), 6, 2000, written, error), error);
    CHECK_MSG(inB.waitBytes(6, 2000) == 6, "B 应收到属于自己的回包");
    CHECK(inB.takeBytes() == "pong-B");
    CHECK_MSG(inA.takeBytes().empty(), "A 不应收到 B 的数据");

    CHECK(clientA->stats().sendsQueued == 1);
    CHECK(clientB->stats().sendsQueued == 1);
    CHECK(server->stats().framesReceived == 2);
    CHECK(server->stats().droppedFrames == 0);
    CHECK(server->stats().sendErrors == 0);

    clientA->close();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK_MSG(server->state() == comm::ConnectionState::Connected,
              "A 断开不应影响服务器链路状态");
    CHECK_MSG(clientB->state() == comm::ConnectionState::Connected, "A 断开不应影响 B");

    serverLost.waitCount(1, 3000);
    CHECK_MSG(serverLost.count() == 1, "客户端断开应触发服务端会话断开事件");
    if (serverLost.count() >= 1) {
        CHECK_MSG(serverLost.lastPeer().connectionId == fromA.connectionId,
                  "会话断开事件应指向 A 的 connectionId");
    }

    CHECK(sendLink(*clientB, "ping-B2\n", error));
    CHECK_MSG(serverIn.waitFrames(3, 2000) == 3, "A 断开后服务器应继续收到 B 的帧");
    const std::uint32_t idB2 = serverIn.lastFrom().connectionId;
    CHECK(idB2 == fromB.connectionId);
    CHECK_MSG(sendToSessionSyncLink(*server, idB2,
             reinterpret_cast<const std::uint8_t*>("pong-B2"), 7, 2000, written, error), error);
    CHECK_MSG(inB.waitBytes(7, 2000) == 7, "A 断开后 B 仍应能收发");
    CHECK(inB.takeBytes() == "pong-B2");

    udpLink->close();
    udpLink->clearDataHandler();
    clientB->close();
    clientB->clearDataHandler();
    clientA->clearDataHandler();
    server->close();
    server->clearDataHandler();
    server->clearDisconnectHandler();
}

/// 异常断开事件：对端踢掉连接 → DisconnectHandler 触发 PeerClosed。
void testDisconnectEvent(TcpEchoServer& server) {
    section("异常断开事件（对端踢出）");

    auto link = makeLink("tcp-client");
    DisconnectRecorder recorder;
    recorder.attach(link);

    std::string error;
    CHECK_MSG(openLink(*link, makeTcpClient(server.port()), error), error);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    server.dropClients();
    recorder.waitCount(1, 3000);
    CHECK_MSG(recorder.count() == 1, "对端异常断开应恰好触发一次");
    if (recorder.count() >= 1) {
        const comm::ErrorCode reason = recorder.lastReason();
        CHECK_MSG(reason == comm::ErrorCode::PeerClosed
                      || reason == comm::ErrorCode::ConnectionReset,
                  comm::errorCodeName(reason));
    }
    CHECK(link->state() == comm::ConnectionState::Disconnected);
    link->clearDisconnectHandler();
}

/// 宿主泵：注册在泵线程 → 回调在泵线程执行；close() 唤醒阻塞的泵退出。
void testPumpAffinity(unsigned short port) {
    section("宿主泵：回调线程亲和 + close 唤醒退出");

    auto link = makeLink("tcp-client");
    std::thread::id pumpTid;
    std::thread::id callbackTid;
    std::string received;
    std::atomic<bool> registered{false};
    std::string pumpExitErr;

    std::thread pump([&] {
        pumpTid = std::this_thread::get_id();
        link->setDataHandler([&](const comm::Endpoint&, const std::uint8_t* data,
                                std::size_t size) {
            callbackTid = std::this_thread::get_id();
            received.assign(reinterpret_cast<const char*>(data), size);
        });
        registered.store(true);
        while (true) {
            std::string err;
            const int n = link->dispatchCallbacks(-1, err);
            if (n < 0) {
                pumpExitErr = err;
                break;
            }
        }
    });
    while (!registered.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    std::string error;
    CHECK_MSG(openLink(*link, makeTcpClient(port), error), error);
    const std::string payload = "pump-affinity";
    CHECK(sendLink(*link, payload, error));

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (received.size() < payload.size()
           && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK_MSG(received == payload, "泵模式下数据应经消息回调送达");
    CHECK_MSG(callbackTid == pumpTid, "消息回调必须在泵（宿主）线程执行");
    CHECK_MSG(link->pendingCallbacks() == 0, "执行后邮箱应清空");

    link->close();
    pump.join();
    CHECK_MSG(pumpExitErr.find("NotOpen") != std::string::npos, pumpExitErr);
}

/// 泵的防误用：未注册不可泵；非宿主线程不可泵。
void testPumpWrongThread() {
    section("泵的防误用校验");

    auto link = makeLink("tcp-client");
    std::string error;
    CHECK(link->dispatchCallbacks(0, error) == -1);
    CHECK_MSG(error.find("NotRegistered") != std::string::npos, error);

    link->setDisconnectHandler([](const comm::Endpoint&, comm::ErrorCode,
                                 const std::string&) {});
    int result = 0;
    std::string threadErr;
    std::thread wrong([&] {
        result = link->dispatchCallbacks(0, threadErr);
    });
    wrong.join();
    CHECK(result == -1);
    CHECK_MSG(threadErr.find("InvalidThread") != std::string::npos, threadErr);
}

/// 分型虚接口：一个接口一条链路，open(自己的 config)，跨类型方法不存在（编译期挡住）。
void testTypedWrappers(unsigned short tcpPort, unsigned short udpPort) {
    section("能力接口：ILink + ISender / IEndpointSender / ISessionSender / IBroadcaster");
    std::string error;

    auto client = makeLink("tcp-client");
    comm::TcpClientConfig tc;
    tc.options.name = "wrap-tcp";
    tc.remoteHost = "127.0.0.1";
    tc.remotePort = tcpPort;
    tc.options.frame.mode = comm::FrameConfig::Mode::Delimiter;
    tc.options.frame.delimiter = '\n';
    CHECK_MSG(openLink(*client, tc, error), error);
    CHECK(client->state() == comm::ConnectionState::Connected);
    CHECK(comm::paramsAs<comm::TcpClientConfig>(client->params()).options.name == "wrap-tcp");
    CHECK(sendLink(*client, "wrap-tcp\n", error));
    comm::ReceiveView view;
    CHECK_MSG(client->receive(view, 2000, error), error);
    CHECK(std::string(reinterpret_cast<const char*>(view.data), view.size) == "wrap-tcp");
    CHECK_MSG(client->stats().bytesSent >= 9, "统计经接口可达");
    client->close();
    CHECK(!client->isOpen());

    auto udp = makeLink("udp");
    comm::UdpConfig uc;
    uc.bindHost = "127.0.0.1";
    CHECK_MSG(openLink(*udp, uc, error), error);
    comm::Endpoint target;
    target.address = "127.0.0.1";
    target.port = udpPort;
    CHECK(sendToEndpointLink(*udp, target, "wrap-udp", error));
    CHECK_MSG(udp->receive(view, 2000, error), error);
    CHECK(std::string(reinterpret_cast<const char*>(view.data), view.size) == "wrap-udp");
    udp->close();

    auto serial = makeLink("serial");
    comm::SerialConfig sc;
    sc.portName = "COM250";
    CHECK(!openLink(*serial, sc, error));
    CHECK_MSG(error.find("PortNotFound") != std::string::npos
                  || error.find("PortBusy") != std::string::npos, error);

    auto server = makeLink("tcp-server");
    comm::TcpServerConfig sv;
    sv.options.name = "wrap-server";
    sv.bindHost = "127.0.0.1";
    sv.options.frame.mode = comm::FrameConfig::Mode::Delimiter;
    sv.options.frame.delimiter = '\n';

    // 会话接入回调：每个客户端 accept 成功后触发一次，peer.connectionId 标识会话
    std::atomic<int> sessionCount{0};
    std::atomic<std::uint32_t> acceptedSessionId{0};
    server->setSessionHandler([&](const comm::Endpoint& peer) {
        sessionCount.fetch_add(1);
        acceptedSessionId.store(peer.connectionId);
    });

    CHECK_MSG(openLink(*server, sv, error), error);
    const unsigned short listenPort = server->localEndpoint().port;
    CHECK(listenPort != 0);

    auto client2 = makeLink("tcp-client");
    comm::TcpClientConfig tc2;
    tc2.remoteHost = "127.0.0.1";
    tc2.remotePort = listenPort;
    CHECK_MSG(openLink(*client2, tc2, error), error);

    // 会话接入回调：客户端连上即触发（不依赖它发数据）
    for (int i = 0; i < 100 && sessionCount.load() < 1; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(sessionCount.load() == 1);
    CHECK(acceptedSessionId.load() != 0);

    CHECK(sendLink(*client2, "wrap-session\n", error));
    CHECK_MSG(server->receive(view, 2000, error), error);
    CHECK(std::string(reinterpret_cast<const char*>(view.data), view.size) == "wrap-session");
    const std::uint32_t sessionId = view.from.connectionId;
    CHECK(sessionId != 0);
    CHECK_MSG(sendToSessionSyncLink(*server, sessionId, "wrap-pong", 2000, error), error);
    CHECK_MSG(client2->receive(view, 2000, error), error);
    CHECK(std::string(reinterpret_cast<const char*>(view.data), view.size) == "wrap-pong");

    // 广播：单会话时 queued == 1
    std::size_t queued = 0;
    CHECK_MSG(sendToAllLink(*server, "broadcast-1", queued, error), error);
    CHECK(queued == 1);
    CHECK_MSG(client2->receive(view, 2000, error), error);
    CHECK(std::string(reinterpret_cast<const char*>(view.data), view.size) == "broadcast-1");

    // 第二个客户端接入后广播：queued == 2，两个会话各收到一份
    auto client3 = makeLink("tcp-client");
    CHECK_MSG(openLink(*client3, tc2, error), error);
    for (int i = 0; i < 100 && server->stats().serverSessionsCurrent < 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(server->stats().serverSessionsCurrent == 2);

    CHECK_MSG(sendToAllLink(*server, "broadcast-2", queued, error), error);
    CHECK(queued == 2);
    CHECK_MSG(client2->receive(view, 2000, error), error);
    CHECK(std::string(reinterpret_cast<const char*>(view.data), view.size) == "broadcast-2");
    CHECK_MSG(client3->receive(view, 2000, error), error);
    CHECK(std::string(reinterpret_cast<const char*>(view.data), view.size) == "broadcast-2");

    // 一个会话断开后广播：只发给剩下的那个
    client3->close();
    for (int i = 0; i < 200 && server->stats().serverSessionsCurrent > 1; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(server->stats().serverSessionsCurrent == 1);
    CHECK_MSG(sendToAllLink(*server, "broadcast-3", queued, error), error);
    CHECK(queued == 1);
    CHECK_MSG(client2->receive(view, 2000, error), error);
    CHECK(std::string(reinterpret_cast<const char*>(view.data), view.size) == "broadcast-3");

    // 会话全空时广播：返回 false 并给出明确原因（不是静默成功）
    client2->close();
    for (int i = 0; i < 200 && server->stats().serverSessionsCurrent > 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(server->stats().serverSessionsCurrent == 0);
    error.clear();
    CHECK(!sendToAllLink(*server, "nobody", queued, error));
    CHECK_MSG(error.find("没有已接入的会话") != std::string::npos, error);

    server->close();
}

/// 分型虚接口：工厂创建、ILink* 多态调用、config() 往返。
/// 承接原 testAnyLink（AnyLink 已随薄壳删除，运行期选型由宿主自持 variant 实现）。
void testTypedInterfaces(unsigned short tcpPort) {
    section("分型虚接口");

    std::string error;
    auto client = makeLink("tcp-client");
    CHECK(client != nullptr);

    comm::ILink* base = client.get();
    CHECK(base != nullptr);
    CHECK(base->state() == comm::ConnectionState::Disconnected);

    // 连接回调：open 成功时恰好触发一次，带回本地端点
    std::atomic<int> connectCount{0};
    std::atomic<unsigned short> connectPort{0};
    client->setConnectHandler([&](const comm::Endpoint& local) {
        connectCount.fetch_add(1);
        connectPort.store(local.port);
    });

    CHECK_MSG(openLink(*client, makeTcpClient(tcpPort), error), error);
    CHECK(base->state() == comm::ConnectionState::Connected);
    for (int i = 0; i < 100 && connectCount.load() < 1; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(connectCount.load() == 1);
    CHECK(connectPort.load() != 0);

    CHECK(sendLink(*client, "typed-iface", error));
    comm::ReceiveView view;
    CHECK_MSG(client->receive(view, 2000, error), error);
    CHECK(std::string(reinterpret_cast<const char*>(view.data), view.size) == "typed-iface");

    const comm::TcpClientConfig cfg = comm::paramsAs<comm::TcpClientConfig>(client->params());
    CHECK(cfg.remotePort == tcpPort);

    base->close();
    CHECK(base->state() == comm::ConnectionState::Disconnected);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(connectCount.load() == 1);   // 主动 close 不触发连接回调

    auto tcpServer = makeLink("tcp-server");
    auto udp = makeLink("udp");
    auto serial = makeLink("serial");
    CHECK(tcpServer != nullptr);
    CHECK(udp != nullptr);
    CHECK(serial != nullptr);
    CHECK(udp->state() == comm::ConnectionState::Disconnected);
    CHECK(comm::paramsAs<comm::UdpConfig>(udp->params()).bindHost.empty());
    CHECK(comm::paramsAs<comm::SerialConfig>(serial->params()).portName == "COM1");

}

/// 逐条覆盖 validateOptions / 四份 validateConfig 的可构造非法值：
/// 每条都要求返回 false **且 error 非空**（否则调用方拿不到原因）。
void testTypedConfigValidation() {
    section("分型配置校验边界");

    std::string error;

    comm::TcpClientConfig client;
    CHECK(!comm::validateConfig(client, error));
    CHECK_MSG(error.find("remoteHost") != std::string::npos, error);

    error.clear();
    client.remoteHost = "127.0.0.1";
    client.remotePort = 0;
    CHECK(!comm::validateConfig(client, error));
    CHECK_MSG(error.find("remotePort") != std::string::npos, error);

    error.clear();
    client.remotePort = 502;
    client.connectTimeoutMs = -1;
    CHECK(!comm::validateConfig(client, error));
    CHECK_MSG(error.find("connectTimeoutMs") != std::string::npos, error);

    comm::TcpServerConfig server;
    error.clear();
    server.maxSessions = 0;
    CHECK(!comm::validateConfig(server, error));
    CHECK_MSG(error.find("maxSessions") != std::string::npos, error);

    error.clear();
    server.maxSessions = 64;
    server.backlog = 0;
    CHECK(!comm::validateConfig(server, error));
    CHECK_MSG(error.find("backlog") != std::string::npos, error);

    comm::UdpConfig udp;
    error.clear();
    udp.peerHost = "127.0.0.1";
    udp.peerPort = 0;
    CHECK(!comm::validateConfig(udp, error));
    CHECK_MSG(error.find("peerPort") != std::string::npos, error);

    error.clear();
    udp.peerHost.clear();
    udp.maxDatagram = 0;
    CHECK(!comm::validateConfig(udp, error));
    CHECK_MSG(error.find("maxDatagram") != std::string::npos, error);

    error.clear();
    udp.maxDatagram = 65508;
    CHECK(!comm::validateConfig(udp, error));
    CHECK_MSG(error.find("maxDatagram") != std::string::npos, error);

    comm::SerialConfig serial;
    error.clear();
    serial.portName.clear();
    CHECK(!comm::validateConfig(serial, error));
    CHECK_MSG(error.find("portName") != std::string::npos, error);

    error.clear();
    serial.portName = "COM1";
    serial.baudRate = 0;
    CHECK(!comm::validateConfig(serial, error));
    CHECK_MSG(error.find("baudRate") != std::string::npos, error);

    error.clear();
    serial.baudRate = 115200;
    serial.dataBits = 4;
    CHECK(!comm::validateConfig(serial, error));
    CHECK_MSG(error.find("dataBits") != std::string::npos, error);

    comm::LinkOptions options;
    error.clear();
    options.reconnect.enabled = true;
    options.reconnect.intervalMs = 5000;
    options.reconnect.maxIntervalMs = 1000;
    CHECK(!comm::validateOptions(options, error));
    CHECK_MSG(error.find("intervalMs") != std::string::npos, error);

    error.clear();
    options.reconnect.enabled = false;
    options.frame.lengthFieldBytes = 3;
    CHECK(!comm::validateOptions(options, error));
    CHECK_MSG(error.find("lengthFieldBytes") != std::string::npos, error);

    error.clear();
    options.frame.lengthFieldBytes = 4;
    options.maxPendingFrames = 0;
    CHECK(!comm::validateOptions(options, error));
    CHECK_MSG(error.find("maxPendingFrames") != std::string::npos, error);

    comm::LinkOptions defaultOptions;
    error.clear();
    CHECK_MSG(comm::validateOptions(defaultOptions, error), error);

    comm::TcpClientConfig okClient;
    okClient.remoteHost = "127.0.0.1";
    okClient.remotePort = 502;
    CHECK_MSG(comm::validateConfig(okClient, error), error);

    comm::TcpServerConfig okServer;
    CHECK_MSG(comm::validateConfig(okServer, error), error);

    comm::UdpConfig okUdp;
    CHECK_MSG(comm::validateConfig(okUdp, error), error);

    comm::SerialConfig okSerial;
    CHECK_MSG(comm::validateConfig(okSerial, error), error);

    comm::UdpConfig udpWithFrame;
    udpWithFrame.options.frame.mode = comm::FrameConfig::Mode::LengthPrefix;
    CHECK_MSG(comm::validateConfig(udpWithFrame, error), error);
}

comm::TcpClientConfig makeReconnectTcpClient(unsigned short port, int intervalMs,
                                             int maxIntervalMs, int maxAttempts) {
    comm::TcpClientConfig config = makeTcpClient(port);
    config.options.reconnect.enabled = true;
    config.options.reconnect.intervalMs = intervalMs;
    config.options.reconnect.maxIntervalMs = maxIntervalMs;
    config.options.reconnect.maxAttempts = maxAttempts;
    return config;
}

/// ST-R1：回环踢断 → 自动重连成功（断开回调恰 1 次 + detail 标记 + 静默恢复 + 回显可用）。
void testAutoReconnectRecover() {
    section("自动重连：踢断后重连成功");

    TcpEchoServer server;
    CHECK(server.start());

    auto link = makeLink("tcp-client");
    DisconnectRecorder recorder;
    recorder.attach(link);
    DataBucket bucket;
    bucket.attach(link);

    std::string error;
    CHECK_MSG(openLink(*link, makeReconnectTcpClient(server.port(), 50, 200, 0), error), error);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    server.kickAll();
    recorder.waitCount(1, 3000);
    CHECK_MSG(recorder.count() == 1, "链路丢失应恰好触发 1 次断开回调");
    if (recorder.count() >= 1) {
        CHECK_MSG(recorder.lastDetail().find("将自动重连") != std::string::npos,
                  "detail 应含（将自动重连）标记：" + recorder.lastDetail());
    }

    bool recovered = false;
    for (int i = 0; i < 100; ++i) {
        if (link->state() == comm::ConnectionState::Connected) {
            recovered = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK_MSG(recovered, "重连应在 1s 内恢复 Connected");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK_MSG(recorder.count() == 1, "重连过程与成功不应触发更多回调");
    CHECK_MSG(link->stats().reconnects == 1,
              "reconnects 应为 1（成功那次也计），实际 "
                  + std::to_string(link->stats().reconnects));

    const std::string payload = "reconnect-echo";
    CHECK(sendLink(*link, payload, error));
    CHECK_MSG(bucket.waitBytes(payload.size(), 2000) == payload.size(), "重连后应能继续回显");

    link->close();
    link->clearDataHandler();
    link->clearDisconnectHandler();
    server.stop();
}

/// ST-R2：对端持续拒绝 → 重试 maxAttempts 次后停止，全程无额外回调。
void testAutoReconnectMaxAttempts() {
    section("自动重连：maxAttempts 上限");

    TcpEchoServer server;
    CHECK(server.start());

    auto link = makeLink("tcp-client");
    DisconnectRecorder recorder;
    recorder.attach(link);

    std::string error;
    CHECK_MSG(openLink(*link, makeReconnectTcpClient(server.port(), 30, 120, 2), error), error);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    server.kickAll();
    server.stop();
    recorder.waitCount(1, 3000);
    CHECK_MSG(recorder.count() == 1, "链路丢失应恰好 1 次断开回调");

    bool reached = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < deadline) {
        if (link->stats().reconnects >= 2) {
            reached = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK_MSG(reached, "应发起 2 次重连尝试，实际 "
                           + std::to_string(link->stats().reconnects));

    bool settled = false;
    auto disconnectedSince = std::chrono::steady_clock::time_point::max();
    const auto settleDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < settleDeadline) {
        const auto now = std::chrono::steady_clock::now();
        if (link->stats().reconnects >= 2) {
            if (link->state() == comm::ConnectionState::Disconnected) {
                if (disconnectedSince == std::chrono::steady_clock::time_point::max()) {
                    disconnectedSince = now;
                }
                if (now - disconnectedSince >= std::chrono::milliseconds(500)) {
                    settled = true;
                    break;
                }
            } else {
                disconnectedSince = std::chrono::steady_clock::time_point::max();
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK_MSG(settled, "最后一次尝试失败后应回到 Disconnected");

    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    CHECK_MSG(link->stats().reconnects == 2,
              "reconnects 应停在 maxAttempts=2，实际 "
                  + std::to_string(link->stats().reconnects));
    CHECK_MSG(link->state() == comm::ConnectionState::Disconnected,
              "放弃后应保持 Disconnected");
    CHECK_MSG(recorder.count() == 1, "重试失败不应增加断开回调次数");

    link->close();
    link->clearDisconnectHandler();
}

/// ST-R3：重连等待期用户 close() → 撤销重连，泵以 NotOpen 退出，对象可析构。
void testAutoReconnectCloseCancels() {
    section("自动重连：等待期 close 取消重连");

    TcpEchoServer server;
    CHECK(server.start());

    auto link = makeLink("tcp-client");
    DisconnectRecorder recorder;
    recorder.attach(link);

    std::string error;
    CHECK_MSG(openLink(*link, makeReconnectTcpClient(server.port(), 800, 800, 0), error), error);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    CHECK_MSG(link->dispatchCallbacks(0, error) >= 0, "进入宿主泵模式不应失败");

    server.kickAll();
    bool gotLost = false;
    const auto lostDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < lostDeadline) {
        const int n = link->dispatchCallbacks(50, error);
        if (recorder.count() >= 1) {
            gotLost = true;
            break;
        }
        if (n < 0) {
            break;
        }
    }
    CHECK_MSG(recorder.count() == 1 && gotLost, "泵模式下断开回调应送达且恰 1 次");
    if (recorder.count() >= 1) {
        CHECK_MSG(recorder.lastDetail().find("将自动重连") != std::string::npos,
                  "detail 应含（将自动重连）标记：" + recorder.lastDetail());
    }

    link->close();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK_MSG(link->stats().reconnects == 0, "close 后不应再发起任何重连尝试");
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    CHECK_MSG(link->stats().reconnects == 0, "退避定时器应已撤销");

    const int n = link->dispatchCallbacks(100, error);
    CHECK_MSG(n == -1, "close 后泵应退出");
    CHECK_MSG(error.find("NotOpen") != std::string::npos, error);

    link->clearDisconnectHandler();
    server.stop();
}

/// ST-R4：重连等待期宿主 open() → 旧核取消，新配置生效，旧核无后续回调。
void testAutoReconnectHostOpen() {
    section("自动重连：等待期宿主 open() 换新核");

    TcpEchoServer server1;
    TcpEchoServer server2;
    CHECK(server1.start());
    CHECK(server2.start());

    auto link = makeLink("tcp-client");
    DisconnectRecorder recorder;
    recorder.attach(link);
    DataBucket bucket;
    bucket.attach(link);

    std::string error;
    CHECK_MSG(openLink(*link, makeReconnectTcpClient(server1.port(), 1000, 1000, 0), error), error);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    server1.kickAll();
    recorder.waitCount(1, 3000);
    CHECK_MSG(recorder.count() == 1, "链路丢失应恰好 1 次断开回调");

    CHECK_MSG(openLink(*link, makeTcpClient(server2.port()), error), error);
    CHECK_MSG(link->state() == comm::ConnectionState::Connected, "open 新配置应成功");
    CHECK_MSG(link->stats().reconnects == 0, "新核的重连计数应为 0");

    const std::string payload = "host-open-echo";
    CHECK(sendLink(*link, payload, error));
    CHECK_MSG(bucket.waitBytes(payload.size(), 2000) == payload.size(), "新链路应能回显");

    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    CHECK_MSG(recorder.count() == 1, "换核后不应有额外断开回调");

    link->close();
    link->clearDataHandler();
    link->clearDisconnectHandler();
    server1.stop();
    server2.stop();
}

/// ST-R5：泵模式 + 重连 → 等待期泵不退出（邮箱未关），复连后新帧可取。
void testAutoReconnectPumpAlive() {
    section("自动重连：泵模式存活");

    TcpEchoServer server;
    CHECK(server.start());

    auto link = makeLink("tcp-client");
    DisconnectRecorder recorder;
    recorder.attach(link);
    DataBucket bucket;
    bucket.attach(link);

    std::string error;
    CHECK_MSG(openLink(*link, makeReconnectTcpClient(server.port(), 600, 600, 0), error), error);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK_MSG(link->dispatchCallbacks(0, error) >= 0, "进入宿主泵模式不应失败");

    server.kickAll();
    bool gotLost = false;
    const auto lostDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < lostDeadline) {
        const int n = link->dispatchCallbacks(50, error);
        if (recorder.count() >= 1) {
            gotLost = true;
            break;
        }
        if (n < 0) {
            break;
        }
    }
    CHECK_MSG(recorder.count() == 1 && gotLost, "泵模式下断开回调应送达且恰 1 次");

    bool pumpAlive = true;
    std::string pumpError;
    for (int i = 0; i < 6; ++i) {
        const int n = link->dispatchCallbacks(50, pumpError);
        if (n < 0) {
            pumpAlive = false;
            break;
        }
    }
    CHECK_MSG(pumpAlive, "重连等待期内泵不应退出：" + pumpError);

    bool recovered = false;
    for (int i = 0; i < 100; ++i) {
        if (link->state() == comm::ConnectionState::Connected) {
            recovered = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK_MSG(recovered, "重连应在 1s 内恢复 Connected");

    const std::string payload = "pump-reconnect";
    CHECK(sendLink(*link, payload, error));
    const auto echoDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (bucket.waitBytes(payload.size(), 0) < payload.size()
           && std::chrono::steady_clock::now() < echoDeadline) {
        link->dispatchCallbacks(50, error);
    }
    CHECK_MSG(bucket.waitBytes(payload.size(), 2000) == payload.size(),
              "复连后新帧应经邮箱送达");

    link->close();
    link->clearDataHandler();
    link->clearDisconnectHandler();
    server.stop();
}

/// ST-R6：退避序列 ±50% 容差（intervalMs=50, maxIntervalMs=150，3 次失败）。
void testAutoReconnectBackoff() {
    section("自动重连：退避序列（±50% 容差）");

    TcpEchoServer server;
    CHECK(server.start());

    auto link = makeLink("tcp-client");
    DisconnectRecorder recorder;
    recorder.attach(link);

    std::string error;
    CHECK_MSG(openLink(*link, makeReconnectTcpClient(server.port(), 50, 150, 0), error), error);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    server.kickAll();
    server.stop();

    const auto t0 = std::chrono::steady_clock::now();
    const auto nowMs = [&t0] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - t0).count();
    };
    std::vector<long long> starts;
    std::vector<long long> fails;
    int lastR = 0;
    comm::ConnectionState prev = link->state();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < deadline
           && (starts.size() < 3 || fails.size() < 2)) {
        const int r = static_cast<int>(link->stats().reconnects);
        const comm::ConnectionState st = link->state();
        if (r > lastR) {
            starts.push_back(nowMs());
            lastR = r;
        }
        if (prev == comm::ConnectionState::Connecting
            && st == comm::ConnectionState::Disconnected) {
            fails.push_back(nowMs());
        }
        prev = st;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    link->close();
    link->clearDisconnectHandler();

    CHECK_MSG(starts.size() >= 3 && fails.size() >= 2, "应观察到 3 次尝试与 2 次失败");
    if (starts.size() >= 3 && fails.size() >= 2) {
        const long long gap1 = starts[1] - fails[0];
        const long long gap2 = starts[2] - fails[1];
        std::printf("  退避间隔: %lldms / %lldms（期望约 100 / 150）\n", gap1, gap2);
        CHECK_MSG(gap1 >= 50 && gap1 <= 150, "失败→第 2 次发起应 ≈100ms（±50%）："
                                                 + std::to_string(gap1));
        CHECK_MSG(gap2 >= 75 && gap2 <= 225, "失败→第 3 次发起应 ≈150ms（±50%）："
                                                 + std::to_string(gap2));
    }
}

void testSessionStats() {
    section("会话统计（serverSessions 字段）");

    auto server = makeLink("tcp-server");
    comm::TcpServerConfig serverCfg;
    serverCfg.bindHost = "127.0.0.1";
    serverCfg.bindPort = 0;
    serverCfg.options.frame.mode = comm::FrameConfig::Mode::Delimiter;
    serverCfg.options.frame.delimiter = '\n';

    DataBucket serverIn;
    serverIn.attach(server);
    DisconnectRecorder serverLost;
    serverLost.attach(server);

    std::string error;
    CHECK_MSG(openLink(*server, serverCfg, error), error);
    const unsigned short listenPort = server->localEndpoint().port;
    CHECK_MSG(server->stats().serverSessionsCurrent == 0, "初始在册会话应为 0");
    CHECK_MSG(server->stats().serverSessionsAccepted == 0, "初始累计接入应为 0");

    auto clientA = makeLink("tcp-client");
    auto clientB = makeLink("tcp-client");
    CHECK_MSG(openLink(*clientA, makeTcpClient(listenPort), error), error);
    CHECK_MSG(openLink(*clientB, makeTcpClient(listenPort), error), error);
    CHECK(sendLink(*clientA, "s1-a\n", error));
    CHECK(sendLink(*clientB, "s1-b\n", error));
    CHECK_MSG(serverIn.waitFrames(2, 3000) == 2, "两个客户端都应被服务端接受");

    CHECK_MSG(server->stats().serverSessionsCurrent == 2, "在册会话应为 2");
    CHECK_MSG(server->stats().serverSessionsAccepted == 2, "累计接入应为 2");

    clientA->close();
    serverLost.waitCount(1, 3000);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK_MSG(server->stats().serverSessionsCurrent == 1, "断开 1 个后在册应为 1");
    CHECK_MSG(server->stats().serverSessionsAccepted == 2, "累计接入不因断开减少");

    auto tcpClient = makeLink("tcp-client");
    auto udpLink = makeLink("udp");
    CHECK_MSG(openLink(*tcpClient, makeTcpClient(listenPort), error), error);
    CHECK_MSG(openLink(*udpLink, makeUdp(), error), error);
    CHECK(tcpClient->stats().serverSessionsCurrent == 0);
    CHECK(tcpClient->stats().serverSessionsAccepted == 0);
    CHECK(udpLink->stats().serverSessionsCurrent == 0);
    CHECK(udpLink->stats().serverSessionsAccepted == 0);

    server->close();
    CHECK_MSG(server->stats().serverSessionsCurrent == 0, "服务端关闭后在册会话应归 0");

    tcpClient->close();
    udpLink->close();
    clientB->close();
    server->clearDisconnectHandler();
    clientB->clearDataHandler();
}

bool isComFormat(const std::string& name) {
    if (name.size() < 4 || name.compare(0, 3, "COM") != 0) {
        return false;
    }
    for (std::size_t i = 3; i < name.size(); ++i) {
        if (name[i] < '0' || name[i] > '9') {
            return false;
        }
    }
    return true;
}

int comNumber(const std::string& name) {
    int value = 0;
    for (std::size_t i = 3; i < name.size(); ++i) {
        value = value * 10 + (name[i] - '0');
    }
    return value;
}

/// ST-E1/E2：可调用不崩溃、项项合法、数值升序、两次调用结果一致。
void testSerialEnum() {
    section("串口枚举");

    const std::vector<std::string> ports = comm::availableSerialPorts();
    std::printf("  本机串口 %zu 个\n", ports.size());
    for (const std::string& name : ports) {
        CHECK_MSG(isComFormat(name), "端口名应形如 COM[0-9]+：" + name);
    }
    for (std::size_t i = 1; i < ports.size(); ++i) {
        CHECK_MSG(comNumber(ports[i - 1]) < comNumber(ports[i]),
                  "应按端口号数值升序：" + ports[i - 1] + " vs " + ports[i]);
    }
    CHECK_MSG(ports == comm::availableSerialPorts(), "两次枚举结果应一致");
}

/// 四个页面各自是独立控件：`value()` 吐出的就是对象 `open()` 接收的那份 config。
/// 主窗口把这四个控件**提升**后放进 QTabWidget（一页一种传输），这里验证控件自身的往返、
/// 隔离与校验；页签结构由 testMainWindowBuilds 验证。
void testConfigWidgetRoundTrip() {
    section("参数配置控件往返");

    TcpClientEditor tcpClientEditor;
    TcpServerEditor tcpServerEditor;
    UdpEditor udpEditor;
    SerialEditor serialEditor;

    comm::TcpClientConfig tcpClient;
    tcpClient.options.name = "cfg-test";
    tcpClient.remoteHost = "10.1.2.3";
    tcpClient.remotePort = 6553;
    tcpClient.localHost = "10.0.0.1";
    tcpClient.localPort = 1234;
    tcpClient.connectTimeoutMs = 4321;
    tcpClient.tcpNoDelay = false;
    tcpClient.keepAlive = true;

    tcpClient.options.frame.mode = comm::FrameConfig::Mode::Delimiter;
    tcpClient.options.frame.delimiter = 0x7E;
    tcpClient.options.frame.maxFrameBytes = 65536;

    tcpClient.options.reconnect.enabled = true;
    tcpClient.options.reconnect.intervalMs = 250;
    tcpClient.options.reconnect.maxIntervalMs = 5000;
    tcpClient.options.reconnect.maxAttempts = 5;

    tcpClient.options.maxPendingFrames = 123;
    tcpClient.options.overflow = comm::LinkOptions::Overflow::DropNewest;

    int editedCount = 0;
    QObject::connect(&tcpClientEditor, &TcpClientEditor::edited,
                     [&editedCount] { ++editedCount; });

    tcpClientEditor.setValue(tcpClient);
    CHECK_MSG(editedCount == 0, "setValue 不应触发 edited");

    const comm::TcpClientConfig outClient = tcpClientEditor.value();
    CHECK(outClient.options.name == "cfg-test");
    CHECK(outClient.remoteHost == "10.1.2.3");
    CHECK(outClient.remotePort == 6553);
    CHECK(outClient.localHost == "10.0.0.1");
    CHECK(outClient.localPort == 1234);
    CHECK(outClient.connectTimeoutMs == 4321);
    CHECK(!outClient.tcpNoDelay);
    CHECK(outClient.keepAlive);

    CHECK(outClient.options.frame.mode == comm::FrameConfig::Mode::Delimiter);
    CHECK(outClient.options.frame.delimiter == 0x7E);
    CHECK(outClient.options.frame.maxFrameBytes == 65536);

    CHECK(outClient.options.reconnect.enabled);
    CHECK(outClient.options.reconnect.intervalMs == 250);
    CHECK(outClient.options.reconnect.maxAttempts == 5);

    CHECK(outClient.options.maxPendingFrames == 123);
    CHECK(outClient.options.overflow == comm::LinkOptions::Overflow::DropNewest);

    comm::TcpServerConfig tcpServer;
    tcpServer.bindHost = "0.0.0.0";
    tcpServer.bindPort = 7777;
    tcpServer.backlog = 32;
    tcpServer.maxSessions = 8;
    tcpServerEditor.setValue(tcpServer);
    const comm::TcpServerConfig outServer = tcpServerEditor.value();
    CHECK(outServer.bindPort == 7777);
    CHECK(outServer.backlog == 32);
    CHECK(outServer.maxSessions == 8);

    comm::UdpConfig udp;
    udp.bindHost = "0.0.0.0";
    udp.bindPort = 8888;
    udp.peerHost = "10.9.9.9";
    udp.peerPort = 9999;
    udp.enableBroadcast = true;
    udp.maxDatagram = 1400;
    udpEditor.setValue(udp);
    const comm::UdpConfig outUdp = udpEditor.value();
    CHECK(outUdp.bindPort == 8888);
    CHECK(outUdp.peerHost == "10.9.9.9");
    CHECK(outUdp.peerPort == 9999);
    CHECK(outUdp.enableBroadcast);
    CHECK(outUdp.maxDatagram == 1400);

    comm::SerialConfig serial;
    serial.portName = "COM7";
    serial.baudRate = 9600;
    serial.dataBits = 7;
    serial.parity = comm::SerialConfig::Parity::Even;
    serial.stopBits = comm::SerialConfig::StopBits::Two;
    serial.flow = comm::SerialConfig::Flow::RtsCts;
    serial.options.name = "serial-page";
    serial.options.maxPendingFrames = 321;
    serialEditor.setValue(serial);
    const comm::SerialConfig outSerial = serialEditor.value();
    CHECK(outSerial.portName == "COM7");
    CHECK(outSerial.baudRate == 9600);
    CHECK(outSerial.dataBits == 7);
    CHECK(outSerial.parity == comm::SerialConfig::Parity::Even);
    CHECK(outSerial.stopBits == comm::SerialConfig::StopBits::Two);
    CHECK(outSerial.flow == comm::SerialConfig::Flow::RtsCts);

    // 四个控件互不影响：改一个不改变另一个（各自持有自己的 config）
    comm::TcpClientConfig tcpSide = tcpClientEditor.value();
    tcpSide.options.name = "tcp-side";
    tcpClientEditor.setValue(tcpSide);

    comm::SerialConfig serialSide = serialEditor.value();
    serialSide.options.name = "serial-side";
    serialEditor.setValue(serialSide);

    CHECK_MSG(tcpClientEditor.value().options.name == "tcp-side",
              tcpClientEditor.value().options.name);
    CHECK_MSG(serialEditor.value().options.name == "serial-side",
              serialEditor.value().options.name);

    const int tcpIntervalBefore = tcpClientEditor.value().options.reconnect.intervalMs;
    comm::UdpConfig udpSide = udpEditor.value();
    udpSide.options.reconnect.enabled = true;
    udpSide.options.reconnect.intervalMs = 777;
    udpSide.options.reconnect.maxIntervalMs = 5000;
    udpEditor.setValue(udpSide);
    CHECK_MSG(udpEditor.value().options.reconnect.intervalMs == 777,
              std::to_string(udpEditor.value().options.reconnect.intervalMs));
    CHECK_MSG(tcpClientEditor.value().options.reconnect.intervalMs == tcpIntervalBefore,
              "改 UDP 页的重连间隔不应影响 TCP 页");

    const comm::TcpClientConfig stillThere = tcpClientEditor.value();
    CHECK(stillThere.options.name == "tcp-side");
    CHECK(stillThere.options.frame.mode == comm::FrameConfig::Mode::Delimiter);
    CHECK(stillThere.options.frame.delimiter == 0x7E);
    CHECK(stillThere.options.frame.maxFrameBytes == 65536);
    CHECK(stillThere.options.reconnect.enabled);
    CHECK(stillThere.options.reconnect.intervalMs == 250);
    CHECK(stillThere.options.reconnect.maxAttempts == 5);
    CHECK(stillThere.options.maxPendingFrames == 123);
    CHECK(stillThere.options.overflow == comm::LinkOptions::Overflow::DropNewest);

    // 编辑锁与公共选项区显隐：四页各自施加，调用不应崩、值不应丢
    tcpClientEditor.setEditable(false);
    tcpServerEditor.setEditable(false);
    udpEditor.setEditable(false);
    serialEditor.setEditable(false);
    tcpClientEditor.setEditable(true);
    tcpServerEditor.setEditable(true);
    udpEditor.setEditable(true);
    serialEditor.setEditable(true);
    CHECK(tcpClientEditor.value().options.name == "tcp-side");

    tcpClientEditor.setOptionsVisible(false);
    tcpServerEditor.setOptionsVisible(false);
    udpEditor.setOptionsVisible(false);
    serialEditor.setOptionsVisible(false);
    tcpClientEditor.setOptionsVisible(true);
    tcpServerEditor.setOptionsVisible(true);
    udpEditor.setOptionsVisible(true);
    serialEditor.setOptionsVisible(true);
    CHECK_MSG(tcpClientEditor.value().options.name == "tcp-side",
              "隐藏/恢复公共选项区不应丢值");

    auto* portCombo = serialEditor.findChild<QComboBox*>(QStringLiteral("portNameCombo"));
    CHECK_MSG(portCombo != nullptr, "串口页应有 portNameCombo（可枚举下拉）");

    comm::SerialConfig inList;
    inList.portName = "COM3";
    serialEditor.setValue(inList);

    SerialEditor::setPortEnumerator([] {
        return std::vector<std::string>{"COM1", "COM3", "COM10"};
    });
    serialEditor.refreshPorts();
    if (portCombo != nullptr) {
        CHECK_MSG(portCombo->count() == 3, std::to_string(portCombo->count()));
        CHECK(portCombo->itemText(0) == QStringLiteral("COM1"));
        CHECK(portCombo->itemText(1) == QStringLiteral("COM3"));
        CHECK(portCombo->itemText(2) == QStringLiteral("COM10"));
        CHECK(portCombo->currentText() == QStringLiteral("COM3"));
    }

    comm::SerialConfig missing;
    missing.portName = "COM9";
    serialEditor.setValue(missing);
    CHECK_MSG(serialEditor.value().portName == "COM9",
              serialEditor.value().portName);
    if (portCombo != nullptr) {
        CHECK_MSG(portCombo->count() == 4, std::to_string(portCombo->count()));
        CHECK_MSG(portCombo->currentText() == QStringLiteral("COM9（未检测到）"),
                  portCombo->currentText().toUtf8().constData());
        CHECK(portCombo->currentData().toString() == QStringLiteral("COM9"));
    }

    SerialEditor::setPortEnumerator([] {
        return std::vector<std::string>{"COM1", "COM3", "COM9", "COM10"};
    });
    serialEditor.refreshPorts();
    if (portCombo != nullptr) {
        CHECK_MSG(portCombo->count() == 4, std::to_string(portCombo->count()));
        CHECK_MSG(portCombo->currentText() == QStringLiteral("COM9"),
                  portCombo->currentText().toUtf8().constData());
        CHECK(serialEditor.value().portName == "COM9");
    }

    QString reason;

    comm::TcpClientConfig badClient;
    badClient.remotePort = 502;
    tcpClientEditor.setValue(badClient);
    reason.clear();
    CHECK_MSG(!tcpClientEditor.isConfigValid(&reason), "空 remoteHost 应校验失败");
    CHECK_MSG(!reason.isEmpty(), "失败必须给出原因");
    CHECK_MSG(reason.contains(QStringLiteral("remoteHost")),
              reason.toUtf8().constData());

    comm::SerialConfig badBaud;
    badBaud.baudRate = 0;
    serialEditor.setValue(badBaud);
    reason.clear();
    CHECK_MSG(!serialEditor.isConfigValid(&reason), "baudRate=0 应校验失败");
    CHECK_MSG(reason.contains(QStringLiteral("baudRate")), reason.toUtf8().constData());

    comm::SerialConfig oddBits;
    oddBits.dataBits = 4;
    serialEditor.setValue(oddBits);
    CHECK(serialEditor.value().dataBits == 8);
    CHECK_MSG(serialEditor.isConfigValid(&reason), "规范化后应是合法配置");

    comm::SerialConfig okSerial;
    serialEditor.setValue(okSerial);
    reason.clear();
    CHECK_MSG(serialEditor.isConfigValid(&reason), reason.toUtf8().constData());
    CHECK_MSG(reason.isEmpty(), "校验通过时不应写 reason");

    SerialEditor::setPortEnumerator(std::function<std::vector<std::string>()>());
}

/// 最关键的一条：证明 DispatchHook 真的把回调送到了 GUI 线程。
void testDispatchHookThreadAffinity() {
    section("回调投递到 UI 线程");

    TcpEchoServer server;
    CHECK(server.start());

    auto link = makeLink("tcp-client");
    comm::TcpClientConfig config = makeTcpClient(server.port());
    config.options.frame.mode = comm::FrameConfig::Mode::Delimiter;
    config.options.frame.delimiter = '\n';

    auto received = std::make_shared<std::string>();
    QThread* callbackThread = nullptr;
    QThread* uiThread = QThread::currentThread();

    link->setDispatchHook([](std::function<void()> task) {
        QMetaObject::invokeMethod(qApp, std::move(task), Qt::QueuedConnection);
    });
    link->setDataHandler([&received, &callbackThread](const comm::Endpoint&,
                                                     const std::uint8_t* payload,
                                                     std::size_t size) {
        callbackThread = QThread::currentThread();
        received->assign(reinterpret_cast<const char*>(payload), size);
    });

    std::string error;
    CHECK_MSG(openLink(*link, config, error), error);
    CHECK(sendLink(*link, "qt-hook\n", error));

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (received->empty() && std::chrono::steady_clock::now() < deadline) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(5);
    }

    CHECK(!received->empty());
    CHECK(*received == "qt-hook");
    CHECK(callbackThread == uiThread);
    if (callbackThread != nullptr) {
        std::printf("  回调线程=%p  UI 线程=%p\n",
                    static_cast<void*>(callbackThread), static_cast<void*>(uiThread));
    }

    link->close();
    link->clearDataHandler();
    server.stop();
}

/// 主窗口能构建并显示（离屏模式下也能捕获布局/初始化崩溃）
void testMainWindowBuilds() {
    section("主窗口构建");

    MainWindow window;
    window.resize(1000, 700);
    window.show();
    QApplication::processEvents();
    CHECK(window.isVisible());

    // 左栏是 QTabWidget + 四个"提升"的 Editor（一页一种传输，没有类型下拉）
    auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("tabs"));
    CHECK_MSG(tabs != nullptr, "主窗口应有页签容器 tabs");
    if (tabs != nullptr) {
        CHECK(tabs->count() == 4);
        CHECK(tabs->tabText(0) == QStringLiteral("TCP 客户端"));
        CHECK(tabs->tabText(1) == QStringLiteral("TCP 服务端"));
        CHECK(tabs->tabText(2) == QStringLiteral("UDP"));
        CHECK(tabs->tabText(3) == QStringLiteral("串口"));
        CHECK(tabs->currentIndex() >= 0 && tabs->currentIndex() < 4);
    }

    CHECK(window.findChild<TcpClientEditor*>() != nullptr);
    CHECK(window.findChild<TcpServerEditor*>() != nullptr);
    CHECK(window.findChild<UdpEditor*>() != nullptr);
    CHECK(window.findChild<SerialEditor*>() != nullptr);

    // 预置目标是 TCP 客户端页（--host/--port 语义），页签应停在第一页
    window.presetTarget(QStringLiteral("127.0.0.1"), 19001);
    auto* tcpPage = window.findChild<TcpClientEditor*>();
    if (tcpPage != nullptr) {
        CHECK(tcpPage->value().remotePort == 19001);
        CHECK(tcpPage->value().remoteHost == "127.0.0.1");
    }
}

}

int runSelfTest() {
    g_passed = 0;
    g_failed = 0;

    std::printf("=== QTCommunication 自检 ===\n");

    TcpEchoServer tcpEcho;
    UdpEchoServer udpEcho;
    if (!tcpEcho.start() || !udpEcho.start()) {
        std::printf("回显服务器启动失败\n");
        return 1;
    }
    std::printf("回显服务器: tcp=%u udp=%u\n", tcpEcho.port(), udpEcho.port());

    testBasics();
    testTcpSyncEcho(tcpEcho.port());
    testTcpAsyncEcho(tcpEcho.port());
    testTcpSendSync(tcpEcho.port());
    testTcpMultiThreadSend(tcpEcho.port());
    testReceiveTimeout(tcpEcho.port());
    testTcpOpenFailure();
    testUdpEcho(udpEcho.port());
    testUdpIcmpKeepsLink();
    testUdpConnectedSync();
    testSerialAbsent();
    testCallbackException(tcpEcho.port());
    testCloseAndReopen(tcpEcho.port());
    testDisconnectEvent(tcpEcho);
    testPumpAffinity(tcpEcho.port());
    testPumpWrongThread();
    testMultiInstance(udpEcho.port());
    testTypedWrappers(tcpEcho.port(), udpEcho.port());
    testTypedInterfaces(tcpEcho.port());
    testTypedConfigValidation();

    testAutoReconnectRecover();
    testAutoReconnectMaxAttempts();
    testAutoReconnectCloseCancels();
    testAutoReconnectHostOpen();
    testAutoReconnectPumpAlive();
    testAutoReconnectBackoff();
    testSessionStats();
    testSerialEnum();

    testConfigWidgetRoundTrip();
    testDispatchHookThreadAffinity();
    testMainWindowBuilds();

    tcpEcho.stop();
    udpEcho.stop();

    std::printf("\n===== 通过 %d 项，失败 %d 项 =====\n", g_passed, g_failed);
    return g_failed;
}

}
