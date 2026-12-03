// src/app_logo_collapse.h
// 主窗 logo 坍缩态控制器（need541）。状态机/几何在 core/logo_collapse_anim（headless
// 可测），本层只做窗口胶水：E1/E2 尺寸与矩形、E3 激活来源、E4 最小化否决、
// E5 显示请求接管、E6 整窗拖拽面、ticker 驱动、账本冻结、过渡层绘制。
//
// 接线面（既有文件只留调用行）：main.cpp 调 install() + 热键判向；app_sidebar 在
// brand 元素挂 onPress/onHover 回调、compose 末尾调 composeOverlay、记账处取
// ledgerFrame。功能逻辑一律在本模块内。
#pragma once

#include <eui/dsl_base.h>

namespace app::logo_collapse {

// 注册主窗焦点转发（E3）与显示请求接管（E5）。幂等；可在窗口创建前调用——
// 需要窗口句柄的 E4/E6 在首次坍缩时再挂。
void install();

// 动画中或 logo 态（全局热键判向用：这些态下 F2 应展开而不是隐藏）。
bool isActive();

// 展开入口（热键/Dock/显示请求之外的宿主侧入口）。已接管返回 true。
bool expand();

// 侧栏 brand 按下（内部自计双击；坐标仅用位移判拖拽，单位不限）。
void onBrandPress(double x, double y);
// 展开态 brand 悬停（提示 500ms 自计；logo 态不出提示）。
void onBrandHover(bool hovered);

// 每帧绘制：过渡层/logo 态面层与 logo、展开态提示。须在主干内容之后调用。
void composeOverlay(eui::Ui& ui, const eui::Screen& screen);

// 账本记账（替代侧栏的 noteFrame 调用）：坍缩相关态写坍缩前冻结值，展开态写当帧
// 实况。一行接入，冻结规则全在本模块。
void noteGeometryFrame(float liveW, float liveH);

} // namespace app::logo_collapse
