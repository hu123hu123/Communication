#include "AsioRuntime.h"

#include <algorithm>

namespace qtc {
namespace {

int defaultIoThreads() {
    const unsigned hardware = std::thread::hardware_concurrency();
    const int half = hardware == 0 ? 2 : static_cast<int>(hardware / 2);
    return std::clamp(half, 2, 4);
}

}

AsioRuntime& AsioRuntime::instance() {
    static AsioRuntime* runtime = new AsioRuntime();
    return *runtime;
}

void AsioRuntime::configure(const comm::RuntimeOptions& options) {
    std::lock_guard<std::mutex> guard(m_mutex);
    if (m_started) {
        return;
    }
    m_ioThreads = options.ioThreads > 0 ? options.ioThreads : defaultIoThreads();
    m_dispatchThreads = options.dispatchThreads > 0 ? options.dispatchThreads : 1;
    m_configured = true;
}

void AsioRuntime::startIfNeeded() {
    if (m_started) {
        return;
    }
    if (!m_configured) {
        m_ioThreads = defaultIoThreads();
        m_dispatchThreads = 2;
        m_configured = true;
    }

    m_io = std::make_unique<asio::io_context>();
    m_dispatch = std::make_unique<asio::io_context>();
    m_ioWork = std::make_unique<WorkGuard>(asio::make_work_guard(*m_io));
    m_dispatchWork = std::make_unique<WorkGuard>(asio::make_work_guard(*m_dispatch));

    m_threads.reserve(static_cast<std::size_t>(m_ioThreads + m_dispatchThreads));
    for (int i = 0; i < m_ioThreads; ++i) {
        m_threads.emplace_back([this] { m_io->run(); });
    }
    for (int i = 0; i < m_dispatchThreads; ++i) {
        m_threads.emplace_back([this] { m_dispatch->run(); });
    }
    m_started = true;
}

asio::io_context& AsioRuntime::io() {
    std::lock_guard<std::mutex> guard(m_mutex);
    startIfNeeded();
    return *m_io;
}

asio::io_context& AsioRuntime::dispatch() {
    std::lock_guard<std::mutex> guard(m_mutex);
    startIfNeeded();
    return *m_dispatch;
}

int AsioRuntime::ioThreadCount() const {
    return m_ioThreads > 0 ? m_ioThreads : defaultIoThreads();
}

int AsioRuntime::dispatchThreadCount() const {
    return m_dispatchThreads > 0 ? m_dispatchThreads : 1;
}

void AsioRuntime::shutdown() noexcept {
    std::vector<std::thread> threads;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (!m_started) {
            return;
        }
        m_ioWork.reset();
        m_dispatchWork.reset();
        m_io->stop();
        m_dispatch->stop();
        threads.swap(m_threads);
        m_started = false;
    }
    for (std::thread& thread : threads) {
        if (thread.joinable()) {
            thread.join();
        }
    }
}

}
