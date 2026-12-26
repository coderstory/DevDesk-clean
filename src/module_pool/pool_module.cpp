#include "pool_module.h"

#include <eui/dsl_base.h>

#include <string>

namespace module::pool {

PoolModule::PoolModule() : page_(std::make_unique<PoolPage>()) {}

PoolModule::~PoolModule() = default;

std::string PoolModule::iconGlyph() const { return eui::utf8(0xF00B); }  // fa-table-list

void PoolModule::compose(eui::Ui& ui, const eui::Screen& screen) { page_->compose(ui, screen); }

bool PoolModule::onKeyEvent(const eui::KeyEvent& event) { return page_->onKeyEvent(event); }

void PoolModule::onPageEnter() { page_->onPageEnter(); }

void PoolModule::onStart() { page_->onStart(); }

void PoolModule::onStop() { page_->onStop(); }

} // namespace module::pool

extern "C" ::core::Module* create_pool_module() {
    return new module::pool::PoolModule();
}