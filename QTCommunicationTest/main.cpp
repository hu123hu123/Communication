#include <QApplication>
#include <QStringList>

#include <winsock2.h>
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include "EchoServer.h"
#include "MainWindow.h"
#include "QTCommunication/CommLink.h"
#include "SelfTest.h"

#pragma comment(lib, "ws2_32.lib")

namespace {

struct Options {
    bool selfTest = false;
    bool loopback = false;
    bool help = false;
    QString host = QStringLiteral("127.0.0.1");
    int port = 19001;
    int udpPort = 19002;
    int durationSec = 0;
};

Options parseOptions(const QStringList& args) {
    Options options;
    for (int i = 1; i < args.size(); ++i) {
        const QString arg = args.at(i);
        if (arg == QStringLiteral("--selftest")) {
            options.selfTest = true;
        } else if (arg == QStringLiteral("--loopback")) {
            options.loopback = true;
        } else if (arg == QStringLiteral("--help") || arg == QStringLiteral("-h")
                   || arg == QStringLiteral("/?")) {
            options.help = true;
        } else if (arg == QStringLiteral("--host") && i + 1 < args.size()) {
            options.host = args.at(++i);
        } else if (arg == QStringLiteral("--port") && i + 1 < args.size()) {
            options.port = args.at(++i).toInt();
        } else if (arg == QStringLiteral("--udp-port") && i + 1 < args.size()) {
            options.udpPort = args.at(++i).toInt();
        } else if (arg == QStringLiteral("--duration") && i + 1 < args.size()) {
            options.durationSec = args.at(++i).toInt();
        } else if (!arg.startsWith(QStringLiteral("--"))) {
            options.host = arg;
            if (i + 1 < args.size()) {
                options.port = args.at(++i).toInt();
            }
        }
    }
    return options;
}

void printUsage() {
    std::printf(
        "QTCommunicationTest —— 通信库测试台\n"
        "\n"
        "  QTCommunicationTest                      打开图形界面\n"
        "  QTCommunicationTest 127.0.0.1 19001      指定预置目标后打开界面\n"
        "  QTCommunicationTest --selftest           跑全部自动用例（返回码 0 = 全过）\n"
        "  QTCommunicationTest --loopback [--port n] [--udp-port n] [--duration n]\n"
        "                                           当前进程当回显服务器，供别的程序连；\n"
        "                                           --duration n 运行 n 秒后自动退出\n");
}

/// 回显服务模式：两个线程各守一个端口，回车结束。
int runLoopback(const Options& options) {
    testbed::TcpEchoServer tcp;
    testbed::UdpEchoServer udp;
    if (!tcp.start(static_cast<unsigned short>(options.port))) {
        std::printf("TCP 回显启动失败，端口 %d 可能被占用\n", options.port);
        return 1;
    }
    if (!udp.start(static_cast<unsigned short>(options.udpPort))) {
        std::printf("UDP 回显启动失败，端口 %d 可能被占用\n", options.udpPort);
        return 1;
    }
    std::printf("回显服务已启动：TCP %u / UDP %u\n", tcp.port(), udp.port());
    if (options.durationSec > 0) {
        std::printf("将运行 %d 秒后自动退出……\n", options.durationSec);
        std::fflush(stdout);
        std::this_thread::sleep_for(std::chrono::seconds(options.durationSec));
    } else {
        std::printf("按回车结束……\n");
        std::fflush(stdout);
        const int ch = std::getchar();
        if (ch == EOF) {
            std::printf("stdin 已关闭（EOF），自动退出\n");
        }
    }
    tcp.stop();
    udp.stop();
    std::printf("回显服务已停止\n");
    return 0;
}

void printVersionBanner() {
    std::printf("QTCommunication %s\n", comm::version());
}

/// 只有命令行模式需要文本控制台：--selftest / --loopback / --help。
/// 图形界面模式一个都不建 —— exe 是 Windows 子系统，双击运行不会闪黑框。
bool needsConsole(const Options& options) {
    return options.selfTest || options.loopback || options.help;
}

/// 附着或新建控制台，并把三个标准流接过去。
/// @param preferOwn true  = 优先新建独立窗口（--loopback 要读回车，必须有自己接键的控制台）
///                  false = 优先附着父控制台（cmd / PowerShell 里输出与重定向都能捕获）
///
/// 注意：只有当标准流**没有被重定向**时才接到 CONOUT$/CONIN$。
/// 否则 `QTCommunicationTest.exe --selftest > log.txt` 会被抢回控制台，日志文件变空。
void setupConsole(bool preferOwn) {
    const bool ok = preferOwn
        ? (::AllocConsole() != FALSE || ::AttachConsole(ATTACH_PARENT_PROCESS) != FALSE)
        : (::AttachConsole(ATTACH_PARENT_PROCESS) != FALSE || ::AllocConsole() != FALSE);
    if (!ok) {
        return;
    }

    const auto redirected = [](DWORD which) {
        const HANDLE handle = ::GetStdHandle(which);
        if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
            return false;
        }
        const DWORD type = ::GetFileType(handle);
        return type == FILE_TYPE_PIPE || type == FILE_TYPE_DISK;
    };

    FILE* stream = nullptr;
    if (!redirected(STD_OUTPUT_HANDLE)) {
        freopen_s(&stream, "CONOUT$", "w", stdout);
    }
    if (!redirected(STD_ERROR_HANDLE)) {
        freopen_s(&stream, "CONOUT$", "w", stderr);
    }
    if (!redirected(STD_INPUT_HANDLE)) {
        freopen_s(&stream, "CONIN$", "r", stdin);
    }
    ::SetConsoleOutputCP(CP_UTF8);
}

}

int main(int argc, char** argv) {
    const QStringList args = [argc, argv] {
        QStringList list;
        for (int i = 0; i < argc; ++i) {
            list << QString::fromLocal8Bit(argv[i]);
        }
        return list;
    }();
    const Options options = parseOptions(args);

    if (needsConsole(options)) {
        // 回显模式要读回车，必须有自己能接键的控制台；其余模式优先复用父控制台。
        setupConsole(options.loopback && options.durationSec <= 0);
    }

    WSADATA wsaData{};
    const bool wsaReady = (::WSAStartup(MAKEWORD(2, 2), &wsaData) == 0);

    if (options.selfTest && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }

    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("QTCommunicationTest"));
    QApplication::setApplicationVersion(QString::fromLatin1(comm::version()));

    if (options.help) {
        printUsage();
        if (wsaReady) {
            ::WSACleanup();
        }
        return 0;
    }

    if (!wsaReady) {
        std::printf("警告：WSAStartup 失败，网络用例会失败\n");
    }

    if (options.loopback) {
        const int result = runLoopback(options);
        comm::shutdownRuntime();
        if (wsaReady) {
            ::WSACleanup();
        }
        return result;
    }

    if (options.selfTest) {
        printVersionBanner();
        const int failures = testbed::runSelfTest();
        comm::shutdownRuntime();
        if (wsaReady) {
            ::WSACleanup();
        }
        return failures == 0 ? 0 : 1;
    }

    int result = 0;
    {
        MainWindow window;
        window.presetTarget(options.host, options.port);
        window.show();
        result = app.exec();
    }

    comm::shutdownRuntime();
    if (wsaReady) {
        ::WSACleanup();
    }
    return result;
}
