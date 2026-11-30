// src/module_memory/gateway/telemem_client.h
// 检索接口缝（spec §2 ④）：调用方只依赖 IMemoryRetriever，不 import/直连 telemem；
// A 阶段实现 = 转发 telemem MCP（127.0.0.1:8421 JSON-RPC），升级 C 换实现时调用方零改动。
// 密钥红线：本通道不带任何凭据（引擎侧已注入）。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/result.h"
#include "platform/json.h"

namespace module::memory::gateway {

struct MemoryHit {
    std::string text;      // 记忆正文（单行化前）
    std::string memoryId;  // 引擎侧条目 id（来源标注；缺失为空）
    std::string dateText;  // "YYYY-MM-DD"（缺失为空）
    double score = 0.0;    // 相关度（排序输入；缺失 0）
};

// get_memories 清单条目（decay 遗忘扫描输入，池31）：只取遗忘判定所需三字段；
// updated_at 解析失败/缺失 → 0（消费侧 curator 按「无使用记录」跳过，保守不删）
struct MemoryListItem {
    std::string id;
    std::string text;
    std::int64_t updatedAtEpoch = 0;
};

class IMemoryRetriever {
public:
    virtual ~IMemoryRetriever() = default;

    // 检索：调用方给硬超时（hook 通道 ≤800ms）；失败 = Error，不抛异常。
    // need#257：本通道 = hybrid 检索（向量召回 + 关键词门控），融合口径见下方常量。
    virtual core::Result<std::vector<MemoryHit>> search(const std::string& query,
                                                        int limit,
                                                        int timeoutMs) = 0;

    // 带显式相似度下限的检索（bug415 门控确认档用）。默认忽略 threshold 直接
    // 转发 search——既有假实现/调用方零改动；TelememHttpRetriever 真实传参。
    virtual core::Result<std::vector<MemoryHit>> searchWithThreshold(
        const std::string& query, int limit, int timeoutMs, double threshold) {
        (void)threshold;
        return search(query, limit, timeoutMs);
    }
    // 直存语义入库（infer=false：不调云端提炼）；返回引擎侧新条目 id（缺失空串）
    virtual core::Result<std::string> addDirect(const std::string& text) = 0;

    // 提炼语义入库（infer=true：telemem 调云端 LLM 把原文段提炼为结论再落库，
    // 需-3 spec §2）。接口默认 NotImplemented：既有假实现/直存调用方零波及，
    // 提炼通道由 TelememHttpRetriever 与测试假实现按需实现。硬档暂停闸与
    // 每小时节流在 pipeline::infer_batch 消费侧统一设闸，本通道不做成本判定。
    virtual core::Result<std::string> addInferred(const std::string& text) {
        (void)text;
        return core::Result<std::string>::fail(core::ErrorCode::NotImplemented,
                                               "本实现不支持提炼入库");
    }

    // E-1 refine 接口位（OQ-4 裁决预留，波 2 不接线）：E-1 拆分「修饰」与
    // 「入库」后由此实现（text → 终稿文本，不落库，落库通道由卡侧另行选择）；
    // 当前终稿修饰走 addInferred 云端过桥（infer=true，修饰+落库一体，
    // infer_batch 消费）。默认 NotImplemented，接线方按需 override。
    virtual core::Result<std::string> refine(const std::string& text) {
        (void)text;
        return core::Result<std::string>::fail(
            core::ErrorCode::NotImplemented,
            "E-1 未就绪：当前终稿修饰走 addInferred 云端过桥");
    }

    // 条目正文整条改写（需-3 路②补标通道：update_memory(memory_id, text)，
    // 引擎 required=[memory_id,text] 已核实）。默认 NotImplemented 同上。
    virtual core::Result<void> updateMemoryText(const std::string& memoryId,
                                                const std::string& text) {
        (void)memoryId;
        (void)text;
        return core::Result<void>::fail(core::ErrorCode::NotImplemented,
                                        "本实现不支持条目改写");
    }

    // 移出「自动想起」（卡片代理层执行面）：live 对账定案（2026-10-28）——
    // telemem 1.10.1 无 forgotten 过滤缝（update 打标记后 search 照回），唯一
    // 真实生效通道 = delete_memory；故 true → delete_memory，false（恢复）引擎
    // 侧无缝 → 如实报 NotImplemented，恢复由提案执行层按原卡证据重录入
    virtual core::Result<void> setMemoryForgotten(const std::string& memoryId,
                                                  bool forgotten) = 0;

