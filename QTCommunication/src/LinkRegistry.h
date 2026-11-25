#pragma once

/**
 * @file LinkRegistry.h
 * @brief 链路类型注册表（**内部头，不发布到 Public**）。
 *
 * 注册表本身是"一个 id → 一个构造器"的进程内表。公共头里的
 * `QTC_REGISTER_LINK` / `detail::registerLink<T>()` 是它的门面，
 * 实现文件不需要直接碰本文件。
 *
 * 与 VisionFrame 插件框架的差别：那边是跨 DLL，需要 C 导出符号把注册表交给宿主；
 * 这里是**同一个 DLL**，注册表就在本模块内存里，因此没有任何 ABI 导出层。
 */

#include "QTCommunication/CommLink.h"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace comm {
namespace detail {

/// 一条注册表条目：稳定标识 + 显示名 + 构造器。
struct LinkEntry {
    std::string id;          ///< 稳定标识，如 "tcp-client"（持久化依赖，发布后不可改）
    std::string displayName; ///< 界面显示名（中文）
    std::unique_ptr<ILink> (*factory)() = nullptr;
};

/// 进程内单例注册表。只在本 DLL 内使用，不导出。
class LinkRegistry {
public:
    static LinkRegistry& instance() {
        static LinkRegistry s_registry;
        return s_registry;
    }

    /// 登记一种链路。同 id 重复登记返回 false（先到者生效）。
    bool add(const LinkEntry& entry) {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const LinkEntry& it : m_entries) {
            if (it.id == entry.id) {
                return false;
            }
        }
        m_entries.push_back(entry);
        return true;
    }

    /// 按 id 造对象；未注册返回 nullptr。构造在锁外执行，避免构造期回头查表死锁。
    std::unique_ptr<ILink> create(const std::string& id) const {
        std::unique_ptr<ILink> (*ctor)() = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const LinkEntry& it : m_entries) {
                if (it.id == id) {
                    ctor = it.factory;
                    break;
                }
            }
        }
        return (ctor != nullptr) ? ctor() : nullptr;
    }

    bool has(const std::string& id) const {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const LinkEntry& it : m_entries) {
            if (it.id == id) {
                return true;
            }
        }
        return false;
    }

    /// 全部条目的快照（按登记顺序）。
    std::vector<LinkEntry> entries() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_entries;
    }

private:
    LinkRegistry() = default;
    LinkRegistry(const LinkRegistry&) = delete;
    LinkRegistry& operator=(const LinkRegistry&) = delete;

    mutable std::mutex m_mutex;
    std::vector<LinkEntry> m_entries;
};

} // namespace detail
} // namespace comm
