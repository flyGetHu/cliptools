# cliptools — 项目协作

这是个人开发工作用的原生工具箱。高频路径是唤起、找到内容、处理或回贴、回到原应用。剪贴板、JSON 和密钥共用浮动面板，API 调试在独立窗口持续工作。密钥管理与 API 用例准备使用不同的 MCP 服务。优先保住键盘操作、原有草稿和返回位置。评估新工具时先判断能否复用当前选中内容，避免每个动作都占一个常驻入口。

本文件补充全局协作规则。主工作树保留在主线，开发先查 `git worktree list` 和 `git status -sb`，复用本任务独立 worktree。只评审时记录发现，不顺带改行为。提交、推送、安装、发版和对外发送按已有授权分别处理。

## 一份源码，两端交付

- 在 Mac 开发，将公共改动和需要的两端适配放在同一任务分支。Windows 由使用者在另一台电脑验收同一提交或同一份源码快照。Windows 发现的问题回到原分支修复，不长期维护两份工具代码。版本号相同不足以认定源码相同。
- 共用 Blood 0.0.21、`package.lock` 锁定的 `ui` / `ui.app` / `ui.desktop`、业务逻辑、界面、存储契约和用例。gRPC 助手共用 `platform/grpc`。保持原生应用形态，不引入 Node、WebView 或运行时插件依赖。
- [main.blood](main.blood) 提供 `cliptools.Platform`。[platform.blood](platform.blood) 是共享 `ct_*` 接口及缓冲区包装。[package.blood](package.blood) 按目标链接 `platform/mac/*.m` 或 `platform/win/*.c`。系统句柄、输入法、系统剪贴板、原生编辑器、窗口、网络和密钥服务留在适配层。改接口同时核对两个实现、链接清单、返回值和失败语义。
- 同一操作在两端应有相同结果。键名、系统默认热键、权限、数据路径和凭据保护按当地系统处理。面板主修饰键为 Mac ⌘、Windows Ctrl。Mac 全局录制区分 Control 与 Command，API 切换标签保留 Control+Tab。不要在业务层逐页复制平台分支。

## 修改入口

| 任务 | 从哪里开始 | 必须保留 |
| --- | --- | --- |
| 新增工具或入口 | [接入与验收经验](docs/playbook/desktop.md)、[项目 Skill](.agents/skills/cliptools-cross-platform/SKILL.md) | 分清当前条目动作、面板工具、独立工作区。工具标识与排序分开，现有主键 1/2/3、设置和退出语义不变 |
| 状态与绘制 | `ui/state.blood`、`ui/update.blood`、`ui/navigation.blood`、`ui/draw*.blood` | 绘制只读，更新记录意图。`ui/run.blood` 调度副作用与生命周期。`ui/widgets.blood` 统一主题和控件，`ui/icons.blood` 提供图标 |
| 焦点与编辑 | `ui/editors.blood`、`ui/draw_help.blood`、两端原生编辑器 | 编辑器和焦点绑定依赖控件路径。改布局同步核对滚动、覆盖层、输入法、撤销和 Esc 分层返回，提示与实际动作一致 |
| 剪贴板 | `clipboard.blood`、`store.blood`、`ui/history_effects.blood`、`ui/clip_tools.blood` | 可见行按高度计算，选中项、滚轮、翻页与数字槽位共用同一视口。临时打开 JSON 后能返回原草稿，从历史导入 cURL 只准备请求 |
| API 与草稿 | `json/`、`http/`、`drafts.blood`、`ui/draft_effects.blood`、`ui/work*.blood`、`mcp/` | 导入、预览和看响应均不发请求。保留显式发送、请求取消、写锁、版本冲突检查、原子写入和失败恢复。MCP 与窗口用同一数据目录和程序 |
| 窗口与打包 | `ui/run.blood`、`platform/`、`installer/` | 同一数据目录各复用一个主实例和一个 API 窗口。失焦收起面板，API 窗口独立。保留 `sh.on_close(.QuitApp)`，Windows 保留 GUI 子系统、`mainCRTStartup`、升级关闭与退出保存 |

## 用户 Skill 的维护与同步

- [密钥库](skills/cliptools-vault/SKILL.md)和[接口用例](skills/cliptools-http/SKILL.md)随项目维护。修改 `--vault-mcp`、`run`、`env` 或 `--mcp` 契约时核对对应 Skill、示例和桌面文案。仓库内的 `cliptools-cross-platform` 只供开发，不发布到全局。
- 改过这两份 Skill 的正文或 `agents/openai.yaml` 后，先用合成数据或现有用例验证受影响路径。随后在当前任务工作树执行 `python3 scripts/sync_skills.py` 和 `python3 scripts/sync_skills.py --check`，完成本机 Codex 全局同步再交付。用户明确只要草案或限定隔离目录时遵从该范围。Windows 可用 `py -3`。
- 只从项目源文件同步。全局副本有独立修改时先比对并保留，避免覆盖。项目 Skill 的更新不包含注册 MCP、授予令牌、导入密钥或发送请求。同步工具改动用 `python3 tests/skills/test_sync.py` 在临时目录回归。

## 数据边界

- 开发与测试用独立 `CLIPTOOLS_DATA_DIR`、合成样本和本机回环服务。该变量只隔离应用文件，系统剪贴板、全局快捷键、登录项和系统权限仍有真实影响。不要从日常实例取样。真实回贴需明确目标和覆盖范围。
- 两端都要跳过 `Clipboard Viewer Ignore`、`ExcludeClipboardContentFromMonitorProcessing`、`org.nspasteboard.ConcealedType`、`dyn.com.todesk.owner` 和 `CanIncludeInClipboardHistory=0`。暂停期间不补录。回贴前核对目标和剪贴板版本，失效时停止。
- 个人密钥库参见[项目接入手册](docs/playbook/vault.md)。只同步 KDBX 主文件。目录映射和授权留在本机，密钥 MCP 的读取权限不授予 API 用例服务。
- API 项目库、环境、HTTP 历史与草稿沿用钥匙串或 DPAPI 保护。读取或解密失败保留原文件。剪贴板历史、JSON 草稿和导出文件可能为明文。源码包不带个人数据，日志、截图和测试证据不含真实正文、地址、窗口标题或凭据。

## 验收与交接

- [README](README.md) 维护环境、命令和代码索引。[双端验收](docs/playbook/desktop.md#双端验收) 维护隔离方法、Windows 步骤与复测点。只改文档时检查事实、链接和受影响的工具，无需打包应用。
- 按改动选择用例。共享逻辑跑 `blood check`、`blood test`、`blood lint`。Mac 的 `tests/macos/run.sh` 已包含这三项。UI 或原生交互另从项目入口验实际窗口，覆盖受影响的尺寸、状态和返回路径。保留必要的脱敏证据。
- 交付分别写清源码标识、两端通过、失败和未验项。静态接口检查、模拟布局、历史版本实测各自注明范围。Windows 未跑时列真机步骤，不能用 Mac 通过代签。

[规则变更记录](docs/rules/RULES_CHANGELOG.md)

最近审查:2026-12-26
