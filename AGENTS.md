# cliptools — 项目协作

这是个人开发工作用的原生工具箱。高频路径是唤起、找到内容、处理或回贴、回到原应用。剪贴板、JSON 和密钥共用浮动面板，API 调试在独立窗口持续工作。密钥管理与 API 用例准备使用不同的 MCP 服务。优先保住键盘操作、原有草稿和返回位置。评估新工具时先判断能否复用当前选中内容，避免每个动作都占一个常驻入口。

本文件补充全局协作规则。主工作树保留在主线，开发先查 `git worktree list` 和 `git status -sb`，复用本任务独立 worktree。只评审时记录发现，不顺带改行为。提交、推送、安装、发版和对外发送按已有授权分别处理。

## 一份源码，三端验收

- 公共改动、原生适配与测试放在同一任务分支。macOS、Windows 提供完整工具箱，Linux 提供 API 工作区与用例 MCP。跨机使用同一提交或同一份源码快照，在原分支修复各端问题。版本号相同不足以认定源码相同。以[能力与验收表](docs/playbook/desktop.md#三端验收)确定适用范围。
- 共用 Blood 0.0.21、`package.lock` 锁定的 `ui` / `ui.app` / `ui.desktop`、业务逻辑、界面、存储契约和用例。gRPC 助手共用 `platform/grpc`。保持原生应用形态，不引入 Node、WebView 或运行时插件依赖。
- [main.blood](main.blood) 提供 `cliptools.Platform`。[platform.blood](platform.blood) 是共享 `ct_*` 接口及缓冲区包装。[package.blood](package.blood) 按目标链接 `platform/mac/*.m`、`platform/win/*.c` 或 `platform/linux/*.c`。系统句柄、输入法、系统剪贴板、原生编辑器、窗口、网络和密钥服务留在适配层。改接口同时核对三端定义、链接清单、返回值和失败语义。未支持的服务应明确拒绝调用。
- 共享能力在三端应有相同结果。键名、系统默认热键、权限、数据路径和凭据保护按当地系统处理。主修饰键为 Mac ⌘、Windows 和 Linux Ctrl。Mac 全局录制区分 Control 与 Command，API 切换标签保留 Control+Tab。不要在业务层逐页复制平台分支。

## 修改入口

| 任务 | 从哪里开始 | 必须保留 |
| --- | --- | --- |
| 新增工具或入口 | [接入与验收经验](docs/playbook/desktop.md)、[项目 Skill](.agents/skills/cliptools-cross-platform/SKILL.md) | 分清当前条目动作、面板工具、独立工作区。工具标识与排序分开，现有主键 1/2/3、设置和退出语义不变 |
| 状态与绘制 | `ui/state.blood`、`ui/update.blood`、`ui/navigation.blood`、`ui/draw*.blood` | 绘制只读，更新记录意图。`ui/run.blood` 调度副作用与生命周期。`ui/widgets.blood` 统一主题和控件，`ui/icons.blood` 提供图标 |
| 焦点与编辑 | `ui/editors.blood`、`ui/draw_help.blood`、三端原生编辑器 | 编辑器和焦点绑定依赖控件路径。改布局同步核对滚动、覆盖层、输入法、撤销和 Esc 分层返回，提示与实际动作一致 |
| 剪贴板 | `clipboard.blood`、`store.blood`、`ui/history_effects.blood`、`ui/clip_tools.blood` | 可见行按高度计算，选中项、滚轮、翻页与数字槽位共用同一视口。临时打开 JSON 后能返回原草稿，从历史导入 cURL 只准备请求 |
| API 与草稿 | `json/`、`http/`、`drafts.blood`、`ui/draft_effects.blood`、`ui/work*.blood`、`mcp/` | 导入、预览和看响应均不发请求。保留显式发送、请求取消、写锁、版本冲突检查、原子写入和失败恢复。MCP 与窗口用同一数据目录和程序 |
| 窗口与打包 | `ui/run.blood`、`platform/`、`installer/` | 完整工具箱的同一数据目录各复用一个主实例和一个 API 窗口。Linux 只启动 API 窗口。失焦收起面板，API 窗口独立。保留 `sh.on_close(.QuitApp)`，Windows 保留 GUI 子系统、`mainCRTStartup`、升级关闭与退出保存 |

## 用户 Skill 的维护与同步

- [密钥库](skills/cliptools-vault/SKILL.md)和[接口用例](skills/cliptools-http/SKILL.md)随项目维护。修改 `--vault-mcp`、`run`、`env` 或 `--mcp` 契约时核对对应 Skill、示例和桌面文案。仓库内的 `cliptools-cross-platform` 只供开发，不发布到全局。
- 改过这两份 Skill 的正文或 `agents/openai.yaml` 后，先用合成数据或现有用例验证受影响路径。随后在当前任务工作树执行 `python3 scripts/sync_skills.py` 和 `python3 scripts/sync_skills.py --check`，完成本机 Codex 全局同步再交付。用户明确只要草案或限定隔离目录时遵从该范围。Windows 可用 `py -3`。
- 只从项目源文件同步。全局副本有独立修改时先比对并保留，避免覆盖。项目 Skill 的更新不包含注册 MCP、授予令牌、导入密钥或发送请求。同步工具改动用 `python3 tests/skills/test_sync.py` 在临时目录回归。

## 数据边界

- 开发与测试用独立 `CLIPTOOLS_DATA_DIR`、合成样本和本机回环服务。Linux 还要隔离 `XDG_CONFIG_HOME`、`XDG_DATA_HOME`，包括单跑 Blood 测试时。环境变量只隔离应用文件，系统剪贴板、全局快捷键、登录项和系统权限仍有真实影响。不要从日常实例取样。真实回贴需明确目标和覆盖范围。
- Mac 和 Windows 的采集都要跳过 `Clipboard Viewer Ignore`、`ExcludeClipboardContentFromMonitorProcessing`、`org.nspasteboard.ConcealedType`、`dyn.com.todesk.owner` 和 `CanIncludeInClipboardHistory=0`。已有设置不可读时暂停采集，修复后不补录。回贴前核对目标和剪贴板版本，失效时停止。
- 个人密钥库参见[项目接入手册](docs/playbook/vault.md)。只同步 KDBX 主文件。目录映射和授权留在本机，密钥 MCP 的读取权限不授予 API 用例服务。
- API 项目库、环境、HTTP 历史与草稿分别使用 Mac 钥匙串、Windows DPAPI、Linux 账户文件密钥保护。读取或解密失败保留原文件。剪贴板历史、JSON 草稿和导出文件可能为明文。源码包不带个人数据，日志、截图和测试证据不含真实正文、地址、窗口标题或凭据。
- 持久化格式变更写清可读版本、允许的旧格式和升级时机。分别验证保护层与业务版本，拒绝会丢字段的写回。故障测试要检查主文件、`pending/` 和重启结果。普通退出前读完原生编辑器输入，仅在最新草稿可恢复或用户明确放弃后退出。

## 验收与交接

- [README](README.md) 维护依赖、启动命令和代码索引。[三端验收](docs/playbook/desktop.md#三端验收) 维护能力范围、隔离方法、命令和人工复测。纯文档改动检查事实、链接及受影响的工具。
- 在源码根目录运行 `python3 scripts/verify.py`（Windows 用 `py -3 scripts/verify.py`）。共享改动可加 `--shared`。平台、构建或 UI 改动运行对应系统的完整入口，另验实际窗口的尺寸、键鼠、输入法、焦点与返回。Linux 桌面使用 `scripts/linux.py` 的 GTK 路径。
- 参见[构建与分发](docs/playbook/build.md)。日常构建和打包只读版本。改版本须单独执行。复用前核对源码、工具链与产物。构建链路变更覆盖失败后旧程序、助手、符号和清单仍一致的场景。
- 修复缺陷保留最小回归用例。交付写清源码标识、三端分别通过、失败、未验或不适用的内容。静态接口、模拟布局、交叉编译、历史版本结果和本次真机实测分列。缺少真机时给出目标系统可复现的步骤与预期。

[规则变更记录](docs/rules/RULES_CHANGELOG.md)

最近审查 2026-12-27
