# cliptools

使用 Blood 0.0.21 编写的 Windows 效率工具箱：原生桌面面板（`pkg/ui`），内置剪贴板历史、JSON 格式化与 HTTP 调试。系统能力通过 Thin C 适配层（`platform/win/*.c`，经 Blood FFI 调用 Win32 / WIC / WinHTTP）实现，单个原生可执行文件交付。

> 当前仅实现 Windows 10/11 平台层；macOS 平台适配层（NSPasteboard、全局快捷键、辅助功能粘贴、托盘等）尚未实现。

## 快速开始

```sh
blood check
blood test          # 64 个测试
blood build cliptools.main -o ./build/cliptools.exe
./build/cliptools.exe
```

- 需要 Blood 0.0.21（含 Clang / Windows SDK 链接环境，已在 Windows 11 实测）。
- 构建产物是 Windows GUI 子系统程序，启动时不会弹出终端/控制台窗口（`win_clipboard.c` 的 `.drectve` 指定 `/subsystem:windows` + `mainCRTStartup`）。
- 依赖固定在 `package.lock`；首次构建如本机没有缓存会按 `.Blood` 源拉取官方包。
- 默认数据目录：`%APPDATA%\com.flygethu.cliptools`，包含 `settings.json`、`history.json` + `blobs/`、`http_history.json`、`http_draft.json`、`json_draft.json`；只读写当前格式，不迁移旧数据。
- 开发/测试时可设置环境变量 `CLIPTOOLS_DATA_DIR` 指向独立目录，避免改动真实数据。

### 本地故障日志

默认在 `%APPDATA%\com.flygethu.cliptools\logs` 下，指定 `CLIPTOOLS_DATA_DIR` 时跟随该目录。日志只保存在本机，时间为 UTC。

- 看到面板一闪而过时先查 `activity.log`。它记录启动、显示、焦点、工具切换、收起和退出。出现 `blur`、`hidden` 表示失焦收起。下次启动的 `previous=incomplete` 表示没看到上次的退出记录，强制结束或断电也可能出现。
- 发生未处理异常或中止时查 `crash.log`，包含构建标识、进程与线程编号、运行时长、异常代码及可取得的模块相对偏移，最多 24 帧。不会写入剪贴板内容、查询词、网址、请求、凭据、窗口标题或内存转储。强制结束、极早期故障、磁盘不可写等情况可能没有崩溃记录。
- 每种日志达到 256 KiB 左右时保留一份后缀为 `.1` 的旧文件。活动日志在下次写入时轮换，崩溃日志在下次启动时轮换。
- 打包会在 `build/symbols/<构建标识>/` 留存对应的 exe 与 PDB，安装包不含 PDB。排查时在保留归档并安装 LLVM 的开发机上运行 `.\installer\resolve-crash.ps1`，可用 `-LogPath` 指定日志。脚本读取最后一次异常，用对应版本的符号还原程序函数名。部分函数没有源码行号。直接用 blood build 或跳过构建打包时不保证有对应归档。

### 制作安装包

安装 Inno Setup 6（`winget install JRSoftware.InnoSetup`）后，在仓库根目录运行：

```powershell
.\package.cmd
```

每次打包会自动把 `package.blood` 的补丁版本号加 1（如 `0.1.0` → `0.1.1`），构建 `build\cliptools.exe`、注入 `platform\win\cliptools.ico` 图标资源，再输出带版本号的 `build\cliptools-<版本>-setup.exe`。需要按当前版本重新打包时运行 `.\package.cmd -NoBump`。

安装包为中文界面，按当前用户安装到 `%LOCALAPPDATA%\Programs\cliptools`，无需管理员权限，创建开始菜单快捷方式并提供可选的桌面快捷方式；卸载入口在 Windows「设置 → 应用」或安装目录的 `unins000.exe`。安装、覆盖升级和卸载会先请求运行中的 cliptools 退出（优先正常关闭并保存草稿，超时才强制结束）；卸载会清理程序文件和开机自启启动项，保留 `%APPDATA%\com.flygethu.cliptools` 下的历史、设置和草稿。

