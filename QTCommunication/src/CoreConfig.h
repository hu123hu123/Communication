#pragma once

#include <string>

#include "QTCommunication/CommLink.h"

namespace qtc {

/// 内核配置。字段组织见 docs/internal/分型配置模型设计.md §10.2：
///
/// - 顶层 `options` 是**权威副本**：内核所有热路径代码只读 `m_config.options.*`；
/// - 四个传输 config 各自还含一份 `options` 副本（公共头的结构，去不掉），
///   由 toCore() 用同一个源同时写入，因此两份**恒等**；
/// - `LinkEngine::xxxConfig()` 取的是传输 config 那一份（它才含传输字段），
///   所以必须保证恒等 —— 这就是"双写"而非"只写一份"的原因。
///
/// 替代方案（每次读时 switch 到当前传输的那份）会在按帧判队列上限的热路径上
/// 多一次分支，不采用。
struct CoreConfig {
    comm::LinkKind kind = comm::LinkKind::TcpClient;   ///< 由 toCore() 唯一决定，不来自调用方
    comm::LinkOptions options;                         ///< 权威副本（内核只读这里）

    comm::TcpClientConfig tcpClient;                   ///< 含 tcpClient.options（与 options 恒等）
    comm::TcpServerConfig tcpServer;                   ///< 含 tcpServer.options（与 options 恒等）
    comm::UdpConfig udp;                               ///< 含 udp.options（与 options 恒等）
    comm::SerialConfig serial;                         ///< 含 serial.options（与 options 恒等）
};

/// 四份分型配置 → 内核配置。kind 由重载唯一决定，options 双写（顶层 + 传输 config 内）。
CoreConfig toCore(const comm::TcpClientConfig& config);
CoreConfig toCore(const comm::TcpServerConfig& config);
CoreConfig toCore(const comm::UdpConfig& config);
CoreConfig toCore(const comm::SerialConfig& config);

/// 内核建链前的终检：按 kind 分派到对应的公开 comm::validateConfig。
/// 校验规则**只有一份来源**（CommConfig.cpp），这里不做任何规则复制。
/// @param config 待校验的内核配置，调用方拥有，函数只读不修改。
/// @param error  调用方拥有；仅在返回 false 时写入首个不合法项的说明（UTF-8）。
bool validateCore(const CoreConfig& config, std::string& error);

}
