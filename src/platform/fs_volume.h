// 卷属性探测：路径所在卷的大小写敏感性（normKey 折叠前提）。
// 实现按平台拆（fs_volume_win / fs_volume_posix），业务代码零平台宏。
#pragma once

#include <filesystem>

namespace platform::fs_volume {

// p 所在卷是否大小写不敏感。实测等价：路径存在且与自身异 casing 等价 = 不敏感。
// 路径不存在时退父目录探测；探测失败保守按敏感返回（不折叠，宁漏查重不误覆）。
bool caseInsensitive(const std::filesystem::path& p);

}  // namespace platform::fs_volume
