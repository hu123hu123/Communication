#pragma once

#include <functional>
#include <string>
#include <vector>

#include <QWidget>

#include "QTCommunication/CommLink.h"

#ifndef QTCOMMUNICATIONCTRL_API
#  if defined(QTCOMMUNICATIONCTRL_LIBRARY)
#    define QTCOMMUNICATIONCTRL_API Q_DECL_EXPORT
#  else
#    define QTCOMMUNICATIONCTRL_API Q_DECL_IMPORT
#  endif
#endif

namespace Ui {
class TcpClientEditor;
class TcpServerEditor;
class UdpEditor;
class SerialEditor;
class FrameEditor;
class ReconnectEditor;
class QueueEditor;
}

/// TCP 客户端参数。界面由 Qt Designer 的 TcpClientEditor.ui 生成。
///
/// 3.0.0 起每个传输页**自带完整 config**：页面内嵌一个 LinkOptionsEditor，
/// `setValue/value` 一并读写 `config.options`（名称 / 分帧 / 重连 / 队列），
/// 外部不再需要把 frame 单独灌进来。
class QTCOMMUNICATIONCTRL_API TcpClientEditor : public QWidget {
    Q_OBJECT
public:
    explicit TcpClientEditor(QWidget* parent = nullptr);
    ~TcpClientEditor() override;

    void setValue(const comm::TcpClientConfig& value);
    comm::TcpClientConfig value() const;

    /// 只允许查看不允许编辑（含内嵌的公共选项区）
    void setEditable(bool editable);
    /// 公共选项区是否露出（默认 true；隐藏后值仍在，value() 照样吐出）
    void setOptionsVisible(bool visible);

    /// 即时校验：内部调 comm::validateConfig()，失败时把原因写进 reason（UTF-8 → QString）。
    bool isConfigValid(QString* reason = nullptr) const;

signals:
    void edited();

private:
    Ui::TcpClientEditor* ui = nullptr;
};

/// TCP 服务端（监听）参数。
class QTCOMMUNICATIONCTRL_API TcpServerEditor : public QWidget {
    Q_OBJECT
public:
    explicit TcpServerEditor(QWidget* parent = nullptr);
    ~TcpServerEditor() override;

    void setValue(const comm::TcpServerConfig& value);
    comm::TcpServerConfig value() const;

    void setEditable(bool editable);
    void setOptionsVisible(bool visible);
    bool isConfigValid(QString* reason = nullptr) const;

signals:
    void edited();

private:
    Ui::TcpServerEditor* ui = nullptr;
};

/// UDP 参数。注意：`options.frame` 对 UDP 恒被忽略（UdpCore 强制 Raw），
/// 界面把分帧区置灰并给出提示，但**仍然读写它** —— 保持四页形状一致、值往返不丢。
class QTCOMMUNICATIONCTRL_API UdpEditor : public QWidget {
    Q_OBJECT
public:
    explicit UdpEditor(QWidget* parent = nullptr);
    ~UdpEditor() override;

    void setValue(const comm::UdpConfig& value);
    comm::UdpConfig value() const;

    void setEditable(bool editable);
    void setOptionsVisible(bool visible);
    bool isConfigValid(QString* reason = nullptr) const;

signals:
    void edited();

private:
    Ui::UdpEditor* ui = nullptr;
};

/// 串口参数。注意：`options.frame` 的读写与其它三页一致；本页的差异在端口名。
///
/// **端口名可枚举**：`portNameCombo` 是可编辑组合框，列表来自
/// `comm::availableSerialPorts()`（真实调用通信库的导出函数），用户也能直接手输。
/// 已拔出/未检测到的端口**不会被静默改值**：枚举结果里没有它时，列表末尾追加一项
/// `"COMx（未检测到）"` 并选中，而 `value()` 仍返回 `COMx`。
class QTCOMMUNICATIONCTRL_API SerialEditor : public QWidget {
    Q_OBJECT
public:
    explicit SerialEditor(QWidget* parent = nullptr);
    ~SerialEditor() override;

    void setValue(const comm::SerialConfig& value);
    comm::SerialConfig value() const;

    void setEditable(bool editable);
    void setOptionsVisible(bool visible);
    bool isConfigValid(QString* reason = nullptr) const;

    /// 重新枚举端口并刷新下拉框（首次显示时自动跑一次，见 showEvent）。
    void refreshPorts();

    /// 注入串口枚举器（测试 / 宿自定义用；传空 `std::function` = 恢复默认实现
    /// `comm::availableSerialPorts()`）。
    ///
    /// 做成 **static** 而不是数据成员：`std::function` 成员会让导出类触发 C4251
    /// （工程 /W4 /WX）。实现里是 `.cpp` 内的函数内静态变量，头文件不留任何 STL 成员。
    static void setPortEnumerator(std::function<std::vector<std::string>()> fn);

signals:
    /// 任一字段（含内嵌公共选项区）被用户改动后发出
    void edited();

protected:
    /// 惰性首次枚举：构造函数里不发系统调用（Designer 预览、批量建控件都不该探测硬件）。
    void showEvent(QShowEvent* event) override;

private:
    /// 把端口名落到组合框上：列表里有就选中，没有就追加"（未检测到）"项，
    /// 还没有枚举结果就直接写进编辑框（保持可手输）。调用方负责挡信号。
    void applyPortName(const std::string& name);
    /// 取当前组合框里的纯端口名（优先 itemData，手输时回落 currentText）。
    std::string currentPortName() const;

    Ui::SerialEditor* ui = nullptr;
    bool m_portsLoaded = false;
};

/// 分帧参数。
class QTCOMMUNICATIONCTRL_API FrameEditor : public QWidget {
    Q_OBJECT
public:
    explicit FrameEditor(QWidget* parent = nullptr);
    ~FrameEditor() override;

    void setValue(const comm::FrameConfig& value);
    comm::FrameConfig value() const;

signals:
    void edited();

private:
    void updateEnabled();

    Ui::FrameEditor* ui = nullptr;
};

/// 自动重连参数。
class QTCOMMUNICATIONCTRL_API ReconnectEditor : public QWidget {
    Q_OBJECT
public:
    explicit ReconnectEditor(QWidget* parent = nullptr);
    ~ReconnectEditor() override;

    void setValue(const comm::ReconnectConfig& value);
    comm::ReconnectConfig value() const;

signals:
    void edited();

private:
    Ui::ReconnectEditor* ui = nullptr;
};

/// 入站队列参数。
class QTCOMMUNICATIONCTRL_API QueueEditor : public QWidget {
    Q_OBJECT
public:
    explicit QueueEditor(QWidget* parent = nullptr);
    ~QueueEditor() override;

    void setValue(std::size_t maxPending, comm::LinkOptions::Overflow overflow);
    std::size_t maxPending() const;
    comm::LinkOptions::Overflow overflow() const;

signals:
    void edited();

private:
    Ui::QueueEditor* ui = nullptr;
};
