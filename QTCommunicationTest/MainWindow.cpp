#include "MainWindow.h"

#include <QDateTime>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QCheckBox>
#include <QTabBar>
#include <QTextCodec>
#include <QTimer>

#include <functional>
#include <type_traits>
#include <utility>
#include <variant>

#include "CommConfigEditors.h"
#include "ui_MainWindow.h"

namespace {

QString toQString(const std::string& text) {
    return QString::fromUtf8(text.data(), static_cast<int>(text.size()));
}

/// 严格 UTF-8 序列校验（Qt 5.14 没有公开的 isValidUtf8）。
/// 纯 ASCII 也算合法；出现非法首字节/坏续字节/截断序列即判非 UTF-8。
bool isProbablyUtf8(const QByteArray& bytes) {
    const int n = bytes.size();
    int i = 0;
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(bytes.at(i));
        if (c < 0x80) {
            ++i;
            continue;
        }
        int need = 0;
        if ((c & 0xE0) == 0xC0)      need = 1;
        else if ((c & 0xF0) == 0xE0) need = 2;
        else if ((c & 0xF8) == 0xF0) need = 3;
        else return false;
        if (i + need >= n) return false;
        for (int k = 1; k <= need; ++k) {
            if ((static_cast<unsigned char>(bytes.at(i + k)) & 0xC0) != 0x80) {
                return false;
            }
        }
        i += need + 1;
    }
    return true;
}

QString toHexString(const QByteArray& bytes) {
    return QString::fromLatin1(bytes.toHex(' ').toUpper());
}

/// 数据面是**透明字节**，编码由两端约定（库不解释 payload）——测试台的编码
/// 下拉决定收发两端的解释方式：
///   自动    接收先试 UTF-8，失败按 GB18030 并标注（Windows 的 NetAssist 发中文
///           默认走本地 ANSI/GBK，这是"用 NetAssist 测中文乱码"的根源）
///   UTF-8 / GB18030  按所选编码硬解释
///   HEX     纯十六进制显示，不猜编码
QString decodeBytes(const QByteArray& bytes, int codecIndex) {
    switch (codecIndex) {
    case 1:
        return QString::fromUtf8(bytes.constData(), bytes.size());
    case 2: {
        if (QTextCodec* gbk = QTextCodec::codecForName("GB18030")) {
            return gbk->toUnicode(bytes);
        }
        return toHexString(bytes);
    }
    case 3:
        return toHexString(bytes);
    default: {
        if (isProbablyUtf8(bytes)) {
            return QString::fromUtf8(bytes.constData(), bytes.size());
        }
        if (QTextCodec* gbk = QTextCodec::codecForName("GB18030")) {
            return gbk->toUnicode(bytes) + QStringLiteral("（GBK）");
        }
        return toHexString(bytes);
    }
    }
}

/// HEX 发送：解析 "41 42 43" / "41:42:43" / "414243"；非法字符或奇数位返回空。
QByteArray parseHex(const QString& text) {
    QString cleaned;
    for (const QChar& ch : text) {
        if (ch.isDigit()
            || (ch >= QLatin1Char('a') && ch <= QLatin1Char('f'))
            || (ch >= QLatin1Char('A') && ch <= QLatin1Char('F'))) {
            cleaned.append(ch);
        } else if (ch == QLatin1Char(' ') || ch == QLatin1Char(':')
                   || ch == QLatin1Char('-')) {
            continue;
        } else {
            return QByteArray();
        }
    }
    if (cleaned.size() % 2 != 0) {
        return QByteArray();
    }
    return QByteArray::fromHex(cleaned.toLatin1());
}

/// 对 LinkSlot 读一个值：monostate（尚未建链）或空指针时返回 T{}。
template <typename T, typename Fn>
T readLink(const LinkSlot& any, Fn&& fn) {
    T result{};
    std::visit([&](const auto& link) {
        using Link = std::decay_t<decltype(link)>;
        if constexpr (!std::is_same_v<Link, std::monostate>) {
            if (link) {
                result = fn(link.get());
            }
        }
    }, any);
    return result;
}