## 键盘操作

- **多屏唤醒**　首次启动或从隐藏状态唤醒时，面板默认在鼠标所在屏幕的可用工作区居中，避开任务栏。快捷键、托盘和重复启动均生效。面板打开后，移动鼠标或切换工具不会改变窗口位置。窗口可拖拽边缘调整大小（最小 560×480，最大不超过当前屏幕工作区 90%），尺寸按数据目录保存在 `window.json` 并在重新唤起时恢复；设置页提供「恢复默认窗口尺寸」。
- **窗口焦点**　激活时优先获取前台并把输入焦点放到当前页主输入框（剪贴板为搜索框）；仅当 Windows 仍拒绝前台切换时才提示「点击面板后输入」。获得焦点后再切到其他应用，面板自动收起。
- **外观**　跟随 Windows 系统应用浅色/深色设置自动切换（约每秒检测一次），采用 macOS 风格的中性灰阶、系统蓝强调色、圆角与绿色开关；文字与主按钮使用独立加深的蓝色档位满足 WCAG AA 对比度，原生多行编辑器也同步换色。等宽场景（JSON / HTTP 编辑器、路径与响应头）内置 JetBrains Mono（SIL OFL 1.1，随 PE 资源释放到数据目录并私有注册），中文继续回退系统字体。
- **全局快捷键**：默认 `Alt+Space` 剪贴板、`Ctrl+Alt+J` JSON、`Ctrl+Alt+H` HTTP；顶部标签与页脚显示同一份当前配置，隐藏时显示对应功能，显示当前功能时再按一次收起。内置面板键（`Ctrl+1/2/3/,` 等）为保留组合，不可被全局热键占用。按 `F1` 或点顶部 `?` 打开快捷键速查，底部状态栏实时显示当前 `Esc` 会做的事。收起或粘贴后焦点会回到打开面板前的应用；隐藏后也可从托盘菜单重新打开。
- **面板内切换**：`Ctrl+1` / `Ctrl+2` / `Ctrl+3` 切换剪贴板 / JSON / HTTP，并自动把焦点放到主输入框（搜索框 / JSON 文本框 / URL 框）；`Ctrl+,` 从任意页面打开设置；常规宽度下顶部按钮会标注当前全局唤起键。同一数据目录只运行一个实例，重复启动会唤醒已有窗口。
- **剪贴板**：激活即聚焦搜索框，直接输入即搜索，`Ctrl+F` 可随时回到搜索框；`↑` / `↓` 选择，`PgUp` / `PgDn` 翻页，`Home` / `End` 首尾，`→` 查看选中图片的大图（`Esc` 返回），`Enter` 粘贴回原应用，`Shift+Enter` 以纯文本粘贴，`Ctrl+C` 复制，`Ctrl+P` 收藏，`Delete` 删除（搜索非空时先清空搜索）；鼠标双击或单击粘贴，取决于设置。清空未收藏会显示将删除的条数并要求二次确认，无法撤销。
- **JSON**：`Ctrl+V` 粘贴后 `Ctrl+Enter` 格式化，`Ctrl+Shift+C` 复制当前结果（TypeScript 类型视图下复制类型）；过滤框输入即时预览，`Esc` 依次关闭类型结果 / 恢复原文 / 收起。
- **HTTP**：URL 框自动聚焦（路径/参数中的非 ASCII 字符和空格会自动百分号编码），`Ctrl+Enter` 发送并自动收起请求详情显示响应，`Ctrl+Shift+E` 一键展开/收起请求改参，`Ctrl+F` 在响应正文查找（`Enter` 下一处、`Esc` 关闭），`Ctrl+Shift+C` 复制响应正文；`Ctrl+Shift+H` 打开历史、`Ctrl+Shift+F` 打开收藏，列表中 `↑` / `↓` 选择、`PgUp` / `PgDn` 翻页、`Home` / `End` 首尾、`Enter` 或点击载入、`Ctrl+P` 收藏、`Ctrl+Shift+D` 删除，`Esc` 先收起「展开请求」、再返回响应视图；发送中显示已等待秒数并可点击取消，面板收起后请求仍在后台继续。
- **设置**：在工具栏有独立激活态；快捷键输入后按回车或点保存即时校验、检测冲突并注册，显示格式统一为 `Alt+Space` 等；若被其他应用占用或使用了面板内保留组合会提示并自动恢复原快捷键。粘贴方式和开机自启开关切换立即生效，开关可用 Tab 聚焦并带「开/关」文字；选「单击粘贴」时会提示会直接写入前台应用；「退出 cliptools」需二次确认。

