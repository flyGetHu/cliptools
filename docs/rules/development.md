---
topic: 开发工作流(验证阶梯、提交约定、代码边界)
status: active
last_reviewed: 2026-09-14
review_interval: 4w
---

# 开发工作流

## 验证阶梯(每轮改动后按序执行)

1. 前端:`pnpm build`(vue-tsc 类型检查 + vite 构建,一条命令全覆盖)
2. Rust:`cargo check` → `cargo clippy` → `cargo fmt`
3. 联调:`pnpm tauri dev`
4. 涉及窗口/交互/UI:必须截图自查(全局规范六)

## 提交约定

- Conventional Commits:`feat|fix|docs|refactor|chore|test: 描述`(描述可中文)
- 一次提交一件事;前端与 Rust 的同一功能联动改动可同一提交
- 分支:main 为主干,功能开发短分支合入

## 代码边界

- 系统能力(剪贴板/快捷键/窗口/存储/按键模拟)只写在 `src-tauri`,不在前端引替代库
- 前端调用 Tauri 统一封装在 `src/api/`,组件不直接 `invoke`
- Rust command 层保持薄:参数校验 + 转调服务模块;业务逻辑不写在 command 函数里
- 引入新依赖前先查现有 Cargo.toml / package.json 与本文件"技术栈规划",避免功能重复的库
- 前端组件、Rust 模块均以一期模块规划(AGENTS.md)归位,不确定归属时先问
