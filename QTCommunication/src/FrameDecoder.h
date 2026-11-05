#pragma once

#include "AsioPrefix.h"

namespace qtc {

/// 把 TCP 字节流切成帧。跨 feed 调用保持状态，可处理粘包与半包。
class FrameDecoder {
public:
    explicit FrameDecoder(const comm::FrameConfig& config);

    /// 喂入一段字节流，切出的整帧追加到 out。
    /// @param errorFrame 置 true 表示遇到超长帧，缓冲已丢弃，调用方应断开链路。
    void feed(const std::uint8_t* data, std::size_t size,
              std::vector<std::vector<std::uint8_t>>& out, bool& errorFrame);

    void reset();

private:
    /// 尝试从缓冲头部切出一帧；返回 false 表示数据不足。
    bool tryExtractOne(std::vector<std::uint8_t>& out, bool& errorFrame);

    comm::FrameConfig m_config;
    std::vector<std::uint8_t> m_buffer;
};

}
