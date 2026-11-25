#include "QTCommunication/CommLink.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <vector>

namespace comm {
namespace {

std::string trim(const std::string& text) {
    std::size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    std::size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return text.substr(begin, end - begin);
}

std::string lower(const std::string& text) {
    std::string result = text;
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return result;
}

bool toInt(const std::string& text, long& value) {
    if (text.empty()) {
        return false;
    }
    char* end = nullptr;
    const long parsed = std::strtol(text.c_str(), &end, 10);
    if (end == nullptr || *end != '\0') {
        return false;
    }
    value = parsed;
    return true;
}

bool toBool(const std::string& text, bool& value) {
    const std::string normalized = lower(text);
    if (normalized == "1" || normalized == "true" || normalized == "yes" || normalized == "on") {
        value = true;
        return true;
    }
    if (normalized == "0" || normalized == "false" || normalized == "no" || normalized == "off") {
        value = false;
        return true;
    }
    return false;
}

/// 解析 "host:port"，也接受纯 host（port 保持 0）。
bool parseHostPort(const std::string& text, std::string& host, std::uint16_t& port) {
    host.clear();
    port = 0;
    if (text.empty()) {
        return true;
    }
    const std::size_t colon = text.rfind(':');
    if (colon == std::string::npos) {
        host = trim(text);
        return true;
    }
    host = trim(text.substr(0, colon));
    const std::string portText = trim(text.substr(colon + 1));
    if (portText.empty()) {
        return true;
    }
    long value = 0;
    // port = 0 合法：含义是"由系统分配"（TcpServerConfig::bindPort / UdpConfig::bindPort 的默认值），
    // 因此不能用 value <= 0 判错，否则 toParams() 生成的 "host:0" 会被自己拒掉。
    if (!toInt(portText, value) || value < 0 || value > 65535) {
        return false;
    }
    port = static_cast<std::uint16_t>(value);
    return true;
}

/// kind 文本 → LinkKind（键值大小写不敏感，接受 2.x 里的全部别名）。
bool parseKindValue(const std::string& text, LinkKind& kind) {
    const std::string normalized = lower(text);
    if (normalized == "tcp-client" || normalized == "tcpclient" || normalized == "tcp") {
        kind = LinkKind::TcpClient;
        return true;
    }
    if (normalized == "tcp-server" || normalized == "tcpserver" || normalized == "listen") {
        kind = LinkKind::TcpServer;
        return true;
    }
    if (normalized == "udp") {
        kind = LinkKind::Udp;
        return true;
    }
    if (normalized == "serial" || normalized == "com") {
        kind = LinkKind::Serial;
        return true;
    }
    return false;
}

bool parseFrame(const std::string& text, FrameConfig& frame) {
    const std::string normalized = lower(text);
    if (normalized == "raw") {
        frame.mode = FrameConfig::Mode::Raw;
        return true;
    }
    if (normalized == "len1") { frame.mode = FrameConfig::Mode::LengthPrefix; frame.lengthFieldBytes = 1; return true; }
    if (normalized == "len2") { frame.mode = FrameConfig::Mode::LengthPrefix; frame.lengthFieldBytes = 2; return true; }
    if (normalized == "len4") { frame.mode = FrameConfig::Mode::LengthPrefix; frame.lengthFieldBytes = 4; return true; }
    if (normalized == "delim") { frame.mode = FrameConfig::Mode::Delimiter; return true; }
    return false;
}

/// 一条 "key=value"（key 已小写化、两端已 trim）。
struct Entry {
    std::string key;
    std::string value;
};

/// 键处理的三段式结果：识别并写入 / 不属于本键集 / 识别但取值非法。
enum class KeyResult {
    Handled,
    Unknown,
    Failed,
};

/// 把 "a=1;b=2" 拆成条目表。缺少 '=' 的项就地报错（文案与 2.x 一致）。
bool splitEntries(const std::string& text, std::vector<Entry>& entries, std::string& error) {
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t sep = text.find(';', start);
        const std::string token = trim(text.substr(
            start, sep == std::string::npos ? std::string::npos : sep - start));
        if (!token.empty()) {
            const std::size_t eq = token.find('=');
            if (eq == std::string::npos) {
                error = "配置项缺少 '='： " + token;
                return false;
            }
            Entry entry;
            entry.key = lower(trim(token.substr(0, eq)));
            entry.value = trim(token.substr(eq + 1));
            entries.push_back(std::move(entry));
        }
        if (sep == std::string::npos) {
            break;
        }
        start = sep + 1;
    }
    return true;
}

/// kind= 键：识别，并校验与本函数类型一致（纯标签，不写进任何 config）。
KeyResult applyKindKey(const Entry& entry, LinkKind expected, std::string& error) {
    LinkKind parsed = LinkKind::TcpClient;
    if (!parseKindValue(entry.value, parsed)) {
        error = "未知 kind： " + entry.value;
        return KeyResult::Failed;
    }
    if (parsed != expected) {
        error = std::string("kind 与本类型不一致：应为 ") + linkKindName(expected)
              + "，实际为 " + entry.value;
        return KeyResult::Failed;
    }
    return KeyResult::Handled;
}

/// 公共键（写进 options）：name / frame / maxframe / reconnect* / maxpending / overflow。
KeyResult applyCommonKey(const Entry& entry, LinkOptions& options, std::string& error) {
    long number = 0;
    if (entry.key == "name") {
        options.name = entry.value;
        return KeyResult::Handled;
    }
    if (entry.key == "frame") {
        if (!parseFrame(entry.value, options.frame)) {
            error = "frame 非法： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "maxframe") {
        if (!toInt(entry.value, number) || number <= 0) {
            error = "maxframe 非法： " + entry.value;
            return KeyResult::Failed;
        }
        options.frame.maxFrameBytes = static_cast<std::size_t>(number);
        return KeyResult::Handled;
    }
    if (entry.key == "reconnect") {
        if (!toBool(entry.value, options.reconnect.enabled)) {
            error = "reconnect 非法： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "reconnect-interval") {
        if (!toInt(entry.value, number) || number < 0) {
            error = "reconnect-interval 非法： " + entry.value;
            return KeyResult::Failed;
        }
        options.reconnect.intervalMs = static_cast<int>(number);
        return KeyResult::Handled;
    }
    if (entry.key == "reconnect-max-interval") {
        if (!toInt(entry.value, number) || number < 0) {
            error = "reconnect-max-interval 非法： " + entry.value;
            return KeyResult::Failed;
        }
        options.reconnect.maxIntervalMs = static_cast<int>(number);
        return KeyResult::Handled;
    }
    if (entry.key == "reconnect-attempts") {
        if (!toInt(entry.value, number) || number < 0) {
            error = "reconnect-attempts 非法： " + entry.value;
            return KeyResult::Failed;
        }
        options.reconnect.maxAttempts = static_cast<int>(number);
        return KeyResult::Handled;
    }
    if (entry.key == "maxpending") {
        if (!toInt(entry.value, number) || number <= 0) {
            error = "maxpending 非法： " + entry.value;
            return KeyResult::Failed;
        }
        options.maxPendingFrames = static_cast<std::size_t>(number);
        return KeyResult::Handled;
    }
    if (entry.key == "overflow") {
        const std::string mode = lower(entry.value);
        if (mode == "dropoldest") {
            options.overflow = LinkOptions::Overflow::DropOldest;
        } else if (mode == "dropnewest") {
            options.overflow = LinkOptions::Overflow::DropNewest;
        } else if (mode == "closelink") {
            options.overflow = LinkOptions::Overflow::CloseLink;
        } else {
            error = "overflow 非法： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "delimiter") {
        if (!toInt(entry.value, number) || number < 0 || number > 255) {
            error = "delimiter 非法： " + entry.value;
            return KeyResult::Failed;
        }
        options.frame.delimiter = static_cast<std::uint8_t>(number);
        return KeyResult::Handled;
    }
    if (entry.key == "len-header") {
        if (!toBool(entry.value, options.frame.lengthIncludesHeader)) {
            error = "len-header 非法： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    return KeyResult::Unknown;
}

KeyResult applyTcpClientKey(const Entry& entry, TcpClientConfig& config, std::string& error) {
    long number = 0;
    if (entry.key == "remote") {
        if (!parseHostPort(entry.value, config.remoteHost, config.remotePort)) {
            error = "remote 格式错误： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "local") {
        if (!parseHostPort(entry.value, config.localHost, config.localPort)) {
            error = "local 格式错误： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "timeout") {
        if (!toInt(entry.value, number) || number < 0) {
            error = "timeout 非法： " + entry.value;
            return KeyResult::Failed;
        }
        config.connectTimeoutMs = static_cast<int>(number);
        return KeyResult::Handled;
    }
    if (entry.key == "nodelay") {
        if (!toBool(entry.value, config.tcpNoDelay)) {
            error = "nodelay 非法： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "keepalive") {
        if (!toBool(entry.value, config.keepAlive)) {
            error = "keepalive 非法： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "keepalive-idle") {
        if (!toInt(entry.value, number) || number < 0) {
            error = "keepalive-idle 非法： " + entry.value;
            return KeyResult::Failed;
        }
        config.keepAliveIdleMs = static_cast<int>(number);
        return KeyResult::Handled;
    }
    return KeyResult::Unknown;
}

KeyResult applyTcpServerKey(const Entry& entry, TcpServerConfig& config, std::string& error) {
    long number = 0;
    if (entry.key == "bind") {
        if (!parseHostPort(entry.value, config.bindHost, config.bindPort)) {
            error = "bind 格式错误： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "backlog") {
        if (!toInt(entry.value, number) || number <= 0) {
            error = "backlog 非法： " + entry.value;
            return KeyResult::Failed;
        }
        config.backlog = static_cast<int>(number);
        return KeyResult::Handled;
    }
    if (entry.key == "maxsessions") {
        if (!toInt(entry.value, number) || number <= 0) {
            error = "maxsessions 非法： " + entry.value;
            return KeyResult::Failed;
        }
        config.maxSessions = static_cast<int>(number);
        return KeyResult::Handled;
    }
    return KeyResult::Unknown;
}

KeyResult applyUdpKey(const Entry& entry, UdpConfig& config, std::string& error) {
    long number = 0;
    if (entry.key == "bind" || entry.key == "udp-bind") {
        if (!parseHostPort(entry.value, config.bindHost, config.bindPort)) {
            error = entry.key + " 格式错误： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "peer") {
        if (!parseHostPort(entry.value, config.peerHost, config.peerPort)) {
            error = "peer 格式错误： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "broadcast") {
        if (!toBool(entry.value, config.enableBroadcast)) {
            error = "broadcast 非法： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "maxdatagram") {
        if (!toInt(entry.value, number) || number <= 0 || number > 65507) {
            error = "maxdatagram 非法： " + entry.value;
            return KeyResult::Failed;
        }
        config.maxDatagram = static_cast<std::size_t>(number);
        return KeyResult::Handled;
    }
    return KeyResult::Unknown;
}

KeyResult applySerialKey(const Entry& entry, SerialConfig& config, std::string& error) {
    long number = 0;
    if (entry.key == "port") {
        config.portName = entry.value;
        return KeyResult::Handled;
    }
    if (entry.key == "baud") {
        if (!toInt(entry.value, number) || number <= 0) {
            error = "baud 非法： " + entry.value;
            return KeyResult::Failed;
        }
        config.baudRate = static_cast<std::uint32_t>(number);
        return KeyResult::Handled;
    }
    if (entry.key == "databits") {
        if (!toInt(entry.value, number) || number < 5 || number > 8) {
            error = "databits 非法： " + entry.value;
            return KeyResult::Failed;
        }
        config.dataBits = static_cast<std::uint8_t>(number);
        return KeyResult::Handled;
    }
    if (entry.key == "parity") {
        const std::string mode = lower(entry.value);
        if (mode == "none") {
            config.parity = SerialConfig::Parity::None;
        } else if (mode == "odd") {
            config.parity = SerialConfig::Parity::Odd;
        } else if (mode == "even") {
            config.parity = SerialConfig::Parity::Even;
        } else if (mode == "mark") {
            config.parity = SerialConfig::Parity::Mark;
        } else if (mode == "space") {
            config.parity = SerialConfig::Parity::Space;
        } else {
            error = "parity 非法： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "stopbits") {
        const std::string mode = lower(entry.value);
        if (mode == "1") {
            config.stopBits = SerialConfig::StopBits::One;
        } else if (mode == "1.5") {
            config.stopBits = SerialConfig::StopBits::OnePointFive;
        } else if (mode == "2") {
            config.stopBits = SerialConfig::StopBits::Two;
        } else {
            error = "stopbits 非法： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    if (entry.key == "flow") {
        const std::string mode = lower(entry.value);
        if (mode == "none") {
            config.flow = SerialConfig::Flow::None;
        } else if (mode == "rtscts") {
            config.flow = SerialConfig::Flow::RtsCts;
        } else if (mode == "xonxoff") {
            config.flow = SerialConfig::Flow::XonXoff;
        } else {
            error = "flow 非法： " + entry.value;
            return KeyResult::Failed;
        }
        return KeyResult::Handled;
    }
    return KeyResult::Unknown;
}

/// 四个 parseConfig 共用的骨架：拆条目 → 逐个键分派（kind / 公共 / 本类型）→ 校验。
/// 出现不属于本类型的键直接失败并指名该键（分型之后"给 TCP 写 baud"是明确的错误）。
template <class Config>
bool parseTyped(const std::string& text, LinkKind expected,
                KeyResult (*applyOwn)(const Entry&, Config&, std::string&),
                bool (*validate)(const Config&, std::string&),
                Config& out, std::string& error) {
    std::vector<Entry> entries;
    if (!splitEntries(text, entries, error)) {
        return false;
    }

    Config config;
    for (const auto& entry : entries) {
        if (entry.key == "kind") {
            if (applyKindKey(entry, expected, error) == KeyResult::Failed) {
                return false;
            }
            continue;
        }
        KeyResult result = applyCommonKey(entry, config.options, error);
        if (result == KeyResult::Failed) {
            return false;
        }
        if (result == KeyResult::Handled) {
            continue;
        }
        result = applyOwn(entry, config, error);
        if (result == KeyResult::Failed) {
            return false;
        }
        if (result == KeyResult::Handled) {
            continue;
        }
        error = std::string("配置项不属于 ") + linkKindName(expected) + "： " + entry.key;
        return false;
    }

    if (!validate(config, error)) {
        return false;
    }
    out = config;
    return true;
}

}

bool validateOptions(const LinkOptions& options, std::string& error) {
    if (options.reconnect.enabled
        && (options.reconnect.intervalMs < 1
            || options.reconnect.intervalMs > options.reconnect.maxIntervalMs)) {
        error = "reconnect.intervalMs 必须在 1..maxIntervalMs";
        return false;
    }
    if (options.frame.lengthFieldBytes != 1 && options.frame.lengthFieldBytes != 2
        && options.frame.lengthFieldBytes != 4) {
        error = "frame.lengthFieldBytes 只能是 1/2/4";
        return false;
    }
    if (options.frame.maxFrameBytes == 0) {
        error = "frame.maxFrameBytes 必须大于 0";
        return false;
    }
    if (options.maxPendingFrames == 0) {
        error = "maxPendingFrames 必须大于 0";
        return false;
    }
    return true;
}

bool validateConfig(const TcpClientConfig& config, std::string& error) {
    if (!validateOptions(config.options, error)) {
        return false;
    }
    if (config.remoteHost.empty()) {
        error = "TcpClient 需要填写 remoteHost";
        return false;
    }
    if (config.remotePort == 0) {
        error = "TcpClient 需要填写 remotePort";
        return false;
    }
    if (config.connectTimeoutMs < 0) {
        error = "connectTimeoutMs 不能为负";
        return false;
    }
    return true;
}

bool validateConfig(const TcpServerConfig& config, std::string& error) {
    if (!validateOptions(config.options, error)) {
        return false;
    }
    if (config.maxSessions <= 0) {
        error = "TcpServer 的 maxSessions 必须大于 0";
        return false;
    }
    if (config.backlog <= 0) {
        error = "TcpServer 的 backlog 必须大于 0";
        return false;
    }
    return true;
}

bool validateConfig(const UdpConfig& config, std::string& error) {
    if (!validateOptions(config.options, error)) {
        return false;
    }
    if (!config.peerHost.empty() && config.peerPort == 0) {
        error = "Udp 配置了 peerHost 时必须同时填写 peerPort";
        return false;
    }
    if (config.maxDatagram == 0 || config.maxDatagram > 65507) {
        error = "Udp 的 maxDatagram 必须在 1..65507";
        return false;
    }
    return true;
}

bool validateConfig(const SerialConfig& config, std::string& error) {
    if (!validateOptions(config.options, error)) {
        return false;
    }
    if (config.portName.empty()) {
        error = "Serial 需要填写 portName";
        return false;
    }
    if (config.baudRate == 0) {
        error = "Serial 的 baudRate 必须大于 0";
        return false;
    }
    if (config.dataBits < 5 || config.dataBits > 8) {
        error = "Serial 的 dataBits 必须在 5..8";
        return false;
    }
    return true;
}

bool parseConfig(const std::string& text, TcpClientConfig& out, std::string& error) {
    return parseTyped<TcpClientConfig>(text, LinkKind::TcpClient, &applyTcpClientKey,
                                       &validateConfig, out, error);
}

bool parseConfig(const std::string& text, TcpServerConfig& out, std::string& error) {
    return parseTyped<TcpServerConfig>(text, LinkKind::TcpServer, &applyTcpServerKey,
                                       &validateConfig, out, error);
}

bool parseConfig(const std::string& text, UdpConfig& out, std::string& error) {
    return parseTyped<UdpConfig>(text, LinkKind::Udp, &applyUdpKey,
                                 &validateConfig, out, error);
}

bool parseConfig(const std::string& text, SerialConfig& out, std::string& error) {
    return parseTyped<SerialConfig>(text, LinkKind::Serial, &applySerialKey,
                                    &validateConfig, out, error);
}

bool parseLinkKind(const std::string& text, LinkKind& out, std::string& error) {
    std::vector<Entry> entries;
    if (!splitEntries(text, entries, error)) {
        return false;
    }
    for (const auto& entry : entries) {
        if (entry.key != "kind") {
            continue;
        }
        LinkKind kind = LinkKind::TcpClient;
        if (!parseKindValue(entry.value, kind)) {
            error = "未知 kind： " + entry.value;
            return false;
        }
        out = kind;
        return true;
    }
    error = "缺少 kind 项";
    return false;
}

// -----------------------------------------------------------------------------
// 强类型配置 ⇄ 键值参数（4.0.0）
//
// 键名与上方 applyXxxKey 认的键**完全一致**，因此 toParams() 的结果可以直接喂给
// ILink::open()（内部就是 parseConfig）与 parseConfig()（工程文件加载）。
// fromParams() 是纯映射：缺失键取默认、未知键忽略、不做校验 —— 需要校验请再调
// validateConfig()。
// -----------------------------------------------------------------------------

namespace {

/// FrameConfig::Mode → 文本（与 parseFrame 认的写法一致）。
std::string frameModeText(const FrameConfig& frame) {
    switch (frame.mode) {
    case FrameConfig::Mode::Raw:
        return "raw";
    case FrameConfig::Mode::LengthPrefix:
        if (frame.lengthFieldBytes == 1) {
            return "len1";
        }
        if (frame.lengthFieldBytes == 2) {
            return "len2";
        }
        return "len4";
    case FrameConfig::Mode::Delimiter:
        return "delim";
    }
    return "raw";
}

std::string overflowText(LinkOptions::Overflow overflow) {
    switch (overflow) {
    case LinkOptions::Overflow::DropOldest: return "dropoldest";
    case LinkOptions::Overflow::DropNewest: return "dropnewest";
    case LinkOptions::Overflow::CloseLink:  return "closelink";
    }
    return "dropoldest";
}

std::string parityText(SerialConfig::Parity parity) {
    switch (parity) {
    case SerialConfig::Parity::None:  return "none";
    case SerialConfig::Parity::Odd:   return "odd";
    case SerialConfig::Parity::Even:  return "even";
    case SerialConfig::Parity::Mark:  return "mark";
    case SerialConfig::Parity::Space: return "space";
    }
    return "none";
}

std::string stopBitsText(SerialConfig::StopBits stopBits) {
    switch (stopBits) {
    case SerialConfig::StopBits::One:          return "1";
    case SerialConfig::StopBits::OnePointFive: return "1.5";
    case SerialConfig::StopBits::Two:          return "2";
    }
    return "1";
}

std::string flowText(SerialConfig::Flow flow) {
    switch (flow) {
    case SerialConfig::Flow::None:    return "none";
    case SerialConfig::Flow::RtsCts:  return "rtscts";
    case SerialConfig::Flow::XonXoff: return "xonxoff";
    }
    return "none";
}

std::string hostPortText(const std::string& host, std::uint16_t port) {
    if (host.empty()) {
        return std::string();
    }
    return host + ":" + std::to_string(port);
}

/// 公共选项 → 键（四种传输共用这一份，保证往返一致）。
void appendCommonParams(const LinkOptions& options, LinkParams& out) {
    out.set("name", options.name);
    out.set("frame", frameModeText(options.frame));
    out.setSize("maxframe", options.frame.maxFrameBytes);
    out.setInt("delimiter", static_cast<int>(options.frame.delimiter));
    out.setBool("len-header", options.frame.lengthIncludesHeader);
    out.setBool("reconnect", options.reconnect.enabled);
    out.setInt("reconnect-interval", options.reconnect.intervalMs);
    out.setInt("reconnect-max-interval", options.reconnect.maxIntervalMs);
    out.setInt("reconnect-attempts", options.reconnect.maxAttempts);
    out.setSize("maxpending", options.maxPendingFrames);
    out.set("overflow", overflowText(options.overflow));
}

/// 键 → 公共选项（缺失的键保留传入值，未知键忽略）。
void applyCommonParams(const LinkParams& in, LinkOptions& options) {
    if (in.has("name")) {
        options.name = in.get("name");
    }
    if (in.has("frame")) {
        FrameConfig parsed;
        if (parseFrame(in.get("frame"), parsed)) {
            options.frame.mode = parsed.mode;
            options.frame.lengthFieldBytes = parsed.lengthFieldBytes;
        }
    }
    options.frame.maxFrameBytes = in.getSize("maxframe", options.frame.maxFrameBytes);
    options.frame.delimiter = static_cast<std::uint8_t>(
        in.getInt("delimiter", static_cast<int>(options.frame.delimiter)));
    options.frame.lengthIncludesHeader =
        in.getBool("len-header", options.frame.lengthIncludesHeader);
    options.reconnect.enabled = in.getBool("reconnect", options.reconnect.enabled);
    options.reconnect.intervalMs = in.getInt("reconnect-interval", options.reconnect.intervalMs);
    options.reconnect.maxIntervalMs =
        in.getInt("reconnect-max-interval", options.reconnect.maxIntervalMs);
    options.reconnect.maxAttempts =
        in.getInt("reconnect-attempts", options.reconnect.maxAttempts);
    options.maxPendingFrames = in.getSize("maxpending", options.maxPendingFrames);
    if (in.has("overflow")) {
        const std::string mode = lower(in.get("overflow"));
        if (mode == "dropnewest") {
            options.overflow = LinkOptions::Overflow::DropNewest;
        } else if (mode == "closelink") {
            options.overflow = LinkOptions::Overflow::CloseLink;
        } else if (mode == "dropoldest") {
            options.overflow = LinkOptions::Overflow::DropOldest;
        }
    }
}

} // namespace

LinkParams toParams(const TcpClientConfig& config) {
    LinkParams out;
    out.set("kind", linkKindName(LinkKind::TcpClient));
    out.set("remote", hostPortText(config.remoteHost, config.remotePort));
    out.set("local", hostPortText(config.localHost, config.localPort));
    out.setInt("timeout", config.connectTimeoutMs);
    out.setBool("nodelay", config.tcpNoDelay);
    out.setBool("keepalive", config.keepAlive);
    out.setInt("keepalive-idle", config.keepAliveIdleMs);
    appendCommonParams(config.options, out);
    return out;
}

LinkParams toParams(const TcpServerConfig& config) {
    LinkParams out;
    out.set("kind", linkKindName(LinkKind::TcpServer));
    out.set("bind", hostPortText(config.bindHost, config.bindPort));
    out.setInt("backlog", config.backlog);
    out.setInt("maxsessions", config.maxSessions);
    appendCommonParams(config.options, out);
    return out;
}

LinkParams toParams(const UdpConfig& config) {
    LinkParams out;
    out.set("kind", linkKindName(LinkKind::Udp));
    out.set("bind", hostPortText(config.bindHost, config.bindPort));
    out.set("peer", hostPortText(config.peerHost, config.peerPort));
    out.setBool("broadcast", config.enableBroadcast);
    out.setSize("maxdatagram", config.maxDatagram);
    appendCommonParams(config.options, out);
    return out;
}

LinkParams toParams(const SerialConfig& config) {
    LinkParams out;
    out.set("kind", linkKindName(LinkKind::Serial));
    out.set("port", config.portName);
    out.setInt("baud", static_cast<int>(config.baudRate));
    out.setInt("databits", static_cast<int>(config.dataBits));
    out.set("parity", parityText(config.parity));
    out.set("stopbits", stopBitsText(config.stopBits));
    out.set("flow", flowText(config.flow));
    appendCommonParams(config.options, out);
    return out;
}

void fromParams(const LinkParams& in, TcpClientConfig& out) {
    out = TcpClientConfig{};
    applyCommonParams(in, out.options);
    if (in.has("remote")) {
        (void)parseHostPort(in.get("remote"), out.remoteHost, out.remotePort);
    }
    if (in.has("local")) {
        (void)parseHostPort(in.get("local"), out.localHost, out.localPort);
    }
    out.connectTimeoutMs = in.getInt("timeout", out.connectTimeoutMs);
    out.tcpNoDelay = in.getBool("nodelay", out.tcpNoDelay);
    out.keepAlive = in.getBool("keepalive", out.keepAlive);
    out.keepAliveIdleMs = in.getInt("keepalive-idle", out.keepAliveIdleMs);
}

void fromParams(const LinkParams& in, TcpServerConfig& out) {
    out = TcpServerConfig{};
    applyCommonParams(in, out.options);
    if (in.has("bind")) {
        (void)parseHostPort(in.get("bind"), out.bindHost, out.bindPort);
    }
    out.backlog = in.getInt("backlog", out.backlog);
    out.maxSessions = in.getInt("maxsessions", out.maxSessions);
}

void fromParams(const LinkParams& in, UdpConfig& out) {
    out = UdpConfig{};
    applyCommonParams(in, out.options);
    const std::string bindKey = in.has("bind") ? "bind" : "udp-bind";
    if (in.has(bindKey)) {
        (void)parseHostPort(in.get(bindKey), out.bindHost, out.bindPort);
    }
    if (in.has("peer")) {
        (void)parseHostPort(in.get("peer"), out.peerHost, out.peerPort);
    }
    out.enableBroadcast = in.getBool("broadcast", out.enableBroadcast);
    out.maxDatagram = in.getSize("maxdatagram", out.maxDatagram);
}

void fromParams(const LinkParams& in, SerialConfig& out) {
    out = SerialConfig{};
    applyCommonParams(in, out.options);
    if (in.has("port")) {
        out.portName = in.get("port");
    }
    const int baud = in.getInt("baud", static_cast<int>(out.baudRate));
    if (baud > 0) {
        out.baudRate = static_cast<std::uint32_t>(baud);
    }
    const int dataBits = in.getInt("databits", static_cast<int>(out.dataBits));
    if (dataBits >= 5 && dataBits <= 8) {
        out.dataBits = static_cast<std::uint8_t>(dataBits);
    }
    if (in.has("parity")) {
        const std::string mode = lower(in.get("parity"));
        if (mode == "none") {
            out.parity = SerialConfig::Parity::None;
        } else if (mode == "odd") {
            out.parity = SerialConfig::Parity::Odd;
        } else if (mode == "even") {
            out.parity = SerialConfig::Parity::Even;
        } else if (mode == "mark") {
            out.parity = SerialConfig::Parity::Mark;
        } else if (mode == "space") {
            out.parity = SerialConfig::Parity::Space;
        }
    }
    if (in.has("stopbits")) {
        const std::string mode = lower(in.get("stopbits"));
        if (mode == "1") {
            out.stopBits = SerialConfig::StopBits::One;
        } else if (mode == "1.5") {
            out.stopBits = SerialConfig::StopBits::OnePointFive;
        } else if (mode == "2") {
            out.stopBits = SerialConfig::StopBits::Two;
        }
    }
    if (in.has("flow")) {
        const std::string mode = lower(in.get("flow"));
        if (mode == "none") {
            out.flow = SerialConfig::Flow::None;
        } else if (mode == "rtscts") {
            out.flow = SerialConfig::Flow::RtsCts;
        } else if (mode == "xonxoff") {
            out.flow = SerialConfig::Flow::XonXoff;
        }
    }
}

}
