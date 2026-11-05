#pragma once

#include <QMainWindow>

#include <memory>
#include <variant>

#include "EchoServer.h"
#include "QTCommunication/CommLink.h"

namespace Ui {
class MainWindow;
}

/// 运行期选型容器（测试台私有示例）：宿主自持 variant 装 unique_ptr<分型接口>。
/// 库 3.0.0 不再提供统一容器——这正是"对外只有接口与 config"的自然结果。
using LinkSlot = std::variant<std::monostate,
                                       std::unique_ptr<comm::ITcpClient>,
                                       std::unique_ptr<comm::ITcpServer>,
                                       std::unique_ptr<comm::IUdp>,
                                       std::unique_ptr<comm::ISerial>>;

/// 图形化测试页：左边页签配参数，右边连接、发数据、看回包与统计。
///
/// 左栏是**四个 widget 提升**拼成的 QTabWidget（TcpClientEditor / TcpServerEditor /
/// UdpEditor / SerialEditor，头文件 CommConfigEditors.h）——这正是接入指南推荐的写法：
/// 页面 `value()` 吐出的 config 直接喂给对象 `open()`，中间没有任何转换。
///
/// 传输类型可以在界面上选，所以链路是**运行期选型**的容器。库不提供该容器（对外只有
/// 四个分型虚接口），这里演示宿主自持选型的标准写法：`std::variant` 装
/// `unique_ptr<分型接口>`，open 时工厂创建对应实现。
///
/// 替换语义：再次 openTyped 会先 reset 旧接口指针（旧链路随之析构，socket 由
/// 内核关闭），不会被静默复用。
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

    /// 建链：make_unique 对应接口 → 挂回调 → open。
    /// 回调必须**先于** open 挂上：DispatchHook 决定回调落在哪个线程，
    /// open 之后再挂会让首帧走库的默认派发线程，直接碰控件就会崩。
    template <typename Interface, typename Config>
    bool openTyped(const Config& config, std::string& error);

    /// 当前链路（monostate = 尚未建链）；unique_ptr 析构经虚析构回到 DLL 内。
    LinkSlot m_link;
    Ui::MainWindow* ui = nullptr;                        ///< Designer 生成的界面
    /// 当前**链路**的传输类型（open 时记下；连接期间页签被锁，不会与界面不一致）。
    comm::LinkKind m_kind = comm::LinkKind::TcpClient;
    bool m_connected = false;
    /// 异常断开后置 true；连接成功时用来区分"首次连接"与"自动重连恢复"。
    bool m_linkLost = false;
    std::unique_ptr<testbed::TcpEchoServer> m_loopback;   ///< 界面内自测用的回显服务
};
