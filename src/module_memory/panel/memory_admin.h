// src/module_memory/panel/memory_admin.h — need260 记忆修剪/管理数据面纯函数：
// 全走既有引擎缝（listAll = get_memories，setMemoryForgotten = delete_memory）。
#pragma once
#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>
#include "core/result.h"
#include "module_memory/gateway/telemem_client.h"
namespace module::memory::memory_admin {
inline constexpr float kRowHeight = 48.0f;  // 行高 / 隙 / 缓冲（同 md 树口径）
inline constexpr float kRowGap = 6.0f;
inline constexpr float kRowPitch = kRowHeight + kRowGap;
inline constexpr std::size_t kVirtualBuffer = 3;
// 可见窗口：只建视口行，不随数据量膨胀
inline std::pair<std::size_t, std::size_t> visibleRowRange(
    std::size_t count, float scroll, float viewportH, float pitch) {
    if (count == 0 || !(pitch > 0.0f)) return {0, 0};
    const float off = std::max(0.0f, scroll);
    const auto raw = static_cast<std::size_t>(off / pitch);
    const std::size_t first = raw > kVirtualBuffer ? raw - kVirtualBuffer : 0;
    const std::size_t last = std::min<std::size_t>(
        static_cast<std::size_t>((off + std::max(0.0f, viewportH)) / pitch) + 1 + kVirtualBuffer,
        count);
    return {std::min(first, last), last};
}
inline bool wipeArmed(const std::string& input) { return input == "清除"; }  // 强确认闸
// 逐条 delete_memory（无 delete-all）；空 ids = 先列举再全清。
inline core::Result<int> deleteMemories(gateway::IMemoryRetriever& engine,
                                        std::vector<std::string> targets,
                                        int timeoutMs = 10000) {
    if (targets.empty()) {  // 全清：先列举（列举失败即上抛，不清一半）
        auto items = engine.listAll(10000, timeoutMs);
        if (items.isFail()) return core::Result<int>::fail(items.errorCode(), items.errorMessage());
        for (const auto& it : items.value()) targets.push_back(it.id);
    }
    int deleted = 0;
    std::string err;
    for (const auto& id : targets) {
        if (id.empty()) continue;
        auto r = engine.setMemoryForgotten(id, true);
        if (r.isOk()) ++deleted; else if (err.empty()) err = r.errorMessage();
    }
    if (deleted == 0 && !targets.empty())
        return core::Result<int>::fail(core::ErrorCode::Internal, err.empty() ? "删除失败" : err);
    return core::Result<int>::ok(deleted);
}
inline core::Result<int> deleteAll(gateway::IMemoryRetriever& e, int t = 10000)
{ return deleteMemories(e, {}, t); }
}  // namespace module::memory::memory_admin
