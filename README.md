# cliptools

Windows / macOS 内置效率工具箱，使用 Tauri 2 + Rust + Vue 3 + TypeScript。所有功能均为仓库中的第一方插件，随应用安装、更新，打开即可使用；当前不支持第三方插件。

| 内置功能 | 默认快捷键 |
|---|---|
| 剪贴板历史：搜索、收藏、复制与回贴 | Alt + Space |
| JSON 编辑器：格式化、过滤、压缩、转义与复制 | Ctrl + Alt + J |
| HTTP 调试：cURL 导入、发送请求、响应查看与收藏 | Ctrl + Alt + H |

快捷键可在「功能快捷键」中分别修改。再次按当前功能的快捷键隐藏面板，按另一个功能的快捷键直接切换。也可通过顶部功能列表和托盘菜单打开。

面板无边框，拖动顶部空白处可移动；切回其他应用自动隐藏。插件切换保留内容，同时暂停隐藏页面的定时刷新。

## 剪贴板操作

界面借鉴 uTools 官方剪贴板的分类和列表交互，由本项目独立实现。

- 全部 / 文本（含富文本）/ 图像 / 文件 / 收藏，支持搜索完整正文和文件路径。
- 分类在数据库中筛选，向下滚动继续加载，旧收藏不会受最近记录数量限制。搜索支持 Unicode 大小写匹配，长正文显示命中附近的预览并高亮关键词。
- 单击选中；双击或 Enter 粘贴到原应用；↑↓ 选择。
- Ctrl / ⌘ C 复制，Ctrl / ⌘ P 收藏；在列表内按 Space 查看完整内容，按 `/` 返回搜索。
- 列表内 ←→ 切换分类；搜索框内使用 Alt + ←→ 切换分类。
- 右键打开操作菜单；Delete 删除选中记录，清空按钮仅删除未收藏历史，均有确认提示。
- 删除只影响历史和应用保存的图片副本，不会删除文件条目对应的原文件。

## JSON 编辑器

JSON 编辑器参考 uTools 官方插件的浅色代码区和底部操作栏。支持行号、高亮、括号匹配、折叠、查找替换（Ctrl / ⌘ F）、撤销和自动换行。首次进入空编辑区时尝试载入剪贴板中的有效 JSON；整段粘贴会自动格式化，切换插件保留草稿。

底部过滤支持 `.key.subkey`、`[0][1]`、`["含点的.key"]`、`.map(x=>x.val)`、`.filter(x=>x.enabled)` 及 `===` / `!==` 等值比较，可组合链式使用。过滤为只读预览，点击 `this` 回原文，点击「采用结果」继续编辑；这里实现的是这些常用表达式，不是任意 JavaScript 执行环境。

工具栏提供四空格格式化（Ctrl / ⌘ Enter）、压缩、转义 / 反转义、TypeScript 类型生成和复制。JSON 数据处理在 Rust 中执行，保留大整数和字段顺序。当前未加入官方插件的 XML / YAML / URL Params 自动转换。

## HTTP 调试

直接在地址栏粘贴 cURL，或使用「导入 cURL」/「从剪贴板导入」。导入只填充请求，不自动发送。Ctrl / ⌘ Enter 发送，Ctrl / ⌘ L 定位地址，Ctrl / ⌘ S 收藏。切换工具、隐藏与重新启动保留请求草稿。

- 编辑 URL、Params、Headers、Raw JSON / 文本、URL 编码表单、Basic / Bearer 认证；重复参数与请求头按列表保留。
- Rust 直接访问 localhost、局域网及 HTTPS 服务，不受浏览器 CORS 限制，不使用系统代理。支持取消、0.1–300 秒超时、可选重定向及调试用证书校验开关（默认校验）。隐藏面板或切换插件不会中断正在发送的请求。
- 响应显示状态码、耗时、实际读取字节数、Headers 与正文。JSON 支持高亮、折叠、查找、原文切换和复制，格式化保留大整数；最多读取解压后 4 MB，超出明确标记截断，二进制响应显示类型与大小。
- 最近 100 条已获得响应的请求及最多 50 条收藏保存在本机；历史另有约 8 MB 文本预算，超过时从旧记录开始清理。响应正文不持久化。草稿、历史和收藏包含请求里的认证信息，使用现有插件存储保存，未加密。
- cURL 支持 Bash 引号、反斜杠续行与常用 Windows CMD 引号 / `^` 续行；覆盖 `-X/-H/-d/-b/-u/-G/-I/-L/-k`、`--data-raw/--data-binary/--data-urlencode/--json/--url-query/--max-time` 等常用参数。复制为 cURL 输出 Bash 格式。
- 当前版本不支持 shell 变量/命令替换、多请求命令、`@文件`、multipart 文件上传、自定义代理和脚本；不支持的参数会报错，导入失败保留原请求。`Content-Length` / `Transfer-Encoding` 由客户端根据实际正文生成。

