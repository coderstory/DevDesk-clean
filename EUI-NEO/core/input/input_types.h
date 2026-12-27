#pragma once

#include "core/render/render_types.h"

#include <cmath>
#include <cstdint>
#include <string>

namespace core {

enum class CursorShape {
    Arrow,
    Hand,
    IBeam
};

enum class InputKey : std::uint16_t {
    Unknown,
    Backspace, Tab, Enter, Escape, Space,
    Insert, Delete, Home, End, PageUp, PageDown,
    Left, Right, Up, Down,
    PrintScreen, ScrollLock, Pause, CapsLock, NumLock,
    LeftShift, RightShift, LeftControl, RightControl,
    LeftAlt, RightAlt, LeftSuper, RightSuper, Menu,
    Digit0, Digit1, Digit2, Digit3, Digit4,
    Digit5, Digit6, Digit7, Digit8, Digit9,
    A, B, C, D, E, F, G, H, I, J, K, L, M,
    N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    Apostrophe, Comma, Minus, Period, Slash, Semicolon, Equal,
    LeftBracket, Backslash, RightBracket, GraveAccent,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    F13, F14, F15, F16, F17, F18, F19, F20, F21, F22, F23, F24,
    Numpad0, Numpad1, Numpad2, Numpad3, Numpad4,
    Numpad5, Numpad6, Numpad7, Numpad8, Numpad9,
    NumpadDecimal, NumpadDivide, NumpadMultiply, NumpadSubtract,
    NumpadAdd, NumpadEnter, NumpadEqual,
    Count
};

enum class KeyAction {
    Press,
    Repeat,
    Release
};

struct KeyModifiers {
    bool control = false;
    bool shift = false;
    bool alt = false;
    bool super = false;
    bool capsLock = false;
    bool numLock = false;

    bool shortcut() const {
#if defined(__APPLE__)
        return super;
#else
        return control;
#endif
    }
};

/** @brief 逻辑键事件；与字符输入分离，包含动作、扫描码及修饰键。 */
struct KeyEvent {
    /** @brief 平台映射后的逻辑键；实际输入文本由 TextInputEvent 提供。 */
    InputKey key = InputKey::Unknown;
    /** @brief 输入动作阶段。 */
    KeyAction action = KeyAction::Press;
    /** @brief 事件发生时的键盘修饰状态。 */
    KeyModifiers modifiers;
    /** @brief 平台原始扫描码，不等同于 Unicode 字符。 */
    int scanCode = 0;

    /** @brief 查询按键或指针是否处于按下阶段。 */
    bool isDown() const {
        return action == KeyAction::Press || action == KeyAction::Repeat;
    }
};

/** @brief UTF-8 文字、粘贴或 IME 组合输入；组合文本不能直接视为已提交正文。 */
struct TextInputEvent {
    /** @brief 本次已提交的 UTF-8 文本，不含尚未确认的 IME 组合内容。 */
    std::string text;
    /** @brief 粘贴的 UTF-8 文本。 */
    std::string pasteText;
    /** @brief 尚未提交的 IME 组合文本。 */
    std::string compositionText;
    /** @brief 组合串内光标 UTF-8 字节偏移；非组合态恒 0。 */
    int compositionCursor = 0;
    /** @brief 当前是否仍在 IME 组合阶段。 */
    bool composing = false;
    /** @brief IME 组合内容或阶段是否发生变化。 */
    bool compositionChanged = false;

    /** @brief 查询本次文字或 IME 事件是否包含有效输入。 */
    bool hasInput() const {
        return !text.empty() || !pasteText.empty() || compositionChanged || composing ||
               !compositionText.empty();
    }
};

/** @brief 可组合的指针按钮标志。 */
enum class PointerButton : std::uint8_t {
    None /**< 不启用该类型或标志。 */,
    Left /**< 鼠标左键。 */,
    Middle /**< 中键。 */,
    Right /**< 鼠标右键。 */,
    X1 /**< 第一个扩展侧键。 */,
    X2 /**< 第二个扩展侧键。 */
};

/** @brief 可组合的指针按钮位集合。 */
class PointerButtons {
public:
    /** @brief 可组合的指针按钮位集合。 */
    constexpr PointerButtons() = default;
    /** @brief 可组合的指针按钮位集合。 */
    constexpr PointerButtons(PointerButton button) : bits_(bit(button)) {}

    /** @brief 查询当前按钮位集合是否包含指定按钮。 */
    constexpr bool contains(PointerButton button) const {
        return button != PointerButton::None && (bits_ & bit(button)) != 0;
    }

