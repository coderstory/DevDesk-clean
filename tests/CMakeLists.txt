include(${CMAKE_CURRENT_SOURCE_DIR}/web_terminal_tests.cmake)

add_executable(devdesk_tests
    test_main.cpp
    ${CMAKE_SOURCE_DIR}/src/app_sidebar.cpp
    # debt419：app_sidebar 拆分后依赖 app_fluid/app_titlebar 的 internal 符号，直编处须同编
    ${CMAKE_SOURCE_DIR}/src/app_fluid.cpp
    ${CMAKE_SOURCE_DIR}/src/app_titlebar.cpp
    ${CMAKE_SOURCE_DIR}/src/app_assembly.cpp
    # need541：app_sidebar 直编处须同编 logo 坍缩控制器（app::logo_collapse::*）
    ${CMAKE_SOURCE_DIR}/src/app_logo_collapse.cpp
    # app::toggle 桥实现缝：settings_module.cpp 引用其符号；probe 同样需要
    #（probe 只链 module_* 库，app_assembly.cpp 不在 probe 链接集）
    ${CMAKE_SOURCE_DIR}/src/module_toggle_bridge.cpp
    # app::tray 壁纸托盘桥实现缝：test_wallpaper_tray.cpp 引用其符号
    ${CMAKE_SOURCE_DIR}/src/wallpaper_tray_bridge.cpp
    # 退出丢稿防线桥（need:291）：app_sidebar.cpp（本目标直编）引用
    # app::quit_save::drawConfirmDialog；test_channels.cpp 引用 guard 符号
    ${CMAKE_SOURCE_DIR}/src/quit_save_bridge.cpp
    # 壁纸删除确认弹窗桥（need356 F-02）：app_sidebar.cpp 同款直编引用
    # app::wallpaper_delete::*；test_wallpaper_delete.cpp 直测桥与文案映射
    ${CMAKE_SOURCE_DIR}/src/wallpaper_delete_bridge.cpp
    # 调度通知渠道层（波 S5）：渠道注册表 + 四个内置渠道，随测试二进制直编
    #（src/module_schedule 模块装配由宿主波注册，这里只覆盖渠道层）
    ${CMAKE_SOURCE_DIR}/src/module_schedule/channel_registry.cpp
    ${CMAKE_SOURCE_DIR}/src/module_schedule/channels/fullscreen_channel.cpp
    ${CMAKE_SOURCE_DIR}/src/module_schedule/channels/toast_channel.cpp
    ${CMAKE_SOURCE_DIR}/src/module_schedule/channels/os_notification.cpp
    ${CMAKE_SOURCE_DIR}/src/module_schedule/channels/silent_channel.cpp
    ${CMAKE_SOURCE_DIR}/src/module_schedule/channels/alarm_channel.cpp
    test_core/test_result.cpp
    test_core/test_paths.cpp
    test_core/test_logging.cpp
    test_core/test_sqlite.cpp
    test_core/test_sqlite_concurrency.cpp
    test_core/test_sql_dump.cpp
    test_core/test_theme.cpp
    test_core/test_theme_fontscale.cpp
    test_core/test_theme_accents.cpp
    test_core/test_router.cpp
    test_core/test_schema.cpp
    test_core/test_app_config.cpp
    test_core/test_proxy_stats.cpp
    test_core/test_time.cpp
    test_core/test_window_layout.cpp
    test_core/test_window_geometry.cpp
    # bug#570：IME 锚点视口钳制（EUI-NEO clampImeRectToViewport）——候选窗
    # 画到窗体外的防回归几何锚（真 IME 无头不可测，钉纯几何契约）
    test_core/test_ime_anchor_clamp.cpp
    # need#541：主窗 logo 坍缩态纯逻辑（状态机/插值/双击/账本），无窗口依赖
    test_core/test_logo_collapse_state.cpp
    # bug#228：主窗可见态裁定的纯逻辑（visibleFromNativeFlags，含 cloak 归一入参）
    test_platform/test_window_visibility.cpp
    test_core/test_tool_registry.cpp
    test_core/test_mcp_tool_registry.cpp
    # need#392：tool_result 32KB 预算单一来源（防再漂契约）
    test_core/test_tool_result_budget.cpp
    test_core/test_file_perms.cpp
    test_core/test_atomic_write.cpp
    test_core/test_db_backup.cpp
    test_core/test_event_bus.cpp
    test_platform/test_http_client.cpp
    # S6a：Request.proxyMode 三模式 → curl 代理参数映射（纯函数缝 resolveProxy）
    test_platform/test_http_proxy.cpp
    test_platform/test_http_server.cpp
    test_platform/test_credential_protection.cpp
    test_platform/test_json.cpp
    test_platform/test_github_api.cpp
    test_platform/test_utf8.cpp
    # bug362：paths::toUtf8（fs::path → UTF-8）跨平台字节口径
    test_platform/test_paths_utf8.cpp
    test_platform/test_file_open.cpp
    test_platform/test_terminal_launch.cpp
    # debt246：ConPTY v2 redist 三级查找顺序判定（terminal_conpty_lookup.h 纯函数，全平台编译）
    test_platform/test_terminal_conpty_lookup.cpp
    test_platform/test_terminal_vterm_core.cpp
    test_platform/test_terminal_vterm_golden.cpp
    test_platform/test_terminal_vterm_mouse.cpp
    # bug#667 Windows 半边：libvterm 后端 OSC 10/11 查询应答 + 播种规范化 + 子进程改写
    test_platform/test_terminal_vterm_dynamic_colors.cpp
    # need328：mac 终端 spawn 目录传参链（非 Apple 平台编空 TU，守卫先例同
    # test_file_watcher.cpp；符号解析靠下方 devdesk_terminal_bridge 链接）
    test_platform/test_terminal_workdir.cpp
    # bug#667：mac 桥 OSC 10/11 播种 + 子进程改写读回（非 Apple 平台编空 TU，
    # 符号解析同样靠 devdesk_terminal_bridge 链接）
    test_platform/test_terminal_swift_seed.cpp
    test_platform/test_file_watcher.cpp
    # git 管理器只读 v1 批次一（need:8）：Repo 契约 POC（方案 §4.2 步骤 8）
    test_platform/test_git_raii.cpp
    test_platform/test_git_paths.cpp
    test_platform/test_git_threads.cpp
    # git 管理器只读 v1 批次二（need:7）：树模型/变更模型/模块登记+记忆仓
    test_platform/test_git_tree_model.cpp
    test_platform/test_git_status_model.cpp
    # need291 Git 管理器重设计（doc25 §5）：变更列表行模型新用例族（含原 GitChangesModel 用例等价改挂）
    test_platform/test_git_change_list_model.cpp
    # git 管理器只读 v1 批次三（need:10）：diff 行模型 / 内容四态模型
    test_platform/test_git_diff_model.cpp
    test_platform/test_git_content_model.cpp
    test_platform/test_git_registry_module.cpp
    # git 管理器只读 v1 批次四（need:11）：刷新联动/节流/过期条/N10/submodule 降级
    test_platform/test_git_refresh.cpp
    # 债-20 process_runner 真实现契约（POSIX 族；win 侧用例整体空转另行登记）
    test_platform/test_process_runner.cpp
    test_platform/test_tray_icon.cpp
    test_platform/test_single_instance.cpp
    test_platform/test_notification.cpp
    # 开机自启动平台层（UAT6）：注入缝假 writer 断言注册内容/注销/回读，headless 不写系统
    test_platform/test_autostart.cpp
    # 防系统休眠平台层（need575）：请求态断言（win 真下发为线程级随进程消亡，mac no-op 同构）
    test_platform/test_prevent_sleep.cpp
    # 多显示器平台层（need:31）：toggle 状态机/窗口过滤纯逻辑 + 注入缝假 ops/writer
    test_platform/test_show_desktop_taskbar.cpp
    # .md 文件关联平台层（F-06）：注入缝配置（DevDeskTest.md/.mdtest）实登记链路，禁触真实 .md
    test_platform/test_file_association.cpp
    # .md 文件关联 mac 版本映射（F-09）：纯逻辑（11=LS/12+=NSWorkspace），win 可编译运行
    test_platform/test_file_association_api_map.cpp
    # 移入废纸篓平台能力（need356 B1）：POSIX 兜底诚实降级 + 签名编译期守卫
    test_platform/test_file_trash.cpp
    test_modules/test_markdown.cpp
    test_modules/test_markdown_service.cpp
    test_modules/test_md_folder_tree.cpp
    test_modules/test_markdown_tools.cpp
    test_modules/test_md_note_git.cpp
    # need394（OP-1=B）：notes_* 三工具 MCP 注册已下线——移除断言与 md_*×5 注册
    # 断言并入 test_markdown_tools.cpp（原 test_notes_mcp_tools.cpp 退役删除）
    test_modules/test_md_highlight.cpp
    # ui_kit/text_highlight 五类代码词法扫描器（need:10 批次三）
    test_modules/test_text_highlight_lexers.cpp
    test_modules/test_md_keyword_highlight.cpp
    # need263 批 2：notepad 语言映射单一真源 + per-line 高亮 provider
    test_modules/test_notepad_language.cpp
    # need263 批 2 棒 2：查找/替换纯函数引擎（findAll/环绕/大小写/全词/CJK/
    # F-07 落点锁全边界/replaceAll 计数/mergeRuns 切分）
    test_modules/test_notepad_find.cpp
    # need263 批 3 棒 B：F-11 JSON 格式化（parse→stringify 幂等/键序/行列换算
    # 边界）+ F-13 预览态工具条联动矩阵（纯函数）
    test_modules/test_notepad_preview.cpp
    test_modules/test_md_file_open.cpp
    test_modules/test_md_keyboard.cpp
    test_modules/test_md_block_model.cpp
    test_modules/test_md_block_interact.cpp
    test_modules/test_md_live_edit.cpp
    test_modules/test_md_live_spike.cpp
    test_modules/test_md_preview_highlight.cpp
    # need559：mermaid 预览分流模型层（分流/降级/缓存/块高缩放）
    test_modules/test_md_mermaid.cpp
    test_modules/test_md_sync_map.cpp
    # 池369（P1）：md 模式 tab 切换冻结量化探针（编辑/实时/双栏/预览）
    test_modules/test_md_mode_switch_perf.cpp
    # 池 bug#470/bug#471：进页同步读库 / 每帧快照的规模实测（home/mcp/wallpaper/
    # settings；只钉「规模不敏感」不变量，绝对毫秒仅打印）
    test_modules/test_page_compose_perf.cpp
    test_modules/test_todo_service.cpp
    test_modules/test_todo_tools.cpp
    # UAT6.2 H31：todo 卡片关联 md 文档（置值/解除/失联灰态/迁移幂等/正面图标/
    # 详情选文档→跳转负载全链）
    test_modules/test_todo_doc_link.cpp
    test_modules/test_agent_store.cpp
    test_modules/test_agent_cron.cpp
    test_modules/test_schedule_rule.cpp
    test_modules/test_agent_time_text.cpp
    test_modules/test_agent_trigger_config.cpp
    test_modules/test_agent_scheduler.cpp
    test_modules/test_agent_loop.cpp
    test_modules/test_agent_draft.cpp
    test_modules/test_agent_tools.cpp
    # 需-6 出厂任务模板：字段完整性（名称/cron/提示词）+ 工具引用全在注册清单
    test_modules/test_agent_task_templates.cpp
    # 需-219 预设批新工具断言：schedule.runs/agent.runs/mcp.health
    test_modules/test_agent_preset_batch.cpp
    test_modules/test_hot_parse.cpp
    test_modules/test_hot_tool.cpp
    test_modules/test_notify_tool.cpp
    test_modules/test_app_now_tool.cpp
    test_modules/test_net_fetch_tool.cpp
    test_modules/test_message_blocks.cpp
    # need305：app_secrets 薄封装（往返/protect 落库形态/时间戳/未注册 appDatabase）
    test_modules/test_secrets_store.cpp
    test_modules/test_agent_ui.cpp
    test_modules/test_agent_detail_layout.cpp
    test_modules/test_agent_system_prompt.cpp
    test_modules/test_direct_llm_client.cpp
    test_modules/test_todo_ui.cpp
    # 并行批 B 弹窗域守卫：逾期全量滚动（B-2）/天数列宽（C-10）/选择器小窗高（C-11）/
    # 右键菜单按状态过滤（B-5）/新建草稿守卫与只读输入（B-6）
    test_modules/test_todo_dialogs.cpp
    # 池15 归档动画观察缝：快照查询 + 在途重复触发收编回插四帧边界断言
    test_modules/test_todo_anim_seam.cpp
    test_modules/test_ui_modern.cpp
    # W2b（§4.1/§4.15）：四级按钮 + FormRow helper 无头断言（色值/几何/尺寸统一）
    test_modules/test_ui_kit_button.cpp
    # W2c（§4.3/§4.2/§4.4）：选中态 / Tab / 开关 helper 无头断言
    #（绿竖线/绿下划线/绿轨道三件套 + 灰态防回归）
    test_modules/test_ui_kit_selection.cpp
    # W2d（§4.10/§4.12/§4.9）：微信式轻提示 + EmptyState + 问号字形验证无头断言
    #（黑半透明 bg alpha / 白字 onPrimary / 1.5s 自动消失 / 空状态就近按钮 /
    # 0xF059 问号字形绑定 fontFamily=Icon）。
    test_modules/test_ui_kit_feedback.cpp
    # UAT6.2 字号无级调节批：slider helper 无头断言（四节点/取值绑定/token 落点/
    # 行程映射与越界钳制）+ 归一化值→百分比映射钉值。
    test_modules/test_ui_kit_slider.cpp
    # need:296 D2：统一估宽入口 cachedTextWidth 无头断言（weight 入键不串档 /
    # 同键重入一致 / 不同文本不互串）。
    test_modules/test_ui_kit_text_metrics.cpp
    # need201 果冻 v2：jellyPose 时间线关键帧 / 扭摆差分反相 / active 窗口无头断言
    test_modules/test_ui_kit_jelly.cpp
    # 池168/need184③：窗口 ring 最大化隐藏分支无头断言
    test_modules/test_window_ring.cpp
    # 图标批（2026-10-20 C 方案终端窗 >_）：品牌几何 logo helper 契约
    #（结构 id / 归一化几何与位图资产同源 / 档位缩放线性 / opacity 透传）
    test_modules/test_logo_helper.cpp
    test_modules/test_view_state.cpp
    test_modules/test_claude.cpp
    test_modules/test_claude_service.cpp
    test_modules/test_credential_storage.cpp
    test_modules/test_claude_tools.cpp
    test_modules/test_provider_config.cpp
    test_modules/test_settings_sync.cpp
    test_modules/test_claude_ui.cpp
    test_modules/test_proxy_router.cpp
    test_modules/test_streaming_proxy.cpp
    test_modules/test_streaming_stress.cpp
    test_modules/test_upstream_dialect.cpp
    test_modules/test_home.cpp
    test_modules/test_github_sync_card.cpp
    test_modules/test_github_sync_card_spacing.cpp
    test_modules/test_github_sync_engine.cpp
    test_modules/test_github_sync_logic.cpp
    # 需-11 项目卡存储层：CRUD 往返/重启持久化/老库补列迁移/空名拒绝
    test_modules/test_project_cards.cpp
    # 需-11 project_info MCP 工具：中文命中/缺 name 明确错误/未知名清单/装配接线
    test_modules/test_project_info_tool.cpp
    # 需-11 项目卡设置卡：表单/列表/删除门控/按钮回调/卡高几何（无头 compose）
    test_modules/test_local_git_probe.cpp
    # F-18 记事本关联纯逻辑（接管退役 test_md_assoc_logic.cpp）
    test_modules/test_notepad_assoc.cpp
    # need556 全局快捷键：注册表增删查/重名拒绝、禁绑规则（F12/单修饰/裸键）、
    # 组合串解析/序列化 roundtrip、动作表恒 2 项 + 默认组合 = PRD §5.2 值断言
    test_modules/test_global_hotkey.cpp
    test_modules/test_settings.cpp    test_modules/test_terminal_input_router.cpp
    test_modules/test_terminal_keyencoder.cpp
    test_modules/test_terminal_controller.cpp
    # need#511：零会话空态三变体 + 进页不建会话 + ⌘T
    test_modules/test_terminal_empty_state.cpp
    # P0/P1 终端页纯函数：视口顶行/选区两段映射/搜索命中重基准/按列裁剪
    test_modules/test_terminal_page_viewport.cpp
    test_modules/test_terminal_metrics.cpp
    test_modules/test_terminal_text_util.cpp
    test_modules/test_terminal_links.cpp
    test_modules/test_terminal_settings.cpp
    test_modules/test_terminal_frame.cpp
    # bug#667：OSC 10/11 改写动态默认色的消费解算（纯函数）
    test_modules/test_terminal_dyn_colors.cpp
    ${DEVDESK_WEB_TERMINAL_TEST_SOURCES}
    test_modules/test_module_icons.cpp
    test_modules/test_font_em_layout.cpp
    test_modules/test_module_gating.cpp
    test_modules/test_menu_beautify.cpp
    # bug#606/#618：EUI-NEO 组件层回归（菜单 autoWidth 不截断 / input 缺省 placeholder）
    test_modules/test_eui_component_fixes.cpp
    test_modules/test_mcp_session_store.cpp
    # 定时调度子系统 S3 存储层：迁移幂等/唯一键守恒/CRUD 往返/软删隔离
    test_modules/test_schedule_store.cpp
    # 定时调度子系统 S6b 企业微信 webhook 渠道：UTF-8 截断边界/errcode 分类全表/
    # 令牌桶节奏/请求体组装/凭据不泄进日志字符串
    test_modules/test_wecom_channel.cpp
    # 定时调度子系统 S4 调度引擎：到期触发/错过三策略/回拨不重放/串行/队列满/归档/编辑重算/投递重试
    test_modules/test_schedule_engine.cpp
    # 波 S7a 列表页/模块装配：装配排序/开关落库/归档折叠/系统段空注册表/注册表项完整
    test_modules/test_schedule_ui_list.cpp
    # need527（A-9 后半 / P0-2）：渠道管理弹窗生产写入路径 + 行级渠道物化
    #（同 kind 多行各读各的 secret_ref，防恒读 wecom.0）
    test_modules/test_schedule_channels_ui.cpp
    # B-0 护栏（批次 B 弹窗几何）：内容区面积 / 字号缩放档 / 最小高与 compact /
    # 按钮右锚与第三动作左锚。改壳前必须绿，改壳后必须仍绿。
    test_modules/test_dialog_geometry.cpp
    # need534（批次 D）：页面布局密度档契约（值域 + mac 档逐字不变守卫）
    test_modules/test_density_metrics.cpp
    # need453 待办到期提醒：到期投递/同截止去重/完成归档排除/节流/单轮上限下轮补投
    test_modules/test_todo_due_watcher.cpp
    # need455 每小时整点数据库备份：跨点触发/不足一小时不备/保留份数裁剪/开关/失败路径
    test_modules/test_db_backup_watcher.cpp
    # need382（B 档）通知收件箱：同事件去重/多源汇入排序/已读状态/容量淘汰/扫描器双源
    test_modules/test_notice_inbox.cpp
    test_modules/test_mcp_protocol.cpp
    test_modules/test_mcp_tools_builtin.cpp
    test_modules/test_mcp_html_to_markdown.cpp
    test_modules/test_mcp_fetch_tool.cpp
    # UI 批：MCP 菜单页（卡片网格/详情弹窗/后台试运行）
    test_modules/test_mcp_page.cpp

    # need244：「安装到 Claude Code」配置读写（~/.claude.json 顶层 mcpServers 键级
    # 安装/卸载；保留其余 server 与全部自身状态字段；缺失文件不自动创建）
    test_modules/test_mcp_claude_config.cpp
    # need279：「安装到 ZCode」配置读写（~/.zcode/cli/config.json 顶层 mcp.servers
    # 键级安装/卸载；同名异址冲突不覆盖；缺失文件不自动创建）
    test_modules/test_mcp_zcode_config.cpp
    # need#616：「安装到 omp」配置读写（~/.omp/agent/mcp.json 顶层 mcpServers）
    test_modules/test_mcp_omp_config.cpp
    # need#616：「安装到 dsh」配置读写（profile cordis.patch.yml loader 行）
    test_modules/test_mcp_dsh_config.cpp
    test_modules/test_tray_dynamic.cpp
    test_modules/test_theme_hierarchy.cpp
    test_modules/test_editor_font.cpp
    test_modules/test_app_sidebar.cpp
    test_modules/test_home_anim.cpp  # need506 首页动画：桥缝/泵合流/点阵/打字机
    test_modules/test_app_assembly.cpp
    test_modules/test_module_toggle_bridge.cpp
    # 全局 ticker（core 层）：注册/注销、firstAt/interval/expireAt 时间维度、
    # 回调内自注销、空表空转、user 透传
    test_modules/test_ticker.cpp
    test_modules/test_wallpaper_module.cpp
    # P2 纯逻辑 + P4 服务骨架：设置/轮换/让路/片库/文案/服务接线
    test_modules/test_wallpaper_core.cpp
    # P3a 平台层纯逻辑：mpv 路径/参数/JSON/管道名/stub 行为
    test_modules/test_wallpaper_platform.cpp
    # P5 播放/片库页面 UI：来源/Tab/状态卡/折叠/空态/片库卡/1000×640 无滚动条
    test_modules/test_wallpaper_ui.cpp
    # P5 尾托盘壁纸组：spec 形状/打开页映射/托盘桥/让路态暂停语义
    test_modules/test_wallpaper_tray.cpp
    # need356 B3 删除链路：托盘 spec 8 项形态、确认弹窗桥、服务删除（注入假 mover）
    test_modules/test_wallpaper_delete.cpp
    # macOS 平台层纯逻辑：图片四铺法几何 / 全屏覆盖率聚合 / 图片尺寸头解码
    test_modules/test_wallpaper_macos_platform.cpp
    # 从花見导入纯逻辑：文件名+字节大小签名（\x1f 歧义消除）+ 去重判定矩阵
    test_modules/test_wallpaper_importer.cpp
    test_modules/test_splash_contract.cpp
    # need:273 记事本批 1：core 扩展名单一真源清单↔判据一致性 + 编码/行尾/
    # 编码回写纯函数无头直测（断言面 = 技术方案卡 §十一）
    test_modules/test_notepad_file_types.cpp
    test_modules/test_notepad_encoding.cpp
    # need:263 批 4 棒 A：未保存保护纯决策层（三选映射/veto 裁决+豁免一次性
    # 消费/quit guard 扫描三态，clue #269 穷尽路径纯函数面）
    test_modules/test_notepad_protect.cpp
    # need289 修复棒 1：F-04 另存为落地单点（session 迁移字段矩阵/写失败零副
    # 作用/干净字节直通/中文空格宽路径；对话框面 = probe H 段 + 真机 QA）
    test_modules/test_notepad_saveas.cpp
    # need#654 UX 走查修复批 3：保存冲突面 / 载入上限 / 查重键 / 另存为默认名
    test_modules/test_notepad_ux_fix.cpp
    # B3：MCP 设置面（配置/桥/卡片）+ 服务生命周期用例
    test_modules/test_mcp_settings.cpp
    test_modules/test_mcp_service.cpp
    # need381：ITool→IMcpTool 适配层（镜像往返/并发/映射五形态/annotations/坏 schema；
    # F-01 真工具 diff 与断言归 probes/mcp_e2e_probe.cpp）
    test_modules/test_mcp_tool_mirror.cpp
    # 波 S5：调度通知渠道层（注册表分发/空与未知 id/静默/载荷透传/去重键/主线程封送/全屏聚合冷却）
    test_modules/test_channels.cpp
    # need#14 池台账可视化 B1：路径/通道/错误映射/最近项目/布局 + 集成夹具 B1 子集
    test_modules/test_pool_path.cpp
    test_modules/test_pool_channel.cpp
    test_modules/test_pool_error.cpp
    test_modules/test_pool_recent.cpp
    test_modules/test_pool_layout.cpp
    test_modules/test_pool_integration.cpp
    # need#14 B2：分页/缓存/投影/查询配方
    test_modules/test_pool_page.cpp
    test_modules/test_pool_cache.cpp
    test_modules/test_pool_projection.cpp
    test_modules/test_pool_query.cpp
    # need#14 B3：防抖 + 表单/迭代条
    test_modules/test_pool_debounce.cpp
    test_modules/test_pool_form.cpp
    # 波 S7b：编辑弹窗纯逻辑（六 kind 往返/锚定日期周几校验/预览 5 次迭代/渠道多选落库/非法 spec 红字）
    test_modules/test_schedule_ui_edit.cpp
    # 波 S7b：运行历史抽屉纯装配（倒序排序/limit 截断/渠道尝试重试汇总/经 store 读两表）
    test_modules/test_schedule_ui_history.cpp
    # app::mcp 桥实现缝：app_assembly.cpp 与 settings_module.cpp 引用其符号
    #（module_toggle_bridge.cpp 同款理由）
    ${CMAKE_SOURCE_DIR}/src/mcp_service_bridge.cpp
    # app::toast_notice 桥实现缝：toast_channel.cpp 引用其符号（同款理由）
    ${CMAKE_SOURCE_DIR}/src/toast_notice_bridge.cpp
    # 债-18 UI 驱动入口底层件无头单测：只 include ui_driver/ 四个底层头
    #（零 probe_harness 依赖——probe_harness 拖 png.h/GL loader/GLFW 窗口设施，
    # 本目标链接集没有 PNG 目标，混编排头即编译失败，见方案卡 §3 分层纪律）
    test_modules/test_ui_driver_schema.cpp
    test_modules/test_ui_driver_keys.cpp
    test_modules/test_ui_driver_checks.cpp
    test_modules/test_ui_driver_report.cpp
    # need:132 审查打回轮：字体度量本端门禁 doctest（资产指纹/测宽 hash/回退链序
    # 三件断言，见文件头注释；hash 基线常量变更须显式过 review）
    unit/font_metrics_gate.cpp
    # need:266 系统字体族枚举本端门禁 doctest（枚举非空/常见家族命中/按名
    # resolve 到真实字体文件，与 EUI-NEO tests/unit/system_font_families.cpp
    # 同构）。2026-11-16 曾因依赖未合入 main 的 feat/system-font-enum 停用；
    # need266 已合入（EUI dadd536 / DevDesk 5d205f9c 指针）→ 恢复（clue 270）。
    unit/system_font_gate.cpp
    # need#490 二维码编码器：与 evidence/need490-qr-poc/qr.py 参考矩阵逐位对照
    # need#490 W2 鉴权纯逻辑（令牌/TOTP/票据/限流）；符号来自 devdesk_module_terminal + devdesk_platform
)

