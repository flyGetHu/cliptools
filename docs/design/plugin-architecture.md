# 内置第一方插件架构

> 更新：2026-09-16。用户已明确并授权收敛范围：多个第一方插件，同仓开发、随应用发布、打开即用、各自快捷键直达。
> 本文替代 2026-09-15 的第三方插件平台规划；技术选型仍沿用 [一期选型](feasibility-and-tech-selection.md)。

## 1. 产品范围

- cliptools 是内置效率工具箱，当前包含剪贴板历史、JSON 格式化和 HTTP 调试。
- 插件全部由项目维护者编写；用户无需安装、下载或审批插件权限。
- 每个功能有独立的全局快捷键，可在「功能快捷键」设置页修改。
- 功能列表和托盘菜单提供不依赖快捷键的入口。
- 当前不提供第三方目录加载、Git 安装、插件市场、公开 SDK、插件独立更新或权限审批流程。
- 新功能按第一方模块加入仓库并随主程序发版。未来若开放第三方，需重新设计信任与分发模型，不能直接开启目录扫描。届时的已知改造面：registry 增加外部装载来源与完整性校验、`plugin_api` 增加用户可见的权限审批、剪贴板既有直连 command（`commands.rs`）收口进鉴权层、资源协议与插件 KV 的隔离强度重新评估。

默认快捷键：

| 功能 | 默认组合 | 说明 |
|---|---|---|
| 剪贴板历史 | Alt + Space | 兼容已有单快捷键设置 |
| JSON 格式化 | Ctrl + Alt + J | 格式化、压缩、校验、复制 |
| HTTP 调试 | Ctrl + Alt + H | cURL 导入、请求、响应、历史与收藏 |

快捷键已被其他应用占用时，设置页显示具体失败原因，功能列表和托盘仍可进入。

## 2. 模块职责

- `plugins/builtin.json`：唯一内置清单，记录插件 id、仓库目录与默认快捷键；编译进 Rust，同时供构建脚本使用。
- `plugins/<功能>/`：第一方 UI、描述文件和局部 `src/api/` 封装。当前统一 Vue + TypeScript。
- `src/`：宿主功能选择、当前功能搜索栏、全局设置；不承载插件业务 UI。
- `src-tauri/src/plugin/registry.rs`：只加载清单中的目录，核对 id 和入口；额外放入的目录不加载。
- `plugin/manifest.rs`：plugin.json 解析与权限常量定义。
- `plugin/api.rs`：`plugin_api` 单入口，按「调用方 webview label → 插件 → manifest 权限声明」逐级校验后分发系统能力；Tauri ACL 对 local origin 的自有 command 不设防，插件权限由该层业务鉴权兜底。
- `plugin/runtime.rs`：统一激活入口和唯一当前插件状态。快捷键、托盘与前端调用共享该入口；异步串行处理，防止快速切换交错。
- `plugin/container.rs`、`protocol.rs`：child webview 的创建、显隐、尺寸与资源定位。
- `hotkey.rs`、`settings.rs`：逐插件注册、录制、冲突处理、持久化与旧设置迁移。
- `panel.rs`：窗口显示与焦点；`paste_back.rs`：回贴时序。
- 剪贴板监听与 SQLite 业务继续使用 Rust 的 `watcher/store/commands`；JSON 格式化业务在 `json_tool.rs`，HTTP 请求业务在 `http_tool.rs`。第一方插件允许拥有 Rust 业务模块，无需将业务存储迁到前端 KV。

### 2.1 Tauri 实现约束（维护必读）

以下保留自 2026-09-15 的实测记录：

