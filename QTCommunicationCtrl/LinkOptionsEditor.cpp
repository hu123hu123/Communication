#include "LinkOptionsEditor.h"

#include <QLineEdit>
#include <QSignalBlocker>

#include "CommConfigEditors.h"
#include "ui_LinkOptionsEditor.h"

namespace {

QString toQString(const std::string& text) {
    return QString::fromUtf8(text.data(), static_cast<int>(text.size()));
}

std::string toStdString(const QString& text) {
    return text.toUtf8().toStdString();
}

}

LinkOptionsEditor::LinkOptionsEditor(QWidget* parent)
    : QGroupBox(parent), ui(new Ui::LinkOptionsEditor) {
    ui->setupUi(this);

    connect(ui->nameEdit, &QLineEdit::textChanged, this, [this] { emitChanged(); });
    connect(ui->frameEditor, &FrameEditor::edited, this, [this] { emitChanged(); });
    connect(ui->reconnectEditor, &ReconnectEditor::edited, this, [this] { emitChanged(); });
    connect(ui->queueEditor, &QueueEditor::edited, this, [this] { emitChanged(); });
}

LinkOptionsEditor::~LinkOptionsEditor() {
    delete ui;
}

void LinkOptionsEditor::emitChanged() {
    if (m_loading) {
        return;
    }
    emit edited();
}

void LinkOptionsEditor::setValue(const comm::LinkOptions& value) {
    const QSignalBlocker blocker(this);
    m_loading = true;
    ui->nameEdit->setText(toQString(value.name));
    ui->frameEditor->setValue(value.frame);
    ui->reconnectEditor->setValue(value.reconnect);
    ui->queueEditor->setValue(value.maxPendingFrames, value.overflow);
    m_loading = false;
}

comm::LinkOptions LinkOptionsEditor::value() const {
    comm::LinkOptions options;
    options.name = toStdString(ui->nameEdit->text());
    options.frame = ui->frameEditor->value();
    options.reconnect = ui->reconnectEditor->value();
    options.maxPendingFrames = ui->queueEditor->maxPending();
    options.overflow = ui->queueEditor->overflow();
    return options;
}

void LinkOptionsEditor::setEditable(bool editable) {
    m_editable = editable;
    ui->nameEdit->setEnabled(editable);
    ui->frameEditor->setEnabled(editable && !m_frameInactive);
    ui->reconnectEditor->setEnabled(editable && !m_reconnectInactive);
    ui->queueEditor->setEnabled(editable);
}

bool LinkOptionsEditor::isEditable() const {
    return m_editable;
}

void LinkOptionsEditor::setOptionsVisible(bool visible) {
    setVisible(visible);
}

void LinkOptionsEditor::setFrameInactive(const QString& hint) {
    m_frameInactive = !hint.isEmpty();
    ui->frameEditor->setEnabled(m_editable && !m_frameInactive);
    ui->frameHintLabel->setText(hint);
    ui->frameHintLabel->setVisible(m_frameInactive);
}

void LinkOptionsEditor::setReconnectInactive(const QString& hint) {
    m_reconnectInactive = !hint.isEmpty();
    ui->reconnectEditor->setEnabled(m_editable && !m_reconnectInactive);
    ui->reconnectEditor->setToolTip(hint);
}
