#include "pool_view_state.h"

#include <algorithm>
#include <cmath>

namespace module::pool {

namespace {

using platform::json::JsonObject;
using platform::json::JsonValue;
using platform::json::getIfBool;
using platform::json::getIfInt;
using platform::json::getIfString;
using platform::json::makeInt;
using platform::json::makeString;
using platform::json::makeArray;

std::string strField(const JsonObject& o, const char* key) {
    return getIfString(o, key).value_or(std::string());
}
int64_t intField(const JsonObject& o, const char* key, int64_t def = 0) {
    return getIfInt(o, key).value_or(def);
}
bool boolField(const JsonObject& o, const char* key, bool def = false) {
    return getIfBool(o, key).value_or(def);
}

void collectArrayRows(const JsonValue& arr, std::vector<JsonValue>& out) {
    if (!arr.isArray()) return;
    for (int i = 0; i < arr.size(); ++i) out.push_back(arr[i]);
}

bool isTruthyField(const JsonObject& o, const char* key) {
    const auto v = o.get(key);
    if (v.isBool()) return v.asBool();
    if (v.isNumber()) return v.asInt() != 0;
    return false;
}

bool isNotFoundTrace(const JsonObject& trace) {
    if (!boolField(trace, "ok", true)) return true;
    if (!trace.has("need")) return true;
    const auto need = trace.get("need");
    if (!need.isObject()) return true;
    return intField(need.asObject(), "deleted", 0) != 0;
}

} // namespace

float round8(float x) { return std::floor(x / 8.0f + 0.5f) * 8.0f; }

float r0Height(int titleLines, int acceptanceCount) {
    return std::min(72.0f + 24.0f * static_cast<float>(titleLines) +
                        24.0f * static_cast<float>(acceptanceCount),
                    240.0f);
}

namespace {

FilterRowWidths idealFilterRow(float iterW, float ownerW) {
    return FilterRowWidths{120.0f, 136.0f, iterW, 96.0f, std::min(ownerW, 120.0f)};
}

// 左右内边距 16×2 + 组内 8×2 + 组间 16×2（三组：分类 | 范围 | 人）
float filterRowGutter() {
    return kFilterPadX * 2.0f + kFilterGap * 2.0f + kFilterGroupGap * 2.0f;
}

float rowSum(const FilterRowWidths& f) {
    return f.pool + f.status + f.iteration + f.priority + f.owner;
}

} // namespace

float filterRowWidth(float iterW, float ownerW) {
    const FilterRowWidths f = idealFilterRow(iterW, ownerW);
    return rowSum(f) + filterRowGutter();
}

FilterRowWidths fitFilterRow(float pageW, float iterW, float ownerW) {
    FilterRowWidths f = idealFilterRow(iterW, ownerW);
    const float avail = std::max(0.0f, pageW - filterRowGutter());
    float excess = rowSum(f) - avail;
    if (excess <= 0.0f) return f;
    auto take = [&](float& cur, float minW) {
        if (excess <= 0.0f) return;
        const float cut = std::min(std::max(0.0f, cur - minW), excess);
        cur -= cut;
        excess -= cut;
    };
    // #29 §7：先缩弹性件（迭代→140、负责人→96），仍超再缩固定件（池种→104、状态→120）
    take(f.iteration, 140.0f);
    take(f.owner, 96.0f);
    take(f.pool, 104.0f);
    take(f.status, 120.0f);
    if (excess > 0.0f) {
        const float total = rowSum(f);
        const float scale = total > 0.0f ? std::max(0.0f, total - excess) / total : 0.0f;
        f.pool *= scale;
        f.status *= scale;
        f.iteration *= scale;
        f.priority *= scale;
        f.owner *= scale;
    }
    return f;
}

float popupLeft(float anchorX, float anchorW, float popupW, float pageW) {
    float px = anchorX;
    if (px + popupW > pageW - 8.0f) px = anchorX + anchorW - popupW;
    return std::max(8.0f, px);
}

LayoutMetrics computeLayout(float windowW, float windowH, float sidebarW, int titleLines,
                            int acceptanceCount) {
    LayoutMetrics m;
    m.pageW = windowW - sidebarW;
    m.listW = std::clamp(round8(m.pageW * 0.32f), 360.0f, 480.0f);
    m.detailW = m.pageW - m.listW - 1.0f;
    m.searchW = std::clamp(round8(m.pageW * 0.22f), 200.0f, 320.0f);
    m.iterW = std::clamp(round8(m.pageW * 0.22f), 176.0f, 260.0f);
    m.ownerW = std::clamp(round8(m.pageW * 0.10f), 104.0f, 120.0f);
    m.filter = fitFilterRow(m.pageW, m.iterW, m.ownerW);
    m.dialogW = std::clamp(round8(windowW * 0.5f), 480.0f, 760.0f);
    m.contentH = windowH - kHeaderAH - kHeaderBH - kHeaderCH;
    m.entriesViewportH = m.contentH - kListHeaderH - kListFooterH;
    m.docsViewportH = m.contentH - kListHeaderH;
    m.r1H = m.contentH - r0Height(titleLines, acceptanceCount);
    return m;
}

// ---- 筛选 / 查询配方 ----

std::string lifecycleLabel(const std::string& lifecycle) {
    if (lifecycle.empty()) return "打开";
    for (const auto& o : kLifecycleOptions)
        if (lifecycle == o.value) return o.label;
    return lifecycle;
}

bool usesPoolFetch(const EntryFilters& f) {
    return !f.pool.empty() || !f.priority.empty() || !f.owner.empty();
}

bool hasEntryFilter(const EntryFilters& f) {
    // 默认 lifecycle=open 不算已筛选
    return !f.pool.empty() || (!f.lifecycle.empty() && f.lifecycle != "open") ||
           !f.priority.empty() || !f.owner.empty() ||
           (f.iteration != "all" && !f.iteration.empty());
}

std::string entrySortLabel(const EntryFilters& f) {
    return usesPoolFetch(f) ? "排序：优先级→编号" : "排序：编号升序";
}

std::string clueSortLabel(const ClueFilters& f) {
    return f.includeStale ? "排序：创建顺序" : "排序：最新创建";
}

std::string listToolName(PoolViewKind kind, const EntryFilters& e, const DocFilters& /*d*/,
                         const ClueFilters& /*c*/, const std::string& keyword) {
    switch (kind) {
        case PoolViewKind::Entries:
            return usesPoolFetch(e) ? "pool_fetch" : "pool_search";
        case PoolViewKind::Docs:
            return keyword.empty() ? "doc_list" : "doc_search";
        case PoolViewKind::Clues:
            return keyword.empty() ? "clue_fetch" : "pool_search";
    }
    return "pool_search";
}

JsonValue entryListArgs(const EntryFilters& f, const std::string& keyword, int page,
                        int pageSize) {
    JsonObject obj;
    obj.set("keyword", makeString(keyword));
    obj.set("page", makeInt(page));
    obj.set("page_size", makeInt(pageSize));
    obj.set("iteration", makeString(f.iteration.empty() ? "all" : f.iteration));
    obj.set("lifecycle", makeString(f.lifecycle.empty() ? "open" : f.lifecycle));
    if (usesPoolFetch(f)) {
        if (!f.pool.empty()) obj.set("pool", makeString(f.pool));
        if (!f.priority.empty()) obj.set("priority", makeString(f.priority));
        if (!f.owner.empty()) obj.set("owner", makeString(f.owner));
    }
    return JsonValue(obj);
}

JsonValue docListArgs(const DocFilters& d, const std::string& keyword) {
    JsonObject obj;
    if (!keyword.empty()) {
        obj.set("keyword", makeString(keyword));
    } else if (!d.type.empty()) {
        obj.set("type", makeString(d.type));
    }
    return JsonValue(obj);
}

JsonValue clueListArgs(const ClueFilters& c, const std::string& keyword) {
    JsonObject obj;
    if (!keyword.empty()) {
        obj.set("keyword", makeString(keyword));
        obj.set("attachments", platform::json::makeBool(true));
    } else {
        obj.set("status", makeString(c.includeStale ? "all" : "current"));
        if (!c.domain.empty()) obj.set("domain", makeString(c.domain));
    }
    return JsonValue(obj);
}

JsonValue detailTraceArgs(int64_t id) {
    JsonObject obj;
    obj.set("id", makeInt(id));
    obj.set("events_limit", makeInt(0));
    return JsonValue(obj);
}

JsonValue detailClueArgs(int64_t id) {
    JsonObject obj;
    obj.set("need_id", makeInt(id));
    obj.set("status", makeString("all"));
    return JsonValue(obj);
}

JsonValue clueSubjectArgs(const std::string& subject) {
    JsonObject obj;
    obj.set("subject", makeString(subject));
    obj.set("status", makeString("all"));
    return JsonValue(obj);
}

JsonValue docGetArgs(int64_t docId) {
    JsonObject obj;
    obj.set("id", makeInt(docId));
    return JsonValue(obj);
}

JsonValue poolAddArgs(const std::string& pool, const std::string& title,
                      const std::string& priority, const std::string& owner,
                      const std::string& detail) {
    JsonObject obj;
    obj.set("pool", makeString(pool));
    obj.set("title", makeString(title));
    obj.set("priority", makeString(priority));
    if (!owner.empty()) obj.set("owner", makeString(owner));  // temp 空负责人：省略 owner 字段
    obj.set("detail", makeString(detail));
    obj.set("allow_expired", makeInt(0));
    return JsonValue(obj);
}

// ---- 列表状态 ----

void debounceInput(DebounceState& d, int64_t nowMs) { d.deadlineMs = nowMs + kSearchDebounceMs; }
bool debounceDue(const DebounceState& d, int64_t nowMs) {
    return d.deadlineMs > 0 && nowMs >= d.deadlineMs;
}
bool debouncePending(const DebounceState& d) { return d.deadlineMs > 0; }
void debounceCancel(DebounceState& d) { d.deadlineMs = 0; }

void filtersChanged(ViewListState& s) {
    s.requestSeq++;
    s.page = 1;
    s.rows.clear();
    s.total = 0;
    s.hasMore = false;
    s.nextPage = 0;
    s.scrollOffset = 0.0f;
    s.selectedId = 0;
    s.loading = true;
    s.refetchNeeded = true;
    s.loadingMore = false;
    s.loadMoreError.clear();
    s.errorText.clear();
    s.searchPending = false;
    s.searchStatus = SearchStatus::Default;
}

void keywordChanged(ViewListState& s, const std::string& keyword) {
    s.keyword = keyword;
    s.requestSeq++;
    s.page = 1;
    s.scrollOffset = 0.0f;
    s.loadMoreError.clear();
    s.loading = true;
    s.refetchNeeded = true;
    s.searchPending = !keyword.empty();
    s.searchStatus = keyword.empty() ? SearchStatus::Default : SearchStatus::Inputing;
}

void appendPageRequested(ViewListState& s) {
    s.loadingMore = true;
    s.loadMoreError.clear();
}

int nextRequestPage(const ViewListState& s) {
    if (s.kind != PoolViewKind::Entries || !s.hasMore) return 0;
    return s.nextPage > 0 ? s.nextPage : s.page + 1;
}

bool hasActiveListQuery(const ViewListState& s) {
    if (!s.keyword.empty()) return true;
    switch (s.kind) {
        case PoolViewKind::Entries: return hasEntryFilter(s.entryFilters);
        case PoolViewKind::Docs: return !s.docFilters.type.empty() || s.docFilters.attachedOnly;
        case PoolViewKind::Clues: return !s.clueFilters.domain.empty() || s.clueFilters.includeStale;
    }
    return false;
}

bool rowsClickable(const ViewListState& s) { return !s.searchPending; }

bool viewTabNeedsFetch(bool loaded, bool hasKeyword, bool loading, bool refetchNeeded) {
    // loading 且非待重取 = 在途请求：再派会 requestSeq++ 丢在途回包
    if (loading && !refetchNeeded) return false;
    return !loaded || hasKeyword || refetchNeeded;
}

std::string searchStatusText(const ViewListState& state) {
    const int n = state.total > 0 ? state.total : static_cast<int>(state.rows.size());
    switch (state.searchStatus) {
        case SearchStatus::Default: return {};
        case SearchStatus::Inputing:
            // refetchNeeded = 防抖窗内（已改词未派发）；派发后在途请求显示「检索中…」
            return state.refetchNeeded ? "输入中" : "检索中…";
        case SearchStatus::Result: return "共 " + std::to_string(n) + " 条";
        case SearchStatus::Empty: return "无结果";
    }
    return {};
}

bool applyListPayload(ViewListState& s, long long seq, const JsonObject& obj, bool append) {
    if (seq != s.requestSeq) return false;  // 旧响应丢弃
    std::vector<ListRowModel> parsed;
    std::vector<JsonValue> rawRows;
    if (s.kind == PoolViewKind::Clues && !s.keyword.empty())
        collectArrayRows(obj.get("clues"), rawRows);  // pool_search(attachments=true) 线索在 .clues
    else
        collectArrayRows(obj.get("rows"), rawRows);
    if (s.kind == PoolViewKind::Entries) {
        for (const auto& rv : rawRows) {
            if (!rv.isObject()) continue;
            const auto r = rv.asObject();
            ListRowModel m;
            m.id = intField(r, "id");
            m.title = strField(r, "title");
            m.pool = strField(r, "pool");
            m.status = strField(r, "status");
            m.priority = strField(r, "priority");
            m.owner = strField(r, "owner");
            m.updated = strField(r, "updated");
            m.iteration = strField(r, "iteration");
            parsed.push_back(std::move(m));
        }
    } else if (s.kind == PoolViewKind::Docs) {
        for (const auto& rv : rawRows) {
            if (!rv.isObject()) continue;
            const auto r = rv.asObject();
            ListRowModel m;
            m.id = intField(r, "id");
            m.title = strField(r, "title");
            m.docType = strField(r, "type");
            m.slug = strField(r, "slug");
            m.version = static_cast<int>(intField(r, "version"));
            m.needId = intField(r, "need_id");
            m.updated = strField(r, "updated");
            parsed.push_back(std::move(m));
        }
        parsed = filterDocRows(parsed, s.docFilters, !s.keyword.empty());
    } else {
        for (const auto& rv : rawRows) {
            if (!rv.isObject()) continue;
            const auto r = rv.asObject();
            ListRowModel m;
            m.id = intField(r, "id");
            m.domain = strField(r, "domain");
            m.fact = strField(r, "fact");
            m.title = m.fact;
            m.subject = strField(r, "subject");
            m.status = strField(r, "status");
            m.isCurrent = r.has("is_current") ? getIfInt(r, "is_current").value_or(1) != 0 : true;
            m.supersededBy = intField(r, "superseded_by");
            m.needId = intField(r, "need_id");
            m.updated = strField(r, "created");
            parsed.push_back(std::move(m));
        }
        parsed = filterClueRows(parsed, s.clueFilters, !s.keyword.empty());
    }
    if (append) {
        s.rows.insert(s.rows.end(), parsed.begin(), parsed.end());
        s.page = static_cast<int>(intField(obj, "page", s.page + 1));
    } else {
        s.rows = std::move(parsed);
        s.page = static_cast<int>(intField(obj, "page", 1));
    }
    if (s.kind == PoolViewKind::Entries) {
        s.total = static_cast<int>(intField(obj, "total", static_cast<int64_t>(s.rows.size())));
    } else {
        s.total = static_cast<int>(s.rows.size());
    }
    s.hasMore = s.kind == PoolViewKind::Entries && boolField(obj, "has_more", false);
    s.nextPage = static_cast<int>(intField(obj, "next_page", 0));
    s.loading = false;
    s.loadingMore = false;
    s.searchPending = false;
    s.loadMoreError.clear();
    s.errorText.clear();
    if (s.rows.empty() && hasActiveListQuery(s)) {
        s.searchStatus = SearchStatus::Empty;
    } else if (!s.rows.empty()) {
        s.searchStatus = SearchStatus::Result;
    } else {
        s.searchStatus = SearchStatus::Default;
    }
    return true;
}

bool applyListFailure(ViewListState& s, long long seq, const std::string& errorText, bool append,
                      const std::string& errorReason) {
    if (seq != s.requestSeq) return false;
    s.loadingMore = false;
    s.loading = false;
    s.searchPending = false;
    if (append) {
        s.loadMoreError = errorText;  // 保留已加载行与 page
    } else {
        // 保留旧行 + 呈现错误条（R-24/R-32）；状态不切回 Default，按当前结果/无结果判定
        s.errorText = errorText;
        s.errorReason = errorReason;
    }
    return true;
}

std::string loadedCountText(const ViewListState& s) {
    if (s.rows.empty()) return {};
    const int n = static_cast<int>(s.rows.size());
    switch (s.kind) {
        case PoolViewKind::Entries:
            if (s.total <= 0) return {};
            return "已加载 " + std::to_string(n) + " / 共 " + std::to_string(s.total) + " 条";
        case PoolViewKind::Docs: return "共 " + std::to_string(n) + " 篇";
        case PoolViewKind::Clues: return "共 " + std::to_string(n) + " 条";
    }
    return {};
}

std::string allLoadedText(const ViewListState& s) {
    if (s.kind != PoolViewKind::Entries || s.rows.empty() || s.hasMore || s.total <= 0) return {};
    return "已全部加载（共 " + std::to_string(s.total) + " 条）";
}

std::string listSortLabel(const ViewListState& s) {
    switch (s.kind) {
        case PoolViewKind::Entries: return entrySortLabel(s.entryFilters);
        case PoolViewKind::Docs:
            return s.keyword.empty() ? "排序：最近更新" : "排序：文档编号";
        case PoolViewKind::Clues:
            if (!s.keyword.empty()) return "排序：工具返回序";
            return clueSortLabel(s.clueFilters);
    }
    return {};
}

std::string listEmptyTitle(const ViewListState& s) {
    if (hasActiveListQuery(s)) return "没有匹配的结果";
    switch (s.kind) {
        case PoolViewKind::Entries: return "这个项目还没有条目";
        case PoolViewKind::Docs: return "这个项目还没有文档";
        case PoolViewKind::Clues: return "这个项目还没有线索";
    }
    return "这个项目还没有条目";
}

ListErrorParts splitListErrorParts(const std::string& primary, const std::string& reason) {
    ListErrorParts out;
    const std::string sep = "\xEF\xBC\x9A";  // 中文冒号「：」
    const size_t pos = primary.find(sep);
    // 前缀过长（>48 字节）说明整句就是原文，不拆，避免标题成半句
    if (pos != std::string::npos && pos > 0 && pos <= 48) {
        out.title = primary.substr(0, pos);
        const std::string rest = primary.substr(pos + sep.size());
        out.reason = !reason.empty() ? reason : rest;
    } else {
        out.title = primary;
        out.reason = reason;
    }
    return out;
}

std::vector<ListRowModel> filterDocRows(const std::vector<ListRowModel>& rows,
                                        const DocFilters& filters, bool keywordSearch) {
    std::vector<ListRowModel> out;
    for (const auto& r : rows) {
        if (keywordSearch && !filters.type.empty() && r.docType != filters.type) continue;
        if (filters.attachedOnly && r.needId == 0) continue;
        out.push_back(r);
    }
    return out;
}

std::vector<ListRowModel> filterClueRows(const std::vector<ListRowModel>& rows,
                                         const ClueFilters& filters, bool keywordSearch) {
    std::vector<ListRowModel> out;
    for (const auto& r : rows) {
        if (!filters.domain.empty() && r.domain != filters.domain && keywordSearch) continue;
        if (keywordSearch && !filters.includeStale && !r.isCurrent) continue;
        out.push_back(r);
    }
    return out;
}

// ---- 投影 ----

std::string formatListTime(const std::string& raw) {
    if (raw.size() < 16) return raw;
    for (int i = 0; i < 16; ++i) {
        const char c = raw[static_cast<size_t>(i)];
        const bool sep = (i == 4 || i == 7) ? c == '-' : (i == 10 ? c == ' ' : (i == 13 ? c == ':' : true));
        if (!sep) return raw;
        if (i != 4 && i != 7 && i != 10 && i != 13 && !(c >= '0' && c <= '9')) return raw;
    }
    return raw.substr(0, 16);
}

std::string formatDetailTime(const std::string& raw) { return raw; }

int estimateTextLines(const std::string& text, float width, float fontSize, int fontWeight) {
    (void)fontWeight;
    if (text.empty()) return 1;
    const float budget = std::max(1.0f, width);
    const float asciiW = fontSize * 0.6f;
    const float wideW = fontSize;
    int lines = 1;
    float lineW = 0.0f;
    size_t i = 0;
    while (i < text.size()) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        if (ch == '\n') {
            ++lines;
            lineW = 0.0f;
            ++i;
            continue;
        }
        const size_t len = (ch < 0x80) ? 1 : ((ch & 0xE0) == 0xC0) ? 2 : ((ch & 0xF0) == 0xE0) ? 3 : 4;
        const float w = (ch < 0x80) ? asciiW : wideW;
        if (lineW > 0.0f && lineW + w > budget) {
            ++lines;
            lineW = 0.0f;
        }
        lineW += w;
        i += len;
    }
    return lines;
}

