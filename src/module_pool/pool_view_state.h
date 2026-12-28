// 池台账纯逻辑层：页面状态、布局公式、列表分页/筛选/检索状态、详情投影与缓存。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "platform/json.h"

namespace module::pool {

enum class PageState { Empty, ProjectLoading, Ready, Degraded };
enum class PoolViewKind { Entries, Docs, Clues };
enum class SearchStatus { Default, Inputing, Result, Empty };

constexpr float kSidebarExpandedW = 200.0f;
constexpr float kSidebarCollapsedW = 72.0f;
// 三行头统一 40 = 全局 kHeaderH（ui_kit/metrics.h）；层级靠字级（项目名 14/600 最大）
constexpr float kHeaderAH = 40.0f;
constexpr float kHeaderBH = 40.0f;
constexpr float kHeaderCH = 40.0f;
constexpr float kRowHeightEntries = 64.0f;
constexpr float kRowHeightDocs = 64.0f;
constexpr float kRowHeightDocsSearch = 80.0f;
constexpr float kRowHeightClues = 96.0f;
constexpr float kListHeaderH = 28.0f;
constexpr float kListFooterH = 36.0f;
constexpr int kPageSize = 10;
constexpr int64_t kSearchDebounceMs = 150;
constexpr float kFilterPadX = 16.0f;
constexpr float kFilterGap = 8.0f;
constexpr float kFilterGroupGap = 16.0f;

float round8(float x);

// 筛选行五控件实际宽（窄窗先缩弹性件、再缩固定件，行总宽恒 ≤ pageW）
struct FilterRowWidths {
    float pool = 0.0f, status = 0.0f, iteration = 0.0f, priority = 0.0f, owner = 0.0f;
};

struct LayoutMetrics {
    float pageW = 0.0f, listW = 0.0f, detailW = 0.0f, searchW = 0.0f, iterW = 0.0f,
        ownerW = 0.0f, dialogW = 0.0f, contentH = 0.0f, entriesViewportH = 0.0f,
        docsViewportH = 0.0f, r1H = 0.0f;
    FilterRowWidths filter;
};

LayoutMetrics computeLayout(float windowW, float windowH, float sidebarW, int titleLines = 1,
                            int acceptanceCount = 2);
float r0Height(int titleLines, int acceptanceCount);
float filterRowWidth(float iterW, float ownerW);
FilterRowWidths fitFilterRow(float pageW, float iterW, float ownerW);
// 筛选弹层左缘：默认锚控件左缘；右缘越 pageW-8 时右对齐控件右缘；再钳到 >=8
float popupLeft(float anchorX, float anchorW, float popupW, float pageW);

struct EntryFilters {
    std::string pool;
    std::string lifecycle = "open";
    std::string iteration = "all";
    std::string priority;
    std::string owner;
};
struct DocFilters {
    std::string type;
    bool attachedOnly = false;
};
struct ClueFilters {
    std::string domain;
    bool includeStale = false;
};

// 界面中文名/副行释义与请求 lifecycle 值的唯一映射（弹层选中值与请求参数同源）
struct LifecycleOption {
    const char* value;
    const char* label;
    const char* detail;
};
inline constexpr LifecycleOption kLifecycleOptions[] = {
    {"open", "打开", "在池 · 排产 · 进行中 · 待编译测试 · 待验收"},
    {"deferred", "推迟", "挂起"},
    {"closed", "关闭", "关闭 · 拒绝"},
    {"all", "全部状态", "全部 8 个状态，含已关闭"},
};
constexpr int kLifecycleOptionCount = 4;

std::string lifecycleLabel(const std::string& lifecycle);
bool usesPoolFetch(const EntryFilters& f);
bool hasEntryFilter(const EntryFilters& f);
std::string entrySortLabel(const EntryFilters& f);
std::string clueSortLabel(const ClueFilters& f);

std::string listToolName(PoolViewKind kind, const EntryFilters& e, const DocFilters& d,
                         const ClueFilters& c, const std::string& keyword);
platform::json::JsonValue entryListArgs(const EntryFilters& f, const std::string& keyword,
                                        int page, int pageSize = kPageSize);
platform::json::JsonValue docListArgs(const DocFilters& d, const std::string& keyword);
platform::json::JsonValue clueListArgs(const ClueFilters& c, const std::string& keyword);
platform::json::JsonValue detailTraceArgs(int64_t id);
platform::json::JsonValue detailClueArgs(int64_t id);
platform::json::JsonValue clueSubjectArgs(const std::string& subject);
platform::json::JsonValue docGetArgs(int64_t docId);
platform::json::JsonValue poolAddArgs(const std::string& pool, const std::string& title,
                                      const std::string& priority, const std::string& owner,
                                      const std::string& detail);

struct ListRowModel {
    int64_t id = 0;
    std::string title, pool, status, priority, owner;
    std::string docType, slug;
    std::string updated, iteration;
    int version = 0;
    int64_t needId = 0;
    std::string domain, fact, subject;
    bool isCurrent = true;
    int64_t supersededBy = 0;
};

struct ViewListState {
    PoolViewKind kind = PoolViewKind::Entries;
    EntryFilters entryFilters;
    DocFilters docFilters;
    ClueFilters clueFilters;
    std::string keyword;
    std::vector<ListRowModel> rows;
    int total = 0;
    int page = 1;
    bool hasMore = false;
    int nextPage = 0;
    bool loading = false;
    bool refetchNeeded = false;  // 筛选/关键词变更后被清待重取（与 loading 的在途请求区分）
    bool loadingMore = false;
    std::string loadMoreError;
    std::string errorText;
    std::string errorReason;  // 错误空态副行原因（原始错误语料，与标题分离）
    float scrollOffset = 0.0f;
    int64_t selectedId = 0;
    long long requestSeq = 0;
    bool searchPending = false;
    SearchStatus searchStatus = SearchStatus::Default;
};

// 防抖统一状态（150ms 窗口；三视图/负责人共用）
struct DebounceState {
    int64_t deadlineMs = 0;
};
void debounceInput(DebounceState& d, int64_t nowMs);
bool debounceDue(const DebounceState& d, int64_t nowMs);
bool debouncePending(const DebounceState& d);
void debounceCancel(DebounceState& d);

void filtersChanged(ViewListState& state);
void keywordChanged(ViewListState& state, const std::string& keyword);
void appendPageRequested(ViewListState& state);
int nextRequestPage(const ViewListState& state);
bool hasActiveListQuery(const ViewListState& state);
bool viewTabNeedsFetch(bool loaded, bool hasKeyword, bool loading, bool refetchNeeded);
bool rowsClickable(const ViewListState& state);
bool applyListPayload(ViewListState& state, long long seq, const platform::json::JsonObject& obj,
                      bool append);
bool applyListFailure(ViewListState& state, long long seq, const std::string& errorText,
                      bool append, const std::string& errorReason = "");
std::string searchStatusText(const ViewListState& state);
std::string loadedCountText(const ViewListState& state);
std::string allLoadedText(const ViewListState& state);
std::string listSortLabel(const ViewListState& state);
std::string listEmptyTitle(const ViewListState& state);
// 错误空态：标题（13/600 短句）与原因副行（12/400 最多 2 行）分离；primary 无前缀冒号时不拆
struct ListErrorParts {
    std::string title;
    std::string reason;
};
ListErrorParts splitListErrorParts(const std::string& primary, const std::string& reason);
std::vector<ListRowModel> filterDocRows(const std::vector<ListRowModel>& rows,
                                         const DocFilters& filters, bool keywordSearch);
std::vector<ListRowModel> filterClueRows(const std::vector<ListRowModel>& rows,
                                          const ClueFilters& filters, bool keywordSearch);

struct ProjectedBug {
    int64_t id = 0;
    std::string time, note;
    bool resolved = false;
};
struct ProjectedDoc {
    int64_t id = 0;
    std::string slug, type, title;
    int version = 0;
    int64_t needId = 0;
};
struct ProjectedClue {
    int64_t id = 0;
    std::string domain, fact, subject, status;
    bool isCurrent = true;
    int64_t supersededBy = 0;
};
struct ProjectedAcceptance {
    int64_t id = 0;
    std::string time, evidence;
};
struct ProjectedEvent {
    int64_t id = 0;
    std::string time, kind, text, fromStatus, toStatus;
};

struct DetailProjection {
    bool notFound = false;
    int64_t id = 0;
    std::string pool, title, status, priority, owner, iteration, blocker, detail, created, updated;
    std::vector<ProjectedBug> bugs;
    std::vector<ProjectedDoc> docs;
    std::vector<ProjectedClue> cluesActive, cluesStale;
    std::vector<ProjectedAcceptance> acceptance;
    std::vector<ProjectedEvent> events;
    int eventsTotal = 0;
};

std::string formatListTime(const std::string& raw);
std::string formatDetailTime(const std::string& raw);
int estimateTextLines(const std::string& text, float width, float fontSize, int fontWeight = 400);
int eventRowHeight(const std::string& text, float contentWidth, float fontSize = 12.0f);
std::string eventKindLabel(const std::string& kind);
bool eventHasFromTo(const ProjectedEvent& e);
std::string eventFromToText(const ProjectedEvent& e);
int detailAttrCount(const DetailProjection& p);
DetailProjection projectTrace(const platform::json::JsonObject& trace,
                              const platform::json::JsonObject& clueRowsAll);
const ProjectedClue* findClueById(const std::vector<ProjectedClue>& all, int64_t id);
std::vector<ProjectedClue> parseClueRows(const platform::json::JsonObject& payload);
bool resolveSupersedeTarget(const std::vector<ProjectedClue>& fetched, int64_t targetId,
                            ProjectedClue& out);
struct DocDetail {
    int64_t id = 0;
    std::string slug, type, title, content;
    int version = 0;
    int64_t needId = 0;
};
DocDetail projectDocGet(const platform::json::JsonObject& payload);

struct CachedDetail {
    platform::json::JsonValue trace;
    platform::json::JsonValue clues;
    int64_t fetchedAtMs = 0;
    int64_t lastUsedMs = 0;
};

class DetailCache {
public:
    static constexpr size_t kMaxEntries = 8;
    static constexpr int64_t kTtlMs = 30000;

    bool lookup(int64_t needId, int64_t nowMs, CachedDetail& out);
    void put(int64_t needId, CachedDetail detail);
    void clear();
    size_t size() const { return entries_.size(); }

private:
    std::unordered_map<int64_t, CachedDetail> entries_;
};

} // namespace module::pool
