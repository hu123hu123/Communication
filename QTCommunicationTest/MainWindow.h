#pragma once

#include <QMainWindow>

#include <memory>
#include <variant>

#include "EchoServer.h"
#include "QTCommunication/CommLink.h"

namespace Ui {
class MainWindow;
}

/// 图形化测试页：左边页签配参数，右边连接、发数据、看回包与统计。
///
/// 左栏是**四个 widget 提升**拼成的 QTabWidget（TcpClientEditor / TcpServerEditor /
/// UdpEditor / SerialEditor，头文件 CommConfigEditors.h）——页面 `params()` 吐出的
/// 键值参数直接喂给 `ILink::open()`，中间没有分型转换。
///
/// 传输类型可以在界面上选，所以链路是**运行期选型**的：v4.0 起库里只有一个基类，
/// 宿主只需要一个 `unique_ptr<comm::ILink>`，发送面按能力接口现查现用
/// （`as<ISender>()` / `as<IBroadcaster>()`），不再需要 variant 装四种指针。
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    /// 命令行预置目标（--host / --port）。
    void presetTarget(const QString& host, int port);

private slots:
    void onConnect();
    void onDisconnect();
    void onSend();
    void onToggleLoopback();
    void onRefreshStatus();

private:
    /// 当前页签对应的传输类型（读界面，未连接时用于预览目标）。
    comm::LinkKind currentKind() const;

    void appendLog(const QString& text);
    void setBusy(bool busy);
    void updateStats();
    void handleConnected(const comm::Endpoint& local);
    void handleSessionAccepted(const comm::Endpoint& peer);
    void handleDisconnect(const comm::Endpoint& peer, comm::ErrorCode reason,
                          const std::string& detail);
    void handleData(const std::uint8_t* payload, std::size_t size);

    /// 建链：按 typeId 造对象 → 挂回调 → open(toParams(config))。
    /// 回调必须**先于** open 挂上：DispatchHook 决定回调落在哪个线程，
    /// open 之后再挂会让首帧走库的默认派发线程，直接碰控件就会崩。
    template <typename Config>
    bool openTyped(const char* typeId, const Config& config, std::string& error);

    /// 当前链路（空 = 尚未建链）；unique_ptr 析构经虚析构回到 DLL 内。
    std::unique_ptr<comm::ILink> m_link;
    Ui::MainWindow* ui = nullptr;                        ///< Designer 生成的界面
    /// 当前**链路**的传输类型（open 时记下；连接期间页签被锁，不会与界面不一致）。
    comm::LinkKind m_kind = comm::LinkKind::TcpClient;
    bool m_connected = false;
    /// 异常断开后置 true；连接成功时用来区分"首次连接"与"自动重连恢复"。
    bool m_linkLost = false;
    std::unique_ptr<testbed::TcpEchoServer> m_loopback;   ///< 界面内自测用的回显服务
};
