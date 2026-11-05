#pragma once

#include "AsioPrefix.h"

namespace qtc {

/// 把 Asio / Winsock 错误码映射到稳定的 ErrorCode。
comm::ErrorCode mapAsioError(const std::error_code& ec);

/// 是否属于“对端已断开”这一类致命错误。
bool isFatalIoError(const std::error_code& ec);

/// 生成人类可读的错误描述，含原始平台码。
std::string describeError(const std::error_code& ec);

}
