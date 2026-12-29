# cliptools

cliptools 是一个原生桌面工具箱，内置剪贴板历史、截图标注、JSON 格式化、API 项目库和个人密钥库，支持 HTTP、WebSocket、gRPC 和本机 MCP。Windows 和 macOS 提供完整工具箱，Linux 提供 API 工作区。三端 API 工作区共用 Blood 0.0.26、`pkg/ui` 与业务逻辑。

## 个人密钥库

面板内按 `⌘4` 或 `Ctrl+4`，也可以在菜单栏或托盘右键选择「密钥」。新建 KDBX 4.1 文件，或从另一台电脑打开同一份 cliptools 库。默认每次启动后手动解锁一次。开启本机自动解锁才会把主密码保存到系统凭据服务。原有 API 数据的系统保护继续保留。

1. 新增一条密钥，或从 `.env`、`.env.*`、`secrets.zsh` 中选一项导入。原文件保持不变。
2. 在详情点「管理引用」，填项目、环境、变量名与字段。在「项目目录」关联实际执行命令的文件夹。
3. 进入该目录，粘贴「复制启动命令」生成的前缀，再接原命令，例如 `cliptools run -- npm run dev`。普通参数仍可保留在 `.env`。必须读取文件的旧项目可用 `cliptools env --output .env.local` 新建被 Git 忽略的明文副本。
4. 要让 Agent 直接维护，打开「接入 MCP」并把生成的配置粘贴到本机私有配置。`--vault-mcp` 允许读取明文和修改，桌面支持撤销。「仅本人」条目不对 Agent 和项目开放。原 `--mcp` 只服务 API 项目库。

参见[项目启动、Codex 授权、跨机同步与恢复](docs/playbook/vault.md)。密钥库仅在 Mac 和 Windows 上提供，两者均需包含 Go 助手。

## 在其他项目里使用 Codex Skill

| Skill | 可以这样交代 |
| --- | --- |
| [`$cliptools-vault`](skills/cliptools-vault/SKILL.md) | “查一下 shop 的 dev 用了哪些变量，不要读值。” 或 “用已经绑定的环境运行 npm test。” |
| [`$cliptools-http`](skills/cliptools-http/SKILL.md) | “按当前订单接口给 cliptools 建两条测试用例，带断言，只保存。” |

两份 Skill 是使用说明。实际调用仍需对应的 MCP 或本机应用。只准备请求时无需授权密钥库。开发本工具用仓库已有的 [跨平台 Skill](.agents/skills/cliptools-cross-platform/SKILL.md)。

修改 `skills/` 中的源文件，在仓库根目录执行以下命令。Windows 可将 `python3` 换成 `py -3`。

```sh
python3 scripts/sync_skills.py
python3 scripts/sync_skills.py --check
```

默认复制到 `~/.codex/skills/`，自定义了 `CODEX_HOME` 时使用它下面的 `skills/`。每台电脑各自安装，复制后不依赖工作树路径。新会话可按名称或需求选用。同步工具只发布这两份正文和界面元数据，用 `.cliptools-skills.json` 记录文件摘要。`--check` 只检查，不写文件。全局副本有独立修改时会停止，请先核对差异。Agent 修改后按项目协作规则执行同步。手工修改时运行同一命令，无后台监听。

## 快速开始

以下示例使用 Python 3 的[统一验收入口](scripts/verify.py)，请先安装完整 Blood 0.0.26、Go 1.26 和 Git。共享测试会编译 C 协议样本，请确保 `clang` 在 PATH 内，或将 `BLOOD_CC` 设为兼容的编译器路径。验收脚本按当前系统构建并测试，不会安装应用或更改版本号。首次构建会按 `package.lock` 下载依赖，再用 `blood pkg fetch --frozen` 离线校验。

只构建当前平台的桌面程序可运行 `python3 scripts/build.py`，Windows 用 `py -3 scripts/build.py`。日常构建和打包都读取 `package.blood` 中的版本。成功后运行 `python3 scripts/build.py check` 核对本地程序、助手和源码。见[构建、版本与分发核对](docs/playbook/build.md)。

