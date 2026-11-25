#include "CommConfigEditors.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>

#include "ui_FrameEditor.h"
#include "ui_QueueEditor.h"
#include "ui_ReconnectEditor.h"
#include "ui_SerialEditor.h"
#include "ui_TcpClientEditor.h"
#include "ui_TcpServerEditor.h"
#include "ui_UdpEditor.h"

#include "LinkOptionsEditor.h"

namespace {

QString toQString(const std::string& text) {
    return QString::fromUtf8(text.data(), static_cast<int>(text.size()));
}

std::string toStdString(const QString& text) {
    return text.toUtf8().toStdString();
}

std::function<std::vector<std::string>()>& portEnumeratorSlot() {
    static std::function<std::vector<std::string>()> slot;
    return slot;
}

/// 取端口列表：注入了就用注入的，否则调通信库的导出函数。
/// **这是 QTCommunicationCtrl 对 QTCommunication.dll 的真实符号引用之一**，
/// 也是"页面必须依赖通信库"这条约束的落地处。
std::vector<std::string> enumerateSerialPorts() {
    const std::function<std::vector<std::string>()>& slot = portEnumeratorSlot();
    if (slot) {
        return slot();
    }
    return comm::availableSerialPorts();
}

template <typename Config>
bool validateWithReason(const Config& config, QString* reason) {
    std::string error;
    const bool ok = comm::validateConfig(config, error);
    if (!ok && reason != nullptr) {
        *reason = toQString(error);
    }
    return ok;
}

}

TcpClientEditor::TcpClientEditor(QWidget* parent) : QWidget(parent), ui(new Ui::TcpClientEditor) {
    ui->setupUi(this);
    auto notify = [this] { emit edited(); };
    connect(ui->hostEdit, &QLineEdit::textChanged, this, notify);
    connect(ui->localHostEdit, &QLineEdit::textChanged, this, notify);
    connect(ui->portSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->localPortSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->timeoutSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->noDelayCheck, &QCheckBox::toggled, this, notify);
    connect(ui->keepAliveCheck, &QCheckBox::toggled, this, notify);
    connect(ui->optionsEditor, &LinkOptionsEditor::edited, this, notify);
}

TcpClientEditor::~TcpClientEditor() {
    delete ui;
}

void TcpClientEditor::setValue(const comm::TcpClientConfig& value) {
    const QSignalBlocker b1(ui->hostEdit), b2(ui->portSpin), b3(ui->localHostEdit),
        b4(ui->localPortSpin), b5(ui->timeoutSpin), b6(ui->noDelayCheck),
        b7(ui->keepAliveCheck);
    ui->hostEdit->setText(toQString(value.remoteHost));
    ui->portSpin->setValue(value.remotePort);
    ui->localHostEdit->setText(toQString(value.localHost));
    ui->localPortSpin->setValue(value.localPort);
    ui->timeoutSpin->setValue(value.connectTimeoutMs);
    ui->noDelayCheck->setChecked(value.tcpNoDelay);
    ui->keepAliveCheck->setChecked(value.keepAlive);
    ui->optionsEditor->setValue(value.options);
}

comm::TcpClientConfig TcpClientEditor::value() const {
    comm::TcpClientConfig config;
    config.remoteHost = toStdString(ui->hostEdit->text());
    config.remotePort = static_cast<std::uint16_t>(ui->portSpin->value());
    config.localHost = toStdString(ui->localHostEdit->text());
    config.localPort = static_cast<std::uint16_t>(ui->localPortSpin->value());
    config.connectTimeoutMs = ui->timeoutSpin->value();
    config.tcpNoDelay = ui->noDelayCheck->isChecked();
    config.keepAlive = ui->keepAliveCheck->isChecked();
    config.options = ui->optionsEditor->value();
    return config;
}

void TcpClientEditor::setEditable(bool editable) {
    setEnabled(editable);
    ui->optionsEditor->setEditable(editable);
}

void TcpClientEditor::setOptionsVisible(bool visible) {
    ui->optionsEditor->setOptionsVisible(visible);
}

bool TcpClientEditor::isConfigValid(QString* reason) const {
    return validateWithReason(value(), reason);
}

TcpServerEditor::TcpServerEditor(QWidget* parent)
    : QWidget(parent), ui(new Ui::TcpServerEditor) {
    ui->setupUi(this);
    auto notify = [this] { emit edited(); };
    connect(ui->bindHostEdit, &QLineEdit::textChanged, this, notify);
    connect(ui->bindPortSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->backlogSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->maxSessionsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->optionsEditor, &LinkOptionsEditor::edited, this, notify);
}

TcpServerEditor::~TcpServerEditor() {
    delete ui;
}