## 已实现能力

### 剪贴板历史

- 选中 JSON 对象、数组或完整 cURL 命令，在详情中点「用 JSON 打开」或「导入 HTTP」。直接读取历史原文，不改写系统剪贴板。cURL 只导入，需手动发送。
- 临时编辑时原草稿保留。「返回剪贴板」丢弃临时修改，恢复原稿和列表位置。点「设为草稿」才会替换原稿。退出程序不保存临时编辑，主动发送的请求仍按原规则记入 HTTP 历史。
- 已有历史无法读取时会暂停写入。解除文件占用或从备份恢复原文件后点「重新载入」。新记录写入成功后才清理超出上限的旧图。
- 面板收起后，如果粘贴目标已变化、剪贴板被改写或快捷键未能发出，程序会停止粘贴并请求 Windows 显示一次通知。系统通知设置可能影响显示。

- `Alt+1…9` 粘贴当前列表对应序号的内容。`Shift+Enter` 以纯文本粘贴，`Enter` 保留原格式。删除单条记录后约 7 秒内可撤销最近一次删除。
- 暂停记录后仍可粘贴已有内容，恢复时不补录。设置可选不限天数（默认）、7、30 或 90 天。确认后立即清理过期未收藏记录，启动和运行期间每小时检查。收藏和没有可靠日期的旧记录不按天清除。

- 约 180 ms 轮询系统剪贴板序列号，剪贴板被占用时等下一轮再读；支持文本、富文本（HTML / RTF）、文件列表、图片（注册 PNG / JPEG 格式或 DIB/DIBV5，经 WIC 统一转 PNG）。
- 检测并跳过密码管理器隐私格式（`Clipboard Viewer Ignore`、`ExcludeClipboardContentFromMonitorProcessing`、`org.nspasteboard.ConcealedType`、`CanIncludeInClipboardHistory=0`）。隐私标记和内容在同一次打开剪贴板时读取。带有 `dyn.com.todesk.owner` 标记的 ToDesk 回写一律跳过，系统粘贴与主动导入仍可用。其他软件若移除全部标记再写入，副本仍可能进入历史。
- 去重置顶、粘贴过的条目置顶（仅更新时间，不产生重复记录）、收藏、500 条未收藏上限（收藏不淘汰）、图片 blob 随条目清理且不删除文件条目的原文件。
- 全部 / 文本 / 图像 / 文件 / 收藏分类（标签带计数）；按完整正文与文件路径做 Unicode 大小写不敏感搜索；列表预览 500 字并在命中附近截取，长文全文仍可查看/复制/回贴。
- 历史持久化在 `history.json` + `blobs/`；原子写入，重启恢复；每次打开面板会清空上次搜索、回到「全部」分类并选中最新记录，新剪贴板内容在未手动浏览时自动跟随置顶。
- 单列条目流（参考 uTools 的分组方式）：每条记录是一个整宽卡片，正文多行预览（选中可「展开/收起」），文件条目按行显示文件名，底部统一元数据行放相对时间、字符/文件/尺寸摘要与最右侧固定序号（对应 `Alt+1…9`）；底部操作条集中放删除、复制、收藏、用 JSON 打开 / 导入 HTTP 与粘贴。列表每次显示 8 条，支持滚轮与 `PgUp`/`PgDn`、`Home`/`End` 和上页/下页按钮。清除搜索保留当前分类，清空未收藏记录需要再次确认，范围包括所有分类。图像条目显示真实缩略图（按原比例缩放，最大 360×240 上传到 UI 缓存）与尺寸/文件尾标识（如 `64×48 · 7aa93395.png`）；文件条目中若包含常见图片文件（`.jpg`/`.jpeg`/`.png`/`.bmp`/`.gif`/`.webp`/`.tif`/`.tiff`/`.ico`），也会显示原图缩略图，缺失或损坏时回退为文件名；点击缩略图打开大图查看器，可切换「适应窗口」与「1:1 原图」并滚动查看，按 `Esc` 或点击空白处关闭。
- 历史写入失败（文件被占用/目录不可写）时在界面显示红色错误提示并保留已捕获的内存记录，不会静默丢数据；解锁后下一次操作会重新落盘。
- 复制条目回系统剪贴板（按类型写文件列表 / 图片 / 富文本 / 纯文本）；粘贴回原应用（恢复前台窗口后等待 180 ms，目标和剪贴板序列号未改变、修饰键已释放时发送 Ctrl+V）。
- 单击选中；默认双击或 Enter 粘贴；设置页可切「单击粘贴 / 双击粘贴」并持久化。
- 打开面板时记录当前前台窗口，收起面板或粘贴时把焦点还给原应用；避免隐藏面板后焦点落到桌面或其他软件。

