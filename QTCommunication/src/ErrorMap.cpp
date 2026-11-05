#include "ErrorMap.h"

#include <windows.h>

namespace qtc {
namespace {

std::uint32_t platformValue(const std::error_code& ec) {
    return static_cast<std::uint32_t>(ec.value());
}

/// 统一按 UTF-8 生成系统错误描述。
/// 注意不能用 ec.message()：它走 ANSI 版本，会混进 GBK 字节，破坏 UTF-8 契约。
std::string systemMessageUtf8(const std::error_code& ec) {
    const std::uint32_t code = platformValue(ec);
    wchar_t* buffer = nullptr;
    const DWORD length = ::FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, static_cast<DWORD>(code), MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::string message;
    if (length != 0 && buffer != nullptr) {
        const int utf8Length = ::WideCharToMultiByte(CP_UTF8, 0, buffer,
                                                     static_cast<int>(length), nullptr, 0,
                                                     nullptr, nullptr);
        if (utf8Length > 0) {
            message.resize(static_cast<std::size_t>(utf8Length));
            ::WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(length),
                                  &message[0], utf8Length, nullptr, nullptr);
        }
        ::LocalFree(buffer);
    }
    while (!message.empty() && (message.back() == '\r' || message.back() == '\n')) {
        message.pop_back();
    }
    if (message.empty()) {
        message = ec.category().name();
    }
    return message;
}

}

comm::ErrorCode mapAsioError(const std::error_code& ec) {
    if (!ec) {
        return comm::ErrorCode::None;
    }
    if (ec == asio::error::eof) {
        return comm::ErrorCode::PeerClosed;
    }
    if (ec == asio::error::connection_reset || ec == asio::error::connection_aborted) {
        return comm::ErrorCode::ConnectionReset;
    }
    if (ec == asio::error::connection_refused) {
        return comm::ErrorCode::ConnectRefused;
    }
    if (ec == asio::error::timed_out) {
        return comm::ErrorCode::Timeout;
    }
    if (ec == asio::error::host_unreachable || ec == asio::error::network_unreachable
        || ec == asio::error::network_down || ec == asio::error::network_reset) {
        return comm::ErrorCode::NetworkUnreachable;
    }
    if (ec == asio::error::address_in_use) {
        return comm::ErrorCode::AddressInUse;
    }
    if (ec == asio::error::access_denied || ec == std::errc::permission_denied) {
        return comm::ErrorCode::AccessDenied;
    }
    if (ec == asio::error::operation_aborted) {
        return comm::ErrorCode::Aborted;
    }
    if (ec == asio::error::bad_descriptor || ec == asio::error::not_connected) {
        return comm::ErrorCode::NotOpen;
    }
    if (ec == std::errc::no_such_file_or_directory) {
        return comm::ErrorCode::PortNotFound;
    }
    if (ec == asio::error::host_not_found || ec == asio::error::host_not_found_try_again) {
        return comm::ErrorCode::DnsResolveFailed;
    }
    return comm::ErrorCode::IoFailure;
}

bool isFatalIoError(const std::error_code& ec) {
    if (!ec) {
        return false;
    }
    return ec == asio::error::eof
        || ec == asio::error::connection_reset
        || ec == asio::error::connection_aborted
        || ec == asio::error::broken_pipe
        || ec == asio::error::bad_descriptor
        || ec == asio::error::network_unreachable
        || ec == asio::error::host_unreachable
        || ec == asio::error::network_down
        || ec == asio::error::network_reset;
}

std::string describeError(const std::error_code& ec) {
    if (!ec) {
        return "ok";
    }
    return systemMessageUtf8(ec) + " (code=" + std::to_string(platformValue(ec)) + ")";
}

}