void TcpServerEditor::setValue(const comm::TcpServerConfig& value) {
    const QSignalBlocker b1(ui->bindHostEdit), b2(ui->bindPortSpin),
        b3(ui->backlogSpin), b4(ui->maxSessionsSpin);
    ui->bindHostEdit->setText(toQString(value.bindHost));
    ui->bindPortSpin->setValue(value.bindPort);
    ui->backlogSpin->setValue(value.backlog);
    ui->maxSessionsSpin->setValue(value.maxSessions);
    ui->optionsEditor->setValue(value.options);
}

comm::TcpServerConfig TcpServerEditor::value() const {
    comm::TcpServerConfig config;
    config.bindHost = toStdString(ui->bindHostEdit->text());
    config.bindPort = static_cast<std::uint16_t>(ui->bindPortSpin->value());
    config.backlog = ui->backlogSpin->value();
    config.maxSessions = ui->maxSessionsSpin->value();
    config.options = ui->optionsEditor->value();
    return config;
}

void TcpServerEditor::setEditable(bool editable) {
    setEnabled(editable);
    ui->optionsEditor->setEditable(editable);
}

void TcpServerEditor::setOptionsVisible(bool visible) {
    ui->optionsEditor->setOptionsVisible(visible);
}

bool TcpServerEditor::isConfigValid(QString* reason) const {
    return validateWithReason(value(), reason);
}

UdpEditor::UdpEditor(QWidget* parent) : QWidget(parent), ui(new Ui::UdpEditor) {
    ui->setupUi(this);
    auto notify = [this] { emit edited(); };
    connect(ui->bindHostEdit, &QLineEdit::textChanged, this, notify);
    connect(ui->peerHostEdit, &QLineEdit::textChanged, this, notify);
    connect(ui->bindPortSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->peerPortSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->broadcastCheck, &QCheckBox::toggled, this, notify);
    connect(ui->maxDatagramSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->optionsEditor, &LinkOptionsEditor::edited, this, notify);

    ui->optionsEditor->setFrameInactive(
        QStringLiteral("UDP 一个报文即一帧，分帧设置不生效"));
    ui->optionsEditor->setReconnectInactive(
        QStringLiteral("UDP 无连接语义：没有断开事件，自动重连不适用"));
}

UdpEditor::~UdpEditor() {
    delete ui;
}

void UdpEditor::setValue(const comm::UdpConfig& value) {
    const QSignalBlocker b1(ui->bindHostEdit), b2(ui->bindPortSpin), b3(ui->peerHostEdit),
        b4(ui->peerPortSpin), b5(ui->broadcastCheck), b6(ui->maxDatagramSpin);
    ui->bindHostEdit->setText(toQString(value.bindHost));
    ui->bindPortSpin->setValue(value.bindPort);
    ui->peerHostEdit->setText(toQString(value.peerHost));
    ui->peerPortSpin->setValue(value.peerPort);
    ui->broadcastCheck->setChecked(value.enableBroadcast);
    ui->maxDatagramSpin->setValue(static_cast<int>(value.maxDatagram));
    ui->optionsEditor->setValue(value.options);
}

comm::UdpConfig UdpEditor::value() const {
    comm::UdpConfig config;
    config.bindHost = toStdString(ui->bindHostEdit->text());
    config.bindPort = static_cast<std::uint16_t>(ui->bindPortSpin->value());
    config.peerHost = toStdString(ui->peerHostEdit->text());
    config.peerPort = static_cast<std::uint16_t>(ui->peerPortSpin->value());
    config.enableBroadcast = ui->broadcastCheck->isChecked();
    config.maxDatagram = static_cast<std::size_t>(ui->maxDatagramSpin->value());
    config.options = ui->optionsEditor->value();
    return config;
}

void UdpEditor::setEditable(bool editable) {
    setEnabled(editable);
    ui->optionsEditor->setEditable(editable);
}

void UdpEditor::setOptionsVisible(bool visible) {
    ui->optionsEditor->setOptionsVisible(visible);
}

bool UdpEditor::isConfigValid(QString* reason) const {
    return validateWithReason(value(), reason);
}

SerialEditor::SerialEditor(QWidget* parent) : QWidget(parent), ui(new Ui::SerialEditor) {
    ui->setupUi(this);
    auto notify = [this] { emit edited(); };
    connect(ui->portNameCombo, &QComboBox::currentTextChanged, this, notify);
    connect(ui->baudCombo, &QComboBox::currentTextChanged, this, notify);
    connect(ui->dataBitsCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, notify);
    connect(ui->parityCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, notify);
    connect(ui->stopBitsCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, notify);
    connect(ui->flowCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, notify);
    connect(ui->optionsEditor, &LinkOptionsEditor::edited, this, notify);

    connect(ui->refreshPortsButton, &QPushButton::clicked, this,
            [this] { refreshPorts(); });

}

