#include "FrameDecoder.h"

#include <algorithm>

namespace qtc {

FrameDecoder::FrameDecoder(const comm::FrameConfig& config) : m_config(config) {}

void FrameDecoder::reset() {
    m_buffer.clear();
}

bool FrameDecoder::tryExtractOne(std::vector<std::uint8_t>& out, bool& errorFrame) {
    switch (m_config.mode) {
    case comm::FrameConfig::Mode::Raw:
        return false;

    case comm::FrameConfig::Mode::Delimiter: {
        const auto it = std::find(m_buffer.begin(), m_buffer.end(),
                                  static_cast<std::uint8_t>(m_config.delimiter));
        if (it == m_buffer.end()) {
            if (m_buffer.size() > m_config.maxFrameBytes) {
                errorFrame = true;
                m_buffer.clear();
            }
            return false;
        }
        out.assign(m_buffer.begin(), it);
        m_buffer.erase(m_buffer.begin(), it + 1);
        return true;
    }

    case comm::FrameConfig::Mode::LengthPrefix: {
        const std::size_t headerBytes = static_cast<std::size_t>(m_config.lengthFieldBytes);
        if (m_buffer.size() < headerBytes) {
            return false;
        }
        std::uint32_t length = 0;
        for (std::size_t i = 0; i < headerBytes; ++i) {
            length = (length << 8) | m_buffer[i];
        }
        if (length > m_config.maxFrameBytes) {
            errorFrame = true;
            m_buffer.clear();
            return false;
        }
        const std::size_t total = m_config.lengthIncludesHeader
                                      ? static_cast<std::size_t>(length)
                                      : headerBytes + static_cast<std::size_t>(length);
        if (total < headerBytes) {
            errorFrame = true;
            m_buffer.clear();
            return false;
        }
        if (m_buffer.size() < total) {
            return false;
        }
        if (m_config.lengthIncludesHeader) {
            out.assign(m_buffer.begin(), m_buffer.begin() + static_cast<std::ptrdiff_t>(total));
        } else {
            out.assign(m_buffer.begin() + static_cast<std::ptrdiff_t>(headerBytes),
                       m_buffer.begin() + static_cast<std::ptrdiff_t>(total));
        }
        m_buffer.erase(m_buffer.begin(), m_buffer.begin() + static_cast<std::ptrdiff_t>(total));
        return true;
    }
    }
    return false;
}

void FrameDecoder::feed(const std::uint8_t* data, std::size_t size,
                        std::vector<std::vector<std::uint8_t>>& out, bool& errorFrame) {
    if (size == 0 || data == nullptr) {
        return;
    }
    if (m_config.mode == comm::FrameConfig::Mode::Raw) {
        out.emplace_back(data, data + size);
        return;
    }

    m_buffer.insert(m_buffer.end(), data, data + size);

    std::vector<std::uint8_t> frame;
    while (true) {
        frame.clear();
        if (!tryExtractOne(frame, errorFrame)) {
            break;
        }
        out.push_back(std::move(frame));
        if (errorFrame) {
            break;
        }
    }

    if (!errorFrame && m_buffer.size() > m_config.maxFrameBytes) {
        errorFrame = true;
        m_buffer.clear();
    }
}

}
