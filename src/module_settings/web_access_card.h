// 「网页终端」设置卡（need#490 W6；need#661 剥除验证链）：设置页独立 tab 全宽卡。
// 数据只经 core::IWebTerminalService 只读快照（SettingsCardsIn::webAccess）——模块隔离
// 铁律：module_settings 不 include module_terminal。
// need#661：只留「服务开关 + 端口 + 地址列表」，无二维码 / 无绑定 / 无六位码 / 无解绑。
#pragma once

#include "settings_ui_cards.h"

#include <core/web_terminal_service.h>
#include <eui/dsl_base.h>

#include <cstdint>
#include <functional>
#include <string>

namespace module::settings {

// 卡高单一来源：compose 侧算卡高与卡片绘制共用（防卡高与内容漂移）。
float webAccessCardHeight(const core::WebAccessSnapshot& snapshot, float cardW);

void drawWebAccessCard(const CardDrawArgs& args);

}  // namespace module::settings
