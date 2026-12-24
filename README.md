# cliptools

使用 Blood 0.0.21 编写的 Windows 效率工具箱：原生桌面面板（`pkg/ui`），内置剪贴板历史、JSON 格式化与 HTTP 调试。系统能力通过 Thin C 适配层（`platform/win/*.c`，经 Blood FFI 调用 Win32 / WIC / WinHTTP）实现，单个原生可执行文件交付。

> 当前仅实现 Windows 10/11 平台层；macOS 平台适配层（NSPasteboard、全局快捷键、辅助功能粘贴、托盘等）尚未实现。

## 快速开始

```sh
blood check
blood test          # 60 个测试
blood build cliptools.main -o ./build/cliptools.exe
./build/cliptools.exe
```

- 需要 Blood 0.0.21（含 Clang / Windows SDK 链接环境，已在 Windows 11 实测）。
- 构建产物是 Windows GUI 子系统程序，启动时不会弹出终端/控制台窗口（`win_clipboard.c` 的 `.drectve` 指定 `/subsystem:windows` + `mainCRTStartup`）。
- 依赖固定在 `package.lock`；首次构建如本机没有缓存会按 `.Blood` 源拉取官方包。
- 默认数据目录：`%APPDATA%\com.flygethu.cliptools`，包含 `settings.json`、`history.json` + `blobs/`、`http_history.json`、`http_draft.json`、`json_draft.json`；只读写当前格式，不迁移旧数据。
- 开发/测试时可设置环境变量 `CLIPTOOLS_DATA_DIR` 指向独立目录，避免改动真实数据。

### 制作安装包

安装 Inno Setup 6（`winget install JRSoftware.InnoSetup`）后，在仓库根目录运行：

```powershell
.\package.cmd
```

每次打包会自动把 `package.blood` 的补丁版本号加 1（如 `0.1.0` → `0.1.1`），构建 `build\cliptools.exe`、注入 `platform\win\cliptools.ico` 图标资源，再输出带版本号的 `build\cliptools-<版本>-setup.exe`。需要按当前版本重新打包时运行 `.\package.cmd -NoBump`。

安装包为中文界面，按当前用户安装到 `%LOCALAPPDATA%\Programs\cliptools`，无需管理员权限，创建开始菜单快捷方式并提供可选的桌面快捷方式；卸载入口在 Windows「设置 → 应用」或安装目录的 `unins000.exe`。安装、覆盖升级和卸载会先请求运行中的 cliptools 退出（优先正常关闭并保存草稿，超时才强制结束）；卸载会清理程序文件和开机自启启动项，保留 `%APPDATA%\com.flygethu.cliptools` 下的历史、设置和草稿。

## 键盘操作

- **全局快捷键**：默认 `Alt+Space` 剪贴板、`Ctrl+Alt+J` JSON、`Ctrl+Alt+H` HTTP；隐藏时显示对应功能，显示当前功能时再按一次收起。`Esc` 收起面板（剪贴板有搜索词时先清空搜索，JSON 有过滤/类型结果时先退出对应状态，设置页先返回功能页，HTTP 历史/收藏列表先返回响应视图）。收起或粘贴后焦点会回到打开面板前的应用。剪贴板页底部始终显示当前保存的全局快捷键，隐藏后也可从托盘菜单重新打开。
- **面板内切换**：`Ctrl+1` / `Ctrl+2` / `Ctrl+3` 切换剪贴板 / JSON / HTTP，并自动把焦点放到主输入框（搜索框 / JSON 文本框 / URL 框）；`Ctrl+,` 从任意页面打开设置；顶部按钮上也标注了这些快捷键。同一数据目录只运行一个实例，重复启动会唤醒已有窗口。
- **剪贴板**：直接输入即搜索；`↑` / `↓` 选择，`PgUp` / `PgDn` 翻页，`Home` / `End` 首尾，`Enter` 粘贴回原应用，`Ctrl+C` 复制，`Ctrl+P` 收藏，`Delete` 删除（搜索为空时）；鼠标双击或单击粘贴，取决于设置。
- **JSON**：`Ctrl+V` 粘贴后 `Ctrl+Enter` 格式化，`Ctrl+Shift+C` 复制当前结果（TypeScript 类型视图下复制类型）；过滤框输入即时预览，`Esc` 依次关闭类型结果 / 恢复原文 / 收起。
- **HTTP**：URL 框自动聚焦（路径/参数中的非 ASCII 字符和空格会自动百分号编码），`Ctrl+Enter` 发送，`Ctrl+Shift+C` 复制响应正文；`Ctrl+Shift+H` 打开历史、`Ctrl+Shift+F` 打开收藏，列表中 `↑` / `↓` 选择、`PgUp` / `PgDn` 翻页、`Home` / `End` 首尾、`Enter` 或点击载入、`Ctrl+P` 收藏、`Ctrl+Shift+D` 删除，`Esc` 先收起「展开请求」、再返回响应视图；发送中可点击取消，面板收起后请求仍在后台继续。
- **设置**：快捷键输入后按回车或点保存即时校验、检测冲突并注册；若被其他应用占用会提示并自动恢复原快捷键。粘贴方式和开机自启开关切换立即生效。

