#pragma once

#include <QGroupBox>

#include "QTCommunication/CommLink.h"

#ifndef QTCOMMUNICATIONCTRL_API
#  if defined(QTCOMMUNICATIONCTRL_LIBRARY)
#    define QTCOMMUNICATIONCTRL_API Q_DECL_EXPORT
#  else
#    define QTCOMMUNICATIONCTRL_API Q_DECL_IMPORT
#  endif
#endif

namespace Ui {
class LinkOptionsEditor;
}

/**
 * @brief 公共选项区：业务别名 + 分帧 + 自动重连 + 入站队列。
 *
 * 分型配置模型下每种传输的 config 都内嵌一份 `comm::LinkOptions`，所以这四个
 * 区块对四种传输都成立。把它们做成**一个可复用控件**、由每个传输页各内嵌一个
 * 实例（而不是四份复制粘贴的代码），同一时刻 4 个实例里 3 个是隐藏的，
 * 开销可忽略，换来"每页自洽"。
 *
 * 值语义：`value()` 永远吐出完整的一份 `LinkOptions`，即使整块被
 * `setOptionsVisible(false)` 隐藏也一样（隐藏是安全的，控件仍然持有值）。
 */
class QTCOMMUNICATIONCTRL_API LinkOptionsEditor : public QGroupBox {
    Q_OBJECT
public:
    explicit LinkOptionsEditor(QWidget* parent = nullptr);
    ~LinkOptionsEditor() override;

    /// 把整份公共选项刷进控件（不会发出 edited）
    void setValue(const comm::LinkOptions& value);

    /// 从控件读整份公共选项
    comm::LinkOptions value() const;

    /// 只允许查看不允许编辑
    void setEditable(bool editable);
    bool isEditable() const;

    /// 整块是否露出（默认 true）。隐藏后值仍在，value() 照样吐出。
    void setOptionsVisible(bool visible);

    /// 分帧对某些传输不生效（UDP 一个报文即一帧）：置灰 FrameEditor 并给出提示。
    /// @param hint 非空 → 置灰 + 显示提示；空 → 恢复可用 + 隐藏提示。
    /// 只置灰、不删控件：隐藏/禁用是安全的，删掉会让 value() 只能吐默认值。
    void setFrameInactive(const QString& hint);

    /// 自动重连对无连接语义的传输（UDP）不适用：置灰 ReconnectEditor 并用工具提示说明。
    /// 只置灰不删控件（与 setFrameInactive 同理，保证 value() 仍能吐出原值）。
    /// @param hint 非空 → 置灰；空 → 恢复可用。
    void setReconnectInactive(const QString& hint);

signals:
    /// 任意一项被用户改动后发出
    void edited();

private:
    void emitChanged();

    Ui::LinkOptionsEditor* ui = nullptr;
    bool m_editable = true;
    bool m_frameInactive = false;
    bool m_reconnectInactive = false;
    bool m_loading = false;
};
