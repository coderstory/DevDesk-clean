// src/quit_save_bridge.h
// 退出丢稿防线桥（need:291 / bug#537）：模块「有未保存修改」查询/放弃缝 +
// 退出 guard 体 + 独立确认子窗（不唤起主窗）。模式同 toast_notice_bridge
// （函数指针缝，真实现由 main.cpp 装配段注入）。
//
// 链路：托盘 Exit / app::requestExit → EUI-NEO 主循环消费点问 quit guard
//（app::setQuitGuard 注册 need272 缝）→ 有未保存修改且保存失败（或未装配保存缝）=
// 开独立确认子窗 + 阻止本次退出；用户在子窗选择重试保存 / 放弃并退出 / 取消收尾
//（前两者先关子窗再 requestExit，guard 二次放行）。
#pragma once

#include <type_traits>

namespace app::quit_save {

using HasUnsavedHandler = bool (*)();
using DiscardHandler = void (*)();
using SaveNowHandler = bool (*)();

// 传 nullptr 对 = 恢复空桩（未装配 = 视为无未保存修改，退出直通）。
void setHandlers(HasUnsavedHandler hasUnsaved, DiscardHandler discard);

// 退出前同步保存缝（markdown.saveFinalForQuit）：guard 先保存再决定放行；
// 未装配 = 保持旧行为（只弹「有未保存修改」确认框，不尝试保存）。
void setSaveHandler(SaveNowHandler saveNow);

// app::setQuitGuard 落点（无捕获函数指针）：无未保存 → 放行；有未保存且有保存缝 →
// 先同步保存，成功即放行；保存失败 → 开独立「重试/放弃并退出」确认子窗并阻止本次退出。
// 未装配保存缝 → 开独立「有未保存修改」确认子窗并阻止本次退出。
bool guard();

// 保存失败弹窗的「重试保存」主路径（onClick / 单测直调）：成功 → 先关子窗再退出；
// 失败 → 子窗保持打开，返回 false。
bool retrySave();

// 「放弃修改并退出」主路径（弹窗钮 onClick / 单测直调）：先关子窗 → 清未保存状态 →
// app::requestExit()（guard 二次消费时 hasUnsaved 已 false → 放行）。
void confirmDiscardAndExit();

// ── 单测观察缝（markdown_module_test_seam.h 同款「最小缝」纪律）──
// 确认弹窗是否处于打开态（guard 阻止后断言弹窗已开 / 收尾后断言已关）。
bool dialogOpenForTest();
// 清 handler + 关子窗（用例间 static 状态隔离；生产代码不得调用）。
void resetForTest();

}  // namespace app::quit_save

static_assert(std::is_same_v<decltype(&app::quit_save::setHandlers),
                             void (*)(app::quit_save::HasUnsavedHandler,
                                      app::quit_save::DiscardHandler)>,
              "quit_save_bridge: setHandlers 签名漂移");
static_assert(std::is_same_v<decltype(&app::quit_save::setSaveHandler),
                             void (*)(app::quit_save::SaveNowHandler)>,
              "quit_save_bridge: setSaveHandler 签名漂移");
static_assert(std::is_same_v<decltype(&app::quit_save::guard), bool (*)()>,
              "quit_save_bridge: guard 签名漂移");
static_assert(std::is_same_v<decltype(&app::quit_save::retrySave), bool (*)()>,
              "quit_save_bridge: retrySave 签名漂移");
static_assert(
    std::is_same_v<decltype(&app::quit_save::confirmDiscardAndExit), void (*)()>,
    "quit_save_bridge: confirmDiscardAndExit 签名漂移");