### 全局快捷键与托盘

- 默认：`Alt+Space` 剪贴板、`Ctrl+Alt+J` JSON、`Ctrl+Alt+H` HTTP；通过 `ui.Window.register_hotkey` / `WindowHost` 注册。
- 隐藏时按快捷键显示对应功能；显示当前功能再按隐藏；显示其他功能时直接切换。
- 设置页可修改快捷键字符串并保存：校验格式、检查功能间冲突、注册失败（被其他应用占用）时在对应行显示原因并自动回滚到原快捷键；成功即写 `settings.json` 并重新注册。
- 托盘常驻图标与右键菜单（剪贴板 / JSON / HTTP / 退出）；左键打开剪贴板。托盘和窗口使用原应用图标（`platform/win/cliptools.ico`，运行时由 `cliptools_icon.h` 内嵌 PNG 生成 HICON），不再使用系统默认图标。
- 窗口管理器发出的关闭请求（如 `Alt+F4`、安装/升级/卸载时的关闭请求）会保存草稿、清理资源并退出托盘进程，而不是只隐藏面板。

### JSON 编辑器

- Windows RichEdit 支持多行输入、行号、自动缩进、撤销与重做。按 `Ctrl+F` 查找原文，回车查找下一处。解析错误会显示行列并定位到错误附近。
- 点击带加减号的行号折叠或展开多行对象和数组。一次折叠一处，编辑或查找时展开。为保证操作响应，最多着色前 512 个词法单元，超过 16,384 个 UTF-16 单元的文本使用纯色。

- 无损解析/格式化/压缩：保留任意精度数字原文和对象字段顺序；错误信息带行列。
- 转义 / 反转义；TypeScript 类型生成（数组联合类型去重排序、空数组 `unknown[]`、保留字段顺序）。
- 过滤表达式：`.key`、`[n]`、`["带点的.key"]`、`['key']`、`.map(x=>...)`、`.filter(x=>...)`、`=== / !== / == / !=` 与 JSON 字面量比较；不是 JS 执行环境。
- 从剪贴板导入、复制结果、过滤预览 / 采用结果 / 清除过滤。过滤失败时保留原文并提示原因，修正后才能采用或复制过滤结果。
- 当前文本、过滤表达式和过滤前原文保存在 `json_draft.json`，停止输入短暂空闲后、收起面板或退出时写入，重启后恢复；过滤预览期间上方文本框显示并可编辑原文，过滤预览只读并随原文实时更新，按 `Esc` 恢复原文不会丢失编辑。