    /** @brief 查询按钮位集合是否为空。 */
    constexpr bool empty() const { return bits_ == 0; }

    /** @brief 按 down 标志添加或清除指定按钮位。 */
    void set(PointerButton button, bool down) {
        if (button == PointerButton::None) {
            return;
        }
        if (down) {
            bits_ |= bit(button);
        } else {
            bits_ &= ~bit(button);
        }
    }

    /** @brief 合并位标志集合，不改变输入。 */
    friend constexpr PointerButtons operator|(PointerButtons left, PointerButtons right) {
        return PointerButtons(left.bits_ | right.bits_);
    }

    /** @brief 比较两个按钮位集合是否完全相同。 */
    friend constexpr bool operator==(PointerButtons left, PointerButtons right) {
        return left.bits_ == right.bits_;
    }

    /** @brief 比较两个按钮位集合是否不同。 */
    friend constexpr bool operator!=(PointerButtons left, PointerButtons right) {
        return !(left == right);
    }

private:
    explicit constexpr PointerButtons(std::uint32_t bits) : bits_(bits) {}

    static constexpr std::uint32_t bit(PointerButton button) {
        return button == PointerButton::None
            ? 0u
            : 1u << (static_cast<std::uint32_t>(button) - 1u);
    }

    std::uint32_t bits_ = 0;
};

constexpr PointerButtons operator|(PointerButton left, PointerButton right) {
    return PointerButtons(left) | PointerButtons(right);
}

enum class PointerAction {
    Move,
    Press,
    Release,
    Cancel
};

/**
 * @brief 指针事件坐标所处的空间（U1 尺度契约第一版，纯增量 API）。
 *
 * - Logical：逻辑像素（DSL 布局单位）。
 * - Physical：物理像素（帧缓冲像素，窗口/显示器上报的原始坐标）。
 *
 * 换算关系：physical = logical * scale（scale 见 PointerEvent::scale）。
 */
enum class PointerSpace {
    Logical,
    Physical
};

struct PointerEvent {
    double x = 0.0;
    double y = 0.0;
    double deltaX = 0.0;
    double deltaY = 0.0;
    PointerAction action = PointerAction::Move;
    PointerButton button = PointerButton::None;
    PointerButtons buttons;
    KeyModifiers modifiers;
    /// 是否来自触摸指针。
    bool touch = false;

    // ---- U1 尺度契约第一版（纯增量；上面既有字段语义一律不变）----
    // scale：本事件所属窗口的当前内容缩放系数（physical = logical * scale），
    //   即 app::update 传入的 dpiScale * app::uiScale()，与 compose 侧
    //   Screen::scale、app::contentScale() 同源同值。
    // space：本事件 x/y/deltaX/deltaY 所处的空间。**既有回调语义不变**——
    //   onPress/onRelease/onDrag 收到的坐标仍是 Physical（原始物理像素），
    //   onMove/onContextMenu 收到的仍是 Logical（框架已除过 scale）。
    // 统一换算（任意指针回调通用）：
    //   logical = (space == PointerSpace::Logical) ? v : v / scale
    //   physical = (space == PointerSpace::Physical) ? v : v * scale
    // 第二版会把全部指针回调统一到同一空间；届时只更新本注释，字段语义不变。
    float scale = 1.0f;
    PointerSpace space = PointerSpace::Physical;

    bool isDown(PointerButton value) const { return buttons.contains(value); }
    bool isPress(PointerButton value) const {
        return action == PointerAction::Press && button == value;
    }
    bool isRelease(PointerButton value) const {
        return action == PointerAction::Release && button == value;
    }
};

struct ScrollEvent {
    double x = 0.0;
    double y = 0.0;
    double pixelX = 0.0;
    double pixelY = 0.0;