SerialEditor::~SerialEditor() {
    delete ui;
}

void SerialEditor::setPortEnumerator(std::function<std::vector<std::string>()> fn) {
    portEnumeratorSlot() = std::move(fn);
}

void SerialEditor::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!m_portsLoaded) {
        m_portsLoaded = true;
        refreshPorts();
    }
}

std::string SerialEditor::currentPortName() const {
    const QVariant current = ui->portNameCombo->currentData();
    if (current.isValid()) {
        return toStdString(current.toString());
    }
    return toStdString(ui->portNameCombo->currentText());
}

void SerialEditor::applyPortName(const std::string& name) {
    const QString text = toQString(name);

    for (int i = 0; i < ui->portNameCombo->count(); ++i) {
        if (toStdString(ui->portNameCombo->itemData(i).toString()) == name) {
            ui->portNameCombo->setCurrentIndex(i);
            return;
        }
    }

    if (ui->portNameCombo->count() > 0 && !name.empty()) {
        ui->portNameCombo->addItem(text + QStringLiteral("（未检测到）"), text);
        ui->portNameCombo->setCurrentIndex(ui->portNameCombo->count() - 1);
        return;
    }

    ui->portNameCombo->setCurrentText(text);
}

void SerialEditor::refreshPorts() {
    const std::string current = currentPortName();
    const std::vector<std::string> ports = enumerateSerialPorts();

    const QSignalBlocker blocker(ui->portNameCombo);
    ui->portNameCombo->clear();
    for (const std::string& port : ports) {
        const QString text = toQString(port);
        ui->portNameCombo->addItem(text, text);
    }
    applyPortName(current);
    m_portsLoaded = true;
}

void SerialEditor::setValue(const comm::SerialConfig& value) {
    const QSignalBlocker b1(ui->portNameCombo), b2(ui->baudCombo), b3(ui->dataBitsCombo),
        b4(ui->parityCombo), b5(ui->stopBitsCombo), b6(ui->flowCombo);
    applyPortName(value.portName);
    ui->baudCombo->setCurrentText(QString::number(value.baudRate));
    ui->dataBitsCombo->setCurrentIndex(value.dataBits >= 5 && value.dataBits <= 8
                                           ? value.dataBits - 5
                                           : 3);
    ui->parityCombo->setCurrentIndex(static_cast<int>(value.parity));
    ui->stopBitsCombo->setCurrentIndex(static_cast<int>(value.stopBits));
    ui->flowCombo->setCurrentIndex(static_cast<int>(value.flow));
    ui->optionsEditor->setValue(value.options);
}

comm::SerialConfig SerialEditor::value() const {
    comm::SerialConfig config;
    config.portName = currentPortName();
    bool ok = false;
    const uint baud = ui->baudCombo->currentText().toUInt(&ok);
    config.baudRate = ok ? baud : 115200;
    config.dataBits = static_cast<std::uint8_t>(5 + ui->dataBitsCombo->currentIndex());
    config.parity = static_cast<comm::SerialConfig::Parity>(ui->parityCombo->currentIndex());
    config.stopBits = static_cast<comm::SerialConfig::StopBits>(ui->stopBitsCombo->currentIndex());
    config.flow = static_cast<comm::SerialConfig::Flow>(ui->flowCombo->currentIndex());
    config.options = ui->optionsEditor->value();
    return config;
}

void SerialEditor::setEditable(bool editable) {
    setEnabled(editable);
    ui->optionsEditor->setEditable(editable);
}

void SerialEditor::setOptionsVisible(bool visible) {
    ui->optionsEditor->setOptionsVisible(visible);
}

bool SerialEditor::isConfigValid(QString* reason) const {
    return validateWithReason(value(), reason);
}

FrameEditor::FrameEditor(QWidget* parent) : QWidget(parent), ui(new Ui::FrameEditor) {
    ui->setupUi(this);
    connect(ui->modeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
        updateEnabled();
        emit edited();
    });
    auto notify = [this] { emit edited(); };
    connect(ui->lengthBytesCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, notify);
    connect(ui->delimiterSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->maxFrameSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    updateEnabled();
}

FrameEditor::~FrameEditor() {
    delete ui;
}

void FrameEditor::updateEnabled() {
    const int mode = ui->modeCombo->currentIndex();
    ui->lengthBytesCombo->setEnabled(mode == 1);
    ui->delimiterSpin->setEnabled(mode == 2);
}

