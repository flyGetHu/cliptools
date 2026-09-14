# cliptools — 项目入职文档

跨平台(Windows / macOS)桌面效率工具,类 uTools 形态:全局快捷键唤起轻量面板、失焦即走。**一期只做剪贴板历史管理**;插件体系为远期方向,不提前实现。

选型过程、架构决策记录、一期验收清单(10 条)全部在 [docs/design/feasibility-and-tech-selection.md](docs/design/feasibility-and-tech-selection.md),动手前先读它。

## 技术栈(已锁定,2026-09-14)

- 外壳:Tauri 2(Rust 核心)+ Vue 3 + TypeScript + Vite
- 规划依赖(**实现对应功能时再引入,不提前加**):
  - `clipboard-rs` — 剪贴板富格式读写(HTML/RTF/文件列表);注意 arboard 只有纯文本+图片,不可替代
  - `tauri-plugin-global-shortcut` — 全局快捷键
  - `enigo` — 模拟按键,粘贴回原应用
  - `rusqlite` — SQLite 存储(图片等 blob 落文件目录,库里存路径)
  - `tauri-plugin-autostart` / `tauri-plugin-updater` — 自启 / 自动更新
  - 前端:Pinia(状态)+ Naive UI(组件,引入时一并装)
- 平台:Windows 10/11 + macOS 13+;**Linux 不支持**(选型时明确排除,不做平台分支妥协)
- 分发:一期先发 Windows;macOS 无 Apple Developer 账号,开发期未签名包自测(本机 `xattr -cr` 放行),对外发 mac 版前再购账号

## 精确命令(仓库根目录)

| 动作 | 命令 |
|------|------|
| 安装依赖 | `pnpm install` |
| 开发运行 | `pnpm tauri dev` |
| 前端类型检查 + 构建 | `pnpm build`(含 `vue-tsc --noEmit`) |
| Rust 编译检查 | `cd src-tauri && cargo check` |
| Rust lint / 格式 | `cd src-tauri && cargo clippy` / `cargo fmt` |
| 打包 | `pnpm tauri build` |

包管理器一律 pnpm,不用 npm/yarn 装依赖。

## 架构边界(必读)

1. **系统能力只在 src-tauri**:剪贴板、快捷键、窗口控制、存储、按键模拟全部实现在 Rust command;前端不引 JS 侧替代库。
2. 前端调用 Tauri 一律封装在 `src/api/`,组件不直接 `invoke`——这是未来插件沙箱(command 白名单)的基础。
3. IPC 走显式 command + event,权限按最小化原则声明在 `src-tauri/capabilities/`。
4. 面板窗口形态(无边框、失焦隐藏、不进任务栏/Dock、macOS 所有工作区可见)的配置集中在 `tauri.conf.json` + 窗口管理模块,不在各处散落设置。

## 一期模块规划(src-tauri/src/)

`watcher`(剪贴板监听)/ `hotkey` / `panel`(窗口管理)/ `store`(SQLite + blob)/ `paste_back`(enigo 时序)/ `settings`。实现功能时按此建模块。

已知关键坑(详细分析见 design 文档 §2、§4):粘贴回贴的焦点时序;macOS 需辅助功能授权引导;密码管理器隐私约定(ConcealedType / Clipboard Viewer Ignore)一期必须实现。

## 按需深入

**项目规范(docs/rules/)**

| 文件 | 主题 |
|------|------|
| [docs/rules/development.md](docs/rules/development.md) | 开发工作流:验证阶梯、提交约定、代码边界 |

**业务经验与踩坑(docs/playbook/)**

| 文件 | 主题 |
|------|------|
| (暂无,踩坑后按全局规范九章事件沉淀) | |

最近审查:2026-09-14
