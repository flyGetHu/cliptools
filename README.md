# cliptools

跨平台(Windows / macOS)桌面效率工具,类 uTools 形态:全局快捷键唤起、失焦即走。一期实现剪贴板历史管理(监听、搜索、粘贴回原应用)。

技术栈:Tauri 2 + Rust + Vue 3 + TypeScript。选型过程与架构决策记录见 [docs/design/feasibility-and-tech-selection.md](docs/design/feasibility-and-tech-selection.md)。

## 快速开始

```bash
pnpm install
pnpm tauri dev
```

## 常用命令

| 动作 | 命令 |
|------|------|
| 开发运行 | `pnpm tauri dev` |
| 前端类型检查 + 构建 | `pnpm build` |
| Rust 编译检查 | `cd src-tauri && cargo check` |
| 打包 | `pnpm tauri build` |

## IDE

VS Code + Vue - Official + Tauri + rust-analyzer。
