// src/platform/window_visibility.h
// 主窗口可见态查询（平台无关接口）：实现按平台拆文件
// （_win = EnumWindows 捕获 HWND + IsIconic/IsWindowVisible + DWMWA_CLOAKED；
//  _macos = 当前 GLFW 上下文窗口的 GLFW_ICONIFIED/GLFW_VISIBLE + NSWindow
//  occlusionState（bug#218：锁屏/完全遮挡判不可见）），
// 业务代码（app_sidebar 动态背景门控）零平台宏。
#pragma once

namespace platform::window_visibility {

// 主窗口当前是否可见（既未最小化，也未被隐藏到托盘）。
//
// 线程：macOS 实现仅主线程可调（走 glfwGetCurrentContext() 取当前上下文）；
//       Windows 实现任意线程可调（只读系统状态：缓存 HWND + IsIconic /
//       IsWindowVisible / DwmGetWindowAttribute）。调用方是否可离开主线程，
//       以后台线程的名义经 canQueryOffMainThread() 判定（need#558 起
//       动态背景泵线程据此自查恢复）。
// 时机：主线程 compose 每帧顶层调用一次（app::drawFluidBackground 的可见态
//       门控）；Windows 后台泵线程在挂起期按节拍自查（仅放行后）。
// 语义：true = 可安全渲染；false = 已确认主窗最小化或隐藏。
//
// 失败开放（fail-open）：任何无法判定的情况——平台无查询能力、窗口句柄
// 尚未就绪、无头测试环境、GLFW 未初始化 / SDL2 后端——一律返回 true，
// 绝不因判定失败而阻塞渲染。两平台的零成本兜底仍由 EUI-NEO 主循环的
// hidden/iconified 跳帧保证（不可见时不跑主窗 update/compose/render），
// 本查询是第二道：不可见帧即便 compose 被调用，调用方也不画流质、不挂泵。
//
// 纯值返回、不抛异常、无外部副作用（Windows 首次调用缓存主窗 HWND，
// 此后只读系统状态）。
//
// macOS 实现的入参说明：判定需要主窗口的 GLFWwindow*；本实现用
// glfwGetCurrentContext() 取（EUI-NEO 主循环在 app::update/compose 之前
// 对主窗 makeCurrent，故门控查询时当前上下文即主窗）。拿不到句柄
// （nullptr——glfwInit 前 / 无 GL 上下文 / SDL2 后端）按 true 降级；
// 将来 EUI-NEO 若暴露主窗句柄，只需改 _macos.cpp 的取句柄一行。
bool mainWindowVisible();

// 窗口可见性能否在非主线程查询（后台线程据此决定是否可自查恢复）。
// why：macOS 走 glfwGetCurrentContext()，只在主线程有当前上下文；Windows 只读
// 系统状态（HWND 缓存 + IsIconic/IsWindowVisible/DwmGetWindowAttribute），任意
// 线程可查。
bool canQueryOffMainThread();

// 原生事实 → 可见裁定（纯函数，无平台依赖，全平台可无头单测）。
// 三个入参都是**已解析好的布尔**，本函数只做合取，不碰任何系统 API：
//   iconified   ：最小化（Windows IsIconic / macOS GLFW_ICONIFIED）
//   windowShown ：未隐藏到托盘（Windows IsWindowVisible / macOS GLFW_VISIBLE）
//   systemHidden：被系统判定为「肉眼看不见」（Windows DWMWA_CLOAKED!=0 /
//                 macOS occlusionState 缺 visible 位）
// 任一条件成立即判不可见。查询本身失败时各平台按 fail-open 把对应入参置
// false（不冒充「不可见」），故本函数不含失败路径。
inline bool visibleFromNativeFlags(bool iconified, bool windowShown,
                                   bool systemHidden) {
    return !iconified && windowShown && !systemHidden;
}

} // namespace platform::window_visibility