# ==================== 用例登记自检（TIN-10） =============# 上面是**手工源表**：漏登记一个用例 .cpp = 该文件永不编译、用例永不注册，
# 套件仍然全绿且无任何提示（唯一信号是 Total 变小，文档改成「以运行输出为准」
# 后更难察觉）。这里拿磁盘实况与已登记表求差，非空即 configure 期 FATAL_ERROR。
# 只读 GLOB + 计数，不改任何编译行为。
file(GLOB _devdesk_cases_on_disk CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/*/*.cpp)

get_target_property(_devdesk_declared devdesk_tests SOURCES)
# REAL_PATH 把 8.3 短名（C:/Users/XXXXXX~1/…）归一成长名——get_target_property
# 拿到的是相对路径、GLOB 拿到的是绝对路径，同一文件可能两种写法，不归一会误判
file(REAL_PATH "${CMAKE_CURRENT_SOURCE_DIR}" _devdesk_tests_dir)
set(_devdesk_cases_declared "")
foreach(_f ${_devdesk_declared})
    get_filename_component(_abs "${_f}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    file(REAL_PATH "${_abs}" _canon)
    # 只收 tests/ 下的用例文件：test_main.cpp（main 定义）与 src/*.cpp 不在核对范围
    string(FIND "${_canon}" "${_devdesk_tests_dir}/" _pos)
    if(NOT _pos EQUAL 0)
        continue()
    endif()
    if(_canon STREQUAL "${_devdesk_tests_dir}/test_main.cpp")
        continue()
    endif()
    list(APPEND _devdesk_cases_declared "${_canon}")
endforeach()

set(_devdesk_cases_on_disk_canon "")
foreach(_f ${_devdesk_cases_on_disk})
    file(REAL_PATH "${_f}" _canon)
    # skip probes/ dir (independent probe exes, not devdesk_tests cases)
    string(FIND "${_canon}" "${_devdesk_tests_dir}/probes/" _probe_pos)
    if(_probe_pos EQUAL 0)
        continue()
    endif()
    # skip live/ dir（真机验收驱动：独立可执行，真网络 + 真凭据，不进 devdesk_tests）
    string(FIND "${_canon}" "${_devdesk_tests_dir}/live/" _live_pos)
    if(_live_pos EQUAL 0)
        continue()
    endif()
    # skip ui_driver/ dir（债-18 场景驱动入口：独立可执行 + 六组装件头，纯函数
    # 无头单测以 test_modules/test_ui_driver_*.cpp 形式登记，不按本目录 GLOB 核对）
    string(FIND "${_canon}" "${_devdesk_tests_dir}/ui_driver/" _uidrv_pos)
    if(_uidrv_pos EQUAL 0)
        continue()
    endif()
    # skip e2e/ dir（独立 Playwright 契约链：常量探针是独立 exe 走 DEVDESK_BUILD_E2E
    # 门，*.mjs/脚本非 C++ 用例——不按本目录 GLOB 核对）
    string(FIND "${_canon}" "${_devdesk_tests_dir}/e2e/" _e2e_pos)
    if(_e2e_pos EQUAL 0)
        continue()
    endif()
    list(APPEND _devdesk_cases_on_disk_canon "${_canon}")
endforeach()

set(_devdesk_cases_missing "")  # 磁盘有、清单无 = 漏登记（会静默不跑）
foreach(_f ${_devdesk_cases_on_disk_canon})
    if(NOT _f IN_LIST _devdesk_cases_declared)
        list(APPEND _devdesk_cases_missing "${_f}")
    endif()
endforeach()
set(_devdesk_cases_stale "")    # 清单有、磁盘无 = 多余条目（文件已删/改名）
foreach(_f ${_devdesk_cases_declared})
    if(NOT _f IN_LIST _devdesk_cases_on_disk_canon)
        list(APPEND _devdesk_cases_stale "${_f}")
    endif()
endforeach()

if(_devdesk_cases_missing OR _devdesk_cases_stale)
    message(FATAL_ERROR
        "tests/CMakeLists.txt 的用例源表与磁盘不一致（TIN-10）：\n"
        "  漏登记（磁盘上有、add_executable 里没有——该文件不会被编译、用例不会被注册）:\n"
        "    ${_devdesk_cases_missing}\n"
        "  多余（add_executable 里有、磁盘上没有）:\n"
        "    ${_devdesk_cases_stale}\n"
        "  修法：把漏登记的文件补进 add_executable(devdesk_tests …)，或删掉已不存在的条目。")
endif()

devdesk_apply_warnings(devdesk_tests)
# 预编译头（PCH）：吃掉 253 个测试 TU 重复解析的 STL/EUI/doctest 头
# （单 TU 实测省 ~3.5s）。只挂 devdesk_tests —— probe exe 是单 TU target，
# 为它生成 gch（10.5s/152MB）不回本；模块 target 各自宏集不同无法 REUSE_FROM
# 共享、逐个建 gch 的磁盘/时间代价不划算。头集合稳定性约束见
# tests/test_common_pch.h 头部注释（高频头进 PCH = 负优化，勿顺手扩充）。
target_precompile_headers(devdesk_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test_common_pch.h)

# 同上（bug#493）：这三个用例 TU 直接 include httplib.h，Windows + OpenSSL 4.1
# 弃用 API 告警叠 -Werror 即红；仅 WIN32 降级为非致命，抑制面只这三个 TU。
if(WIN32)
    set_source_files_properties(
        test_modules/test_proxy_router.cpp
        test_modules/test_streaming_proxy.cpp
        test_modules/test_streaming_stress.cpp
        PROPERTIES COMPILE_OPTIONS "-Wno-error=deprecated-declarations")
endif()

# 终端桥接（macOS）：module_terminal 注册链拉入 create_terminal_module → 需后端符号。
# 库本体在根 CMakeLists 定义（须在 add_subdirectory(tests) 之前）。
if(TARGET devdesk_terminal_bridge)
    target_link_libraries(devdesk_tests PRIVATE devdesk_terminal_bridge)
endif()

# 终端 vterm 转译层 doctest（need:127 Phase 1）：平台中立目标。mac 上只进测试不进
# mac app 链接面（F-06）；WIN32 上由 devdesk_platform 链接（terminal_backend_win）。
target_link_libraries(devdesk_tests PRIVATE devdesk_terminal_vterm)

# need506 首页动画配置缝实现（app_fluid.cpp 已不再承载 home_anim 实现体）
target_link_libraries(devdesk_tests PRIVATE devdesk_home_anim)

# ---- 版本真值注入（2026-09-29）----
# test_settings.cpp 的 aboutVersionLine 断言必须与**被测量**同源：
# devdesk_module_settings 用 PRIVATE 的 DEVDESK_VERSION="${PROJECT_VERSION}"
# 编译 settings_config.cpp，测试 TU 看不到那个宏，历史写法只能把版本号写死
# （v.find("DevDesk 0.1.")，VERSION 涨到 0.7.x 后恒红、且与真值脱钩）。这里把
# **同一个** PROJECT_VERSION 也注进测试 target，断言改成
# 「前缀 == "DevDesk " + DEVDESK_VERSION」——版本一变两边同步变。
# 只挂 devdesk_tests（probes 无版本断言）；不做 PUBLIC 传播，宏不外泄到生产目标。
target_compile_definitions(devdesk_tests PRIVATE
    DEVDESK_VERSION="${PROJECT_VERSION}"
    DEVDESK_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
# need534（批次 D）：test_density_metrics.cpp 的「mac 档逐字不变」用例只需要在
# 非 Windows 跑（Windows 上 posix 档根本没编进来，断言会假红）。
if(NOT WIN32)
    target_compile_definitions(devdesk_tests PRIVATE DEVDESK_DENSITY_EXPECT_POSIX)
endif()

target_include_directories(devdesk_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_SOURCE_DIR}/src/module_claude_proxy
    ${CMAKE_SOURCE_DIR}/src/module_settings
    ${CMAKE_SOURCE_DIR}/src/module_mcp
)


target_link_libraries(devdesk_tests PRIVATE
    devdesk_module_home
    devdesk_module_markdown
    devdesk_module_notepad
    devdesk_module_git
    devdesk_module_todo
    devdesk_module_pool
    devdesk_agent
    devdesk_module_claude_proxy
    devdesk_module_settings
    devdesk_module_about
    devdesk_module_wallpaper
    devdesk_module_mcp
    devdesk_module_terminal
    devdesk_module_schedule
)

# Common-Controls v6 manifest（同主程序；EUI 手势桥 GetWindowSubclass 只在
# comctl32 6.0 导出，缺 manifest 加载即 ENTRY_POINT_NOT_FOUND→bash 127）
if(WIN32)
    target_sources(devdesk_tests PRIVATE "${CMAKE_BINARY_DIR}/devdesk_manifest.rc")
endif()

add_test(NAME devdesk_unit_tests COMMAND devdesk_tests)

# 托盘图标资产拷贝（与 DevDesk app 目标同款 POST_BUILD，根 CMakeLists.txt :334-347）：
# test_tray_icon.cpp 的 tray_icon_asset_shipped 与 tray_icon_retina_sibling_shipped
# 两条用例通过 findShippedAsset 在 exeDir.parent_path()（即 <build>/assets/）下查找
# defaultIconPath() 返回的 assets 相对路径。app 目标的 POST_BUILD 只在 DevDesk 被
# 编译时运行——干净构建只编 devdesk_tests 不会触发资产拷贝，两条用例必红。
# 本块把托盘图标三件套复制到 devdesk_tests 可执行文件旁的上层 assets/ 目录（与
# DevDesk 目标的拷贝产物同径、同文件，不冗余写不变文件）。
add_custom_command(TARGET devdesk_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:devdesk_tests>/../assets"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/tray-icon-template.png"
        "$<TARGET_FILE_DIR:devdesk_tests>/../assets/tray-icon-template.png"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/tray-icon-template@2x.png"
        "$<TARGET_FILE_DIR:devdesk_tests>/../assets/tray-icon-template@2x.png"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/tray-icon-win.ico"
        "$<TARGET_FILE_DIR:devdesk_tests>/../assets/tray-icon-win.ico"
    COMMENT "Copying tray icon assets for devdesk_tests"
)

# need:132 字体门禁（tests/unit/font_metrics_gate.cpp）：三随包字体拷到
# exeDir/assets——EUI resolveFontFilePath 第一候选，cwd 无关（与上方 probe 接线
# 同款纪律）；font_metrics_gate ①的资产指纹断言与注入解析都消费这里的副本。
add_custom_command(TARGET devdesk_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:devdesk_tests>/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/DevDeskSansSC-Regular.otf"
        "$<TARGET_FILE_DIR:devdesk_tests>/assets/DevDeskSansSC-Regular.otf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/DevDeskSansSC-Bold.otf"
        "$<TARGET_FILE_DIR:devdesk_tests>/assets/DevDeskSansSC-Bold.otf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/JetBrainsMono-Regular.ttf"
        "$<TARGET_FILE_DIR:devdesk_tests>/assets/JetBrainsMono-Regular.ttf"
    COMMENT "Copying bundled fonts for devdesk_tests font gate"
    VERBATIM
)

# ==================== 独立 probe 可执行（probes/ 目录） =============# probes/ 下每个 .cpp 是独立小程序（如 dropdown z 可视化验证），不属于
# devdesk_tests 用例（已在上方 TIN-10 自检中排除）：单独编译成可执行，
# 以 LABELS "probe" 注册 ctest，便于定向跑单个 probe。
# DEVDESK_BUILD_PROBES=OFF（2026-10-03，CI 瘦身）：不生成任何 probe 目标与
# ctest 注册。CI runner 无 GUI 会话，UI 探针全走 SKIP_RETURN_CODE 77 —— 白编白跑。
# 本地默认 ON（真门禁在本地）。
# DEVDESK_PROBE_SUBSET=headless（debt422）：只注册真无窗可跑的子集
# （mcp_e2e_probe / word_wrap_poc_probe / devdesk_ui_driver 及其 usage_error 回归），
# 其余 UI 探针 + 变体 + ui_driver 真窗场景不编不注册 —— 让 CI 真跑 probe 层，
# 而不是整层跳过。空值（默认）= 全量，注册面与 headless 档引入前逐条一致。
# （2026-10-03 轻量化：probes/ 从 12 个 .cpp 收到 4 个——删掉的 8 个与无头单测
#  逐条重复，且其中 2 个还被刻意设计成「当前必红」当 TODO 清单用，红灯混在门禁
#  里会淹没真信号。留下的 4 个各有独占判据，见 CLAUDE.md「功能开发生命周期」。）
# devdesk_tests 不引用任何 probes/*.cpp（TIN-10 也把 probes/ 排除在用例核对
# 外），整段包进开关不影响单测；live 类测试（LABELS "live"）不靠 GLOB 注册、
# 也不受本开关影响，见下方各自专段。
option(DEVDESK_BUILD_PROBES "构建 UI probe 可执行（无 GUI 环境设 OFF；CI 走 DEVDESK_PROBE_SUBSET=headless 只编无窗子集）" ON)
set(DEVDESK_PROBE_SUBSET "" CACHE STRING "probe 子集档（空=全量；headless=CI 可跑子集，见上）")
if(DEVDESK_BUILD_PROBES)
file(GLOB _devdesk_probe_sources CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/probes/*.cpp)

foreach(_probe_source ${_devdesk_probe_sources})
    get_filename_component(_probe_name "${_probe_source}" NAME_WE)
    # layout_guard_kit（池 #221）：布局病断言库公共实现，无 main——file(GLOB)
    # 会把它当 probe 源捡成独立可执行（链接必败），这里跳过；它作为额外源码
    # 编进 layout_guard_probe 目标（见下方 elseif 分支）。
    if(_probe_name STREQUAL "layout_guard_kit")
        continue()
    endif()
    # headless 子集档（debt422）：只编真无窗可跑的探针 —— mcp_e2e_probe 桩掉
    # openWindow 后真起 7 模块 37 工具（tests/probes/mcp_e2e_probe.cpp），
    # word_wrap_poc_probe 纯 compose 排版（:249），两条都不碰显示会话；其余探针
    # 一律调 probe::initializeWindowBackend，无显示环境只能 77 跳过，编了纯浪费。
    if("${DEVDESK_PROBE_SUBSET}" STREQUAL "headless"
       AND NOT _probe_name STREQUAL "mcp_e2e_probe"
       AND NOT _probe_name STREQUAL "word_wrap_poc_probe")
        continue()
    endif()
    # 平台专有 probe 按平台选编（平台文件映射同款纪律）：_macos_probe 后缀仅 APPLE
    # 编。CI 无 GUI 会话 DEVDESK_BUILD_PROBES=OFF 看不见本缺口——Mac 侧 58462d40
    # 引入 wallpaper_service_macos_probe（CoreFoundation）漏平台门，双机合并树在
    # Windows 本机（probes=ON）构建红，此为机械补门。
    if(_probe_name MATCHES "_macos_probe$" AND NOT APPLE)
        continue()
    endif()
    # 对称的另一半：_win_probe 后缀仅 WIN32 编。terminal_conpty_win_probe 是
    # ConPTY CreateProcessW + powershell 真起验证（池187 复验），macOS/Linux 上
    # TerminalBackend::spawn 走非 Windows 分支必报「executable path must be
    # absolute」——不加这道门，完整门禁（ctest -L probe）在 Mac 本机与 CI mac
    # 档恒红（池131，2026-11-05 实测）。
    if(_probe_name MATCHES "_win_probe$" AND NOT WIN32)
        continue()
    endif()
    # module_toggle_bridge.cpp：settings 模块引用 app::toggle 桥符号，probe
    # 链接集（module_* 库）里没有 app_assembly.cpp，缝必须单独编进来
    # module_toggle_sidebar_probe / wallpaper_probe：活门控真窗口 probe 还要真
    # app::compose + 真 dispatchModuleToggle → 额外编译 app_sidebar.cpp +
    # app_assembly.cpp（其余 probe 维持最小链接面，不拖 app 层）
    # mcp_page_module.cpp：app_registry.h 的 kModuleRegistry（inline constexpr）
    # 初始化器取全部工厂地址，编 app_assembly.cpp 即 odr-use
    # create_mcp_page_module——其宿主库 devdesk_module_mcp 不在本分支链接集，
    # 该单源须编进来（自洽：只依赖 core/eui/桥缝，不依赖库内其他 TU）
    if(_probe_name STREQUAL "logo_collapse_win_probe" OR
       _probe_name STREQUAL "module_toggle_sidebar_probe" OR
       _probe_name STREQUAL "wallpaper_probe" OR
       _probe_name STREQUAL "h13_fluid_background_probe" OR
       _probe_name STREQUAL "need558_anim_pause_probe" OR
       _probe_name STREQUAL "bug148_167_sweep_probe" OR
       _probe_name STREQUAL "ring_occlusion_probe")
        add_executable(${_probe_name} "${_probe_source}"
            "${CMAKE_SOURCE_DIR}/src/module_toggle_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/mcp_service_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/toast_notice_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/quit_save_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/wallpaper_delete_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/app_sidebar.cpp"
            "${CMAKE_SOURCE_DIR}/src/app_fluid.cpp"
            "${CMAKE_SOURCE_DIR}/src/app_titlebar.cpp"
            "${CMAKE_SOURCE_DIR}/src/app_assembly.cpp"
            "${CMAKE_SOURCE_DIR}/src/app_logo_collapse.cpp"
            "${CMAKE_SOURCE_DIR}/src/module_mcp/claude_mcp_config.cpp"
            "${CMAKE_SOURCE_DIR}/src/module_mcp/zcode_mcp_config.cpp"
            "${CMAKE_SOURCE_DIR}/src/module_mcp/omp_mcp_config.cpp"
            "${CMAKE_SOURCE_DIR}/src/module_mcp/dsh_mcp_config.cpp"
            "${CMAKE_SOURCE_DIR}/src/module_mcp/mcp_config_common.cpp"

            "${CMAKE_SOURCE_DIR}/src/module_mcp/mcp_page_module.cpp")
    elseif(_probe_name STREQUAL "mcp_e2e_probe")
        # need381 MCP e2e：真 onStart 八个业务模块——todo/settings/schedule 的模块
        # 代码引用 app::openWindow/contentScale/setClearColor/setWindowEffect 等
        # app 层符号（定义在 app_assembly.cpp/app_sidebar.cpp）→ 必须直编这两源；
        # quit_save/wallpaper_delete 两桥是 app_sidebar 的引用面（同 devdesk_tests）。
        # devdesk_module_mcp 走链接（下方白名单分支），不直编其源防重复符号。
        add_executable(${_probe_name} "${_probe_source}"
            "${CMAKE_SOURCE_DIR}/src/module_toggle_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/mcp_service_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/toast_notice_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/quit_save_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/wallpaper_delete_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/app_sidebar.cpp"
            "${CMAKE_SOURCE_DIR}/src/app_fluid.cpp"
            "${CMAKE_SOURCE_DIR}/src/app_titlebar.cpp"
            "${CMAKE_SOURCE_DIR}/src/app_assembly.cpp"
            "${CMAKE_SOURCE_DIR}/src/app_logo_collapse.cpp")
    elseif(_probe_name STREQUAL "layout_guard_probe")
        # 池 #221：布局病守卫 kit——kit 实现随本目标一起编（layout_guard_kit.h
        # 为纯声明，layout_guard_kit.cpp 无 main，见上方 continue() 说明）
        add_executable(${_probe_name} "${_probe_source}"
            "${CMAKE_CURRENT_SOURCE_DIR}/probes/layout_guard_kit.cpp"
            "${CMAKE_SOURCE_DIR}/src/module_toggle_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/mcp_service_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/toast_notice_bridge.cpp")
    elseif(_probe_name STREQUAL "wallpaper_delete_dialog_probe")
        # 真渲删除确认弹窗（need356 F-02 实物证据）：弹窗本体在 app 级桥缝
        # wallpaper_delete_bridge.cpp（不在 module_* 链接集）。probe 侧自给
        # app::dslAppConfig / app::compose 空桩（同 agent_dialog_probe），
        # 故不拖 app_sidebar.cpp / app_assembly.cpp。
        add_executable(${_probe_name} "${_probe_source}"
            "${CMAKE_SOURCE_DIR}/src/wallpaper_delete_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/module_toggle_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/mcp_service_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/toast_notice_bridge.cpp")
    else()
        # mcp_service_bridge.cpp：probe 全体链 devdesk_module_settings，settings 引用
        # app::mcp::* 桥符号后缝必须单独编进来（与 module_toggle_bridge.cpp 同款理由）
        add_executable(${_probe_name} "${_probe_source}"
            "${CMAKE_SOURCE_DIR}/src/module_toggle_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/mcp_service_bridge.cpp"
            "${CMAKE_SOURCE_DIR}/src/toast_notice_bridge.cpp")
    endif()
    target_include_directories(${_probe_name} PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/tests
        ${CMAKE_SOURCE_DIR}/src/module_claude_proxy
        ${CMAKE_SOURCE_DIR}/src/module_settings
        ${CMAKE_SOURCE_DIR}/src/module_wallpaper
    )
    target_link_libraries(${_probe_name} PRIVATE
        devdesk_module_home
        devdesk_module_markdown
        devdesk_module_notepad
        devdesk_module_git
        devdesk_module_todo
        devdesk_module_pool
        devdesk_agent
        devdesk_module_claude_proxy
        devdesk_module_settings
        devdesk_module_about
        devdesk_module_wallpaper
        devdesk_module_schedule
        devdesk_module_terminal
        # 不能提前到 module_* 之前：静态库单趟解析，home/settings 模块引用
        # home_anim::* 符号，提前列时链接必报 undefined reference。
        devdesk_home_anim
    )
    if(TARGET devdesk_terminal_bridge)
        target_link_libraries(${_probe_name} PRIVATE devdesk_terminal_bridge)
    endif()
    # mcp_dialog_probe（bug180 两态对照）：McpPageModule + McpToolRegistry 真类型
    if(_probe_name STREQUAL "mcp_dialog_probe" OR
       # mcp_e2e_probe（need381）：真 globalMcpService + ToolMirror 镜像链路
       _probe_name STREQUAL "mcp_e2e_probe")
        target_link_libraries(${_probe_name} PRIVATE devdesk_module_mcp)
    endif()
    # probe_harness.h 的帧捕获段（--screenshot）要 <png.h> 编码 PNG：libpng 由
    # EUI-NEO vendored（1.6.43，简化 API png_image_write_to_file 自带 deflate），
    # 这里只把它的 target 显式链给探针 + 借它传递 include 路径（源目录 + 生成
    # pnglibconf.h 的 build 目录），不引入任何新 vendored 头。EUI-NEO 若哪天
    # 不再带 libpng，这里硬失败——截图能力不能悄悄消失。
    if(TARGET PNG::PNG)
        target_link_libraries(${_probe_name} PRIVATE PNG::PNG)
    elseif(TARGET png_static)
        target_link_libraries(${_probe_name} PRIVATE png_static)
    else()
        message(FATAL_ERROR
            "probe 帧捕获（--screenshot）需要 libpng：EUI-NEO 未导出 "
            "PNG::PNG / png_static target")
    endif()
    devdesk_apply_warnings(${_probe_name})
    if(MSVC)
        target_link_options(${_probe_name} PRIVATE /SUBSYSTEM:CONSOLE)
    elseif(MINGW)
        target_link_options(${_probe_name} PRIVATE -mconsole)
    endif()
    if(WIN32)
        target_sources(${_probe_name} PRIVATE "${CMAKE_BINARY_DIR}/devdesk_manifest.rc")
    endif()
    # 图标字体塞到 exeDir/assets（EUI-NEO resolveProjectAssetPath 的第一候选）。
    # 不补这步时资源只能靠 cwd 命中 <build>/assets：ctest 跑（cwd=build/tests、
    # `../assets` 生效）图标正常，但从仓库根手跑 ./build/tests/xxx 就整片空白 ——
    # 回退到系统符号字体，Font Awesome 码点全无字形。截图证据链必须与 cwd 无关。
    add_custom_command(TARGET ${_probe_name} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:${_probe_name}>/assets"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/EUI-NEO/assets/Font Awesome 7 Free-Solid-900.otf"
            "$<TARGET_FILE_DIR:${_probe_name}>/assets/Font Awesome 7 Free-Solid-900.otf"
        COMMENT "Copying icon font for ${_probe_name}"
        VERBATIM)
    # claude_proxy_e2e_probe（实弹 E2E）带 --db 指向构建目录沙箱路径：探针设计
    # 需真实库快照副本 + 本机可解密 key + 活上游，无参注册会用法退出（曾把
    # probe 链打红）。快照不存在 → 探针 77 退出（下方 SKIP_RETURN_CODE 登记
    # 为 Skipped，实弹禁重跑口径）；操作者把 sqlite3 .backup 快照显式放到该
    # 路径 = 有意实弹，ctest 即真跑。
    if(_probe_name STREQUAL "claude_proxy_e2e_probe")
        add_test(NAME ${_probe_name} COMMAND ${_probe_name}
            --db "${CMAKE_BINARY_DIR}/claude_proxy_e2e_livefire.db")
    else()
        add_test(NAME ${_probe_name} COMMAND ${_probe_name})
    endif()
    set_tests_properties(${_probe_name} PROPERTIES LABELS "probe")
    # 并行探针：每个探针独立数据根（覆盖不走 probe_harness 的探针）
    set_tests_properties(${_probe_name} PROPERTIES
        ENVIRONMENT "DEVDESK_DATA_ROOT=${CMAKE_BINARY_DIR}/probe-data/${_probe_name}")
    # 无显示环境（CI runner 不在 WindowServer / 桌面会话里）→ 探针以
    # probe::kSkipExitCode(77) 退出，这里把它登记成 ctest 的 Skipped 而非
    # Failed。**判据在 tests/probes/probe_harness.h 的金丝雀逻辑里**（裸 GLFW
    # 建一个探针同等要求的隐藏窗，建不出来且错误码属「平台/能力不可用」才跳）。
    # 本行只负责告诉 ctest「77 = 跳过」，不负责判定；少这一行 77 会被当失败。
    set_tests_properties(${_probe_name} PROPERTIES SKIP_RETURN_CODE 77)
    # need#605 F4：桌面抢占族（wallpaper_* / notepad / todo_drag / jelly；2026-11-30
    # 并发实测互抢真桌面假红；2026-12-09 全量轮再实证 logo_collapse_win_probe 的真实
    # 输入注入/前台断言同族——need#541 后加入的成员）共享资源锁 desktop——ctest 同锁
    # 互斥（族内串行）、异锁并发，替代「整个 probe 段全串行」。锁名是 ctest 资源锁
    # 标识串，不是文件路径。
    if(_probe_name MATCHES "^(wallpaper_.*|notepad_probe|todo_drag_probe|jelly_probe|logo_collapse_win_probe)$")
        set_tests_properties(${_probe_name} PROPERTIES RESOURCE_LOCKS "desktop")
    endif()
    # need356 F-02 删除确认弹窗实物证据：带 --shot-* 的变体落两张真渲染 PNG
    #（视频态 / 图片态），路径指向仓库 evidence/ 目录（可提交的证据物）。
    # 默认那条不带参数只跑结构断言（零落盘），这条负责「开关真能出图」。
    if(_probe_name STREQUAL "wallpaper_delete_dialog_probe")
        add_test(NAME ${_probe_name}_shots
            COMMAND ${_probe_name}
                --shot-video "${CMAKE_SOURCE_DIR}/evidence/2026-11-21-need356/delete-dialog-video.png"
                --shot-image "${CMAKE_SOURCE_DIR}/evidence/2026-11-21-need356/delete-dialog-image.png")
        set_tests_properties(${_probe_name}_shots PROPERTIES LABELS "probe")
        set_tests_properties(${_probe_name}_shots PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    # --screenshot 变体：默认那条不带参数走的是「零开销不写文件」路径，光靠它证
    # 不了开关本身能落图。补一条带参的（落图留在构建目录，build/ 已 gitignore）。
    if(_probe_name STREQUAL "screenshot_probe")
        add_test(NAME ${_probe_name}_screenshot_switch
            COMMAND ${_probe_name}
                --screenshot "${CMAKE_CURRENT_BINARY_DIR}/probe-screenshot.png")
        set_tests_properties(${_probe_name}_screenshot_switch
            PROPERTIES LABELS "probe")
        set_tests_properties(${_probe_name}_screenshot_switch
            PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    # home 的短窗尺寸档（2026-10-03 final 批；设计最小窗 UAT3 D-R3-2 起为
    # 1000×640 逻辑（main.cpp:492-493 kMinWindowLogical*），两平台均不钳——
    # 本档 600 刻意**低于**一切真实下限（= 设计下限 640），作守护性深档；
    # 600 低于首页固定内容高，滚动条吸收溢出，保留「真实窗口 + 真实滚动管线」
    # 整跑。默认那条按 1200×1000 跑；组 K 的多档无头 compose 覆盖 845 合成/778
    # 深矮窗/640 设计/600 守护四档高度。
    if(_probe_name STREQUAL "home_probes")
        add_test(NAME ${_probe_name}_min_window
            COMMAND ${_probe_name} --size 1200x600)
        set_tests_properties(${_probe_name}_min_window
            PROPERTIES LABELS "probe")
        set_tests_properties(${_probe_name}_min_window
            PROPERTIES SKIP_RETURN_CODE 77)
    endif()
endforeach()

# ---- need:132 F-06：font_metrics_probe 随包字体接线 ----
# 三个随包字体拷到 exeDir/assets（resolveFontFilePath 第一候选，与上面图标字体
# 同款 cwd 无关纪律）；DEVDESK_PROBE_OS 供 JSON 文件名 <os> 段——由 CMake 给值，
# 源码不写平台宏。
if(TARGET font_metrics_probe)
    if(APPLE)
        set(_font_probe_os "macos")
    elseif(WIN32)
        set(_font_probe_os "windows")
    else()
        set(_font_probe_os "linux")
    endif()
    target_compile_definitions(font_metrics_probe
        PRIVATE DEVDESK_PROBE_OS="${_font_probe_os}")
    add_custom_command(TARGET font_metrics_probe POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:font_metrics_probe>/assets"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/assets/DevDeskSansSC-Regular.otf"
            "$<TARGET_FILE_DIR:font_metrics_probe>/assets/DevDeskSansSC-Regular.otf"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/assets/DevDeskSansSC-Bold.otf"
            "$<TARGET_FILE_DIR:font_metrics_probe>/assets/DevDeskSansSC-Bold.otf"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/assets/JetBrainsMono-Regular.ttf"
            "$<TARGET_FILE_DIR:font_metrics_probe>/assets/JetBrainsMono-Regular.ttf"
        COMMENT "Copying bundled fonts for font_metrics_probe"
        VERBATIM)
endif()

# ==================== 债-18：UI 自动化驱动入口（场景驱动 CLI）====================
# devdesk_ui_driver：tests/ui_driver/ 六组装件（底层 4 头零 probe_harness 依赖 +
# 编排 2 头）+ ui_driver_main.cpp。链接集 = module_toggle_sidebar_probe 同款
# 7 缝源（app 级组装：真 app::compose + 真 dispatchModuleToggle 链路可用，
# 理由见上方 probe 块注释）；PNG::PNG 同款硬保证（失败截图证据链不能静默消失）。
# ctest：三条正路径场景 LABELS "probe" + SKIP_RETURN_CODE 77（金丝雀复用）。
# 负路径演示场景不进回归（WILL_FAIL 无法区分退出码 1/2，见方案卡 §5 红绿总则）。
if(TARGET PNG::PNG)
    set(UIDRIVER_PNG_LINK PNG::PNG)
elseif(TARGET png_static)
    set(UIDRIVER_PNG_LINK png_static)
else()
    message(FATAL_ERROR
        "ui_driver 失败截图/落图需要 libpng：EUI-NEO 未导出 PNG::PNG / png_static target")
endif()
add_executable(devdesk_ui_driver
    ui_driver/ui_driver_main.cpp
    ${CMAKE_SOURCE_DIR}/src/module_toggle_bridge.cpp
    ${CMAKE_SOURCE_DIR}/src/mcp_service_bridge.cpp
    ${CMAKE_SOURCE_DIR}/src/toast_notice_bridge.cpp
    ${CMAKE_SOURCE_DIR}/src/quit_save_bridge.cpp
    ${CMAKE_SOURCE_DIR}/src/wallpaper_delete_bridge.cpp
    ${CMAKE_SOURCE_DIR}/src/app_sidebar.cpp
    ${CMAKE_SOURCE_DIR}/src/app_fluid.cpp
    ${CMAKE_SOURCE_DIR}/src/app_titlebar.cpp
    ${CMAKE_SOURCE_DIR}/src/app_assembly.cpp
    ${CMAKE_SOURCE_DIR}/src/app_logo_collapse.cpp
    ${CMAKE_SOURCE_DIR}/src/module_mcp/claude_mcp_config.cpp
    ${CMAKE_SOURCE_DIR}/src/module_mcp/zcode_mcp_config.cpp
    ${CMAKE_SOURCE_DIR}/src/module_mcp/omp_mcp_config.cpp
    ${CMAKE_SOURCE_DIR}/src/module_mcp/dsh_mcp_config.cpp
    "${CMAKE_SOURCE_DIR}/src/module_mcp/mcp_config_common.cpp"
    ${CMAKE_SOURCE_DIR}/src/module_mcp/mcp_page_module.cpp)
target_include_directories(devdesk_ui_driver PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_SOURCE_DIR}/src/module_claude_proxy
    ${CMAKE_SOURCE_DIR}/src/module_settings
    ${CMAKE_SOURCE_DIR}/src/module_wallpaper
)
target_link_libraries(devdesk_ui_driver PRIVATE
    devdesk_home_anim
    devdesk_module_home
    devdesk_module_markdown
    devdesk_module_notepad
    devdesk_module_git
    devdesk_module_todo
    devdesk_module_pool
    devdesk_agent
    devdesk_module_claude_proxy
    devdesk_module_settings
    devdesk_module_about
    devdesk_module_wallpaper
    devdesk_module_schedule
    devdesk_module_terminal
    ${UIDRIVER_PNG_LINK}
)
if(TARGET devdesk_terminal_bridge)
    target_link_libraries(devdesk_ui_driver PRIVATE devdesk_terminal_bridge)
endif()
devdesk_apply_warnings(devdesk_ui_driver)
if(MSVC)
    target_link_options(devdesk_ui_driver PRIVATE /SUBSYSTEM:CONSOLE)
elseif(MINGW)
    target_link_options(devdesk_ui_driver PRIVATE -mconsole)
endif()
if(WIN32)
    target_sources(devdesk_ui_driver PRIVATE "${CMAKE_BINARY_DIR}/devdesk_manifest.rc")
endif()
# 用法错（无 --script 且无 --dump-ids）必须真红：单独注册一条裸命令回归（无显示
# 环境下它不碰窗口，恒可跑，不需要 SKIP_RETURN_CODE）。
# headless 子集档（debt422）把它挂进 probe 标签族：CI 门禁只跑 ctest -L probe，
# 不挂标签这条恒可跑的驱动入口回归在 CI 永远不执行。SKIP_RETURN_CODE 必须同一行
# 一起给——scripts/check-probe-skip-gate.sh 对每个 probe 标签行做整行断言。
add_test(NAME ui_driver_usage_error COMMAND devdesk_ui_driver)
if("${DEVDESK_PROBE_SUBSET}" STREQUAL "headless")
    set_tests_properties(ui_driver_usage_error PROPERTIES WILL_FAIL TRUE LABELS "probe" SKIP_RETURN_CODE 77)
else()
    set_tests_properties(ui_driver_usage_error PROPERTIES WILL_FAIL TRUE)
endif()
# 正路径场景：真窗 + 临时数据根 + 真 app::compose（截图/dump 落 build/，gitignore）
# need242：terminal-input = 终端页输入注入（type 聚焦 / key 达 PTY / 拖选+复制）
# need394：mcp-claude-install = MCP 页头宿主安装区两钮在场 + 几何（入口已从
# 详情弹窗迁出，弹窗无安装行）。
#（驱动侧无 disabled 断言能力，「服务未运行 → 置灰 + 提示」由 test_mcp_page 的 doctest 钉）
# need290：claude-d1-seed-enable = 种子启用 claude_proxy → ClaudeService 装配正常（D1 回归）
# need302：todo-card-context-menu = click button:"right" 右键原语回归（todo 卡 ctx 菜单）。
# schedule-rule-once-chain = 定时一次性规则建→存→用户页签行卡。
# schedule-cron-edit-chain = cron 表达式建→存→行卡→编辑回显（need307 归因：翻倍
# 根因=预填默认值上追加注入文本，注入前须 Shortcut+A+Backspace 清场，非事件重复投递）。
# need325（manual-triage A-5/A-6）：schedule-resident-enable-chain = 常驻规则建→存→
# 行卡→编辑弹窗停用→「已停用」tag（C-13 tzId 缺陷回归哨）。
# need325（A-4）：todo-keyboard-move = Shortcut+↑/↓ 组合键移动选中卡（位置真锁）。
# headless 子集档（debt422）不注册这 15 条场景：每条都要真窗，CI runner 只能 77 跳过。
# bug#642：terminal-scroll-bottom = 长输出洪峰后视口贴底 + 滚轮双向可驱动（贴底承诺端到端）。
# bug#644②④：terminal-search-esc = 拖选后开搜索条（空查询选区带淡化）+ 键入命中 + Esc 收条。
if(NOT "${DEVDESK_PROBE_SUBSET}" STREQUAL "headless")
foreach(_ui_scene smoke-navigate todo-new-task settings-toggle todo-drag-move terminal-input
        mcp-claude-install claude-d1-seed-enable todo-card-context-menu
        schedule-rule-once-chain schedule-cron-edit-chain schedule-new-save
        schedule-resident-enable-chain todo-keyboard-move
        terminal-scroll-bottom terminal-search-esc sidebar-compact-footer)
    # schedule-new-save：bug#325 回归（保存按钮曾悬垂捕获宿主每帧栈上 FireContext →
    # 点击时 bad_alloc 崩溃）；断言保存成功后用户空态消失。
    add_test(NAME ui_driver_${_ui_scene}
        COMMAND devdesk_ui_driver
            --script "${CMAKE_CURRENT_SOURCE_DIR}/ui_driver/scenes/${_ui_scene}.json"
            --out-dir "${CMAKE_CURRENT_BINARY_DIR}/ui-drive-shots"
            --report-json "${CMAKE_CURRENT_BINARY_DIR}/ui-drive-shots/${_ui_scene}-report.json")
    set_tests_properties(ui_driver_${_ui_scene} PROPERTIES LABELS "probe")
    set_tests_properties(ui_driver_${_ui_scene} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
endif()

# agent_e2e_probe 是 live 型真窗探针：真调 LLM 网关端到端，单次 1~90s 波动
# （真网关延迟敏感），冷启动首跑可长挂——按 github_sync_live 先例挪出 probe
# 默认门禁（BUG-7 裁决，docs/plans/probe-residue-incident.md）。目标照编、
# SKIP_RETURN_CODE 77 登记不变；可执行仍可单独跑/带 live 标签跑。
if(TARGET agent_e2e_probe)
    set_tests_properties(agent_e2e_probe PROPERTIES LABELS "live")
endif()

# need356 B1/B2 两个真环境 probe 同样挪出 probe 默认门禁：它们**有真实副作用**——
# wallpaper_trash_macos_probe 往真实 ~/.Trash 写一个文件（RAII 会删，但不该让日常门禁去动
# 用户废纸篓），wallpaper_import_ledger_macos_probe 写真数据根下的 deleted-videos.sqlite
# （整库备份/还原，任何失败路径都可能残留）。目标照编、SKIP_RETURN_CODE 77 登记不变；
# 显式验收：cd build && ctest -L live -R wallpaper_trash_macos_probe。
# 两个文件名带 _macos_probe 后缀 → GLOB 循环里非 APPLE 平台直接不编不登记（同
# wallpaper_service_macos_probe 的平台门），故本段必须包在 APPLE 判断内，否则
# set_tests_properties 指向不存在的测试名会让 configure 报错。
if(APPLE)
    if(TARGET wallpaper_trash_macos_probe)
        set_tests_properties(wallpaper_trash_macos_probe PROPERTIES LABELS "live")
    endif()
    if(TARGET wallpaper_import_ledger_macos_probe)
        set_tests_properties(wallpaper_import_ledger_macos_probe PROPERTIES LABELS "live")
    endif()
endif()
endif()

# ==================== GitHub Sync 真机验收（**默认不构建**）====================
# tests/live/github_sync_live.cpp 驱动真同步引擎打真 GitHub API：真网络 +
# 真 PAT + 真远端仓，CI 与离线环境必红，所以**默认门禁之外**、LABELS "live"。
#
# **为什么它走开关门控的 CMake 目标**：本驱动要实例化
# SettingsModule（UI 模块），必须链 EUI-NEO 静态库 + macOS 系统框架 + freetype /
# png / md4c / zlib 一整套 vendored 依赖 —— 手敲链接是纯负债。改为**开关门控的
# CMake 目标**：默认 OFF → 默认构建 / CI / `ctest -L probe` 全都看不到它。
#
# 显式入口（两条等价）：
#     cmake -B build ... -DDEVDESK_BUILD_LIVE_TOOLS=ON && cmake --build build
#     bash scripts/run-ghsync-live.sh [scenario ...]
#     (cd build && ctest -L live)
option(DEVDESK_BUILD_LIVE_TOOLS
    "构建真机验收驱动（tests/live/；真网络 + 真凭据，默认 OFF）" OFF)
if(DEVDESK_BUILD_LIVE_TOOLS AND UNIX)  # 2026-11-05：保持 UNIX（github_sync_live 用 sys/wait.h，Windows 无此物）
    # **整体（目标 + ctest 条目）都在 if(UNIX) 里**，不只是 add_test：受编集合
    # 解析器按 if(WIN32)/if(UNIX) 划 Windows 编译面，块里有裸 add_executable 时
    # github_sync_live.cpp 被视作 Windows 必编 → CI Windows job 必红（驱动用
    # popen/sys/wait.h，Windows 无此物）。驱动是 macOS/Linux 真机验收工具，
    # Windows 侧没有「编译了但跑不了」的中间态。
    # module_toggle_bridge.cpp：settings 模块引用 app::toggle 桥符号
    # app_sidebar.cpp / app_assembly.cpp：同 module_toggle_sidebar_probe 的理由
    #（settings_module.cpp 的装配期符号在这些 TU 里）
    # mcp_page_module.cpp：同 probe——kModuleRegistry odr-use 其工厂地址，
    # 链接集里没有 devdesk_module_mcp
    add_executable(github_sync_live
        live/github_sync_live.cpp
        ${CMAKE_SOURCE_DIR}/src/module_toggle_bridge.cpp
        ${CMAKE_SOURCE_DIR}/src/mcp_service_bridge.cpp
        ${CMAKE_SOURCE_DIR}/src/toast_notice_bridge.cpp
        ${CMAKE_SOURCE_DIR}/src/quit_save_bridge.cpp
        ${CMAKE_SOURCE_DIR}/src/wallpaper_delete_bridge.cpp
        ${CMAKE_SOURCE_DIR}/src/app_sidebar.cpp
        ${CMAKE_SOURCE_DIR}/src/app_fluid.cpp
        ${CMAKE_SOURCE_DIR}/src/app_titlebar.cpp
        ${CMAKE_SOURCE_DIR}/src/app_assembly.cpp
        ${CMAKE_SOURCE_DIR}/src/app_logo_collapse.cpp
        ${CMAKE_SOURCE_DIR}/src/module_mcp/claude_mcp_config.cpp
        ${CMAKE_SOURCE_DIR}/src/module_mcp/zcode_mcp_config.cpp
        ${CMAKE_SOURCE_DIR}/src/module_mcp/omp_mcp_config.cpp
        ${CMAKE_SOURCE_DIR}/src/module_mcp/dsh_mcp_config.cpp
        "${CMAKE_SOURCE_DIR}/src/module_mcp/mcp_config_common.cpp"
        ${CMAKE_SOURCE_DIR}/src/module_mcp/mcp_page_module.cpp)
    target_include_directories(github_sync_live PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/tests
        ${CMAKE_SOURCE_DIR}/src/module_claude_proxy
        ${CMAKE_SOURCE_DIR}/src/module_settings
    )
    target_link_libraries(github_sync_live PRIVATE
        devdesk_module_home
        devdesk_module_markdown
        devdesk_module_todo
        devdesk_module_pool
        devdesk_module_schedule
        devdesk_module_mcp
        devdesk_agent
        devdesk_module_claude_proxy
        devdesk_module_settings
        devdesk_module_about
        devdesk_module_wallpaper
    )
    devdesk_apply_warnings(github_sync_live)

    add_test(NAME github_sync_live
        COMMAND bash "${CMAKE_SOURCE_DIR}/scripts/run-ghsync-live.sh"
            "${CMAKE_BINARY_DIR}")
    # LABELS 只有 live、没有 probe：默认门禁跑 `ctest -L probe`，看不到它。
    set_tests_properties(github_sync_live PROPERTIES LABELS "live")
endif()

# ==================== 智能体真机全场景验收（**默认不构建**）====================
# tests/live/agent_live.cpp 驱动进程内 AgentLoop + DirectLlmClient 用**当前激活
# profile 的真 key** 发真 LLM 请求跑场景矩阵 A-I —— 真网络 + 真凭据，CI 与离线
# 环境必红，同 github_sync_live 一类：live 目标默认不构建、不进任何门禁。
#
# **为什么整段包 DEVDESK_BUILD_LIVE_TOOLS && UNIX 双门**：目标链接 todo / markdown /
# claude_proxy / settings / agent 五个模块库，默认 OFF → 默认构建 / CI / Windows
# 受编集合全都看不到它（矩阵票审计教训：live 类目标不受门控会进 Windows 编译炸 CI）。
#
# 显式入口（两条等价）：
#     cmake -B build ... -DDEVDESK_BUILD_LIVE_TOOLS=ON && cmake --build build --target agent_live
#     bash scripts/run-agent-live.sh [scenario ...]
#     (cd build && ctest -L live)
if(DEVDESK_BUILD_LIVE_TOOLS)  # 2026-11-05：放开 Windows（agent_live 零平台宏，链接集与 probe 同构；原 AND UNIX 属矩阵审计保守门）
    # module_toggle_bridge.cpp：settings 模块引用 app::toggle 桥符号
    #（与 devdesk_tests 同款理由，见该目标注释）
    add_executable(agent_live
        live/agent_live.cpp
        ${CMAKE_SOURCE_DIR}/src/module_toggle_bridge.cpp
        ${CMAKE_SOURCE_DIR}/src/mcp_service_bridge.cpp
        ${CMAKE_SOURCE_DIR}/src/toast_notice_bridge.cpp)
    # module_claude_proxy / module_settings：claude_tools.h / app_tools.h 的同级头
    target_include_directories(agent_live PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/src/module_claude_proxy
        ${CMAKE_SOURCE_DIR}/src/module_settings)
    target_link_libraries(agent_live PRIVATE
        devdesk_module_todo
        devdesk_module_pool
        devdesk_module_markdown
        devdesk_module_claude_proxy
        devdesk_module_settings
        devdesk_agent)
    devdesk_apply_warnings(agent_live)

    add_test(NAME agent_live
        COMMAND bash "${CMAKE_SOURCE_DIR}/scripts/run-agent-live.sh"
            "${CMAKE_BINARY_DIR}")
    # LABELS 只有 live、没有 probe：默认门禁跑 `ctest -L probe`，看不到它。
    set_tests_properties(agent_live PROPERTIES LABELS "live")
endif()

# ==================== B4：MCP live 驱动（实连，默认不构建）====================
# 台账 B4-02 的**独立块，无 AND UNIX**：mcp_live.cpp 零平台宏、include 全
# "module_mcp/…" 前缀形态，Windows 受编集合必须纳入它（交叉编译守卫同验）。
# 显式入口：cmake -B build -DDEVDESK_BUILD_LIVE_TOOLS=ON && cmake --build build
#           --target mcp_live；build/tests/mcp_live --check | --serve
if(DEVDESK_BUILD_LIVE_TOOLS)
    # 只链 devdesk_module_mcp（core / platform 经其 PUBLIC 传递）；mcp_live.cpp
    # 不引用 app 层符号,bridge.cpp 只依赖 core——不拉 settings 等兄弟模块
    # toast_notice_bridge.cpp：同款镜像登记（devdesk_module_schedule 渠道层引用其符号）
    add_executable(mcp_live
        live/mcp_live.cpp
        ${CMAKE_SOURCE_DIR}/src/mcp_service_bridge.cpp
        ${CMAKE_SOURCE_DIR}/src/toast_notice_bridge.cpp)
    target_include_directories(mcp_live PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/tests)
    target_link_libraries(mcp_live PRIVATE devdesk_module_mcp)
    devdesk_apply_warnings(mcp_live)

    add_test(NAME mcp_live_check COMMAND mcp_live --check)
    # LABELS 只有 live、没有 probe：默认门禁跑 `ctest -L probe`，看不到它。
    set_tests_properties(mcp_live_check PROPERTIES LABELS "live")
endif()

# ==================== 网页终端 E2E（tests/e2e/；need#661 无加密版）====================
# web_terminal_e2e 是 Playwright 真产品首连（起 Debug 产品 → /api/status → SSE 明文 JSON
# → /api/input 回显 → /api/settings 往返 → 浏览器渲染 → 关流重连 → 杀进程重启）。它需要
# 真 GUI 会话 + node + npm 依赖，**不接进 ctest**（ctest 环境与 node_modules 均不保证）：
# 显式入口 = bash tests/e2e/run-e2e.sh；CI 走 ci.yml 的 Playwright 步（无 GUI 会话时脚本
# 打印 E2E_SKIP_NO_DISPLAY 退 0，不静默绿）。
# web_terminal_contract_probe 是零依赖自检，只钉生产头文件的协议常量（快照出厂态 /
# 补丁语义 / bindState 枚举序）——改协议未同步前端时先在这里红；挂 LABELS "e2e"，
# 默认门禁（ctest -L probe）看不到，与 live 工具同档不污染日常。
option(DEVDESK_BUILD_E2E
    "构建网页终端 E2E 自检（tests/e2e/；协议常量钉子，默认 OFF）" OFF)
if(DEVDESK_BUILD_E2E)
    add_executable(web_terminal_contract_probe e2e/web_terminal_contract_probe.cpp)
    target_include_directories(web_terminal_contract_probe PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(web_terminal_contract_probe PRIVATE devdesk_core)
    devdesk_apply_warnings(web_terminal_contract_probe)
    add_test(NAME web_terminal_contract_probe COMMAND web_terminal_contract_probe)
    set_tests_properties(web_terminal_contract_probe PROPERTIES LABELS "e2e")
endif()

# terminal_grid_geometry_probe.cpp：元素级几何断言（块/半块/框线/宽字/底色）。
# 上方 probes/*.cpp GLOB 已自动注册为 ctest 用例，不另加 add_test（避免重名）。