/// 对 LinkSlot 做一件事：monostate 或空指针时什么也不做。
template <typename Fn>
void visitLink(LinkSlot& any, Fn&& fn) {
    std::visit([&](auto& link) {
        using Link = std::decay_t<decltype(link)>;
        if constexpr (!std::is_same_v<Link, std::monostate>) {
            if (link) {
                fn(link.get());
            }
        }
    }, any);
}

}

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent),
      ui(new Ui::MainWindow) {
    ui->setupUi(this);

    connect(ui->connectButton, &QPushButton::clicked, this, &MainWindow::onConnect);
    connect(ui->disconnectButton, &QPushButton::clicked, this, &MainWindow::onDisconnect);
    connect(ui->sendButton, &QPushButton::clicked, this, &MainWindow::onSend);
    connect(ui->sendEdit, &QLineEdit::returnPressed, this, &MainWindow::onSend);
    connect(ui->loopbackButton, &QPushButton::clicked, this, &MainWindow::onToggleLoopback);

    // 四个页签各是一个提升的 Editor；任一页被改动都刷新一次目标提示。
    connect(ui->tabs, &QTabWidget::currentChanged, this, [this] { onRefreshStatus(); });
    connect(ui->tcpClientEditor, &TcpClientEditor::edited, this, [this] { onRefreshStatus(); });
    connect(ui->tcpServerEditor, &TcpServerEditor::edited, this, [this] { onRefreshStatus(); });
    connect(ui->udpEditor, &UdpEditor::edited, this, [this] { onRefreshStatus(); });
    connect(ui->serialEditor, &SerialEditor::edited, this, [this] { onRefreshStatus(); });

    comm::TcpClientConfig preset;
    preset.options.name = "gui";
    preset.remoteHost = "127.0.0.1";
    preset.remotePort = 19001;
    ui->tcpClientEditor->setValue(preset);
    ui->tabs->setCurrentIndex(0);

    auto* timer = new QTimer(this);
    timer->setInterval(500);
    connect(timer, &QTimer::timeout, this, &MainWindow::updateStats);
    timer->start();

    setBusy(false);
    onRefreshStatus();
    appendLog(QStringLiteral("就绪。左栏配参数，点“连接”开始；无设备时可先点“启动本地回显”。"));
}

MainWindow::~MainWindow() {
    visitLink(m_link, [](auto* link) {
        link->clearDataHandler();
        link->clearConnectHandler();
        if constexpr (std::is_same_v<std::decay_t<decltype(*link)>, comm::ITcpServer>) {
            link->clearSessionHandler();
        }
        link->clearDisconnectHandler();
    });
    visitLink(m_link, [](auto* link) { link->close(); });
    if (m_loopback) {
        m_loopback->stop();
        m_loopback.reset();
    }
    delete ui;
}

template <typename Interface, typename Config>
bool MainWindow::openTyped(const Config& config, std::string& error) {
    using Ptr = std::unique_ptr<Interface>;
    if (!std::holds_alternative<Ptr>(m_link)) {
        m_link = Ptr{};
    }
    auto& slot = std::get<Ptr>(m_link);
    slot.reset();

    slot = Interface::create();
    Interface* link = slot.get();

    link->setDispatchHook([this](std::function<void()> task) {
        QMetaObject::invokeMethod(this, std::move(task), Qt::QueuedConnection);
    });
    if constexpr (std::is_same_v<Interface, comm::ITcpServer>) {
        link->setSessionHandler([this](const comm::Endpoint& peer) {
            handleSessionAccepted(peer);
        });
    }
    link->setConnectHandler([this](const comm::Endpoint& local) {
        handleConnected(local);
    });
    link->setDisconnectHandler([this](const comm::Endpoint& peer, comm::ErrorCode reason,
                                      const std::string& detail) {
        handleDisconnect(peer, reason, detail);
    });
    link->setDataHandler([this](const comm::Endpoint&, const std::uint8_t* payload,
                                std::size_t size) { handleData(payload, size); });

    return link->open(config, error);
}