### HTTP 调试

- 「请求体 → 原始文本」支持多行编辑。按 Enter 换行，Ctrl+F 查找，Ctrl+Z 撤销，Ctrl+Y 重做，Ctrl+Enter 发送。手动点「格式化 JSON」保留大整数和字段顺序，失败时定位错误并保留原文。
- 切换表单和原始文本后，草稿保留两边的输入。发送时只使用当前选中的请求体。Windows 换行和 LF 换行均可使用，混用时编辑后会统一为 LF。

- 点方法名选择常用方法或输入自定义方法。URL 输入框支持直接粘贴 cURL，只导入不发送。请求头、请求体、认证与选项分开编辑。历史和收藏可以按方法或 URL 搜索。
- 完整的 JSON 对象或数组响应在 256 KiB 以内自动排版，可以切回原文。复制始终取原始正文。
- Basic 密码和 Bearer 令牌在认证页遮挡。Authorization、Proxy-Authorization、Cookie、X-API-Key 与 X-Auth-Token 请求头默认隐藏值。复制 cURL 仍含认证内容。

- 基于 WinHTTP 的异步发送（独立线程，不阻塞 UI）：支持取消、0.1–300 秒超时（连接超时上限 15 秒）、自动解压（gzip/deflate）、最多 4 MB 响应读取并标记截断、禁止系统代理、重定向开关（默认最多 10 次）、跳过证书校验开关（默认校验）。
- 请求编辑：方法、URL、可启用/停用的请求头列表、请求体（无 / 原始文本 / 表单编码）、认证（无 / Basic / Bearer）、超时、重定向与证书校验开关；认证与 `Authorization` 请求头冲突会提示。
- 响应查看：状态码（含成功/重定向/客户端错误/服务端错误文字）、耗时、读取字节数、截断标记、最终 URL、响应头与正文（二进制不显示正文）；响应到达后直接显示正文，点「响应头」查看或收起头信息，点「查找」或按 `Ctrl+F` 在正文中定位字段。查看响应、历史或收藏时，点「展开请求」或按 `Ctrl+Shift+E` 编辑请求详情，再收起返回。支持按钮或 `Ctrl+Shift+C` 复制响应正文。发送表单无效或新一次发送开始时会清掉旧响应，避免误看过期结果。
- 请求超时按总耗时计时：到达设定超时时间会中止请求并显示超时错误，不依赖 WinHTTP 默认的分段空闲超时；默认发送 `User-Agent: cliptools/0.1`。
- cURL 导入/导出：兼容 Bash 与 Windows CMD 引号和续行、常用参数、表单与重复头；只解析文本，不执行 shell、不读文件、不执行变量/命令替换。
- 每次成功发起请求都会写入 `http_history.json`（按完整请求去重并置顶，未收藏最多保留 100 条）；历史/收藏列表支持载入、收藏/取消收藏、删除、清空未收藏，收藏不会随历史上限淘汰。
- 当前请求草稿保存在 `http_draft.json`，停止输入短暂空闲后、收起面板或退出时写入，重启后恢复；草稿和历史中的认证信息按明文保存在本地数据目录，不要在共享机器上保存敏感凭据。

### 草稿保存失败时

JSON 和 HTTP 独立提示并自动重试。文件解除占用后无需再次输入。退出时如果仍无法替换原文件，会尝试在同一数据目录的 `pending/` 中保存最新草稿，下次启动时优先恢复。恢复副本与原文件采用相同的明文格式。整个目录无法写入时，退出前请自行保留尚未保存的内容。

### 设置