int eventRowHeight(const std::string& text, float contentWidth, float fontSize) {
    const int lines = std::max(1, estimateTextLines(text, std::max(1.0f, contentWidth), fontSize));
    return 44 + 20 * (lines - 1);
}

std::string eventKindLabel(const std::string& kind) {
    if (kind == "status") return "状态";
    if (kind == "progress") return "进展";
    if (kind == "bug") return "缺陷";
    return kind;
}

bool eventHasFromTo(const ProjectedEvent& e) {
    return !e.fromStatus.empty() || !e.toStatus.empty();
}

std::string eventFromToText(const ProjectedEvent& e) {
    if (!e.fromStatus.empty() && !e.toStatus.empty()) return e.fromStatus + " → " + e.toStatus;
    if (!e.fromStatus.empty()) return e.fromStatus;
    return e.toStatus;
}

int detailAttrCount(const DetailProjection& p) {
    int n = 0;
    if (!p.owner.empty()) ++n;
    if (!p.iteration.empty()) ++n;
    if (!p.blocker.empty()) ++n;
    if (!p.created.empty()) ++n;
    if (!p.updated.empty()) ++n;
    return n;
}

DetailProjection projectTrace(const JsonObject& trace, const JsonObject& clueRowsAll) {
    DetailProjection out;
    if (isNotFoundTrace(trace)) {
        out.notFound = true;
        return out;
    }
    const auto need = trace.get("need").asObject();
    out.id = intField(need, "id");
    out.pool = strField(need, "pool");
    out.title = strField(need, "title");
    out.status = strField(need, "status");
    out.priority = strField(need, "priority");
    out.owner = strField(need, "owner");
    out.blocker = strField(need, "blocker");
    out.detail = strField(need, "detail");
    out.created = strField(need, "created");
    out.updated = strField(need, "updated");
    const auto it = trace.get("iteration");
    if (it.isObject()) out.iteration = strField(it.asObject(), "name");

    std::vector<JsonValue> rows;
    collectArrayRows(trace.get("bugs"), rows);
    for (const auto& rv : rows) {
        if (!rv.isObject()) continue;
        const auto r = rv.asObject();
        if (intField(r, "deleted", 0) != 0) continue;
        ProjectedBug b;
        b.id = intField(r, "id");
        b.time = strField(r, "time");
        b.note = strField(r, "note");
        b.resolved = intField(r, "resolved", 1) != 0;
        out.bugs.push_back(std::move(b));
    }
    rows.clear();
    collectArrayRows(trace.get("acceptance"), rows);
    for (const auto& rv : rows) {
        if (!rv.isObject()) continue;
        const auto r = rv.asObject();
        if (intField(r, "deleted", 0) != 0) continue;
        ProjectedAcceptance a;
        a.id = intField(r, "id");
        a.time = strField(r, "time");
        a.evidence = strField(r, "evidence");
        out.acceptance.push_back(std::move(a));
    }
    rows.clear();
    collectArrayRows(trace.get("docs"), rows);
    for (const auto& rv : rows) {
        if (!rv.isObject()) continue;
        const auto r = rv.asObject();
        if (intField(r, "deleted", 0) != 0) continue;
        ProjectedDoc d;
        d.id = intField(r, "id");
        d.slug = strField(r, "slug");
        d.type = strField(r, "type");
        d.title = strField(r, "title");
        d.version = static_cast<int>(intField(r, "version"));
        d.needId = intField(r, "need_id");
        out.docs.push_back(std::move(d));
    }
    rows.clear();
    collectArrayRows(clueRowsAll.get("rows"), rows);
    for (const auto& rv : rows) {
        if (!rv.isObject()) continue;
        const auto r = rv.asObject();
        ProjectedClue c;
        c.id = intField(r, "id");
        c.domain = strField(r, "domain");
        c.fact = strField(r, "fact");
        c.subject = strField(r, "subject");
        c.status = strField(r, "status");
        c.supersededBy = intField(r, "superseded_by");
        c.isCurrent = isTruthyField(r, "is_current");
        if (c.isCurrent) out.cluesActive.push_back(std::move(c));
        else out.cluesStale.push_back(std::move(c));
    }
    rows.clear();
    collectArrayRows(trace.get("events"), rows);
    for (const auto& rv : rows) {
        if (!rv.isObject()) continue;
        const auto r = rv.asObject();
        ProjectedEvent ev;
        ev.id = intField(r, "id");
        ev.time = strField(r, "time");
        ev.kind = strField(r, "kind");
        ev.text = strField(r, "text");
        ev.fromStatus = strField(r, "from_status");
        ev.toStatus = strField(r, "to_status");
        out.events.push_back(std::move(ev));
    }
    std::sort(out.events.begin(), out.events.end(),
              [](const ProjectedEvent& a, const ProjectedEvent& b) { return a.id > b.id; });
    out.eventsTotal = static_cast<int>(intField(trace, "events_total", static_cast<int64_t>(out.events.size())));
    return out;
}