comm::LinkKind MainWindow::currentKind() const {
    const int page = ui->tabs->currentIndex();
    if (page < static_cast<int>(comm::LinkKind::TcpClient)
        || page > static_cast<int>(comm::LinkKind::Serial)) {
        return comm::LinkKind::TcpClient;
    }
    return static_cast<comm::LinkKind>(page);
}

void MainWindow::presetTarget(const QString& host, int port) {
    comm::TcpClientConfig config = ui->tcpClientEditor->value();
    config.remoteHost = host.toUtf8().toStdString();
    config.remotePort = static_cast<std::uint16_t>(port);
    ui->tcpClientEditor->setValue(config);
    ui->tabs->setCurrentIndex(static_cast<int>(comm::LinkKind::TcpClient));
    onRefreshStatus();
}

void MainWindow::appendLog(const QString& text) {
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz"));
    ui->logEdit->appendPlainText(QStringLiteral("[%1] %2").arg(stamp, text));
    auto* bar = ui->logEdit->verticalScrollBar();
    bar->setValue(bar->maximum());
}

void MainWindow::setBusy(bool busy) {
    m_connected = busy;
    ui->connectButton->setEnabled(!busy);
    ui->disconnectButton->setEnabled(busy);
    // 连接期间锁页签 + 锁四个页的参数：链路已按当前页的 config 建好，再改只会造成误解。
    ui->tabs->tabBar()->setEnabled(!busy);
    ui->tcpClientEditor->setEditable(!busy);
    ui->tcpServerEditor->setEditable(!busy);
    ui->udpEditor->setEditable(!busy);
    ui->serialEditor->setEditable(!busy);
    ui->sendButton->setEnabled(busy);
    ui->sendEdit->setEnabled(busy);
}

void MainWindow::updateStats() {
    if (!m_connected) {
        return;
    }
    const comm::LinkStats stats =
        readLink<comm::LinkStats>(m_link, [](auto* link) { return link->stats(); });
    const std::size_t pending =
        readLink<std::size_t>(m_link, [](auto* link) { return link->pendingSendBytes(); });
    ui->statsLabel->setText(QStringLiteral("发送 %1 字节 · 接收 %2 字节 · 帧 %3 · 待发 %4 字节 · 错误 发送%5/接收%6")
                                .arg(static_cast<qulonglong>(stats.bytesSent))
                                .arg(static_cast<qulonglong>(stats.bytesReceived))
                                .arg(static_cast<qulonglong>(stats.framesReceived))
                                .arg(static_cast<qulonglong>(pending))
                                .arg(static_cast<qulonglong>(stats.sendErrors))
                                .arg(static_cast<qulonglong>(stats.recvErrors)));
}

void MainWindow::onRefreshStatus() {
    if (m_connected) {
        return;
    }
    QString target;
    switch (currentKind()) {
    case comm::LinkKind::TcpClient: {
        const comm::TcpClientConfig config = ui->tcpClientEditor->value();
        target = QStringLiteral("%1:%2").arg(toQString(config.remoteHost))
                     .arg(config.remotePort);
        break;
    }
    case comm::LinkKind::TcpServer: {
        const comm::TcpServerConfig config = ui->tcpServerEditor->value();
        target = QStringLiteral("监听 %1:%2").arg(toQString(config.bindHost))
                     .arg(config.bindPort);
        break;
    }
    case comm::LinkKind::Udp: {
        const comm::UdpConfig config = ui->udpEditor->value();
        target = QStringLiteral("UDP 本地端口 %1").arg(config.bindPort);
        break;
    }
    case comm::LinkKind::Serial: {
        const comm::SerialConfig config = ui->serialEditor->value();
        target = toQString(config.portName);
        break;
    }
    }
    ui->statusLabel->setText(QStringLiteral("未连接 · 目标 %1").arg(target));
    ui->statusLabel->setStyleSheet(QStringLiteral("font-weight:600;color:#5F5E5A;"));
    ui->statsLabel->setText(QStringLiteral("—"));
}