1. child webview 依赖 Tauri 的 `unstable` feature。
2. URL 必须为 `plugin://localhost/<插件id>/<路径>`。Windows 映射为 `http://plugin.localhost/<id>/…`；host 使用插件 id 会被判 Remote origin，导致 capability 不匹配。
3. webview label 不允许点号，id 中的 `.` 映射为 `/`，如 `plugin:com/cliptools/clipboard`。
4. 涉及创建、显示或隐藏 webview 的 command 必须 async；在主线程同步 `add_child` 会死锁。
5. `add_child` 后使用 `get_window("main")`，不能依赖 `get_webview_window("main")`。
6. 插件 id 与目录名分离，资源定位经过注册表。协议保留路径越界校验。
7. 当前第一方模型不是第三方安全沙箱；自有 command 对 local origin 的原有行为不能作为不可信代码隔离保证。
8. dev 与安装版默认共用 appdata，不并行启动，避免同时写 SQLite。
9. 宿主顶部固定占 64 个逻辑像素；调整布局时同步修改容器顶部位置。窗口缩放时更新 child webview 尺寸。
10. Windows 下 child webview 获得键盘焦点会让 Tao 的 `is_focused` 返回 false。失焦隐藏使用系统前台窗口及其 owner 判断整个面板，不能只检查该标记；短暂失焦延迟后复查。

## 3. 激活与生命周期

- 隐藏时按某功能快捷键：显示该功能。
- 显示其他功能时按目标快捷键：直接切换，不先隐藏整个面板。
- 显示同一功能时再次按快捷键：隐藏面板。
- 功能选择和托盘菜单始终打开目标功能。
- Esc 隐藏；从设置返回恢复此前功能及其搜索词。
- 窗口重新获得焦点不改变当前插件，不清除 JSON 编辑内容。
- 导航与动作按键只发给当前激活插件，并校验事件的目标 id，防止切换后旧输入误操作新页面。
- 插件监听使用 `getCurrentWebview().listen` 绑定自己的 webview。Tauri 的全局 `listen` 默认目标为 `Any`，即使宿主 `emit_to` 指定页面也会收到其他插件的定向事件；不能用它订阅插件生命周期或动作键。
- 首次打开才创建插件页面；已创建页面在切换时隐藏并保留，退出应用时释放。当前不实现三级生命周期和闲置回收。
- 激活发送 `plugin://enter`，搜索输入单独发送 `plugin://query`；切换、隐藏或进入设置时发送 `plugin://leave`。插件收到 leave 后暂停定时器、取消待执行查询与弹层，收到 enter 后恢复并刷新；草稿不销毁。剪贴板后台采集独立运行。
- 隐藏一律经过 runtime → panel，确保停用通知与窗口状态一致；宿主 Esc 转发给当前插件，先处理插件弹层，再隐藏面板。插件调用 `panel.focus` 可将原生键盘焦点转入自己的 webview。
- 插件注册完事件监听后调用 `plugin_ready`；宿主重发当前进入载荷，避免冷启动事件早于监听注册。
- 默认入口明确为剪贴板，与是否存在后台任务无关。剪贴板后台采集不依赖页面存活。

## 4. 描述文件与能力调用

`plugin.json` 记录 id、名称、版本、入口、描述、可选搜索提示与能力声明。可选 `iconText` 用于宿主工具栏的文字图标。描述用于宿主工具栏；有 searchPlaceholder 的功能使用宿主搜索框，否则使用插件自己的编辑区。

插件内的 Tauri 调用封装于各自 `src/api/`；生命周期桥接（ready/enter/leave/query/key）由各插件自行封装，重复不足二十行，暂不抽公共前端包，待插件增多、封装开始漂移再收拢。系统能力继续由 Rust 实现。现有 `plugin_api` 的能力声明校验与资源路径限制保留作为内部约束；不增加用户审批页面。剪贴板既有业务命令继续复用。

插件 KV 由 `plugin/storage.rs` 管理：同插件的读改写串行化，临时文件写入并同步成功后替换正式文件，失败保留原数据。该锁约束单个应用进程，仍不可让开发版与安装版同时使用同一数据目录。

剪贴板列表使用 `history_page`，在数据库中按分类和 Unicode 小写文本匹配，再分页返回预览、总数与收藏数。收藏没有列表总量上限；长正文预览定位到搜索命中附近，全文仍通过详情或回贴读取。

JSON 格式化使用 Rust serde_json 的任意精度数字与字段顺序保留选项，避免改变大整数数值。暂不增加跨插件通用事件总线或统一数据存储协议。

