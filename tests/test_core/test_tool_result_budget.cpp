// need#392：tool_result 32KB 预算单一来源。历史三处各写一份拷贝（agent_loop /
// net_fetch_tool / mcp_tool_mirror），漂一次截断口径就分叉 → 钉常量值 + 三处无拷贝。
#include "doctest.h"
#include "core/tool_result_budget.h"
#include <filesystem>
#include <fstream>
namespace {
// true = 违反（未引共享头，或仍留任一种旧拷贝形态）
bool hasLocalCopy(const char* rel) {
    std::ifstream in(test_temp::repoRoot() / rel, std::ios::binary);
    const std::string s{std::istreambuf_iterator<char>(in), {}};
    DOCTEST_CHECK(!s.empty());
    return s.find("core/tool_result_budget.h") == std::string::npos ||
           s.find("= 32 * 1024") != std::string::npos ||
           s.find("= 32u * 1024u") != std::string::npos ||
           s.find("kMaxTextBytes") != std::string::npos;
}
} // namespace
REGISTER_TEST(tool_result_budget_single_source,
              "tool_result_budget: 常量钉值 + 三消费方引用共享头无本地拷贝（防再漂）", {
    DOCTEST_CHECK_EQ(core::kMaxToolResultBytes, std::size_t(32) * 1024);
    DOCTEST_CHECK_EQ(std::string(core::kToolResultTruncatedMarker), "\n[truncated]");
    for (const char* rel : {"src/module_agent/agent_loop.cpp",
                            "src/module_agent/net_fetch_tool.cpp",
                            "src/module_mcp/mcp_tool_mirror.cpp"}) {
        DOCTEST_CHECK(!hasLocalCopy(rel));
    }
    return true;
});