void MainWindow::onConnect() {
    if (m_connected) {
        appendLog(QStringLiteral("已有链路，先断开"));
        return;
    }

    const comm::LinkKind kind = currentKind();
    std::string error;
    bool ok = false;
    switch (kind) {
    case comm::LinkKind::TcpClient:
        ok = openTyped<comm::ITcpClient>(ui->tcpClientEditor->value(), error);
        break;
    case comm::LinkKind::TcpServer:
        ok = openTyped<comm::ITcpServer>(ui->tcpServerEditor->value(), error);
        break;
    case comm::LinkKind::Udp:
        ok = openTyped<comm::IUdp>(ui->udpEditor->value(), error);
        break;
    case comm::LinkKind::Serial:
        ok = openTyped<comm::ISerial>(ui->serialEditor->value(), error);
        break;
    }

    if (!ok) {
        appendLog(QStringLiteral("打开失败：%1").arg(toQString(error)));
        ui->statusLabel->setText(QStringLiteral("未连接"));
        ui->statusLabel->setStyleSheet(QStringLiteral("font-weight:600;color:#A32D2D;"));
        return;
    }

    m_kind = kind;   // 记录链路类型：之后 setBusy 会锁住页签，界面与链路不会不一致
    setBusy(true);
    ui->statusLabel->setText(QStringLiteral("已连接"));
    ui->statusLabel->setStyleSheet(QStringLiteral("font-weight:600;color:#0F6E56;"));
}

void MainWindow::onDisconnect() {
    if (!m_connected) {
        return;
    }
    visitLink(m_link, [](auto* link) { link->close(); });
    m_linkLost = false;
    setBusy(false);
    ui->statusLabel->setText(QStringLiteral("未连接"));
    ui->statusLabel->setStyleSheet(QStringLiteral("font-weight:600;color:#5F5E5A;"));
    ui->statsLabel->setText(QStringLiteral("—"));
    appendLog(QStringLiteral("已断开"));
}