[GitHub Actions](.github/workflows/ci.yml) 在发往 `main` 的 PR、手动运行和推送 `vX.Y.Z` 标签时执行三端验收。通过后可在运行页的 Artifacts 下载 Windows x64 便携包和安装器、macOS arm64 DMG、Linux x86_64 压缩包及校验清单。版本标签的三端任务全部通过后，还会自动[发布 GitHub Release](.github/workflows/release.yml)，在[发布页](https://github.com/flyGetHu/cliptools/releases)保留四个分发包、同名构建清单和 `SHA256SUMS.txt`。详见[标签发布流程](docs/playbook/build.md#标签发布流程)。

### 自动更新

从 **0.2.40** 起，桌面正式版启动约 20 秒后检查[最新正式版](https://github.com/flyGetHu/cliptools/releases/latest)，之后每 4 小时检查一次。无需登录 GitHub，没有关闭、跳过或延后选项。发现更高的正式版本后，程序自动下载本平台的分发包，核对文件大小及 GitHub API 返回的 SHA-256。更新就绪后等待截图结束，按正常退出流程保存草稿，再替换程序并重启。请留意重启会中断正在运行的请求和连接。网络异常、包校验失败或安装目录不可写时保留现有版本。

**0.2.39 及更早版本需要先手动升级一次。** 按 `F1` 查看版本并打开发布页，或直接访问上面的链接。Windows x64 按原安装方式选择 `-setup.exe` 或 `-windows-x64.zip`，macOS Apple Silicon 使用 `.dmg`，Linux x86_64 使用 `-linux-x86_64.tar.gz`。对照 `SHA256SUMS.txt` 校验后退出程序，安装到可写目录。从只读映像启动时需要先把应用复制到本机。

### macOS

目标为 Apple Silicon、macOS 15 及以上。开发需要 Blood 0.0.26、Xcode Command Line Tools 16.3 或更高版本以及 Go 1.26 或更高版本。项目依赖沿用 `package.lock`。

```sh
python3 scripts/verify.py
bash installer/macos/build-app.sh --dmg
open build/cliptools.app
```

- 构建脚本将 gRPC 客户端、字体、图标、许可和登录项清单打入 `build/cliptools.app`。加 `--dmg` 同时生成 `build/cliptools-<版本>-macos.dmg`。默认使用临时签名，可配置 [Developer ID 签名](docs/playbook/build.md#mac-签名与升级)，目前未自动公证。打包不改版本号，也不注册登录项。
- 按 `⌃⇧V` 打开剪贴板，`⌃⇧F` 直达剪贴板收藏，`⌃⇧J` 打开 JSON，`⌃⇧H` 打开独立 API 窗口，`⌃⇧X` 截图。点菜单栏图标也能打开面板，右键显示工具和退出菜单。用 `⌘,` 修改快捷键，录入时 Ctrl 表示 Control，Cmd 表示 Command。
- 在 API 窗口按 `⌘W` 关闭当前标签。有未保存的修改时，按 `Esc` 可以取消关闭并继续编辑。`⇧⌘W` 关闭整个 API 窗口并保留草稿。选好上传文件后，按 `⌘Enter` 即可发送。
- 在浮动面板按 `⌘,` 查看「自动粘贴」和「截图」的授权状态。点「去设置」直达系统的「辅助功能」或「屏幕录制」页，在那里允许 cliptools。重新打开应用内设置会刷新状态。若录屏列表中还没有 cliptools，可先主动截一次图，再按系统提示操作，必要时重启应用。
- 更新后若系统仍勾选，但应用显示「未授权」，先退出旧副本，只从「应用程序」启动新版。点「定位应用」可在访达选中当前副本。在对应隐私页选中旧条目，点「−」移除，再用「+」添加这份 cliptools.app。按提示退出并重开，回到设置复查。只处理失效的那一项。
- 首次后台读取剪贴板时，系统可能会请求许可。选择每次询问或拒绝后，后台记录会暂停。恢复记录可在系统设置中允许 cliptools 读取剪贴板。没有辅助功能权限时，选中条目后用 `⌘V` 手动粘贴。开启自动回贴后，程序会核对原应用、窗口和剪贴板版本。
- 登录自启默认关闭。需要时先把应用放到固定位置，再在设置里开启。系统如需批准，请在「系统设置 → 通用 → 登录项与扩展」中检查。登录启动只显示菜单栏图标。
- 默认数据位于 `~/Library/Application Support/com.flygethu.cliptools/native`，与旧版数据库和图片目录隔离。开发可指定 `CLIPTOOLS_DATA_DIR`，主程序与 MCP 应使用同一目录和同一个应用二进制。测试脚本会创建临时目录、使用独立的钥匙串条目并清理。重新构建的临时签名程序访问原有钥匙串条目时，系统可能再次请求许可。
- 需要单独运行 API 窗口时执行 `build/cliptools.app/Contents/MacOS/cliptools --http-window`。接入 API 项目库 MCP 时使用同一路径和 `--mcp`。使用本地安装的应用时，建议直接从 API 窗口复制配置，避免移动目录后路径失效。

### Windows 10/11

```powershell
py -3 scripts/verify.py
./build/cliptools.exe
```

- 需要 Blood 0.0.26、Clang 和 Windows SDK 链接环境。CI 使用 Windows Server 2025 的 x64 工具链。
- 构建 gRPC 组件需要 Go 1.26。`.\package.cmd -BuildOnly` 构建主程序并嵌入客户端和第三方许可。Windows 使用[临时工作区](scripts/windows.py)编译，保留完整的系统头文件和调试符号。用户运行分发包无需安装 Go 或 protoc。
- 构建产物是 Windows GUI 子系统程序，启动时不会弹出终端/控制台窗口（`win_clipboard.c` 的 `.drectve` 指定 `/subsystem:windows` + `mainCRTStartup`）。
- 依赖固定在 `package.lock`；首次构建如本机没有缓存会按 `.Blood` 源拉取官方包。
- 默认数据目录：`%APPDATA%\com.flygethu.cliptools`，包含 `settings.json`、`history.json` + `blobs/`、`http_library.json`、`http_history.json`、`http_draft.json`、`json_draft.json`。首次使用时历史和草稿为空。旧版 HTTP 明文历史和草稿也可读取。
- 开发/测试时可设置环境变量 `CLIPTOOLS_DATA_DIR` 指向独立目录，避免改动真实数据。

### Linux API 工作区

需要 Blood 0.0.26、[Clang 19 或更高版本](https://github.com/anomalyco/blood/blob/v0.0.26/README.md)、Python 3、Go 1.26、glibc 2.34+、OpenSSL、启用 `ws` 和 `wss` 的 libcurl（实测 8.14.1 和 8.24.0）、Vulkan 驱动和 [wgpu-native v29](https://github.com/gfx-rs/wgpu-native/releases/tag/v29.0.0.0)。构建前确保编译器能找到 `webgpu/webgpu.h`、`webgpu/wgpu.h` 和 `libwgpu_native.so`，默认可用 `/usr/local/include` 和 `/usr/local/lib`。Debian 系列的其余依赖包括 `pkg-config libgtk-3-dev libgtksourceview-4-dev libx11-dev libssl-dev libcurl4-openssl-dev libxcb1-dev libxcb-randr0-dev libwayland-dev libxkbcommon-dev libfontconfig-dev libfreetype-dev libharfbuzz-dev fonts-noto-cjk`。

```sh
python3 scripts/verify.py
./build/cliptools --http-window
```

只构建桌面版时用 `python3 scripts/linux.py`。脚本在临时工作区接入中文字体回退、焦点切换和 GTK 控件，三端右键由 Blood 0.0.26 原生分发，保持锁定的依赖缓存不变。`build/cliptools` 启动已通过校验的套件内的原生程序，助手与它同目录。跨机复制时用 `python3 scripts/build.py --archive` 制作带许可的压缩包，解压后保持主程序与助手同目录。构建前可用 `curl-config --protocols` 确认 libcurl 支持 WS 和 WSS。回环测试需要 OpenSSL 命令行，原生编辑器测试另需 `xvfb xauth`。完整窗口回归还需 `xdotool`、带 X11 后端和 kiosk-shell 的 Weston（实测 14）以及 Xvfb 可用的 Vulkan 驱动，例如 Mesa lavapipe。

请求正文和只读响应使用 GtkSourceView 4，认证字段使用遮挡的 GTK 密码框。X11 和装有 XWayland 的桌面默认内嵌编辑器。纯 Wayland 或指定 `GDK_BACKEND=wayland` 时，「编辑正文」「打开预览」和认证页的「编辑」会打开独立原生窗口，按 Esc 返回，正文跟随当前标签。可用 Ctrl+Z 撤销，Ctrl+Y 或 Ctrl+Shift+Z 重做。

运行 `./build/cliptools --mcp` 时使用与窗口相同的账户和目录。默认数据目录为 `$XDG_DATA_HOME/com.flygethu.cliptools`，未设置时在 `~/.local/share` 下。`CLIPTOOLS_DATA_DIR` 可覆盖该路径。

Linux 使用 OpenSSL AES-256-GCM 保护 API 数据。账户密钥保存在 `${XDG_CONFIG_HOME:-~/.config}/com.flygethu.cliptools/http-v1.key`，目录权限为 0700，文件为 0600。它是本机文件，不受系统钥匙串保护。不要将密钥和数据一起共享。丢失密钥将无法解密已有数据。隔离测试时请同时设置临时 `XDG_CONFIG_HOME` 和 `CLIPTOOLS_DATA_DIR`。

### 本地故障日志

Mac 的活动日志位于数据目录的 `logs/activity.log`，独立 API 窗口写入 `http-window/logs/activity.log`。日志只记录时间戳、进程号和事件名。文件超过 1 MiB 时，下次启动保留一份旧日志。

下面的故障诊断和安装包说明适用于 Windows。日志默认在 `%APPDATA%\com.flygethu.cliptools\logs` 下，指定 `CLIPTOOLS_DATA_DIR` 时跟随该目录。日志只保存在本机，时间为 UTC。

- 看到面板一闪而过时先查 `activity.log`。它记录启动、显示、焦点、工具切换、收起和退出。出现 `blur`、`hidden` 表示失焦收起。下次启动的 `previous=incomplete` 表示没看到上次的退出记录，强制结束或断电也可能出现。
- 发生未处理异常或中止时查 `crash.log`，包含构建标识、进程与线程编号、运行时长、异常代码及可取得的模块相对偏移，最多 24 帧。不会写入剪贴板内容、查询词、网址、请求、凭据、窗口标题或内存转储。强制结束、极早期故障、磁盘不可写等情况可能没有崩溃记录。
- 每种日志达到 256 KiB 左右时保留一份后缀为 `.1` 的旧文件。活动日志在下次写入时轮换，崩溃日志在下次启动时轮换。
- 打包会在 `build/symbols/<构建标识>/` 留存对应的 exe 与 PDB，安装包不含 PDB。排查时在保留归档并安装 LLVM 的开发机上运行 `.\installer\resolve-crash.ps1`，可用 `-LogPath` 指定日志。脚本读取最后一次异常，用对应版本的符号还原程序函数名。部分函数没有源码行号。新归档在符号化前校验最终 EXE 与 PDB 的 SHA-256。旧归档缺少清单时显示提示。直接用 `blood build` 不生成该归档。

### 制作 Windows 分发包

在已安装 Go 和官方 Blood 工具链的 Windows 环境，运行 `.\package.cmd -PortableOnly -NoBump` 可直接生成 `build\cliptools-<版本>-windows-x64.zip`，包含程序、快速上手和第三方许可。此路径不调用 Inno Setup。程序仍使用当前账户的数据目录，旧实例运行时先从托盘退出旧版。分发安装包前请核对所用编译器的许可提示。

安装 Inno Setup 6（`winget install JRSoftware.InnoSetup`）后，在仓库根目录运行：

```powershell
.\package.cmd
```

命令使用当前版本生成 `build\cliptools-<版本>-setup.exe` 和同名附加 `.json` 的清单。`-NoBump` 保留兼容。`-SkipBuild` 只复用经过校验的同源构建。需要调整版本时按[版本步骤](docs/playbook/build.md#版本变更)单独操作。

安装包为中文界面，按当前用户安装到 `%LOCALAPPDATA%\Programs\cliptools`，无需管理员权限，创建开始菜单快捷方式并提供可选的桌面快捷方式；卸载入口在 Windows「设置 → 应用」或安装目录的 `unins000.exe`。安装、覆盖升级和卸载会先请求运行中的 cliptools 退出（优先正常关闭并保存草稿，超时才强制结束）；卸载会清理程序文件和开机自启启动项，保留 `%APPDATA%\com.flygethu.cliptools` 下的历史、设置和草稿。

## 键盘操作

下文按 Windows 键名说明。Mac 面板内的 Ctrl 对应 ⌘，Alt 对应 ⌥。API 标签切换保留 Control+Tab 和 Control+Shift+Tab。Mac 全局唤起键见上面的快速开始。按 `F1` 先看当前工具的快捷键，按 `Esc` 回到操作现场。

- **多屏唤醒**　首次启动或从隐藏状态唤醒时，面板默认在鼠标所在屏幕的可用工作区居中，避开任务栏。快捷键、托盘和重复启动均生效。面板打开后，移动鼠标或切换工具不会改变窗口位置。窗口可拖拽边缘调整大小（最小 560×480，最大不超过当前屏幕工作区 90%），尺寸按数据目录保存在 `window.json` 并在重新唤起时恢复；设置页提供「恢复默认窗口尺寸」。
- **窗口焦点**　唤起时自动聚焦当前工具的主输入框。Windows 暂未允许切到前台时，顶部提示「点击面板激活」。激活后再切到其他应用，面板自动收起。
- **外观**　面板和原生编辑框跟随系统的浅色与深色设置。蓝色标出当前工具、选中的记录和主要操作，搜索命中用暖色突出。安装包内置 JetBrains Mono（SIL OFL 1.1），中文使用系统回退字体。
- **全局快捷键**　Windows 默认用 `Alt+Space`、`Ctrl+Alt+J`、`Ctrl+Alt+H`、`Ctrl+Alt+X` 唤起剪贴板、JSON、API 调试和截图。用 `Ctrl+Alt+F` 直达剪贴板收藏。面板内也可按 `Ctrl+1`、`Ctrl+2`、`Ctrl+3`、`Ctrl+4`，按 `Ctrl+,` 打开设置。剪贴板和 JSON 面板失焦收起。
- **独立 API 窗口**　切回 IDE 后仍然可见。重复唤起会激活原窗口，最大化和位置独立记录在 `http-window.json`。也可直接运行 `cliptools.exe --http-window`。每个数据目录各有一个托盘主程序和一个 API 窗口，退出托盘主程序时同时关闭其 API 窗口。
- **剪贴板**　输入正文、文件名或来源进程名搜索，分类数字跟随搜索结果更新。`Ctrl+F` 回到搜索框。`↑ ↓` 选择，`PgUp` / `PgDn` 翻页，`Home` / `End` 跳到首尾。`→` 查看全文、文件列表或图片。`Ctrl+C` 复制，`Enter` 粘贴。搜索框为空时，`Delete` 删除，`Ctrl+Z` 撤销最近一次删除。搜索框有内容时，`Delete` 清空搜索。Mac 的向前删除用 `Fn+⌫`。退格只编辑文字。Tab 移到按钮后，Enter 执行当前按钮的操作。
- **快速收藏**　搜索框为空时，用 `↑ ↓` 选中一条，按 `←` 加入收藏。重复按不会取消收藏。搜索框有文字时，`←` 移动光标。`Ctrl+P`（Mac `⌘P`）始终可以切换当前条目的收藏状态。
- **取用收藏**　从其他应用按 `Ctrl+Alt+F`（Mac `⌃⇧F`）直接打开收藏，自动选中第一条。用 `↑ ↓` 选择，`Enter` 粘贴。再次按同一全局键收起面板。全局键可在设置里修改。
- **面板内切换**　按 `Ctrl+Shift+F`（Mac `⇧⌘F`）在当前列表和收藏之间切换，保留搜索词，返回时恢复原条目和滚动位置。
- **从历史打开**　单选 JSON 或 cURL，按 `Ctrl+Enter` 临时查看 JSON 或导入待发送的请求。格式有误的小段 JSON 可点「检查 JSON」查看出错位置，按 `Esc` 恢复原草稿。`Enter` 仍然粘贴。多选时和普通文本上，`Ctrl+Enter` 不执行粘贴。
- **JSON**　粘贴后按 `Ctrl+Enter` 格式化，`Ctrl+F` 查找原文，`Ctrl+Shift+C` 复制当前结果或类型。点「对比」或按 `Ctrl+Shift+M` 比较原文和剪贴板里的 JSON。`Esc` 逐层关闭查找、结果或对比。临时查看时再按 `Esc` 返回原记录，常规编辑时收起面板。
- **密钥**　按 `Ctrl+4` 进入[密钥库](docs/playbook/vault.md)。解锁后可直接搜索，`↑ ↓` 选择，`PgUp` / `PgDn` 翻页，`Enter` 看详情，`Ctrl+Shift+C` 复制所选字段。列表里按 `Ctrl+N` 新增。
- **HTTP**　把 URL 或 cURL 粘进地址栏，按 `Ctrl+Enter` 发送。`Ctrl+S` 保存请求到项目库。`Ctrl+Shift+E` 展开或收起请求，`Ctrl+F` 在当前正文里查找，`Ctrl+Shift+C` 复制响应原文。`Ctrl+Shift+H` 打开历史，`Ctrl+Shift+F` 打开收藏。列表里用方向键或翻页键选择，`Enter` 载入，`Ctrl+P` 收藏，`Ctrl+Shift+D` 删除。
- **设置**　可以输入或录制快捷键，按回车或点「保存」应用。保留组合或重复绑定会显示冲突原因，注册失败时恢复原绑定。粘贴方式和开机自启开关立即生效。缩短保留期限或退出应用前会要求确认。

## 已实现能力

### 截图与标注

在 Mac 按 `⌃⇧X`，在 Windows 按 `Ctrl+Alt+X`。也可以右键菜单栏或托盘图标选「截图」，或者点剪贴板搜索栏右侧的「截图」。历史为空时，截图按钮在空白页中。全局快捷键可以在设置中更改。截图只在主动唤起时使用鼠标所在的显示器。

- **选范围**　单击高亮窗口获取该窗口的内容，拖动框选冻结的画面，尚未选区时点「全屏」或按 `F` 选整屏。框选后可拖动选区或边缘微调，按 F 不会扩大范围。单独取窗口内容的时间是点选时，可能与冻结画面略有不同。受保护、已关闭或不支持捕获的窗口可能无法获取。
- **标重点**　选区旁的工具栏提供箭头 `A`、矩形 `R`、画笔 `P`。再按一下当前工具即可退出绘画。点色块或粗细切换下一笔的样式。按 `Ctrl/⌘+Z` 撤销，按 `Tab` 暂时隐藏或显示工具栏。
- **打马赛克**　点工具栏的方格图标或按 `M`，拖框覆盖要打码的区域。点「框选」可切换到「涂抹」，单击或拖动画笔处理不规则区域。点旁边的「中」可循环切换大、小、中三档颗粒，只影响下一笔。按 `Ctrl/⌘+Z` 逐笔撤销。复制、保存和钉住都会保留马赛克，历史原图不变。马赛克仍保留部分图像信息，分享密码等敏感内容前请先移除原文。
- **加文字**　按 `T` 或点工具栏的「T」，再点图中要写字的位置。输入时可直接看到底图，确认、复制和保存都不加文字底色。点色块或字号数字可调整当前文字，字号有 14、20、28 三档。`Shift+Enter` 换行，`Enter` 或点输入框外确认，`Esc` 放弃本段。输入时复制和撤销作用于文字。确认后再按 `Enter` 复制成图，或按 `Ctrl/⌘+Z` 撤销整段。编辑时也可直接点勾或保存，当前文字会一起导出。
- **钉住**　选区或标注完成后，点保存旁的图钉或按 `B`，图片会浮在普通窗口上方。可连续钉住多张，保留标注，不改剪贴板。拖动贴图移动，滚轮缩放，双击关闭单张。右键可复制原分辨率图片、恢复初始大小或关闭全部贴图。退出应用后贴图不保留。
- **完成**　按 `Enter` 或点勾复制，未选工具时也可双击选区。按 `Ctrl/⌘+S` 另存为 PNG。复制不会自动回贴。复制或保存失败时，即使工具栏已隐藏也能看到提示，可直接重试。
- **返回**　`Esc` 或画布右键先取消正在输入的文字或正在画的笔画。已完成标注时，按一次退出工具并保留标注，看到提示后再按一次才会放弃。继续编辑会取消这次放弃操作。点叉直接退出。
- **再次标注**　选中一张剪贴板图片或单个图片文件，点「标注」或按 `Ctrl/⌘+Enter`。大图预览中也可以标注。渲染使用原始分辨率，原始记录保持不变。取消不改剪贴板，复制的成图遵循现有历史记录、去重与暂停设置。

Mac 首次截图需要允许屏幕录制。拒绝后可在系统设置的「隐私与安全性」中修改，必要时重新打开应用。标注已有图片无需录屏权限。Windows 单独捕获窗口需要 Windows 10 1903 或更高版本和可用的图形设备。Linux 仅提供 API 工作区。

### 剪贴板历史

- 搜索后按 `→` 打开全文，自动定位正文或文件路径里的关键词。预览中的「复制」只复制当前条目。按 `Esc` 返回列表，保留搜索词和多选，可以继续合并复制。
- 选中 JSON 对象、数组或完整 cURL 命令，在底部点「打开 JSON」或「导入 API」，也可按 `Ctrl+Enter`。直接读取历史原文，不改写系统剪贴板。cURL 只导入，需手动发送。
- 临时查看 JSON 时，原稿保留光标、滚动和撤销记录。「返回剪贴板」优先回到刚才的记录，即使期间有新复制。点「设为草稿」才会替换原稿。大段 JSON 在点开时完整校验和排版，格式不对会保留原文和旧草稿。cURL 通过本机进程间通信交给 API 窗口，已有请求留在原标签，导入的请求作为独立草稿保存。
- 已有历史无法读取时会暂停写入。解除文件占用或从备份恢复原文件后点「重新载入」。新记录写入成功后才清理超出上限的旧图。
- 面板收起后，如果粘贴目标已变化、剪贴板被改写或快捷键未能发出，程序会停止粘贴并显示提示。Windows 系统通知设置可能影响显示。

- `Alt+1…9` 粘贴当前列表对应序号的内容。`Shift+Enter` 以纯文本粘贴，`Enter` 保留原格式；`Shift+↓/↑` 或 `Shift+点击` 多选，底部操作条提供「合并复制 / 合并粘贴 Enter」，按列表顺序以换行连接各条文本与文件路径，`Esc` 先退出多选。多选可以跨页。在收藏中取消一条的收藏后，合并时不再包含它。合并复制会提示跳过的非文本条数。删除单条记录后，约 7 秒内可点底栏「撤销」。
- 暂停记录后仍可粘贴已有内容，恢复时不补录。设置可选不限天数（默认）、7、30 或 90 天。确认后立即清理过期未收藏记录，启动和运行期间每小时检查。收藏和没有可靠日期的旧记录不按天清除。

- 约 180 ms 轮询系统剪贴板序列号，剪贴板被占用时等下一轮再读；支持文本、富文本（HTML / RTF）、文件列表、图片（注册 PNG / JPEG 格式或 DIB/DIBV5，经 WIC 统一转 PNG）。Mac 使用 NSPasteboard 和 ImageIO，支持多文件 URL 以及 PNG、TIFF、JPEG 等图片。
- 检测并跳过密码管理器隐私格式（`Clipboard Viewer Ignore`、`ExcludeClipboardContentFromMonitorProcessing`、`org.nspasteboard.ConcealedType`、`CanIncludeInClipboardHistory=0`）。隐私标记和内容在同一次打开剪贴板时读取。带有 `dyn.com.todesk.owner` 标记的 ToDesk 回写一律跳过，系统粘贴与主动导入仍可用。其他软件若移除全部标记再写入，副本仍可能进入历史。
- 去重置顶、粘贴过的条目置顶（仅更新时间，不产生重复记录）、收藏、500 条未收藏上限（收藏不淘汰）、图片 blob 随条目清理且不删除文件条目的原文件。
- 全部 / 文本 / 图像 / 文件 / 收藏分类（窗口足够宽时显示计数）；按完整正文与文件路径做 Unicode 大小写不敏感搜索；列表按可用宽度节选，最多取 500 字上下文并突出显示命中位置，长文全文仍可查看/复制/回贴。
- 历史持久化在 `history.json` + `blobs/`；原子写入，重启恢复；每次打开面板会清空上次搜索、回到「全部」分类并选中最新记录，新剪贴板内容在未手动浏览时自动跟随置顶。
- 列表按可用高度显示完整记录。每页前 9 条显示右侧编号，对应 `Alt+1…9`。其余记录可用鼠标或方向键选中后按 `Enter` 粘贴。正文下方显示来源进程、时间和字符数、文件数或图片尺寸。展开长文本时会减少显示条数，选中项始终留在视野内。清空未收藏会列出所有分类合计的删除条数，确认后无法撤销。
- 点「全文」或按 `→` 可查看长文本。全文随窗口宽度自动换行，复制和粘贴保留原文。`Ctrl+F` 查找，`Esc` 先关查找再关全文。点「文件列表」可查看完整路径。图片和图片文件按需加载缩略图，通常缓存 32 项。单页超过 32 行时，缓存可容纳整页。点击缩略图切换到大图，点击图片切换适应窗口和原始像素显示。任一边超过 4096 像素时使用缩放预览。
- 历史文件被占用或目录不可写时，面板会提示保存失败并回退本次修改，已有历史不变。解除占用后，需重新复制未保存的内容或重试操作。
- 复制条目回系统剪贴板（按类型写文件列表 / 图片 / 富文本 / 纯文本）；粘贴回原应用（恢复前台窗口后等待 180 ms，目标和剪贴板序列号未改变、修饰键已释放时发送 Ctrl+V）。
- 单击选中；默认双击或 Enter 粘贴；设置页可切「单击粘贴 / 双击粘贴」并持久化。
- 打开面板时记录当前前台窗口，收起面板或粘贴时把焦点还给原应用；避免隐藏面板后焦点落到桌面或其他软件。

### 全局快捷键与托盘

- 默认：`Alt+Space` 剪贴板、`Ctrl+Alt+F` 剪贴板收藏、`Ctrl+Alt+J` JSON、`Ctrl+Alt+H` HTTP、`Ctrl+Alt+X` 截图。通过 `ui.Window.register_hotkey` / `WindowHost` 注册。
- 隐藏时按快捷键显示对应功能；显示当前功能再按隐藏；显示其他功能时直接切换。
- 设置页可修改快捷键字符串并保存：校验格式、检查功能间冲突、注册失败（被其他应用占用）时在对应行显示原因并自动回滚到原快捷键；成功即写 `settings.json` 并重新注册。
- 托盘常驻图标与右键菜单（剪贴板 / JSON / API 调试 / 密钥 / 截图 / 退出）；左键打开剪贴板。托盘和窗口使用原应用图标（`platform/win/cliptools.ico`，运行时由 `cliptools_icon.h` 内嵌 PNG 生成 HICON），不再使用系统默认图标。
- 窗口管理器发出的关闭请求（如 `Alt+F4`、安装/升级/卸载时的关闭请求）会在保存草稿后清理资源并退出。若最新编辑无法保存，[退出提示](#草稿保存失败时)会让你选择下一步。

### JSON 编辑器

- Windows 使用 RichEdit，Mac 使用 NSTextView。两端支持多行输入、行号、自动缩进、撤销与重做。按 `Ctrl+F` 查找原文，回车查找下一处。解析错误会显示行列并定位到错误附近。
- 点击带加减号的行号折叠或展开多行对象和数组。一次折叠一处，编辑或查找时展开。为保证操作响应，最多着色前 512 个词法单元，超过 16,384 个 UTF-16 单元的文本使用纯色。

- 无损解析/格式化/压缩：保留任意精度数字原文和对象字段顺序；编辑时实时校验，错误信息带行列并在编辑器内红色波浪 + 行号红标定位。
- 对比会按 JSONPath 列出新增、删除、修改和类型变化，行号按格式化后的文本计算。`↑ ↓` 选择差异，`PgUp` / `PgDn` 翻页，`Enter` 打开并排编辑并定位到选中的差异。即使新 JSON 压成一行，也保留原文并定位到对应字段。左侧只读，删除行有红色标记。右侧可编辑，撤销与原稿相互独立。`Esc` 返回差异表，再按一次返回原稿。
- 转义 / 反转义；TypeScript 类型生成（数组联合类型去重排序、空数组 `unknown[]`、保留字段顺序）。
- 过滤表达式：`.key`、`[n]`、`["带点的.key"]`、`['key']`、`.map(x=>...)`、`.filter(x=>...)`、`=== / !== / == / !=` 与 JSON 字面量比较；不是 JS 执行环境。
- 从剪贴板导入、复制结果、过滤预览 / 采用结果 / 清除过滤。过滤失败时保留原文并提示原因，修正后才能采用或复制过滤结果。
- 当前文本、过滤表达式和过滤前原文保存在 `json_draft.json`，停止输入短暂空闲后、收起面板或退出时写入，重启后恢复；过滤预览期间上方文本框显示并可编辑原文，过滤预览只读并随原文实时更新，按 `Esc` 恢复原文不会丢失编辑。

### 从第一次请求到回归测试

1. 点面板顶部的「API 调试」打开独立窗口，填地址或粘贴 cURL。要发 JSON，空白请求页可选「创建 JSON 请求」。在「参数」里增删、停用查询参数，地址栏会同步变化。
2. 在「测试」里填写预期状态码和正文中应出现的原文，每项都可留空。也可填 JSON 字段 `$.items[0].id` 和预期值 `42`，或 `$.status` 和 `"ready"`。支持字符串、数字、布尔值和 null，类型必须相同，数字按原字面比较。按 `Ctrl+Enter` 发送。正文匹配区分大小写，格式化后的空格不会改变匹配结果。
3. 在左栏点「新建项目」，填写「商城」。右键项目或点行尾「…」，选「新建文件夹」，输入「订单」。从该文件夹点「新建请求」后，按 `Ctrl+S`（Mac 用 `⌘S`）只需填写「查询订单」。也可以先编辑请求，再在保存页点「选择位置」或按 `Ctrl+P`（Mac 用 `⌘P`）。搜索项目或文件夹，用 ↑ ↓ 选择，按 Enter 确认位置。点「新建文件夹」可在保存时一起创建。取消不会留下空目录。已有请求可用 `Ctrl+S` 直接保存，点「另存」需更换名称或位置。仍支持粘贴完整路径 `商城/订单/查询订单`。未归属项目的请求首次保存到无活动环境的项目时保留当前响应。编辑地址后标明「上次响应」，不会自动重发，关闭后不恢复响应正文。
4. 将地址改成 `{{baseUrl}}/orders`。请求头、认证、正文和表单也能引用变量。点「补齐变量」一次填写缺失的值，保存并使用。点「环境」切换当前项目的配置，核对目标主机再发送。历史记录重放时使用项目当前环境。
5. 在项目、文件夹、搜索结果或「用例变更」分组旁点「批测」。缺少断言时点「设置预期」，填好并保存后点「返回批测」。点「查看请求」核对查询参数、表单、JSON 正文和断言摘要，再执行。预览不展开环境变量，按常见敏感字段名遮挡，非结构化正文及大于 64 KiB 的正文不展开。默认选中有断言的 GET、HEAD、OPTIONS。其他 HTTP 方法和 gRPC 需手动勾选。WebSocket、文件上传和跳过证书校验的请求请单独调试。可以停止队列、只看失败项或打开原请求排查。「查看响应」直接看本次结果，正文和响应头分开查看，无需重发。预览只在内存中保留，每条最多约 64 KiB，每轮总计约 8 MiB。切到别的标签仍可查看，最近两轮结果保留到关闭 API 窗口。在响应页点「编辑请求」，保存修改后点「返回结果 → 复测失败项」，核对后再运行。

在项目树、搜索结果、「用例变更」和「管理项目」中，右键条目或点行尾的「…」打开菜单。用 ↑ ↓ 选择操作，按 Enter 确认。搜索结果中按 `F2` 可以直接改名。

- **移动请求或文件夹**　选「移动到…」，搜索同一项目内的目标文件夹，也可以选项目根目录。点选或用 ↑ ↓ 选中位置，再按 Enter 或点「移到这里」。Esc 先清空搜索，再取消移动。同名条目不会被覆盖。已打开的标签会跟随新路径，未保存的修改仍留在标签中。
- **删除**　先核对完整位置，按 Esc 可以取消。删除已打开的请求会保留编辑中的草稿。文件夹有子项或项目有关联环境时，先处理其中的内容。

### 切换任务

- cURL 导入报错后，发送按钮和快捷键暂停。重新粘贴有效命令、修改地址或点「返回原请求」后，核对目标再发送。导入和返回都不会主动发送。
- 看到请求历史或收藏列表时，`Ctrl+P` 切换当前记录的收藏状态。回到响应页后，`Ctrl+P` 搜索项目中的请求，按上下键选择，Enter 打开。同一路径会回到已有标签。按 `Ctrl+N` 新建，`Ctrl+Tab` 切到下一项，`Ctrl+Shift+Tab` 返回上一项，`Ctrl+W` 关闭。关闭有改动的标签前会提示。请求发送中或 WebSocket 连接期间，先结束当前操作再切换。
- 标签栏保持一行。用滚轮或左右箭头浏览，点击标题才切换。悬停可看名称，圆点表示未保存。同屏内方法和短标题相同的标签会附上位置序号。点标签上的 × 可直接关闭该标签。
- 点「全部标签」按名称、路径、方法或 `#编号` 查找已打开的请求和草稿。用上下键选择，按 `Enter` 切换，按 `Esc` 返回。标签栏和搜索结果隐藏 URL 的用户信息、查询参数和片段。
- 「关闭其他」保留当前请求，「全部关闭」会留下一个空白请求。搜索只筛选列表，不缩小关闭范围。若待关闭的标签有未保存的修改，窗口会一次列出关闭范围和未保存数量。点「取消」或按 `Esc` 可保留整批。
- 拖动项目树与编辑区之间的分隔条调整宽度。窗口较窄时用「项目库」打开侧栏。高度充足时，发送后可拖动请求和响应之间的分隔条。GET 没有自定义请求头时，默认收紧上半区，给响应正文留出空间。按 Esc 返回上一级，回到编辑器后再按可最小化。

### 让 Agent 准备测试

在 API 窗口的项目侧栏底部点「接入 MCP」复制 Codex 命令或 MCP JSON，使用日常运行的可执行文件路径配置客户端。命令执行后重新连接客户端。安装目录变化时需更新命令路径。开发时确保 MCP 与窗口使用同一 `CLIPTOOLS_DATA_DIR`。Linux 还要使用同一 `XDG_CONFIG_HOME`。

> 阅读本项目订单接口代码。用 cliptools 在「商城/订单」下分别创建查询成功、参数非法的用例。使用 {{baseUrl}} 和 {{token}}，按代码填写请求参数、预期状态码和响应关键字，并将这批请求的 group 设为「订单查询」。保留其他请求，不发送网络请求。

打开「用例变更」查看新建和修改的请求。同一项目可用可选的 `group` 字段合并同名任务，未指定时按最近写入时间分组。分组按路径保留最新变更。未修改的标签自动同步，旧断言结论随之清除。手动改过的标签会提示冲突，可保留本地副本并打开新版。目录、搜索和分组批测只使用已保存的请求，发送前若项目库变化，需要重新核对。

程序以 `--mcp` 参数启动本地 stdio 服务。`list_requests` 返回请求路径、方法和版本号。`save_request` 创建或完整替换请求，覆盖时需带最新的 `revision`。断言字段为 `expectStatus`、`expectText` 和 `expectJson`。后者按 `{"path":"$.id","value":"42"}` 填写，`value` 是 JSON 值的原文。客户端应先核对同名条目，版本冲突后重新读取。两个工具均不能执行请求、列出环境值或读取已保存的正文。请只接入可信客户端，在桌面端核对请求内容、地址和变量用途后再发送。避免在名称、URL 和请求样例中填入真实秘密。

### WebSocket 和 gRPC

- 选择 WebSocket，输入 `ws://` 或 `wss://` 地址并连接。输入消息后按 Enter，或在「编辑消息」里编写多行文本。收到预期文本才通过消息断言。支持手动断开。每条消息最多 4 MiB，二进制帧只显示大小，窗口保留最近约 1 MiB 的消息记录。
- 选择 gRPC，输入 `grpc://主机:端口` 或 `grpcs://主机:端口` 并调用以列出服务。追加 `/包名.服务` 查看方法，再追加 `/方法` 发送 JSON 请求。默认使用服务器反射，也可在「服务」中指定本机 .proto 绝对路径，依赖文件放在同目录及其子目录。以 `-bin` 结尾的元数据用 Base64 填写。成功状态码为 0。
- 支持一元调用与有限的流式调用。客户端流用 JSON 数组，服务端流在结束后一起展示，最多 1024 条，响应上限 4 MiB。没有实时双向流控制台。Mac 直接启动应用包内的 `Contents/Helpers/cliptools-grpc`。Linux 仅启动主程序同目录的 `cliptools-grpc`，请求数据通过本地套接字传递，取消时回收子进程。Windows 每次调用会在临时目录启动内嵌的 gRPC 子进程，结束后清理。禁用临时目录执行的策略可能阻止该功能。

### HTTP 调试

- 「请求体 → 原始文本」支持多行编辑。按 Enter 换行，Ctrl+F 查找，Ctrl+Z 撤销，Ctrl+Y 重做，Ctrl+Enter 发送。手动点「格式化 JSON」保留大整数和字段顺序，失败时定位错误并保留原文。
- 切换表单和原始文本后，草稿保留两边的输入。发送时只使用当前选中的请求体。Windows 换行和 LF 换行均可使用，混用时编辑后会统一为 LF。

- 点方法名选择常用方法或输入自定义方法。URL 输入框支持直接粘贴 cURL，只导入不发送。请求头、请求体、认证与选项分开编辑。历史和收藏可以按方法或 URL 搜索。
- 完整的 JSON 对象或数组响应在 256 KiB 以内自动排版，可以切回原文。正文视图复制原文，响应头视图复制头信息。未截断的正文可以另存为文件，包括二进制内容。
- Basic 密码和 Bearer 令牌在认证页遮挡。Authorization、Proxy-Authorization、Cookie、X-API-Key 与 X-Auth-Token 请求头默认隐藏值。复制 cURL 仍含认证内容。

- Windows 使用 WinHTTP，Mac 使用系统 libcurl，Linux 在事件循环中驱动 libcurl multi。三端支持取消、0.1–300 秒超时（连接超时上限 15 秒）、自动解压（gzip/deflate）、最多 4 MB 响应读取并标记截断、禁止系统代理、重定向开关（默认最多 10 次）、跳过证书校验开关（默认校验）。
- 请求编辑：方法、URL、可启用/停用的请求头列表、请求体（无 / 原始文本 / 表单编码 / multipart 单文件和普通字段）、认证（无 / Basic / Bearer）、超时、重定向与证书校验开关；认证与 `Authorization` 请求头冲突会提示。
- 上传文件在本次选择时读取，请求总计最多 4 MiB。文件内容和路径不随请求保存，再次载入后需重新选文件。
- 收到响应后显示状态码、耗时、大小和正文。发生跳转时显示最终 URL，二进制或截断的响应会单独提示。点「响应头」可展开或收起头信息。请求发送中可取消，最小化后请求继续运行。
- 请求超时按总耗时计时：到达设定超时时间会中止请求并显示超时错误，不依赖 WinHTTP 默认的分段空闲超时；默认发送 `User-Agent: cliptools/0.1`。
- cURL 导入/导出：兼容 Bash 与 Windows CMD 引号和续行、常用参数、表单与重复头；在 URL 栏粘贴 cURL 命令时自动识别并保留已有草稿，只解析文本，不执行 shell、不读文件、不执行变量/命令替换。
- `http_history.json` 按完整请求去重，保留最近 100 条未收藏请求和全部收藏。写入失败时列表恢复到操作前的状态。若历史无法读取，仍可发送请求，程序会保留原文件并在下次发送时重试读取。
- 各标签的请求草稿、顺序和当前选择保存在 `http_draft.json`，短暂空闲或关闭窗口时写入，重启后恢复。响应和本次选择的文件仅在内存中保留。
- 项目库、环境、HTTP 草稿、历史和收藏均加密保存。Windows 使用当前用户的 DPAPI。Mac 使用系统钥匙串保管私钥，通过 Security 框架的 ECIES 和 AES-GCM 保护文档。Linux 使用[账户文件密钥](#linux-api-工作区)。兼容的旧明文历史和草稿会在下次写入时受到保护。不要将文件直接移到其他账户或用旧版程序覆盖。读取或解密失败时保留原文件。
- 保护范围仅限上述文件。当前账户下运行的程序仍可能读取内容。剪贴板历史、JSON 草稿、导出的响应和手动复制的 cURL 可能含明文。复制模板不会展开环境变量，直接填写的凭据仍会复制。
- API 窗口复制 cURL 时，检测到直接填写的 Basic 或 Bearer 凭据、URL 用户信息、常见敏感请求头、查询或表单字段，会加上排除历史标记。仍可主动粘贴，cliptools 不会把标记过的命令再存进历史。原始正文和自定义字段无法保证识别，其他应用也可能忽略标记。建议凭据使用环境变量。

### 草稿保存失败时

JSON 和 API 草稿会在编辑后自动保存。主文件写入失败时会提示并自动重试。退出时如果主文件仍不可写，程序会尝试将最新修改保存在同一数据目录的 `pending/` 中，下次启动优先恢复。HTTP 恢复副本使用相同的数据保护，JSON 恢复副本仍为明文。

- 两处都无法保存时，窗口会保留当前编辑。按 Esc 或选「返回编辑」可以继续修改或自行保留内容。排除磁盘空间、权限或占用问题后，选「重试并退出」。只有明确选「放弃修改并退出」才会丢弃未保存的修改。系统强制终止进程时无法保证弹出提示。
- 主文件或恢复副本读取失败、格式不兼容时，两份文件都会保留，自动保存暂停。请先另存编辑内容，备份并修复文件或使用兼容版本重新打开。JSON 正文可以未写完，也可以为空。
- 剪贴板历史、HTTP 历史和 HTTP 草稿会检查版本和支持的字段，包括受保护文件内层。超前版本不会按旧格式覆盖。已支持的无版本旧明文文件仍可读取。

### 设置

- 可选单击或双击粘贴。五个全局快捷键支持直接输入或按键录制，点击保存生效。
- Windows 开机自启开关：开启时写入当前用户启动项 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\cliptools`，命令为 `"<程序完整路径>" --autostart`；登录 Windows 后以 `--autostart` 启动时只在托盘后台运行，不弹出面板。开关状态以注册表为准，会识别任务管理器/系统设置里的禁用状态，重新开启会清除禁用标记；正常启动时会刷新已有启动命令，设置隔离目录后跳过刷新。卸载时一并清理启动项。
- `settings.json` 的 `pluginHotkeys` 保存五个全局唤起快捷键，键名为 `com.cliptools.clipboard`、`com.cliptools.clipboard.favorites`、`com.cliptools.json`、`com.cliptools.http` 和 `com.cliptools.screenshot`。
- `clipboardPasteGesture`、`clipboardPaused` 和 `retentionDays` 分别保存粘贴方式、暂停状态和保留天数。首次运行没有设置文件时使用默认值。旧版缺省字段和未知插件仍可兼容。
- 已有设置为空、无法读取、JSON 损坏、键重复，或暂停字段类型错误时，Mac 和 Windows 会暂停记录并保留原件。点剪贴板上的「已暂停 · 修复设置」，修复 `settings.json` 后选「重新读取」。也可确认「备份并重置」，原件保存到 `settings.json.damaged`，已有备份不会被替换。重置后仍暂停，手动恢复只记录之后的新复制内容。

## 当前边界

- **平台**支持 Windows 10/11 和 Apple Silicon Mac。Linux 提供 API 项目管理、HTTP、WebSocket、gRPC 和用例 MCP。剪贴板工具箱、截图标注、全局热键和个人密钥库仍仅在 Windows 和 Mac 提供。
- **界面**分为浮动面板和独立 API 窗口。面板默认大小为 840×680，最小为 560×480，可拖动边缘调整并记住大小。唤醒时按鼠标所在屏幕的工作区和缩放比例调整。
- **编辑器**：JSON 和 HTTP 原始请求体支持查找，不支持批量替换。
- **API** 目前使用本机项目库，断言支持状态码、包含文本及 JSON 字段相等。暂不支持脚本断言、Postman 集合导入、共享同步和 OAuth 授权流程。
- **剪贴板**：不支持列表右键菜单。批量清空和按日期清理无法撤销。

## 代码结构

在 macOS、Windows 与 Linux 之间交接开发时，请使用同一提交或同一份源码快照。参见[项目协作规范](AGENTS.md)、[工具接入与三端验收](docs/playbook/desktop.md#三端验收)和[仓库内的跨平台 Skill](.agents/skills/cliptools-cross-platform/SKILL.md)。

```text
package.cmd              Windows 构建、便携包及安装包入口
package.blood            依赖、FFI 链接配置（ui / ui.app / ui.desktop + ct_* C 适配层）
main.blood               提供 Host / WindowHost / Platform，按 --mcp 选择本机服务或 ui.run
types.blood              数据类型、HTML→文本、xxHash64、内容指纹
settings.blood           设置读写（settings.json，当前格式，原子写入）
ui/vault.blood           密钥页状态、项目关联、授权与复制
ui/draw_vault.blood      密钥库列表与表单
platform/grpc/vault/     双端 KDBX、MCP、进程启动与配置文件兼容
hotkeys.blood            快捷键解析、冲突检测、虚拟键与双端修饰键映射
store.blood              剪贴板历史（history.json + blobs，去重/收藏/搜索/分页/清理）
drafts.blood             JSON/HTTP 草稿读写（json_draft.json / http_draft.json）
clipboard.blood          剪贴板条目捕获与按类型回写
mcp/                     本机 stdio 服务与工具定义
platform/grpc/           动态 gRPC 客户端、密钥服务和协议样本
platform/grpc_frame.h    三端共用的 gRPC 请求帧编码
installer/macos/         原生应用包、登录项清单与 DMG 构建脚本
platform/linux/          API 窗口、GTK 编辑器、文件选择、HTTP / WebSocket、gRPC 和本机数据保护
scripts/build.py         三端统一构建、显式版本变更、打包和清单核对
scripts/dependencies.py  核对 Blood 版本和锁定依赖
scripts/ci.py            安装固定工具链、核对标签和收集分发包
scripts/release.py       核验三端产物并从草稿发布 GitHub Release
scripts/artifacts.py     源码摘要、构建目录锁、成套切换和失败回滚
scripts/native_workspace.py  核对官方依赖来源和版本，组装临时桌面工作区
scripts/windows.py       Windows 原生链接检查、全量测试和带符号构建
scripts/linux.py         使用锁定的 Blood Linux 桌面依赖构建
platform/shot*.h         两端共用的选区、画笔、标注和工具栏绘制
platform/mac/mac_shot.m  ScreenCaptureKit 单帧截图与 CoreGraphics 导出
platform/win/win_shot.c  Win32 截图浮层与 GDI+ 标注，win_capture.c 负责窗口捕获
platform/mac/            AppKit、剪贴板、编辑器、IPC、钥匙串及网络适配
tests/macos/             原生集成测试与协议回环
platform.blood           ct_* C 函数的 Blood FFI 声明与缓冲/字符串包装
platform/win/
  win_clipboard.c         剪贴板富格式/HDROP/PNG+DIB(WIC)、PNG 缩略图 RGBA 解码、开机自启注册表项、命令行参数、前台判断、粘贴模拟、居中、托盘、窗口图标、GUI 子系统指令
  win_ws.c / win_grpc.c   WebSocket 会话、gRPC 子进程和取消
  win_library.c           Windows 数据保护、项目库写锁和 MCP 管道
  win_workspace.c         独立 API 窗口复用、唤醒和 cURL 传输
  win_http.c              异步 WinHTTP 发送、取消、超时、重定向、解压、响应二进制编码
  cliptools.ico           应用原始图标（含 16–256 多尺寸 PNG）
  cliptools_icon.h        从 ico 提取的 32×32 / 64×64 PNG 字节数组（供运行时生成 HICON）
json/                     无损 JSON AST/解析/格式化、过滤表达式、转义与 TypeScript 类型
http/
  library*.blood          项目、环境、版本冲突和持久化保护
  templates.blood         变量替换与响应断言
  model.blood             请求/认证模型、URL 查询与表单编码
  curl.blood              cURL 导入导出（只解析文本）
  client.blood            请求校验构建、HTTP 结果解析、错误文案
  store.blood             HTTP 历史/收藏持久化、请求 JSON 编解码、去重与上限
ui/
  state.blood             State / Msg 与剪贴板纯状态转换
  clip_tools.blood        临时打开 JSON、从剪贴板历史导入 cURL
  list_cursor.blood       密钥和 API 项目搜索的选中、滚动与可见范围
  vault_navigation.blood  密钥列表搜索、分页和焦点
  curl_copy.blood         判断导出的 cURL 是否需要排除历史标记
  project_popup*.blood    项目菜单、新建、重命名、删除确认与回归测试
  save_request*.blood     保存位置搜索、文件夹预览、另存与回归测试
  work*.blood             API 窗口、标签、项目树、环境变量与版本同步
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
  releases.blood          本机版本与手动下载入口
  run.blood               Runner 主循环、服务副作用、定时器、托盘、快捷键注册
  widgets.blood           文本/输入框/按钮辅助
scripts/verify.py         当前系统的共享检查、原生构建与自动化验收
tests/api_workspace.py    真实二进制的用例 MCP、权限边界与版本冲突验证
tests/grpc_frames.py      原生编码器和 Go 读取器的共用字节样本校验
tests/loopback.py         三端本机 HTTP、WebSocket 和 gRPC 测试服务
tests/windows/portable.py 便携包内主程序、助手与通信回归
tests/linux/window.py     隔离 X11 和 Wayland 下的项目树保存与重启
installer/
  cliptools.iss           Inno Setup 安装包脚本（中文界面、当前用户安装、关闭运行中的实例后升级/卸载、清理开机自启项）
  build-installer.ps1     Windows 构建入口、图标、字体、gRPC 及构建标识注入、编译安装包
  package-portable.ps1    归档 EXE、快速上手和第三方许可
  ChineseSimplified.isl   Inno Setup 官方简体中文翻译
*_tests.blood             各模块单元测试（`blood test` 全部执行）
package.lock              依赖锁定（Blood 0.0.26 官方包）
```

## 验证

三端共用 [scripts/verify.py](scripts/verify.py)。在仓库根目录执行，首个失败步骤会停止验收。完整命令与[平台能力、数据隔离和手动复测](docs/playbook/desktop.md#三端验收)配套使用。

| 场景 | macOS / Linux | Windows PowerShell |
| --- | --- | --- |
| 共享逻辑、FFI、Go 和辅助脚本 | `python3 scripts/verify.py --shared` | `py -3 scripts/verify.py --shared` |
| 含原生构建和集成测试 | `python3 scripts/verify.py` | `py -3 scripts/verify.py` |

支持 Go 竞态检测的主机可加 `--race`。Mac 和 Windows 完整验收会测试合成密钥库，Windows 从 `-PortableOnly -NoBump` 便携包解出程序与助手。Linux 完整验收使用 GTK 构建、本机回环服务、Xvfb 和 Weston，覆盖右键创建、保存、重启与重命名。单独运行 Linux 的 `blood test` 前要同时隔离 `CLIPTOOLS_DATA_DIR`、`XDG_CONFIG_HOME` 和 `XDG_DATA_HOME`，以免使用日常账户的 API 文件密钥。

从 ZIP 解压后，使用隔离的数据目录测试。保持项目库打开，通过 MCP 写入两条仅指向本机测试服务的 GET 请求。先确认没有自动发送，再批测一条成功、一条预期不符的请求。查看失败响应应不增加请求次数。修改断言后按 Ctrl+S，返回结果并复测失败项，核对服务端只收到一次复测。gRPC 回环测试可用 `go -C platform/grpc run ./testdata/health.go` 启动，按输出地址调用，验证后关闭。

- Blood 单元测试覆盖 JSON、cURL、设置、快捷键解析、剪贴板存储与搜索片段、缩略图等比缩放、富文本片段/PNG 尺寸解析、HTTP 请求构建/URL 编码/响应解析、HTTP 历史/收藏、草稿读写和平台 FFI 冒烟。

以下记录为过往版本的验证范围。

- Windows 11 实际窗口联调已验证：剪贴板文本/文件列表/图片捕获与回写、收藏、搜索与键盘选择/分页/Home/End、`Ctrl+C`/`Ctrl+P`/`Esc`/`Delete`、粘贴回另一个应用（键盘 Enter、双击、单击粘贴均验证）、收起后前台窗口恢复；JSON 粘贴/格式化/复制结果/过滤/采用/TypeScript/错误提示、草稿重启恢复；cURL 导入 + 本地 HTTP 请求 + 响应展示/复制响应/取消/无效 URL 清旧响应、HTTP 历史/收藏/载入/清空/删除、草稿重启恢复；设置保存、无效/冲突校验、被其他应用占用时回滚；全局快捷键显示/隐藏与 `Ctrl+1/2/3` 切换；退出应用。
- 开机自启已验证：设置页开关、`HKCU\...\Run\cliptools` 写入与删除、重开设置/重启后状态恢复、任务管理器禁用标记识别与重新开启时清除、`--autostart` 启动隐藏到托盘且快捷键可唤起、卸载清理启动项。
- 安装包已验证：交互向导中文界面与默认安装路径、静默安装（自定义目录与默认当前用户目录）、开始菜单快捷方式、已安装程序运行、运行中覆盖升级（先优雅退出并保留隔离数据目录草稿）、运行中静默卸载（进程退出、安装目录与卸载注册表项清理）与卸载后数据保留；安装包与程序图标均提取正常。
- `blood lint` 退出码为 0（仍会打印来自官方依赖包与本项目的部分 advice，属于风格建议，不阻塞构建）。
