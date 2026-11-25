/**
 * @file LinkEditorFactory.cpp
 * @brief 参数页注册表与工厂的实现。
 *
 * 注册表放在本文件的匿名命名空间里（不导出、没有 STL 成员暴露到公共头），
 * 因此导出类 LinkEditorFactory 只含静态方法，不会触发 C4251。
 *
 * 四个内置页面的登记在文件末尾；新增页面时本文件不需要改。
 */

#include "LinkEditorFactory.h"

#include <functional>
#include <vector>

#include "CommConfigEditors.h"

namespace {

struct EditorEntry {
    QString typeId;
    QString displayName;
    std::function<ILinkEditor* (QWidget*)> factory;
};

/// 注册表：函数局部静态，保证在任何静态初始化器访问它之前就已构造。
/// 用 std::vector 而非 QVector —— Qt 5.14 的 qvector.h 在 /W4 /WX 下会报 C4127。
std::vector<EditorEntry>& registry() {
    static std::vector<EditorEntry> entries;
    return entries;
}

} // namespace

namespace linkeditor {

bool registerLinkEditorFactory(const char* typeId, const char* displayName,
                               ILinkEditor* (*factory)(QWidget*)) {
    if (typeId == nullptr || *typeId == '\0' || factory == nullptr) {
        return false;
    }
    const QString id = QString::fromUtf8(typeId);
    std::vector<EditorEntry>& entries = registry();
    for (const EditorEntry& existing : entries) {
        if (existing.typeId == id) {
            return false;   // 同 id 先到者生效
        }
    }
    EditorEntry entry;
    entry.typeId = id;
    entry.displayName = QString::fromUtf8(displayName != nullptr ? displayName : "");
    entry.factory = factory;
    entries.push_back(entry);
    return true;
}

} // namespace linkeditor

bool LinkEditorFactory::has(const QString& typeId) {
    for (const EditorEntry& entry : registry()) {
        if (entry.typeId == typeId) {
            return true;
        }
    }
    return false;
}

ILinkEditor* LinkEditorFactory::create(const QString& typeId, QWidget* parent) {
    for (const EditorEntry& entry : registry()) {
        if (entry.typeId == typeId) {
            return entry.factory(parent);
        }
    }
    return nullptr;
}

std::vector<LinkEditorInfo> LinkEditorFactory::availableTypes() {
    std::vector<LinkEditorInfo> types;
    const std::vector<EditorEntry>& entries = registry();
    types.reserve(entries.size());
    for (const EditorEntry& entry : entries) {
        LinkEditorInfo info;
        info.typeId = entry.typeId;
        info.displayName = entry.displayName;
        types.push_back(info);
    }
    return types;
}

// -----------------------------------------------------------------------------
// 内置参数页自注册。
// 必须与页面类同处一个 .cpp —— 理由与通信库侧相同：obj 参与链接即保留初始化器。
// 新增页面：新建 XxxEditor.cpp，写完页面后按同样写法加一行即可。
// -----------------------------------------------------------------------------

QTC_REGISTER_LINK_EDITOR(TcpClientEditor, "tcp-client", "TCP 客户端")
QTC_REGISTER_LINK_EDITOR(TcpServerEditor, "tcp-server", "TCP 服务端")
QTC_REGISTER_LINK_EDITOR(UdpEditor,       "udp",        "UDP")
QTC_REGISTER_LINK_EDITOR(SerialEditor,    "serial",     "串口")