`plugins/shared-editor` 是共享 UI workspace 包，不是内置插件，不进入注册表。JSON 与 HTTP 按插件加载 CodeMirror，负责行号、高亮、折叠、查找和编辑历史；JSON 格式化、过滤、转义和类型生成统一调用 Rust `json_tool`。过滤表达式的语法与边界见 README，不执行任意 JavaScript；过滤预览保留原文，用户可回到原文或采用结果。

HTTP 插件在前端将 cURL 解析为结构化请求，通过 `plugin_api` 的 `http.send/cancel` 转调 Rust `http_tool`，能力声明为 `http:request`。解析不会执行 shell 或读取命令引用的文件。宿主按插件隔离在途请求与取消句柄，每插件只允许一个在途请求；取消与发送 IPC 乱序时保留取消记录。reqwest 负责 TLS、HTTP、重定向、解压与超时，正文读取上限 4 MB。HTTP 草稿、历史、收藏经插件 KV 串行保存，响应只驻留内存。系统能力不进入插件 JS，隐藏期间在途请求可完成，重新进入查看结果。

## 5. 快捷键与设置

`settings.json` 的 `pluginHotkeys` 保存插件 id → 快捷键。旧格式 `hotkey` 映射至剪贴板，新插件补默认值，不覆盖已有设置。

剪贴板列表右上角的设置入口提供「双击粘贴 / 单击粘贴」，Rust 在同一 `settings.json` 中保存 `clipboardPasteGesture`（`doubleClick` / `singleClick`）。旧配置缺省为双击粘贴；保存成功即生效，失败保留原值。单击模式仍可右键预览、复制、收藏和删除，方向键选中与 Enter 粘贴保持不变。

录制期间已注册组合保持注册，由回调将键位发送给设置页，不触发功能切换，避免 Windows 的 Alt+Space 被系统菜单截获；新组合由设置页按键事件捕获。完成、取消、离开窗口或退出设置后结束录制。提交时先校验并注册新键，再写临时设置文件并替换正式文件，成功后注销旧键；保存失败撤销新键，原配置与注册保持有效。注册失败原因可在设置页查看。

## 6. 新增第一方功能

1. 在 `plugins/<功能>/` 增加描述文件、workspace package、UI 与 `src/api/`。
2. 在 `plugins/builtin.json` 增加唯一 id、目录和默认快捷键。
3. 需要系统能力或 Rust 业务时增加对应模块和薄 command，不提前设计第三方扩展接口。
4. 运行 `pnpm install` 与 `pnpm build`；构建脚本依清单构建并同步全部内置插件，缺少入口时失败。
5. 运行 Rust 检查与相关测试，再验证剪贴板、JSON、HTTP 三插件切换、设置和安装包资源。

## 7. 本轮验收

- 安装包应包含剪贴板、JSON 与 HTTP，首次启动无需额外装插件。
- 各自快捷键直达；同键隐藏、异键切换；菜单入口可用。
- 多插件之间搜索、Enter 与生命周期事件不串发，JSON 与 HTTP 草稿保留。
- 内部冲突、无效键、外部占用有提示；取消录制与重启保留原配置。
- 旧用户剪贴板快捷键迁移；新插件补默认快捷键。
- JSON 有效输入、错误定位、大整数与字段顺序保留。
- HTTP cURL 导入只填充请求；参数、请求头、正文与认证可编辑，发送、取消、超时与非成功状态响应可用。
- HTTP 历史与收藏重启后恢复；响应正文只驻留内存；最小窗口下编辑、响应与历史入口可用。
- 额外放入目录不加载；构建、类型检查、Rust lint 与相关测试通过。

Windows 已完成联调、前端构建、Rust 检查与相关测试，并通过 `pnpm release` 生成 0.1.1 的 EXE / MSI 安装包；已核对 EXE 包内三个插件的入口、版本和 HTTP 开源声明。应用与内置插件版本由构建脚本统一递增，产物及校验值归档至 `release/`。macOS 构建与交互仍需对应系统实测，沿用原有发布限制。
