// src/app_logo_collapse.h
// 主窗 logo 坍缩态控制器（need541）：状态机/几何在 core/logo_collapse_anim（headless
// 可测），本层只做窗口胶水。既有文件只留调用行（install / 回调 / composeOverlay /
// 账本记账），功能逻辑一律在本模块内。
#pragma once

#include <eui/dsl_base.h>

namespace app::logo_collapse {

// 注册主窗焦点转发（E3）与显示请求接管（E5）。幂等，可在窗口创建前调用。
void install();

// 标题区守卫：稳态 Logo 整窗算标题区；动画期不放行（D7 输入忽略）。
bool logoTitlebarHit();

// 展开入口（宿主侧）。已接管返回 true。
bool expand();

// 侧栏 brand 按下/悬停：内部收窄到 logo 瓦热区并自计双击/500ms 提示。
void onBrandPress(double x, double y);
void onBrandHover(bool hovered);

// 每帧绘制（须在主干内容之后调用）。
void composeOverlay(eui::Ui& ui, const eui::Screen& screen);

// 账本记账：坍缩相关态写冻结值，展开态写当帧实况。
void noteGeometryFrame(float liveW, float liveH);

} // namespace app::logo_collapse