void MainWindow::onSend() {
    if (!m_connected) {
        appendLog(QStringLiteral("尚未连接"));
        return;
    }
    const QString text = ui->sendEdit->text();
    if (text.isEmpty()) {
        return;
    }

    QByteArray payload;
    switch (ui->codecCombo->currentIndex()) {
    case 3:
        payload = parseHex(text);
        if (payload.isEmpty()) {
            appendLog(QStringLiteral("HEX 解析失败：请输入偶数位十六进制"
                                     "（可含空格/冒号分隔），如 41 42 43"));
            return;
        }
        break;
    case 2: {
        if (QTextCodec* gbk = QTextCodec::codecForName("GB18030")) {
            payload = gbk->fromUnicode(text);
        } else {
            payload = text.toUtf8();
        }
        break;
    }
    default:
        payload = text.toUtf8();
        break;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(payload.constData());
    const std::size_t size = static_cast<std::size_t>(payload.size());
    std::string error;
    bool ok = false;

    switch (m_kind) {
    case comm::LinkKind::Udp: {
        auto* link = std::get_if<std::unique_ptr<comm::IUdp>>(&m_link);
        if (link == nullptr || *link == nullptr) {
            error = "NotOpen: 链路尚未 open()";
            break;
        }
        const comm::UdpConfig config = (*link)->config();
        if (config.peerPort != 0) {
            comm::Endpoint target;
            target.address = config.peerHost;
            target.port = config.peerPort;
            ok = (*link)->sendToEndpoint(target, bytes, size, error);
        } else {
            ok = (*link)->send(bytes, size, error);
        }
        break;
    }
    case comm::LinkKind::TcpClient:
        if (auto* link = std::get_if<std::unique_ptr<comm::ITcpClient>>(&m_link);
            link != nullptr && *link != nullptr) {
            ok = (*link)->send(bytes, size, error);
        } else {
            error = "NotOpen: 链路尚未 open()";
        }
        break;
    case comm::LinkKind::Serial:
        if (auto* link = std::get_if<std::unique_ptr<comm::ISerial>>(&m_link);
            link != nullptr && *link != nullptr) {
            ok = (*link)->send(bytes, size, error);
        } else {
            error = "NotOpen: 链路尚未 open()";
        }
        break;
    case comm::LinkKind::TcpServer: {
        auto* link = std::get_if<std::unique_ptr<comm::ITcpServer>>(&m_link);
        if (link == nullptr || *link == nullptr) {
            error = "NotOpen: 链路尚未 open()";
            break;
        }
        std::size_t queued = 0;
        ok = (*link)->sendToAll(bytes, size, queued, error);
        if (ok) {
            appendLog(QStringLiteral("广播给 %1 个会话").arg(queued));
        }
        break;
    }
    }

    if (!ok) {
        appendLog(QStringLiteral("发送入队失败：%1").arg(toQString(error)));
        return;
    }
    appendLog(QStringLiteral("→ %1 字节").arg(payload.size()));
    ui->sendEdit->clear();
}

void MainWindow::onToggleLoopback() {
    if (m_loopback) {
        m_loopback->stop();
        m_loopback.reset();
        ui->loopbackButton->setText(QStringLiteral("启动本地回显"));
        appendLog(QStringLiteral("本地回显已停止"));
        return;
    }

    unsigned short port = m_kind == comm::LinkKind::TcpClient
                              ? ui->tcpClientEditor->value().remotePort
                              : static_cast<unsigned short>(19001);
    if (port == 0) {
        port = 19001;
    }

    auto server = std::make_unique<testbed::TcpEchoServer>();
    if (!server->start(port)) {
        appendLog(QStringLiteral("本地回显启动失败，端口 %1 可能被占用").arg(port));
        return;
    }
    ui->loopbackButton->setText(QStringLiteral("停止本地回显"));
    appendLog(QStringLiteral("本地回显已启动，端口 %1").arg(server->port()));
    m_loopback = std::move(server);
}

void MainWindow::handleSessionAccepted(const comm::Endpoint& peer) {
    QString text = QStringLiteral("客户端接入");
    if (!peer.address.empty()) {
        text += QStringLiteral("：%1:%2").arg(toQString(peer.address)).arg(peer.port);
    }
    if (peer.connectionId != 0) {
        text += QStringLiteral("（会话 %1）").arg(peer.connectionId);
    }
    appendLog(text);
}

void MainWindow::handleConnected(const comm::Endpoint& local) {
    const bool resumed = m_linkLost;
    m_linkLost = false;
    setBusy(true);
    ui->statusLabel->setText(QStringLiteral("已连接"));
    ui->statusLabel->setStyleSheet(QStringLiteral("font-weight:600;color:#0F6E56;"));
    appendLog(resumed ? QStringLiteral("重连成功，本地端口 %1").arg(local.port)
                      : QStringLiteral("已连接，本地端口 %1").arg(local.port));
}

void MainWindow::handleDisconnect(const comm::Endpoint& peer, comm::ErrorCode reason,
                                  const std::string& detail) {
    QString text = QStringLiteral("异常断开");
    if (peer.connectionId != 0) {
        text += QStringLiteral("（会话 %1）").arg(peer.connectionId);
    } else if (!peer.address.empty()) {
        text += QStringLiteral("（%1）").arg(toQString(peer.address));
    }
    text += QStringLiteral("，原因 %1").arg(
        QString::fromUtf8(comm::errorCodeName(reason)));
    if (!detail.empty()) {
        text += QStringLiteral("，%1").arg(toQString(detail));
    }
    m_linkLost = true;
    appendLog(text);
    ui->statusLabel->setText(QStringLiteral("已断开"));
    ui->statusLabel->setStyleSheet(QStringLiteral("font-weight:600;color:#A32D2D;"));
    setBusy(false);
}

void MainWindow::handleData(const std::uint8_t* payload, std::size_t size) {
    const QByteArray bytes(reinterpret_cast<const char*>(payload),
                           static_cast<int>(size));
    appendLog(QStringLiteral("← %1 字节：%2")
                  .arg(size)
                  .arg(decodeBytes(bytes, ui->codecCombo->currentIndex())));
}