## 已实现能力

### 剪贴板历史

- 约 180 ms 轮询系统剪贴板序列号；支持文本、富文本（HTML / RTF）、文件列表、图片（注册 PNG 格式或 DIB/DIBV5，经 WIC 转 PNG）。
- 检测并跳过密码管理器隐私格式（`Clipboard Viewer Ignore`、`ExcludeClipboardContentFromMonitorProcessing`、`org.nspasteboard.ConcealedType`、`CanIncludeInClipboardHistory=0`）。
- 去重置顶、收藏、500 条未收藏上限（收藏不淘汰）、图片 blob 随条目清理且不删除文件条目的原文件。
- 全部 / 文本 / 图像 / 文件 / 收藏分类；按完整正文与文件路径做 Unicode 大小写不敏感搜索；列表预览 500 字并在命中附近截取，长文全文仍可查看/复制/回贴。
- 历史持久化在 `history.json` + `blobs/`；原子写入，重启恢复；每次打开面板会清空上次搜索、回到「全部」分类并选中最新记录，新剪贴板内容在未手动浏览时自动跟随置顶。
- 列表按每页 8 条的窗口显示并自动跟随选中项，支持 `PgUp`/`PgDn`、`Home`/`End` 和上页/下页按钮；多行预览也不会把选中行裁出视口。图像条目在列表和详情中显示真实缩略图（按原比例缩放，最大 360×240 上传到 UI 缓存），同时显示尺寸和文件尾标识（如 `64×48 · 7aa93395.png`）；详情显示大图预览、尺寸与 PNG 路径。
- 历史写入失败（文件被占用/目录不可写）时在界面显示红色错误提示并保留已捕获的内存记录，不会静默丢数据；解锁后下一次操作会重新落盘。
- 复制条目回系统剪贴板（按类型写文件列表 / 图片 / 富文本 / 纯文本）；粘贴回原应用（隐藏面板前恢复原前台窗口 → 180 ms → SendInput Ctrl+V）。
- 单击选中；默认双击或 Enter 粘贴；设置页可切「单击粘贴 / 双击粘贴」并持久化。
- 打开面板时记录当前前台窗口，收起面板或粘贴时把焦点还给原应用；避免隐藏面板后焦点落到桌面或其他软件。

### 全局快捷键与托盘

- 默认：`Alt+Space` 剪贴板、`Ctrl+Alt+J` JSON、`Ctrl+Alt+H` HTTP；通过 `ui.Window.register_hotkey` / `WindowHost` 注册。
- 隐藏时按快捷键显示对应功能；显示当前功能再按隐藏；显示其他功能时直接切换。
- 设置页可修改快捷键字符串并保存：校验格式、检查功能间冲突、注册失败（被其他应用占用）时在对应行显示原因并自动回滚到原快捷键；成功即写 `settings.json` 并重新注册。
- 托盘常驻图标与右键菜单（剪贴板 / JSON / HTTP / 退出）；左键打开剪贴板。托盘和窗口使用原应用图标（`platform/win/cliptools.ico`，运行时由 `cliptools_icon.h` 内嵌 PNG 生成 HICON），不再使用系统默认图标。
- 窗口管理器发出的关闭请求（如 `Alt+F4`、安装/升级/卸载时的关闭请求）会保存草稿、清理资源并退出托盘进程，而不是只隐藏面板。

### JSON 编辑器

- 无损解析/格式化/压缩：保留任意精度数字原文和对象字段顺序；错误信息带行列。
- 转义 / 反转义；TypeScript 类型生成（数组联合类型去重排序、空数组 `unknown[]`、保留字段顺序）。
- 过滤表达式：`.key`、`[n]`、`["带点的.key"]`、`['key']`、`.map(x=>...)`、`.filter(x=>...)`、`=== / !== / == / !=` 与 JSON 字面量比较；不是 JS 执行环境。
- 从剪贴板导入、复制结果、过滤预览 / 采用结果 / 恢复原文。
- 当前文本、过滤表达式和过滤前原文保存在 `json_draft.json`，停止输入短暂空闲后、收起面板或退出时写入，重启后恢复；过滤预览期间上方文本框显示并可编辑原文，过滤预览只读并随原文实时更新，按 `Esc` 恢复原文不会丢失编辑。

