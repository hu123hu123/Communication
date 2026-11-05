#include "CoreConfig.h"

namespace qtc {

CoreConfig toCore(const comm::TcpClientConfig& config) {
    CoreConfig core;
    core.kind = comm::LinkKind::TcpClient;
    core.options = config.options;
    core.tcpClient = config;
    return core;
}

CoreConfig toCore(const comm::TcpServerConfig& config) {
    CoreConfig core;
    core.kind = comm::LinkKind::TcpServer;
    core.options = config.options;
    core.tcpServer = config;
    return core;
}

CoreConfig toCore(const comm::UdpConfig& config) {
    CoreConfig core;
    core.kind = comm::LinkKind::Udp;
    core.options = config.options;
    core.udp = config;
    return core;
}

CoreConfig toCore(const comm::SerialConfig& config) {
    CoreConfig core;
    core.kind = comm::LinkKind::Serial;
    core.options = config.options;
    core.serial = config;
    return core;
}

bool validateCore(const CoreConfig& config, std::string& error) {
    switch (config.kind) {
    case comm::LinkKind::TcpClient:
        return comm::validateConfig(config.tcpClient, error);
    case comm::LinkKind::TcpServer:
        return comm::validateConfig(config.tcpServer, error);
    case comm::LinkKind::Udp:
        return comm::validateConfig(config.udp, error);
    case comm::LinkKind::Serial:
        return comm::validateConfig(config.serial, error);
    }
    error = "InvalidArgument: 未知的传输类型";
    return false;
}

}
