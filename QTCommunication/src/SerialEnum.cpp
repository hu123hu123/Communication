#include "QTCommunication/CommLink.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace comm {
namespace {

/// 判断 DOS 设备名是否形如 COM[0-9]+（COM + 至少一位数字）。
bool isComPortName(const wchar_t* name, std::size_t length) {
    if (length < 4) {
        return false;
    }
    if (name[0] != L'C' || name[1] != L'O' || name[2] != L'M') {
        return false;
    }
    for (std::size_t i = 3; i < length; ++i) {
        if (name[i] < L'0' || name[i] > L'9') {
            return false;
        }
    }
    return true;
}

/// 取 COM 后缀的数字（调用方保证 name 形如 COM[0-9]+），用于数值感知排序。
std::uint32_t comPortNumber(const std::string& name) {
    std::uint32_t value = 0;
    for (std::size_t i = 3; i < name.size(); ++i) {
        value = value * 10u + static_cast<std::uint32_t>(name[i] - '0');
    }
    return value;
}

}

std::vector<std::string> availableSerialPorts() {
    std::vector<std::string> ports;
    try {
        std::size_t bufferChars = 4096;
        std::vector<wchar_t> buffer;
        for (;;) {
            buffer.assign(bufferChars, L'\0');
            const DWORD filled = ::QueryDosDeviceW(nullptr, buffer.data(),
                                                   static_cast<DWORD>(bufferChars));
            if (filled > 0) {
                break;
            }
            if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
                return ports;
            }
            bufferChars *= 2;
            if (bufferChars > 16u * 1024 * 1024) {
                return ports;
            }
        }

        for (const wchar_t* p = buffer.data(); *p != L'\0'; p += wcslen(p) + 1) {
            const std::size_t length = wcslen(p);
            if (!isComPortName(p, length)) {
                continue;
            }
            std::string name(length, '\0');
            for (std::size_t i = 0; i < length; ++i) {
                name[i] = static_cast<char>(p[i]);
            }
            ports.push_back(std::move(name));
        }

        std::sort(ports.begin(), ports.end(), [](const std::string& lhs, const std::string& rhs) {
            const std::uint32_t a = comPortNumber(lhs);
            const std::uint32_t b = comPortNumber(rhs);
            if (a != b) {
                return a < b;
            }
            return lhs < rhs;
        });
    } catch (...) {
        ports.clear();
    }
    return ports;
}

}