### HTTP 调试

- 基于 WinHTTP 的异步发送（独立线程，不阻塞 UI）：支持取消、0.1–300 秒超时（连接超时上限 15 秒）、自动解压（gzip/deflate）、最多 4 MB 响应读取并标记截断、禁止系统代理、重定向开关（默认最多 10 次）、跳过证书校验开关（默认校验）。
- 请求编辑：方法、URL、可启用/停用的请求头列表、请求体（无 / 原始文本 / 表单编码）、认证（无 / Basic / Bearer）、超时、重定向与证书校验开关；认证与 `Authorization` 请求头冲突会提示。
- 响应查看：状态码、耗时、读取字节数、截断标记、最终 URL、响应头与正文（二进制不显示正文）；响应区固定在请求区下方直接可见，请求详细设置可在上方卡片内滚动，或点「展开请求」全屏编辑请求设置再收起返回；历史和收藏列表模式下请求设置折叠为提示行，避免半截裁切。支持按钮或 `Ctrl+Shift+C` 复制响应正文。发送表单无效或新一次发送开始时会清掉旧响应，避免误看过期结果。
- 请求超时按总耗时计时：到达设定超时时间会中止请求并显示超时错误，不依赖 WinHTTP 默认的分段空闲超时；默认发送 `User-Agent: cliptools/0.1`。
- cURL 导入/导出：兼容 Bash 与 Windows CMD 引号和续行、常用参数、表单与重复头；只解析文本，不执行 shell、不读文件、不执行变量/命令替换。
- 每次成功发起请求都会写入 `http_history.json`（按完整请求去重并置顶，未收藏最多保留 100 条）；历史/收藏列表支持载入、收藏/取消收藏、删除、清空未收藏，收藏不会随历史上限淘汰。
- 当前请求草稿保存在 `http_draft.json`，停止输入短暂空闲后、收起面板或退出时写入，重启后恢复；草稿和历史中的认证信息按明文保存在本地数据目录，不要在共享机器上保存敏感凭据。

### 设置