- 可选单击或双击粘贴。三个全局快捷键支持直接输入或按键录制，点击保存生效。
- 开机自启开关：开启时写入当前用户启动项 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\cliptools`，命令为 `"<程序完整路径>" --autostart`；登录 Windows 后以 `--autostart` 启动时只在托盘后台运行，不弹出面板。开关状态以注册表为准，会识别任务管理器/系统设置里的禁用状态，重新开启会清除禁用标记；正常启动时会刷新已有启动命令，设置隔离目录后跳过刷新。卸载时一并清理启动项。
- 设置文件只使用当前格式（`pluginHotkeys`、`clipboardPasteGesture`、`clipboardPaused`、`retentionDays`），未知字段忽略，不读取或迁移旧字段；单个字段值无效时保留其他可用设置，整份文件不是有效 JSON 时使用默认值并在设置页提示。

## 当前边界

- **平台**：系统适配层只有 Windows 实现（`platform/win/*.c` 与 `package.blood` 中的 `windows: Link`）；macOS 需要补一套 `ct_*` 平台实现，当前在 macOS 上无法构建。
- **UI**：单窗口原生界面，唤醒时按鼠标所在屏幕的工作区和缩放比例调整面板大小（最小 560×480，默认 840×680 且按屏幕工作区自适应收敛，可拖拽调整并记忆），三个功能编译在同一二进制内，无 WebView / Node / 插件运行时。
- **编辑器**：JSON 和 HTTP 原始请求体支持查找，不支持批量替换。
- **HTTP**：响应复制只复制正文（不含响应头）；历史/收藏/草稿文件损坏或格式不符时按空数据启动，不做修复迁移。
- **剪贴板**：不支持列表右键菜单。批量清空和按日期清理无法撤销。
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
  state.blood             State / Msg 与剪贴板纯状态转换
  clip_tools.blood        从历史临时打开 JSON 或 cURL、保留及恢复原草稿
  draft_effects.blood     草稿加载、自动保存、失败重试与恢复
  history_effects.blood   历史载入、记录、清理和撤销
  http_state.blood        请求编辑、HTTP 历史与响应预览
  navigation.blood        面板切换与返回
  preview.blood           记录摘要和匹配片段
  json_state.blood        JSON 格式化、过滤、导入和结果视图切换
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

- Blood 单元测试覆盖 JSON、cURL、设置、快捷键解析、剪贴板存储与搜索片段、缩略图等比缩放、富文本片段/PNG 尺寸解析、HTTP 请求构建/URL 编码/响应解析、HTTP 历史/收藏、草稿读写和 Windows 平台 FFI 冒烟。

以下记录为过往版本的验证范围。

- Windows 11 实际窗口联调已验证：剪贴板文本/文件列表/图片捕获与回写、收藏、搜索与键盘选择/分页/Home/End、`Ctrl+C`/`Ctrl+P`/`Esc`/`Delete`、粘贴回另一个应用（键盘 Enter、双击、单击粘贴均验证）、收起后前台窗口恢复；JSON 粘贴/格式化/复制结果/过滤/采用/TypeScript/错误提示、草稿重启恢复；cURL 导入 + 本地 HTTP 请求 + 响应展示/复制响应/取消/无效 URL 清旧响应、HTTP 历史/收藏/载入/清空/删除、草稿重启恢复；设置保存、无效/冲突校验、被其他应用占用时回滚；全局快捷键显示/隐藏与 `Ctrl+1/2/3` 切换；退出应用。
- 开机自启已验证：设置页开关、`HKCU\...\Run\cliptools` 写入与删除、重开设置/重启后状态恢复、任务管理器禁用标记识别与重新开启时清除、`--autostart` 启动隐藏到托盘且快捷键可唤起、卸载清理启动项。
- 安装包已验证：交互向导中文界面与默认安装路径、静默安装（自定义目录与默认当前用户目录）、开始菜单快捷方式、已安装程序运行、运行中覆盖升级（先优雅退出并保留隔离数据目录草稿）、运行中静默卸载（进程退出、安装目录与卸载注册表项清理）与卸载后数据保留；版本号随 `.\package.cmd` 自动递增并进入安装包文件名与版本信息；安装包与程序图标均提取正常。
- `blood lint` 退出码为 0（仍会打印来自官方依赖包与本项目的部分 advice，属于风格建议，不阻塞构建）。
