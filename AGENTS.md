# cliptools — 项目入职文档

Windows 效率工具箱，Blood 0.0.21 + `pkg/ui` 原生桌面窗口，单个原生可执行文件交付：全局快捷键唤起轻量面板、失焦即走，内置剪贴板历史、JSON 格式化与 HTTP 调试。macOS 平台适配层尚未实现（当前仅 Windows 10/11 可构建运行）。

## 技术栈与约束

- 语言与 UI：Blood 0.0.21、官方包 `ui` / `ui.app` / `ui.desktop`（版本与内容由 `package.lock` 锁定）。
- 系统能力：`platform/win/win_clipboard.c` 与 `win_http.c` 通过 Blood FFI（`ct_*` 符号，`package.blood` 的 `windows: Link`）调用 Win32 / WIC / WinHTTP；Blood 侧统一经 `platform_win.blood` 的 `extern service Win` 包装。
- 平台：Windows 10/11；Linux 不支持；macOS 待补平台层（需实现同一组 `ct_*` 接口）。
- 无 Node / WebView / 插件运行时；所有功能编译进同一二进制。
- 默认数据目录：`%APPDATA%\com.flygethu.cliptools`；开发/测试用环境变量 `CLIPTOOLS_DATA_DIR` 指定隔离目录，避免改动真实用户数据。
  - `settings.json`：快捷键与 `clipboardPasteGesture`；只使用当前格式，不迁移旧字段。
  - `history.json` + `blobs/`：剪贴板历史（原子写入）；不读取旧 `cliptools.db`。
  - `http_history.json`：HTTP 请求历史与收藏（未收藏最多 100 条，原子写入）。
  - `http_draft.json` / `json_draft.json`：HTTP 与 JSON 草稿；短暂空闲后、收起面板或退出时写入。
- 隐私约定必须保留：跳过 `Clipboard Viewer Ignore`、`ExcludeClipboardContentFromMonitorProcessing`、`org.nspasteboard.ConcealedType`、`CanIncludeInClipboardHistory=0` 的剪贴板内容。

## 精确命令（仓库根目录）

| 动作 | 命令 |
|------|------|
| 类型与所有权检查 | `blood check` |
| 单元测试 | `blood test` |
| Lint | `blood lint`（当前退出码 0） |
| 构建可执行文件 | `blood build cliptools.main -o ./build/cliptools.exe` |
| 运行 | `./build/cliptools.exe` |

首次编辑前可查 `blood guide language` / `blood guide std` / `blood guide ui`；依赖包已锁定，不要随意升级或新增依赖。

## 架构边界

1. **界面与状态**：`ui/state.blood` 定义 `State` / `Msg` 与纯状态转换；`ui/update.blood` 只处理消息并记录副作用意图；`ui/draw*.blood` 只读 `State` 绘制；所有 OS 副作用集中在 `ui/run.blood` 的 `side_effects` 与主循环，便于用单元测试覆盖纯逻辑。
2. **系统能力**：只放在 `platform/win/*.c` 与 `platform_win.blood`；UI/核心模块不直接写 FFI 指针或系统结构体。
3. **存储**：`store.blood` 负责 `history.json` + `blobs/` 的读写、去重、分类、搜索预览与清理；`http/store.blood` 负责 HTTP 历史/收藏与请求 JSON 编解码；`drafts.blood` 负责 JSON/HTTP 草稿；`clipboard.blood` 负责剪贴板内容捕获/按类型回写；`settings.blood` 负责当前格式设置解析与原子保存。所有文件只使用当前格式，不做旧数据迁移。
4. **业务逻辑**：JSON 在 `json/`，cURL 与 HTTP 校验/结果解析在 `http/`，快捷键解析与冲突检查在 `hotkeys.blood`；这些模块应为纯函数并配 `*_tests.blood`。
5. **线程与生命周期**：HTTP 请求在 C 侧独立线程执行，UI 定时轮询状态；剪贴板由主循环定时轮询序列号；面板失焦隐藏、粘贴时序、打开前记录前台窗口及收起/粘贴后恢复焦点在 `run.blood` 中维护；剪贴板长列表使用 `CLIP_WINDOW = 8` 的分页窗口并自动跟随选中项；同一数据目录通过 C 侧命名互斥量/事件保持单实例并在重复启动时唤醒已有窗口；快捷键提示和 `Ctrl+1/2/3`/`Ctrl+,` 绑定在 `draw*.blood` 中维护。
6. **约束**：面板窗口形态（无边框浮动面板、失焦隐藏、顶部工具栏）集中在 `ui/run.blood` 的 `shell` 窗口声明与 C 平台函数，不散落各视图。修改 JSON/HTTP 纯逻辑时同步运行 `blood test`；修改 UI 或系统交互后需实际启动窗口验证受影响流程并记录结果。

## 文件索引

| 路径 | 职责 |
|------|------|
| `main.blood` | 入口，provide 服务后调用 `cliptools.ui.run` |
| `types.blood` | `EntryKind` / `ClipboardEntry` / `NewEntry` / HTML→文本 / xxHash64 |
| `store.blood` | 历史存储与分页/搜索/收藏/清理 |
| `clipboard.blood` | 剪贴板捕获与回写 |
| `settings.blood` | 设置解析/保存（当前格式） |
| `drafts.blood` | JSON/HTTP 草稿读写 |
| `hotkeys.blood` | 快捷键解析、冲突检测、虚拟键与 `ui.Mods` 映射 |
| `platform_win.blood` + `platform/win/*.c` | Windows FFI 边界与实现 |
| `json/` | 无损 JSON、过滤、转义、TypeScript 类型 |
| `http/` | 请求模型、cURL 导入导出、请求构建、响应解析、历史/收藏存储 |
| `ui/` | 原生面板状态/更新/绘制/主循环 |
| `*_tests.blood` | 单元测试（`blood test`，当前 59 个） |