    // 全量清单（decay 遗忘扫描输入，池31 缝闭环 2026-10-31）：get_memories
    // limit 无上限（POC 定案）；不传 user_id → 仅默认用户，events 伪用户不在
    // 扫描范围（OQ-1 留档方案卡）
    virtual core::Result<std::vector<MemoryListItem>> listAll(int limit,
                                                              int timeoutMs) = 0;

    // 条目当前版本（baseVersion 前置校验输入，池32 缝闭环 2026-10-31）：引擎
    // 无全局版本缝，以 get_memory 的 updated_at epoch 秒作版本 token（update
    // 必刷 updated_at，mem0 main.py 定案）；not_found → NotFound
    virtual core::Result<std::int64_t> getMemoryVersion(
        const std::string& memoryId) = 0;
};

// MCP-HTTP 实现（生产装配）。telemem 只绑回环（kTelememPort）。
// 会话契约（2026-10-28 live 定案）：telemem 1.10.1 streamable-http 除 initialize
// 外一律要求 Mcp-Session-Id 头（缺失 400 -32600）——本实现 initialize 一次缓存
// 会话 id，tools/call 全部回传；引擎重启致 404 时自动重取一次。
class TelememHttpRetriever : public IMemoryRetriever {
public:
    core::Result<std::vector<MemoryHit>> search(const std::string& query,
                                                int limit,
                                                int timeoutMs) override;
    core::Result<std::vector<MemoryHit>> searchWithThreshold(
        const std::string& query, int limit, int timeoutMs,
        double threshold) override;
    core::Result<std::string> addDirect(const std::string& text) override;
    core::Result<std::string> addInferred(const std::string& text) override;
    core::Result<void> updateMemoryText(const std::string& memoryId,
                                        const std::string& text) override;
    core::Result<void> setMemoryForgotten(const std::string& memoryId,
                                          bool forgotten) override;
    core::Result<std::vector<MemoryListItem>> listAll(int limit,
                                                      int timeoutMs) override;
    core::Result<std::int64_t> getMemoryVersion(
        const std::string& memoryId) override;
};

// ── need#257 hybrid 检索（向量分 + 关键词分融合，纯函数，单测钉住）─────────────
// 背景（bug255 实测：正例 0.4179-0.4380 与负例 0.4098-0.4518 分数带重叠，单一阈值
// 不可解）：关键词子串匹配补向量分短板——词面高度重合的查询（「增量构建」「8421」）
// 靠关键词拉高，只碰功能词的负例（「今天天气怎么样」）关键词分 0 被压下去。
//
// 关键词分 = 查询内容单元在候选文本中的命中率（命中单元数 / 查询单元总数）：
//   - CJK 相邻汉字二元组，剔除功能词二元组（同 hook/inject.cpp kFunctionBigrams；
//     两份各自维护：hook 层是 gateway 的消费者，反向 include 会成环）；
//   - ASCII 词（≥3 字符，忽略大小写）按子串命中计。
// 返回 [0,1]；查询无内容单元 → 0。
double keywordOverlapScore(const std::string& query, const std::string& text);

// 融合分 = 0.6×向量分 + 0.4×关键词分。权重依据（bug255 实测样本反推，见
// telemem_client.cpp 校准表）：向量是语义主信号须占主导（0.6）；关键词 0.4 足以把
// 「向量 0.438 + 词面 2/3」的弱正例抬过 0.5、把「8421」词面 1.0 抬到 0.65，同时让
// 纯负例（关键词 0）停在 0.6×0.45≈0.27——正负分带从重叠拉到互不交叠。
double hybridScore(double vectorScore, double keywordScore);

// 融合门控线：带逐条向量分（mem0 数组形态）的命中 hybridScore ≥ 0.40 才保留。
// 注意：引擎召回下限仍是 0.4（mem0 search_memories 原生 threshold，见
// telemem_client.cpp —— 该下限同时是 memory_e2e_probe S7「红烧肉」拦截断言的
// 契约，不在此下调）。hybrid 在原召回之上做**准入精修**：零关键词的灰带命中
// （向量 0.41-0.45、关键词 0 → hybrid ≈0.25-0.27）被剔除；关键词丰富的弱正例
// （向量 0.438 + 词面 2/3 → hybrid 0.53）被保住——这是旧单阈值做不到的分差。
// 融合段落形态（生产 telemem 1.10.1 唯一形态，无逐条 score）无法算向量项，
// 原样透传（见 filterHitsByHybrid 注释：不可按关键词单独门控，否则杀语义召回）。
inline constexpr double kHybridAcceptThreshold = 0.40;

// hybrid 门控（纯函数，search 后处理与单测共用）：逐条算关键词分并融合/过滤。
// 有 score 的命中改写 score = hybridScore 并按 kHybridAcceptThreshold 门控；
// 融合段落（score==0，无逐条向量分）原样保留（保持原相对顺序）。
std::vector<MemoryHit> filterHitsByHybrid(const std::string& query,
                                          std::vector<MemoryHit> hits);

// 响应解析纯函数（单测钉三层）：SSE 信封剥离 → JSON-RPC envelope（含嵌套
// result.error / body.error 判错，同健康判据契约）→ content[] 逐条化：
//   - text 元素本身是 mem0 风格 JSON 数组（含 memory/score/createdAt 字段）→ 逐条；
//   - text 为 {"query":…,"memories":"<融合段落>"} 信封（telemem search_memories
//     实测唯一形态，live 定案 2026-10-28）→ 取 memories 正文按单条，空段落=无命中；
//     绝不把信封 JSON 原文当记忆正文（旧实现缺陷）。
core::Result<std::vector<MemoryHit>> parseSearchResponse(
    const std::string& httpBody);

// add_memory 响应解析：工具级错误（isError / error 字段）→ Error；成功 → 新条目 id
//（telemem 返回 {"status":"stored",...} 无 id → 空串，调用方按空处理）
core::Result<std::string> parseAddResponse(const std::string& httpBody);

// ISO-8601 UTC（telemem 定案形态 "2026-10-27T12:34:56Z"）→ epoch 秒；容忍空格
// 分隔与毫秒尾缀；空/非法/越界 → 0（纯函数，单测钉住）
std::int64_t isoToEpochSec(const std::string& iso);

// get_memories 清单响应解析（池31）：content[0].text =
// {"results":[{id, memory, updated_at,…}]}（2026-10-28 live 定案 + 2026-10-31
// POC 复核含 updated_at）→ 逐条 MemoryListItem；缺 id/正文的条目跳过
core::Result<std::vector<MemoryListItem>> parseListResponse(
    const std::string& httpBody);

// get_memory 响应解析（池32）：updated_at → epoch 秒；条目不存在（not_found，
// mem0 delete 后形态）→ NotFound；updated_at 缺失/不可解析 → JsonParseError
//（版本校验 fail-closed：宁过期不误删）
core::Result<std::int64_t> parseGetMemoryResponse(const std::string& httpBody);

// add_memory 入参组装（纯函数，单测钉 infer 契约）：infer=false 直存 / true 提炼
inline platform::json::JsonObject buildAddMemoryArgs(const std::string& text,
                                                     bool infer) {
    platform::json::JsonObject args;
    args.set("text", platform::json::makeString(text));
    args.set("infer", platform::json::makeBool(infer));
    return args;
}

// update_memory 入参组装（纯函数，单测钉字段；需-3 路②补标用）
inline platform::json::JsonObject buildUpdateMemoryArgs(
    const std::string& memoryId, const std::string& text) {
    platform::json::JsonObject args;
    args.set("memory_id", platform::json::makeString(memoryId));
    args.set("text", platform::json::makeString(text));
    return args;
}

// 撤销链回填文本比对（纯函数，单测钉住；BUG-114-1）：get_memories 回读正文
//（引擎存储剥尾空白）与采集原文（session_reader 每块补尾换行）在两侧 trim 后
// 比对——精确比对恒差 1 尾字符 → target_ids 恒空 → createUndoCard 拒绝。
// trim 只容忍首尾空白差异：实质内容差异仍失配（不是模糊匹配）。
bool memoryTextMatches(const std::string& stored, const std::string& collected);

}  // namespace module::memory::gateway
