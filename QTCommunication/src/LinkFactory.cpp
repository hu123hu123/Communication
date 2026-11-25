/**
 * @file LinkFactory.cpp
 * @brief 链路工厂与登记入口的实现：查询注册表 + 造对象 + 枚举。
 *
 * 本文件不含任何传输实现，只做「按 id 分发」。四种内置类型的登记在
 * LinkImpl.cpp 末尾（与各自实现类同 TU），因此新增传输类型时本文件不需要改。
 */

#include "QTCommunication/CommLink.h"

#include <string>
#include <vector>

#include "LinkRegistry.h"

namespace comm {
namespace detail {

bool registerLinkFactory(const char* typeId, const char* displayName,
                         std::unique_ptr<ILink> (*factory)()) {
    if (typeId == nullptr || *typeId == '\0' || factory == nullptr) {
        return false;
    }
    LinkEntry entry;
    entry.id = typeId;
    entry.displayName = (displayName != nullptr) ? displayName : "";
    entry.factory = factory;
    return LinkRegistry::instance().add(entry);
}

} // namespace detail

std::unique_ptr<ILink> LinkFactory::create(const std::string& typeId, std::string& error) {
    std::unique_ptr<ILink> link = detail::LinkRegistry::instance().create(typeId);
    if (!link) {
        error = "UnsupportedType: 未注册的链路类型 \"";
        error += typeId.empty() ? std::string("<empty>") : typeId;
        error += "\"";
    }
    return link;
}

std::unique_ptr<ILink> LinkFactory::create(const std::string& typeId) {
    std::string ignored;
    return create(typeId, ignored);
}

std::unique_ptr<ILink> LinkFactory::create(LinkKind kind) {
    // LinkKind 只是内置类型的标签，统一换算成稳定 typeId 再查表。
    return detail::LinkRegistry::instance().create(std::string(linkKindName(kind)));
}

bool LinkFactory::hasType(const std::string& typeId) {
    return detail::LinkRegistry::instance().has(typeId);
}

std::vector<LinkTypeInfo> LinkFactory::availableTypes() {
    const std::vector<detail::LinkEntry> entries = detail::LinkRegistry::instance().entries();
    std::vector<LinkTypeInfo> types;
    types.reserve(entries.size());
    for (const detail::LinkEntry& it : entries) {
        LinkTypeInfo info;
        info.id = it.id;
        info.displayName = it.displayName;
        types.push_back(info);
    }
    return types;
}

} // namespace comm