- 剪贴板粘贴方式；三个功能快捷键的输入与保存；对应状态/错误提示。
- 开机自启开关：开启时写入当前用户启动项 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\cliptools`，命令为 `"<程序完整路径>" --autostart`；登录 Windows 后以 `--autostart` 启动时只在托盘后台运行，不弹出面板。开关状态以注册表为准，会识别任务管理器/系统设置里的禁用状态，重新开启会清除禁用标记；每次启动会按当前程序路径刷新已存在的启动命令。卸载时一并清理启动项。
- 设置文件只使用当前格式（`pluginHotkeys`、`clipboardPasteGesture`），未知字段忽略，不读取或迁移旧字段；单个字段值无效时保留其他可用设置，整份文件不是有效 JSON 时使用默认值并在设置页提示。

## 当前边界

- **平台**：系统适配层只有 Windows 实现（`platform/win/*.c` 与 `package.blood` 中的 `windows: Link`）；macOS 需要补一套 `ct_*` 平台实现，当前在 macOS 上无法构建。
- **UI**：单窗口原生界面，三个功能编译在同一二进制内，无 WebView / Node / 插件运行时。
- **编辑器**：JSON/HTTP 的文本输入是单行输入框 + 只读多行预览，没有行号、语法高亮、折叠、查找替换；JSON 过滤改表达式后立即应用。
- **HTTP**：响应复制只复制正文（不含响应头）；历史/收藏/草稿文件损坏或格式不符时按空数据启动，不做修复迁移。
- **剪贴板**：无列表右键菜单、快捷键修改用文本框输入而非按键录制、暂停/恢复监听未提供；长列表使用每页 8 条的分页窗口而不是连续滚轮。
- **数据迁移**：不读取或迁移任何旧版数据；所有功能都使用当前文件格式，首次运行使用空历史/草稿。

## 代码结构

```text
package.cmd              一键打包入口（自动递增版本、构建并编译安装包）
package.blood            依赖、FFI 链接配置（ui / ui.app / ui.desktop + ct_* C 适配层）
main.blood               入口：provide Host / WindowHost / Win 后调用 ui.run
types.blood              数据类型、HTML→文本、xxHash64、内容指纹
settings.blood           设置读写（settings.json，当前格式，原子写入）
hotkeys.blood            快捷键解析/校验/冲突检测/Windows 虚拟键与 ui.Mods 映射
store.blood              剪贴板历史（history.json + blobs，去重/收藏/搜索/分页/清理）
drafts.blood             JSON/HTTP 草稿读写（json_draft.json / http_draft.json）
clipboard.blood          剪贴板条目捕获与按类型回写
platform_win.blood       ct_* C 函数的 Blood FFI 声明与缓冲/字符串包装
platform/win/
  win_clipboard.c         剪贴板富格式/HDROP/PNG+DIB(WIC)、PNG 缩略图 RGBA 解码、开机自启注册表项、命令行参数、前台判断、粘贴模拟、居中、托盘、窗口图标、GUI 子系统指令
  win_http.c              异步 WinHTTP 发送、取消、超时、重定向、解压、响应二进制编码
  cliptools.ico           应用原始图标（含 16–256 多尺寸 PNG）
  cliptools_icon.h        从 ico 提取的 32×32 / 64×64 PNG 字节数组（供运行时生成 HICON）
json/                     无损 JSON AST/解析/格式化、过滤表达式、转义与 TypeScript 类型
http/
  model.blood             请求/认证模型、URL 查询与表单编码
  curl.blood              cURL 导入导出（只解析文本）
  client.blood            请求校验构建、WinHTTP 结果解析、错误文案
  store.blood             HTTP 历史/收藏持久化、请求 JSON 编解码、去重与上限
ui/
  state.blood             State / Msg 与纯状态转换（剪贴板/JSON/HTTP）
  update.blood            消息处理与副作用意图
  draw.blood              根视图/快捷键/设置页
  draw_clipboard.blood    剪贴板视图
  draw_json.blood         JSON 视图
  draw_http.blood         HTTP 视图
  run.blood               Runner 主循环、服务副作用、定时器、托盘、快捷键注册
  widgets.blood           文本/输入框/按钮辅助
installer/
  cliptools.iss           Inno Setup 安装包脚本（中文界面、当前用户安装、关闭运行中的实例后升级/卸载、清理开机自启项）
  build-installer.ps1     构建 exe、注入 PE 图标、自动递增版本、编译安装包
  ChineseSimplified.isl   Inno Setup 官方简体中文翻译
*_tests.blood             各模块单元测试（`blood test` 全部执行）
package.lock              依赖锁定（Blood 0.0.21 官方包）
```

## 验证

```sh
blood check
blood test
blood lint
blood build cliptools.main -o ./build/cliptools.exe
```

- 60 个 Blood 单元测试覆盖 JSON、cURL、设置、快捷键解析、剪贴板存储与搜索片段、缩略图等比缩放、富文本片段/PNG 尺寸解析、HTTP 请求构建/URL 编码/响应解析、HTTP 历史/收藏、草稿读写和 Windows 平台 FFI 冒烟。
- Windows 11 实际窗口联调已验证：剪贴板文本/文件列表/图片捕获与回写、收藏、搜索与键盘选择/分页/Home/End、`Ctrl+C`/`Ctrl+P`/`Esc`/`Delete`、粘贴回另一个应用（键盘 Enter、双击、单击粘贴均验证）、收起后前台窗口恢复；JSON 粘贴/格式化/复制结果/过滤/采用/TypeScript/错误提示、草稿重启恢复；cURL 导入 + 本地 HTTP 请求 + 响应展示/复制响应/取消/无效 URL 清旧响应、HTTP 历史/收藏/载入/清空/删除、草稿重启恢复；设置保存、无效/冲突校验、被其他应用占用时回滚；全局快捷键显示/隐藏与 `Ctrl+1/2/3` 切换；退出应用。
- 开机自启已验证：设置页开关、`HKCU\...\Run\cliptools` 写入与删除、重开设置/重启后状态恢复、任务管理器禁用标记识别与重新开启时清除、`--autostart` 启动隐藏到托盘且快捷键可唤起、卸载清理启动项。
- 安装包已验证：交互向导中文界面与默认安装路径、静默安装（自定义目录与默认当前用户目录）、开始菜单快捷方式、已安装程序运行、运行中覆盖升级（先优雅退出并保留隔离数据目录草稿）、运行中静默卸载（进程退出、安装目录与卸载注册表项清理）与卸载后数据保留；版本号随 `.\package.cmd` 自动递增并进入安装包文件名与版本信息；安装包与程序图标均提取正常。
- `blood lint` 退出码为 0（仍会打印来自官方依赖包与本项目的部分 advice，属于风格建议，不阻塞构建）。
