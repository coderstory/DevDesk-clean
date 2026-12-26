// 池台账模块平台差异：Python 解释器候选项序（探测 2s/4s 由通道层统一执行）。
#pragma once

#include <string>
#include <vector>

namespace module::pool {

// 按优先级排列的 Python 候选命令（每项 = argv 前缀，不含参数）。
std::vector<std::vector<std::string>> pythonCandidates();

} // namespace module::pool