cURL 短参数展开逻辑改编自 Yaak，交互参考 Restfox；版权与 MIT 许可证随插件产物分发，见 [开源声明](plugins/http/public/THIRD_PARTY_NOTICES.txt)。CodeMirror 组件由 HTTP 和 JSON 插件共用，依赖仍按插件页面加载。

## 开发

```bash
pnpm install
pnpm tauri dev
```

| 操作 | 命令 |
|---|---|
| 构建全部内置插件 | `pnpm build:plugins` |
| 前端类型检查与构建、同步打包资源 | `pnpm build` |
| Rust 检查 | `cd src-tauri && cargo check` |
| Rust lint / 测试 | `cd src-tauri && cargo clippy` / `cargo test` |
| cURL 导入导出测试（Node 22.18+） | `pnpm --filter @cliptools/http-plugin test` |
| 本地 HTTP 联调服务 | `node plugins/http/tests/fixture-server.mjs` |
| 重新导出应用图标 | `pnpm icons:generate` |
| 检查所有版本一致 | `pnpm version:check` |
| 只递增版本，不打包 | `pnpm version:bump` |
| 构建当前版本的安装包 | `pnpm build:app` |
| 递增版本并构建安装包 | `pnpm release` |
| 版本与构建脚本测试 | `pnpm test:scripts` |

## 版本与构建

根目录 `package.json` 的版本作为基准，应用、Rust 包及锁文件、内置插件描述文件和 `plugins/*` workspace 包保持同一版本。`cliptoolsApi` 是独立的接口版本，不随应用升版改变；pnpm 锁文件中的 workspace 链接不需要改动。

```bash
pnpm release                 # 默认递增补丁版本，然后检查并打包
pnpm release minor           # 次版本：0.1.1 → 0.2.0
pnpm release major           # 主版本：0.2.0 → 1.0.0
pnpm release 1.2.0           # 指定一个比当前版本更高的版本
pnpm release --dry-run       # 仅查看计划，不改版本、不构建
pnpm version:bump minor      # 只同步递增版本
pnpm version:bump --dry-run  # 预览默认补丁版本及受影响文件
pnpm build:app               # 不升版，检查并构建当前版本
```

构建脚本依次运行前端类型检查与构建、Rust check / Clippy / 格式检查、脚本与 cURL 测试、Rust 测试，然后以 release 模式打包。Rust 使用 `--locked`，前端仅构建一次；全部检查通过才生成安装包。脚本只在 Windows / macOS 本机构建，格式沿用 Tauri 配置：Windows 为 NSIS `.exe` 与 MSI `.msi`，macOS 为 `.app` / `.dmg`。

安装包额外归档至 `release/<版本>/windows-<架构>/` 或 `release/<版本>/macos-<架构>/`，附带 `SHA256SUMS.txt`；macOS 归档可分发的 DMG，APP 保留在 Tauri 原输出目录。只收集本轮生成且版本匹配的产物，不会把旧包当作新包。`release/` 已加入 Git 忽略。

打包失败会保留已递增的版本，修复后运行 `pnpm build:app` 重试；再次执行 `pnpm release` 会继续升版。版本操作与完整构建互斥，避免同时启动两次构建；正常结束或构建报错会释放锁，强制终止后按错误提示清理遗留锁。脚本不会创建 Git 提交、标签或上传产物。

当前仅支持稳定版 `X.Y.Z`，拒绝同版本、降级和预发布后缀。为兼容 Windows MSI，主/次版本上限为 255，补丁版本上限为 65535，参见 [Windows Installer 版本规则](https://learn.microsoft.com/en-us/windows/win32/msi/productversion)。

新增功能时，在 `plugins/` 开发并加入 `plugins/builtin.json`；构建与宿主只使用这份清单。开发版与安装版共用 appdata，请避免同时运行。

详见 [内置插件架构](docs/design/plugin-architecture.md)及[技术选型](docs/design/feasibility-and-tech-selection.md)。macOS 需单独进行平台实测与签名分发准备。
