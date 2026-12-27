// 主窗 logo 坍缩态控制器（need541）：状态机/几何在 core/logo_collapse_anim（headless
// 可测），本层只做窗口胶水。既有文件只留调用行（install / 回调 / composeOverlay /
// 账本记账），功能逻辑一律在本模块内。
#pragma once

#include <core/window/window_types.h>
#include <eui/dsl_base.h>

#include <functional>

namespace app::logo_collapse {

// 注册主窗焦点转发（E3）与显示请求接管（E5）。幂等，可在窗口创建前调用。
void install();

// logo 稳态查询（state==Logo）：标题条/窗环退场、caption 命中让位客户区
//（双击展开改由 plate onPress 承接，HTCAPTION 拖拽模态循环会吞快速第二击）。
bool logoSteady();
// 测试缝：plate hover 态（NC 面回调维护）——探针断言 hover 链用，产品代码勿读
bool plateHoveredForTest();
int plateHoverInEventsForTest();
// 测试缝：稳态按压尺度（NC onPress/onRelease 维护）——探针断言按压链用
double pressScaleForTest();

// 窗体本体未展开（logo 稳态或收起/展开动画期）：流质与首页动画据此一律暂停。
bool bodyCollapsed();

// 右击菜单 handler 注入（宿主侧托盘同款，参数=物理屏幕坐标）：未注入右击无操作
//——probe/测试最小链接面没有托盘菜单 TU，不得 extern 直引其定义。
void setContextMenuHandler(std::function<bool(int, int)> handler);

// probe 专用：生产由首次主窗焦点回调回填 g_handle；probe 无 app 主循环，
// 永不回填则动画不启动。同时清 g_styledHandle，否则同进程二次使用会被
// 「g_styledHandle==g_handle 即已稳态」守卫静默跳过稳态副作用。生产代码不得调用。
void setWindowHandleForTest(core::window::Handle handle);

// 展开入口（宿主侧）。已接管返回 true。
bool expand();

// 侧栏 brand 按下/悬停：内部收窄到 logo 瓦热区并自计双击/500ms 提示。
void onBrandPress(double x, double y);
void onBrandHover(bool hovered);

// brand 瓦几何直报（need541 修复，线索#355）：compose 期 ui.find 读 frame 恒为
// 零矩形（EUI 布局未跑），热区全零 = 双击/悬停全部静默丢弃。改为由 drawSidebar
// 绘制 brand 行处直接上报——绘制时手里就有全部数值。local = brand 行内坐标
// （onPress 事件坐标换算后的行内热区）；abs = 画布逻辑坐标（窗口锚点/光标
// /scale 换算口径）；w/h = 瓦边长。侧栏画到的帧调用（全屏/未绘制帧不调）。
void noteBrandTile(float localX, float localY, float absX, float absY, float w, float h);

// 每帧绘制（须在主干内容之后调用）。
void composeOverlay(eui::Ui& ui, const eui::Screen& screen);

// 账本记账：坍缩相关态写冻结值，展开态写当帧实况。
void noteGeometryFrame(float liveW, float liveH);

} // namespace app::logo_collapse
