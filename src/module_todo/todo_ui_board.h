// Todo 看板区绘制单元：表头、看板、列、列内容、卡片。
// 不持有模块状态、不捕获 this：画图数据经 BoardView 显式入参，回写动作走 BoardActions。
// 元素 id/文案/几何/控制流是无头 UI 用例契约（按 id 定位，不得改）。拖拽状态机留在 TodoModule，
// 本单元只画「拖动中」视觉（源列调暗 + 目标列高亮 + 占位条 + 跟手副本），原样转交指针事件。
#pragma once

#include "todo_ui_logic.h"

#include <core/theme.h>
#include <eui/dsl_base.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

namespace module::todo::ui {

// 板面几何快照（drawBoard / drawCard 每帧刷新）：写权在本单元、读权在模块（hitDropColumn）
struct BoardPlate {
    float height = 0.0f;
    float cardW = 0.0f;
    // 板面左缘在 compose 空间的 x（= 页面内边距）。columnX 是列相对板面的偏移，
    // 菜单锚点/命中换算要 page 坐标时必须加上它（Windows 紧凑档 pad=24 ≠ mac 32）
    float originX = 0.0f;
    // 逐列实际几何（compose 空间，列左缘 + 当帧宽）：drawBoard 每帧填入，含归档折叠动画宽度。
    // 拖拽命中优先吃这两条向量——归档折叠窄条与展开宽列都按真实宽度命中
    std::vector<float> columnX;
    std::vector<float> columnWidth;
    // 逐列当帧是否双列 + 逐列卡宽（判据/滚动上限/拖拽槽位换算唯一来源；每帧刷新）
    std::vector<bool> columnTwo;
    std::vector<float> columnCardW;
    // 卡 hover 集（E1-c 果冻，need297 批次E）：写 = bg.onHover（指针事件驱动），
    // 读 = drawCard 每帧。板面是模块常驻成员（非每帧重建），失效 id 残留无害；
    // schedule_ui_list hoveredCardIds_ 同款模式
    std::unordered_set<std::string> hoverCards;
};

// 看板 → 模块的回写通道（模块构造期绑定一次）；回调体写在模块侧，读模块当下状态，不是当帧快照
struct BoardActions {
    std::function<void(const std::string&)> searchChanged;
    std::function<void()> searchCancelled;
    // 回车立即提交（C-6 防抖窗口内跳过等待；无待提交时 no-op）
    std::function<void()> searchSubmitted;
    std::function<void()> overdueClicked;
    std::function<void()> addTaskClicked;
    std::function<void()> retryClicked;
    std::function<void(size_t, float)> columnScrollChanged;
    std::function<void(const Task&)> cardClicked;
    std::function<void(const Task&, int, int, float)> cardMenu;
    std::function<void(const Task&, int, int, const eui::Rect&)> cardPressed;
    // 四参：指针 x/y（命中换算，物理像素）+ 按下点起累计位移 totalX/totalY（跟手副本锚点用，框架算）
    std::function<void(double, double, double, double)> cardDragged;
    std::function<void(double, double, bool)> cardReleased;
    std::function<void()> archiveToggle;
    // B-9：归档列灰字提示行「看全部」——本次会话取消 20 张渲染上限
    std::function<void()> archiveSeeAll;
    // 普通列列头点击切换折叠（need#169）：参数 = 列下标；归档列仍走 archiveToggle（H20 口径不变）
    std::function<void(size_t)> columnToggle;
};

// 看板绘制的只读输入（模块每帧组装一次）：容器是模块成员的引用（不拷贝），拖拽中间态与标量取当帧快照
struct BoardView {
    const std::vector<Column>& columns;
    const std::vector<Task>& tasks;
    const std::unordered_set<int64_t>& searchMatchIds;
    const std::string& searchQuery;
    // C-6：防抖窗口内 query 已更新但结果未应用 → 过滤仍按上一份已应用查询走
    //（空 = 未激活搜索）。board 的过滤/空态文案只看它，不看 searchQuery。
    bool searchActive = false;
    const std::map<int64_t, float>& columnScrolls;
    int64_t selectedTaskId = 0;
    bool dragActive = false;
    int64_t dragTaskId = 0;
    int dragHoverColumn = -1;
    // 拖拽插入行预览（-1 = 不预览，0 = 首卡前，>= 列卡数 = 列尾）
    int dragHoverRow = -1;
    // 拖拽跟手副本在页面 compose 空间的左上角（模块每帧换算，见 ui::dragGhostAnchor）。
    // 给的是绝对锚点不是「卡内偏移」——副本画在页面顶层 root（列内 translate 会被 scrollView 的 clip 剪掉）
    bool dragGhostOn = false;
    float dragGhostX = 0.0f;
    float dragGhostY = 0.0f;
    size_t overdueCount = 0;
    bool hasService = false;
    const std::string& loadError;
    const BoardActions& act;
    // 落位淡入按 dragActive 门控列内容容器 opacity：拖拽中 0.6，松手 0.6→1.0 淡回（0.12s OutQuad）
    bool archiveExpanded = false;
    // H20 归档折叠动画进度（0=折叠，1=展开）：宽度插值 / 窄态与展开头交叉淡化 / 卡片内容淡入
    // 的唯一输入。动画由模块侧驱动（archiveExpanded 是目标态），本单元只按当帧值布局。
    float archiveT = 0.0f;
    // B-9：本次会话「看全部」→ 归档列取消最近 20 张渲染上限（模块停用复位）
    bool archiveShowAll = false;
    // 全列折叠泛化（need#169）：与 columns 对齐的普通列折叠进度/目标态；归档位以
    // archiveT/archiveExpanded 为准（同一模块状态源填入，仅口径不同）。构造后赋值。
    std::vector<float> columnCollapseT;
    std::vector<bool> columnExpanded;
    // 池405：db 导入后的后台重载在途 → 板出骨架（首帧不等全量重查），数据到位下一帧整板刷新
    bool loading = false;
    // C-2 / P2-8：系统「减少动态效果」开 → 卡果冻时间线静止（模块每帧查平台一次填入）。
    bool reducedMotion = false;
};

// 表头（标题 + 搜索框 + 逾期入口 + 新建任务；H20 起「+ 列」入口删除）
void drawHeader(eui::Ui& ui, float contentW, float headerH, float bodyH,
                const core::theme::Tokens& t, const BoardView& v);

// 看板主体（错误态 / 空态 / 列行）。plate 为出参：每帧刷新几何快照。
void drawBoard(eui::Ui& ui, float contentW, float bodyH,
               const core::theme::Tokens& t, const BoardView& v, BoardPlate& plate);

// 拖拽跟手副本（页面级顶层 root：画在 todo.root 之后、弹窗之前）；v.dragGhostOn = false 时零元素产出
void drawDragGhost(eui::Ui& ui, const core::theme::Tokens& t,
                   const BoardView& v, const BoardPlate& plate);

} // namespace module::todo::ui
