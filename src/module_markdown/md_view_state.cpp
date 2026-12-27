// markdown 视图状态存取（接口见 md_view_state.h）：整份状态存 ui_view_state 表
// 「markdown」一行；单写者（markdown 模块页）且整存整取，故不按顶层键拆行。
#include "module_markdown/md_view_state.h"

#include <algorithm>
#include <utility>

#include "core/app_config.h"
#include "core/ui_view_state.h"
#include "core/logging.h"
#include "platform/json.h"

namespace module::markdown {

namespace {
constexpr const char* kKeyLastPath = "lastPath";
constexpr const char* kKeyMode = "mode";
constexpr const char* kKeyCollapsedDirs = "collapsedDirs";
constexpr const char* kKeySelectedDir = "selectedDir";
constexpr const char* kKeyTreePanelCollapsed = "treePanelCollapsed";
constexpr const char* kKeyTreePanelWidth = "treePanelWidth";
constexpr const char* kKeyPreviewHintDone = "previewHintDone";
constexpr int kMaxMode = 3;  // ViewMode::Live（0=Edit 1=Split 2=Preview 3=Live）

// 路径穿越守卫：笔记路径一律 POSIX 相对路径，含 ".." 段即拒
bool hasTraversal(const std::string& p) {
    return p.find("..") != std::string::npos;
}
} // namespace

MarkdownViewStateStore::MarkdownViewStateStore(core::data::SqliteDb* db)
    : db_(db) {}

MarkdownViewState MarkdownViewStateStore::sanitized(
    const MarkdownViewState& st) {
    MarkdownViewState out;
    if (!st.lastPath.empty() && !hasTraversal(st.lastPath)) {
        out.lastPath = st.lastPath;
    }
    out.mode = (st.mode >= 0 && st.mode <= kMaxMode) ? st.mode : 0;
    for (const auto& d : st.collapsedDirs) {
        if (!d.empty() && !hasTraversal(d)) out.collapsedDirs.push_back(d);
    }
    // "" = 根目录行（合法值）；非空则与其它路径同规则（拒 ".." 穿越）
    if (st.selectedDir.empty() || !hasTraversal(st.selectedDir)) {
        out.selectedDir = st.selectedDir;
    }
    // bool 无非法域（UAT2 F批面板折叠态），原样透传；缺键走默认 false
    out.treePanelCollapsed = st.treePanelCollapsed;
    out.treePanelWidth =
        std::clamp(st.treePanelWidth, kTreePanelWidthMin, kTreePanelWidthMax);
    // 已读位：逐项拒 ".."（与 lastPath/collapsedDirs 同规则）
    for (const auto& p : st.previewHintDone) {
        if (!p.empty() && !hasTraversal(p)) out.previewHintDone.push_back(p);
    }
    return out;
}

core::Result<MarkdownViewState> MarkdownViewStateStore::loadChecked() const {
    MarkdownViewState st;  // 全默认值兜底
    if (db_ == nullptr) {
        return core::Result<MarkdownViewState>::fail(
            core::ErrorCode::NotFound,
            "应用数据库未就绪（core::appDatabase() 为空）");
    }
    auto raw = core::ui_view_state::get(*db_, kMarkdownViewStateModule);
    if (raw.isFail()) {
        // 键不存在 = 首次启动（正常路径，静默用默认）；表不存在 / SQL 失败 = 真故障，报出来。
        if (raw.errorCode() == core::ErrorCode::NotFound) {
            return core::Result<MarkdownViewState>::ok(st);
        }
        return core::Result<MarkdownViewState>::fail(
            raw.errorCode(),
            "读取 ui_view_state[" + std::string(kMarkdownViewStateModule) +
                "] 失败: " + raw.errorMessage());
    }
    auto parsed = platform::json::parse(raw.value());
    if (parsed.isFail() || !parsed.value().isObject()) {
        return core::Result<MarkdownViewState>::fail(
            core::ErrorCode::JsonParseError,
            "ui_view_state[" + std::string(kMarkdownViewStateModule) +
                "] 不是合法 JSON 对象: " +
                (parsed.isFail() ? parsed.errorMessage()
                                 : std::string("顶层非对象")));
    }
    platform::json::JsonObject obj = parsed.value().asObject();

    if (auto v = platform::json::getIfString(obj, kKeyLastPath)) {
        st.lastPath = *v;
    }
    if (auto v = platform::json::getIfInt(obj, kKeyMode)) {
        st.mode = static_cast<int>(*v);
    }
    if (obj.has(kKeyCollapsedDirs) && obj.get(kKeyCollapsedDirs).isArray()) {
        platform::json::JsonValue arr = obj.get(kKeyCollapsedDirs);
        for (int i = 0; i < arr.size(); ++i) {
            platform::json::JsonValue item = arr[i];
            if (item.isString()) st.collapsedDirs.push_back(item.asString());
        }
    }
    if (auto v = platform::json::getIfString(obj, kKeySelectedDir)) {
        st.selectedDir = *v;
    }
    if (auto v = platform::json::getIfBool(obj, kKeyTreePanelCollapsed)) {
        st.treePanelCollapsed = *v;
    }
    if (auto v = platform::json::getIfInt(obj, kKeyTreePanelWidth)) {
        st.treePanelWidth = static_cast<int>(*v);
    }
    if (obj.has(kKeyPreviewHintDone) && obj.get(kKeyPreviewHintDone).isArray()) {
        platform::json::JsonValue arr = obj.get(kKeyPreviewHintDone);
        for (int i = 0; i < arr.size(); ++i) {
            platform::json::JsonValue item = arr[i];
            if (item.isString()) st.previewHintDone.push_back(item.asString());
        }
    }
    return core::Result<MarkdownViewState>::ok(sanitized(st));
}

MarkdownViewState MarkdownViewStateStore::load() const {
    auto loaded = loadChecked();
    if (loaded.isFail()) {
        LOG_ERROR("Markdown: 读取视图状态失败，回退默认值（本次改动将无法保存）: " +
                  loaded.errorMessage());
        return sanitized(MarkdownViewState{});
    }
    return loaded.value();
}

core::Result<void> MarkdownViewStateStore::save(
    const MarkdownViewState& stRaw) const {
    const MarkdownViewState st = sanitized(stRaw);
    if (db_ == nullptr) {
        return core::Result<void>::fail(
            core::ErrorCode::NotFound,
            "应用数据库未就绪（core::appDatabase() 为空），视图状态未保存");
    }

    platform::json::JsonObject obj;
    obj.set(kKeyLastPath, platform::json::makeString(st.lastPath));
    obj.set(kKeyMode, platform::json::makeInt(st.mode));
    obj.set(kKeyCollapsedDirs, platform::json::makeStringArray(st.collapsedDirs));
    obj.set(kKeySelectedDir, platform::json::makeString(st.selectedDir));
    obj.set(kKeyTreePanelCollapsed,
            platform::json::makeBool(st.treePanelCollapsed));
    obj.set(kKeyTreePanelWidth, platform::json::makeInt(st.treePanelWidth));
    obj.set(kKeyPreviewHintDone,
            platform::json::makeStringArray(st.previewHintDone));

    auto text = platform::json::stringify(
        platform::json::JsonValue(obj), /*pretty=*/true);
    if (text.isFail()) {
        return core::Result<void>::fail(core::ErrorCode::Internal,
                                        "视图状态序列化失败: " + text.errorMessage());
    }
    // 一次 UPSERT 即一次提交——与旧的「原子写文件」等价，且自带事务原子性（不会半截）。
    return core::ui_view_state::set(*db_, kMarkdownViewStateModule, text.value());
}

core::Result<void> saveEditorFontSizePref(core::data::SqliteDb* db, int px) {
    if (db == nullptr) {
        return core::Result<void>::fail(
            core::ErrorCode::NotFound,
            "应用数据库未就绪（core::appDatabase() 为空），字号偏好未保存");
    }
    // 全键 = SettingsStore::keyNamespace()（"config.json:"，settings_config.cpp
    // :171/:330 keyFor 同源）+ "editorFontSize"（kKeyEditorFontSize）。module 互不
    // 依赖不可 include，字面在此对齐；漂移由 md_editor_font_pref_settings_contract
    // 用例钉住（键名/前缀任一变，SettingsStore 读回即红）。
    // 十进制整数文本 = settings_config save 的 makeInt 序列化形态（163 契约：
    // SettingsStore::load 经 asInt 直读）。
    return core::appconfig::set(*db, "config.json:editorFontSize",
                                std::to_string(px));
}

} // namespace module::markdown
