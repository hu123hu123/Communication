#pragma once

#include "AsioPrefix.h"
#include "QTCommunication/CommLink.h"

namespace qtc {

/// 每个模块 DLL 内部一份：一个 I/O 上下文负责收发完成，一个 Dispatch 上下文跑用户回调。
/// 懒初始化，永不析构（leak-on-exit），避免静态析构顺序问题。
class AsioRuntime {
public:
    static AsioRuntime& instance();

    void configure(const comm::RuntimeOptions& options);

    asio::io_context& io();
    asio::io_context& dispatch();

    int ioThreadCount() const;
    int dispatchThreadCount() const;

    /// 显式停止并回收线程。正常流程不需要调用。
    void shutdown() noexcept;

private:
    AsioRuntime() = default;
    void startIfNeeded();

    std::mutex m_mutex;
    bool m_started = false;
    bool m_configured = false;
    int m_ioThreads = 0;
    int m_dispatchThreads = 0;

    std::unique_ptr<asio::io_context> m_io;
    std::unique_ptr<asio::io_context> m_dispatch;
    using WorkGuard = asio::executor_work_guard<asio::io_context::executor_type>;
    std::unique_ptr<WorkGuard> m_ioWork;
    std::unique_ptr<WorkGuard> m_dispatchWork;
    std::vector<std::thread> m_threads;
};

}
