#pragma once

#include "core/module_interface.h"
#include "pool_page.h"

#include <memory>

namespace module::pool {

class PoolModule : public ::core::Module {
public:
    PoolModule();
    ~PoolModule() override;

    ::core::PageId pageId() const override { return ::core::PageId::Pool; }
    std::string displayName() const override { return "池台账"; }
    std::string shortName() const override { return "池台账"; }
    std::string iconGlyph() const override;

    void compose(eui::Ui& ui, const eui::Screen& screen) override;
    bool onKeyEvent(const eui::KeyEvent& event) override;
    void onPageEnter() override;
    void onStart() override;
    void onStop() override;

    PoolPage& page() { return *page_; }

private:
    std::unique_ptr<PoolPage> page_;
};

} // namespace module::pool