    /** @brief 查询当前滚动事件是否包含非零增量。 */
    bool active() const { return x != 0.0 || y != 0.0 || pixelX != 0.0 || pixelY != 0.0; }
};

/** @brief 多指手势的生命周期阶段。 */
enum class GesturePhase {
    Begin /**< 开始手势。 */,
    Update /**< 更新当前手势。 */,
    End /**< 手势正常结束。 */,
    Cancel /**< 取消当前按压或手势。 */
};

/** @brief 多触点手势事件，携带阶段、中心、平移、缩放与旋转变化。 */
struct GestureEvent {
    /** @brief 手势开始、更新、结束或取消阶段。 */
    GesturePhase phase = GesturePhase::Update;
    /** @brief 横向坐标，单位遵循所属类型。 */
    double x = 0.0;
    /** @brief 纵向坐标，单位遵循所属类型。 */
    double y = 0.0;
    /** @brief 本事件横向位移。 */
    double deltaX = 0.0;
    /** @brief 本事件纵向位移。 */
    double deltaY = 0.0;
    /** @brief 缩放比，1 表示不缩放。 */
    double scale = 1.0;
    /** @brief 本次手势的旋转增量，单位为度。 */
    double rotation = 0.0;
    /** @brief 参与当前手势的触点数量。 */
    unsigned int touchCount = 0;
};

/** @brief 节点的 hover、按压、拖动和焦点状态，由 Runtime 更新。 */
struct InteractionState {
    /** @brief 指针是否悬停。 */
    bool hover = false;
    /** @brief 是否保持按压。 */
    bool pressed = false;
    /** @brief 本次更新是否形成有效点击。 */
    bool clicked = false;
    /** @brief 本次更新是否开始按压。 */
    bool pressStarted = false;
    /** @brief 本次更新是否释放按压。 */
    bool released = false;
    /** @brief 当前按压是否已取消。 */
    bool canceled = false;
    /** @brief 本次更新是否处于拖动阶段。 */
    bool drag = false;
    // 本次交互期间 drag 是否激活过（位移超阈值）。激活后即使松手回到元素内也不算 click。
    bool dragMoved = false;
    /** @brief 是否处于启用或激活状态。 */
    bool active = false;
    /** @brief 交互状态是否发生变化。 */
    bool changed = false;
    /** @brief 拥有当前按压捕获的按钮。 */
    PointerButton activeButton = PointerButton::None;
    /** @brief 拖动起点横坐标。 */
    double dragStartX = 0.0;
    /** @brief 拖动起点纵坐标。 */
    double dragStartY = 0.0;
    /** @brief 本帧横向拖动增量。 */
    double dragDeltaX = 0.0;
    /** @brief 本帧纵向拖动增量。 */
    double dragDeltaY = 0.0;

    /** @brief 根据命中区域、指针动作和允许按钮更新 hover、按压、拖动及点击标记。 */
    void update(const Rect& bounds,
                const PointerEvent& event,
                bool topmostHover,
                PointerButtons acceptedButtons,
                double dragThreshold = 2.0,
                bool enabled = true) {
        const bool oldHover = hover;
        const bool oldPressed = pressed;
        const bool oldDrag = drag;
        const bool oldActive = active;
        const PointerButton oldActiveButton = activeButton;

        clicked = false;
        pressStarted = false;
        released = false;
        canceled = false;

        if (!enabled) {
            hover = false;
            pressed = false;
            drag = false;
            dragMoved = false;
            active = false;
            activeButton = PointerButton::None;
            dragDeltaX = 0.0;
            dragDeltaY = 0.0;
            changed = oldHover != hover || oldPressed != pressed || oldDrag != drag ||
                      oldActive != active || oldActiveButton != activeButton;
            return;
        }

        hover = topmostHover && bounds.contains(event.x, event.y);
        if (!active && hover && event.action == PointerAction::Press &&
            acceptedButtons.contains(event.button)) {
            active = true;
            activeButton = event.button;
            pressStarted = true;
            dragMoved = false;
            dragStartX = event.x;
            dragStartY = event.y;
        }

        pressed = active && event.buttons.contains(activeButton);
        dragDeltaX = event.x - dragStartX;
        dragDeltaY = event.y - dragStartY;
        drag = pressed && (std::fabs(dragDeltaX) > dragThreshold ||
                           std::fabs(dragDeltaY) > dragThreshold);
        if (drag) {
            dragMoved = true;
        }

        const bool matchingEnd = active && event.button == activeButton &&
            (event.action == PointerAction::Release || event.action == PointerAction::Cancel);
        if (matchingEnd) {
            released = true;
            canceled = event.action == PointerAction::Cancel;
            // drag 激活过的交互即使松手在元素内也不触发 click（拖拽不等于点击）。
            clicked = !canceled && !dragMoved && hover;
            active = false;
            pressed = false;
            drag = false;
            dragMoved = false;
            activeButton = PointerButton::None;
        }

        changed = oldHover != hover || oldPressed != pressed || oldDrag != drag ||
                  oldActive != active || oldActiveButton != activeButton || pressStarted ||
                  released || clicked || canceled;
    }
};

} // namespace core
