#pragma once

// Loader 家族头：LoaderBuilder + Ui::loader 工厂定义。
// LoaderBuilder 不继承 BuilderBase（scope 包装器，非元素 builder）。
// 家族头之间禁止互相 include（隔离前提）。

#include "core/dsl_core.h"
#include "core/dsl_ui.h"

#include <string>
#include <utility>

namespace core::dsl {

/** @brief 控制子内容是否组合，以及隐藏时保留还是销毁作用域状态。 */
class LoaderBuilder {
public:
    /** @brief 借用 Ui 并保存稳定 id；构建器不拥有 Ui，二者仅在当前组合阶段使用。 */
    LoaderBuilder(Ui& ui, std::string id);

    /** @brief 控制是否组合子内容；隐藏时状态保留或销毁由 mode 决定。 */
    LoaderBuilder& active(bool value = true) {
        active_ = value;
        return *this;
    }

    /** @brief 选择当前对象的运行或显示模式。 */
    LoaderBuilder& mode(LoaderMode value) {
        mode_ = value;
        return *this;
    }

    /** @brief 隐藏时不组合子内容，并释放该 loader 作用域的实例状态。 */
    LoaderBuilder& destroyOnHide() {
        mode_ = LoaderMode::DestroyOnHide;
        return *this;
    }

    /** @brief 隐藏时跳过子内容组合，但保留 loader 实例状态以供再次显示。 */
    LoaderBuilder& keepAlive() {
        mode_ = LoaderMode::KeepAlive;
        return *this;
    }

    /** @brief 注册子内容组合函数；捕获的引用须在函数执行时仍有效。 */
    template <typename Fn>
    LoaderBuilder& content(Fn&& compose);

    /** @brief 把当前配置声明到 Ui；在本次 compose 中调用以生成组件节点。 */
    void build() {}

private:
    Ui* ui_ = nullptr;
    std::string id_;
    bool active_ = true;
    LoaderMode mode_ = LoaderMode::DestroyOnHide;
};

inline LoaderBuilder Ui::loader(const std::string& id) {
    return LoaderBuilder(*this, id);
}

inline LoaderBuilder::LoaderBuilder(Ui& ui, std::string id)
    : ui_(&ui), id_(std::move(id)) {}

template <typename Fn>
LoaderBuilder& LoaderBuilder::content(Fn&& compose) {
    if (ui_ == nullptr) {
        return *this;
    }
    if (!active_) {
        if (mode_ == LoaderMode::DestroyOnHide) {
            ui_->releaseStateScope(id_);
        }
        return *this;
    }

    ui_->pushScope(id_);
    std::forward<Fn>(compose)();
    ui_->popScope();
    return *this;
}

} // namespace core::dsl
