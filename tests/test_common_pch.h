// devdesk_tests 预编译头（PCH）。只收「稳定 + 被全部测试 TU 重复解析」的头：
// gch 一处重建 = 全 target 253 个 TU 重编，任何头想进来先看它的近期变更频率。
// 刻意排除（勿顺手加回）：
//   - test_support.h、core/module 头：高频变更，进 PCH 会让日常调整演变成全量重编；
//   - EUI-NEO components/*.h：仅部分 TU 消费，摊薄收益抵不过 gch 变大后的加载损耗。
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include <eui/dsl_base.h>
#include <eui/types.h>

#include "doctest.h"
