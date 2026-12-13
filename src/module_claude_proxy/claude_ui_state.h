// Claude UI 瞬时状态：按「可视区域」收成的纯值 struct（无方法、无虚接口）。
// ProfileListState = 左栏列表；DetailState = 详情页签；FormState = 表单 + 弹窗
#pragma once

#include "claude_service.h"
#include "provider_config.h"

#include <chrono>
#include <cstdint>
#include <future>
#include <string>
#include <utility>
#include <vector>

namespace module::claude {

// 数据刷新：工作线程产物（不触碰 this，结果经 future 值回渲染线程再落成员）。
struct DataRefresh {
    bool wantProfiles = false;
    std::vector<Profile> profiles;
    std::string profilesError;
    Profile active;
    bool hasActive = false;
    // 发起时的标脏代号（bug623）：harvest 只认「带回代号 == 当前代号」才清脏，
    // 否则说明查询在途期间又有写标脏，本轮结果不含那次写。
    uint64_t revision = 0;
};

// 左栏：Profile 列表 + header/引导条 + 数据缓存
struct ProfileListState {
    // compose 数据缓存（刷新语义见 refreshDataCache）：初值脏 = 首帧必查
    std::vector<Profile> cachedProfiles_;
    std::string cachedProfilesError_;
    Profile cachedActive_;
    bool cachedHasActive_ = false;
    bool dataDirty_ = true;
    // 标脏代号（bug623）：每次标脏自增；刷新派发时快照此值，harvest 带回比对，
    // 不一致 = 在途期间有新写 → 保留脏重查，避免旧结果把新写清掉。
    uint64_t dataRevision_ = 0;
    bool dataLoaded_ = false;   // 快照是否装载过；false = 首帧骨架态（bug404：装填走后台不阻塞 compose）
    // shared_future = 结果共享状态（worker 发布 → 唤醒 → 渲染线程收割）；async future 留作 join 句柄。在途判据 = refreshFuture_.valid()
    std::shared_future<DataRefresh> refreshFuture_;
    std::future<void> refreshWorker_;
    std::chrono::steady_clock::time_point lastRefreshPost_{};  // 节流窗口起点
    static constexpr int64_t kRefreshIntervalMs = 200;

    // 选中态（0 = 跟随激活 profile）。池#370：单击=仅切详情展示（selectedId_ 即时落）
    int64_t selectedId_ = 0;
    // 双击检测（池#370）：上次单击的 profile id 与时刻；同卡 500ms 内再点 = 双击触发切换
    int64_t lastClickId_ = 0;
    std::chrono::steady_clock::time_point lastClickTime_{};
    // Profile 列表滚动位置
    float profilesScrollOffset_ = 0.0f;
    // 引导条一次性标记（会话内代理从未启动过才显示；内存态）
    bool proxyEverSeen_ = false;
    // S3.4 引导条手动关闭（用户点 × 收起）
    bool guideDismissed_ = false;
    // 切换 Profile 二次确认弹窗（UAT6；池#370 改道）：双击卡片先弹窗，确认才执行激活
    bool switchConfirmOpen_ = false;
    int64_t switchTargetId_ = 0;
    std::string switchTargetName_;
    bool switchBypassConfirm_ = false;  // 测试缝：true 时双击直接激活不弹窗（全量测试回归门控）
    // 列表右键菜单：目标 profile id（0 = 无）+ 锚点（页面坐标）+ 开合标志
    int64_t ctxProfileId_ = 0;
    float ctxMenuX_ = 0.0f;
    float ctxMenuY_ = 0.0f;
    bool ctxMenuOpen_ = false;
};

struct DetailState {
    // 0 基础信息 / 1 模型配置 / 2 环境变量
    int detailTab_ = 0;
    // bug626「⋯ 更多」菜单：开合 + 锚点（页面坐标，给 contextMenu 用）
    bool detailMenuOpen_ = false;
    float detailMenuX_ = 0.0f;
    float detailMenuY_ = 0.0f;
    // 当前激活 id（compose 每帧填）：判「设为当前」是否已生效
    int64_t detailActiveId_ = 0;
};

// 新建/编辑表单 + 删除确认弹窗
struct FormState {
    bool formOpen_ = false;
    int64_t formEditId_ = 0;   // 0 = 新建，非 0 = 编辑该 id
    int formTab_ = 0;          // 0 基础信息 / 1 模型配置 / 2 环境变量
    std::string formName_;
    std::string formUrl_;
    std::string formKey_;
    std::string formKeyHint_;  // 编辑时显示现有 key 脱敏提示
    std::string formError_;
    // 导入可用性预检（仅新建）：true = 后台验证中，确认钮转「预检中…」且重复
    // 提交无操作；结果由模块 harvest 回写（通过→自动建，失败→formError_ 明确原因）
    bool formPrechecking_ = false;
    AuthField formAuthField_ = AuthField::Both;  // 认证字段（鉴权头三态）
    bool formAuthFieldOpen_ = false;             // 下拉展开态
    ModelsConfig formModels_;  // 槽位表全行（默认模型 = def 槽位）
    std::vector<std::pair<std::string, std::string>> formEnvRows_;  // env 键值行
    float formEnvScroll_ = 0.0f;  // env 页滚动偏移（need332⑦ virtualList 视口）

    bool deleteConfirmOpen_ = false;
    int64_t deleteTargetId_ = 0;
    std::string deleteTargetName_;
};


struct ClaudeUiState {
    ProfileListState list;
    DetailState detail;
    FormState form;
};

// 数据缓存的后台刷新：compose 每帧只做「搬已就绪结果进快照 + 发下一次刷新意图」两件无 IO 的事；SQLite 查询全在后台（同步查会与代理 worker 争锁）。失败保持脏、按节流窗口重试。

// 唯一跑在后台线程的 DB 入口（static 语义：不碰模块成员）
DataRefresh runDataRefresh(ClaudeService* svc, bool wantProfiles);

// 落快照（只在渲染线程调：onStart 首次装载 + compose 收割）
void applyDataRefresh(ProfileListState& st, DataRefresh r);

// 收割：后台结果就绪才搬（wait_for(0) 不阻塞；未就绪快照沿用上次值）
void harvestDataRefresh(ProfileListState& st);

// 节流：失败重试 / 连续写操作标脏时按窗口合并
bool refreshDue(const ProfileListState& st);

// compose 每帧调：只发意图 + 搬快照，零 IO（脏 = 进页/写操作后重查；
// 未装载同样走后台，首帧读空快照 → 列表骨架态）
void refreshDataCache(ProfileListState& st, ClaudeService* svc);

} // namespace module::claude