void FrameEditor::setValue(const comm::FrameConfig& value) {
    const QSignalBlocker b1(ui->modeCombo), b2(ui->lengthBytesCombo),
        b3(ui->delimiterSpin), b4(ui->maxFrameSpin);
    ui->modeCombo->setCurrentIndex(static_cast<int>(value.mode));
    ui->lengthBytesCombo->setCurrentIndex(value.lengthFieldBytes == 1 ? 0
                                           : value.lengthFieldBytes == 2 ? 1
                                                                         : 2);
    ui->delimiterSpin->setValue(value.delimiter);
    ui->maxFrameSpin->setValue(static_cast<int>(value.maxFrameBytes));
    updateEnabled();
}

comm::FrameConfig FrameEditor::value() const {
    comm::FrameConfig config;
    config.mode = static_cast<comm::FrameConfig::Mode>(ui->modeCombo->currentIndex());
    config.lengthFieldBytes = ui->lengthBytesCombo->currentIndex() == 0 ? 1
                            : ui->lengthBytesCombo->currentIndex() == 1 ? 2
                                                                        : 4;
    config.delimiter = static_cast<std::uint8_t>(ui->delimiterSpin->value());
    config.maxFrameBytes = static_cast<std::size_t>(ui->maxFrameSpin->value());
    return config;
}

ReconnectEditor::ReconnectEditor(QWidget* parent)
    : QWidget(parent), ui(new Ui::ReconnectEditor) {
    ui->setupUi(this);
    auto notify = [this] { emit edited(); };
    connect(ui->enabledCheck, &QCheckBox::toggled, this, notify);
    connect(ui->intervalSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->maxIntervalSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->maxAttemptsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
}

ReconnectEditor::~ReconnectEditor() {
    delete ui;
}

void ReconnectEditor::setValue(const comm::ReconnectConfig& value) {
    const QSignalBlocker b1(ui->enabledCheck), b2(ui->intervalSpin),
        b3(ui->maxIntervalSpin), b4(ui->maxAttemptsSpin);
    ui->enabledCheck->setChecked(value.enabled);
    ui->intervalSpin->setValue(value.intervalMs);
    ui->maxIntervalSpin->setValue(value.maxIntervalMs);
    ui->maxAttemptsSpin->setValue(value.maxAttempts);
}

comm::ReconnectConfig ReconnectEditor::value() const {
    comm::ReconnectConfig config;
    config.enabled = ui->enabledCheck->isChecked();
    config.intervalMs = ui->intervalSpin->value();
    config.maxIntervalMs = ui->maxIntervalSpin->value();
    config.maxAttempts = ui->maxAttemptsSpin->value();
    return config;
}

QueueEditor::QueueEditor(QWidget* parent) : QWidget(parent), ui(new Ui::QueueEditor) {
    ui->setupUi(this);
    auto notify = [this] { emit edited(); };
    connect(ui->maxPendingSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, notify);
    connect(ui->overflowCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, notify);
}

QueueEditor::~QueueEditor() {
    delete ui;
}

void QueueEditor::setValue(std::size_t maxPending, comm::LinkOptions::Overflow overflow) {
    const QSignalBlocker b1(ui->maxPendingSpin), b2(ui->overflowCombo);
    ui->maxPendingSpin->setValue(static_cast<int>(maxPending));
    ui->overflowCombo->setCurrentIndex(static_cast<int>(overflow));
}

std::size_t QueueEditor::maxPending() const {
    return static_cast<std::size_t>(ui->maxPendingSpin->value());
}

comm::LinkOptions::Overflow QueueEditor::overflow() const {
    return static_cast<comm::LinkOptions::Overflow>(ui->overflowCombo->currentIndex());
}

// =============================================================================
// ILinkEditor 适配：页面只与键值参数打交道，强类型接口内部转一道。
//
// 每个页面只写这两行转换，别的什么都不用改；新增一种链路时照抄这四行即可。
// setParams 用 fromParams（纯映射，缺键取默认），params 用 toParams（全量输出）。
// =============================================================================

void TcpClientEditor::setParams(const comm::LinkParams& params) {
    comm::TcpClientConfig config;
    comm::fromParams(params, config);
    setValue(config);
}

comm::LinkParams TcpClientEditor::params() const {
    return comm::toParams(value());
}

void TcpServerEditor::setParams(const comm::LinkParams& params) {
    comm::TcpServerConfig config;
    comm::fromParams(params, config);
    setValue(config);
}

comm::LinkParams TcpServerEditor::params() const {
    return comm::toParams(value());
}

void UdpEditor::setParams(const comm::LinkParams& params) {
    comm::UdpConfig config;
    comm::fromParams(params, config);
    setValue(config);
}

comm::LinkParams UdpEditor::params() const {
    return comm::toParams(value());
}

void SerialEditor::setParams(const comm::LinkParams& params) {
    comm::SerialConfig config;
    comm::fromParams(params, config);
    setValue(config);
}

comm::LinkParams SerialEditor::params() const {
    return comm::toParams(value());
}