std::vector<ProjectedClue> parseClueRows(const JsonObject& payload) {
    std::vector<ProjectedClue> out;
    std::vector<JsonValue> rows;
    collectArrayRows(payload.get("rows"), rows);
    for (const auto& rv : rows) {
        if (!rv.isObject()) continue;
        const auto r = rv.asObject();
        ProjectedClue c;
        c.id = intField(r, "id");
        c.domain = strField(r, "domain");
        c.fact = strField(r, "fact");
        c.subject = strField(r, "subject");
        c.status = strField(r, "status");
        c.supersededBy = intField(r, "superseded_by");
        // current 面（clue_fetch status=current）行不带 is_current：缺省即有效
        c.isCurrent = r.has("is_current") ? isTruthyField(r, "is_current") : true;
        out.push_back(std::move(c));
    }
    return out;
}

const ProjectedClue* findClueById(const std::vector<ProjectedClue>& all, int64_t id) {
    for (const auto& c : all) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

bool resolveSupersedeTarget(const std::vector<ProjectedClue>& fetched, int64_t targetId,
                            ProjectedClue& out) {
    const auto* c = findClueById(fetched, targetId);
    if (c == nullptr) return false;
    out = *c;
    return true;
}

DocDetail projectDocGet(const JsonObject& payload) {
    DocDetail out;
    JsonObject doc = payload;
    if (payload.has("doc") && payload.get("doc").isObject()) doc = payload.get("doc").asObject();
    out.id = intField(doc, "id");
    out.slug = strField(doc, "slug");
    out.type = strField(doc, "type");
    out.title = strField(doc, "title");
    out.version = static_cast<int>(intField(doc, "version"));
    out.needId = intField(doc, "need_id");
    out.content = strField(doc, "content");
    return out;
}

// ---- 详情缓存 ----

bool DetailCache::lookup(int64_t needId, int64_t nowMs, CachedDetail& out) {
    auto it = entries_.find(needId);
    if (it == entries_.end()) return false;
    if (nowMs - it->second.fetchedAtMs > kTtlMs) {
        entries_.erase(it);
        return false;
    }
    it->second.lastUsedMs = nowMs;
    out = it->second;
    return true;
}

void DetailCache::put(int64_t needId, CachedDetail detail) {
    auto it = entries_.find(needId);
    if (it != entries_.end()) {
        detail.lastUsedMs = std::max(detail.lastUsedMs, detail.fetchedAtMs);
        it->second = std::move(detail);
        return;
    }
    if (entries_.size() >= kMaxEntries) {
        auto victim = entries_.begin();
        for (auto cur = entries_.begin(); cur != entries_.end(); ++cur) {
            if (cur->second.lastUsedMs < victim->second.lastUsedMs) victim = cur;
        }
        entries_.erase(victim);
    }
    entries_.emplace(needId, std::move(detail));
}

void DetailCache::clear() { entries_.clear(); }

} // namespace module::pool