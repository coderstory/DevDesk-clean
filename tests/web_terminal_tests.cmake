# need#490 网页终端测试源清单。
# 单独成文件的原因：W1–W7 各波并行改测试清单，主 tests/CMakeLists.txt 反复合并冲突；
# 主文件只 include + 展开变量，不再逐行出现 web 用例。
# need#661：保删验证链四块（鉴权 / 加密 / 二维码 / 网卡枚举）对应用例不恢复。
set(DEVDESK_WEB_TERMINAL_TEST_SOURCES
    test_modules/test_terminal_web_service.cpp
    test_modules/test_terminal_web_grid.cpp
    test_modules/test_terminal_web_bridge.cpp
    test_modules/test_web_access_card.cpp
)
