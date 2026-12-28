# 构建、版本与分发核对

从包含 `package.blood` 的目录运行。依赖与启动方式见 [README](../../README.md#快速开始)，桌面功能验收见[三端验收](desktop.md#三端验收)。本地构建命令不会安装或上传应用。推送版本标签会触发 [Desktop CI](../../.github/workflows/ci.yml)。

## 选择命令

| 目的 | macOS | Windows x64 | Linux |
| --- | --- | --- | --- |
| 日常构建 | `python3 scripts/build.py` | `py -3 scripts/build.py` | `python3 scripts/build.py` |
| 完整自动化 | `python3 scripts/verify.py` | `py -3 scripts/verify.py` | `python3 scripts/verify.py` |
| 本地分发包 | `python3 scripts/build.py --archive` 生成 DMG | `py -3 scripts/build.py --archive` 生成便携 ZIP | `python3 scripts/build.py --archive` 生成 tar.gz |
| 核对本地构建 | `python3 scripts/build.py check` | `py -3 scripts/build.py check` | `python3 scripts/build.py check` |

- 生成 Windows 安装包另用 `.\package.cmd` 或 `py -3 scripts/build.py --installer`，需要 Inno Setup 6。`-BuildOnly` 生成已嵌入资源的 EXE，`-PortableOnly` 生成便携包。旧的 `-NoBump` 仍可传入。`-GrpcOnly` 会完整重建匹配的 EXE，停止向 `-GrpcTargetPath` 指定的未知程序原位注入助手。
- Windows 的 Blood 0.0.24 会检查外部 C 源码预处理后的每一行，Windows SDK 头文件中的内联汇编也可能导致拒绝链接。[Windows 入口](../../scripts/windows.py)和 Linux 共用[临时工作区](../../scripts/native_workspace.py)，按 `package.lock` 取出已校验的官方包作为成员。Windows 保留原始 C 文件和编译器头文件。升级时同步复核 `BLOOD_COMMIT` 与锁定依赖集合，运行 `python3 tests/test_native_workspace.py` 并在 Windows 实际构建。
- Mac 保留 `bash installer/macos/build-app.sh [--dmg]` 入口。应用默认采用临时签名，签名和磁盘映像分别验证。对外分发前还需要按目标渠道检查签名、公证和权限。
- Linux 保留 `python3 scripts/linux.py` 入口。自定义 `build … -o 路径` 时使用独立的输出目录。`build/cliptools` 是本地启动脚本，直接执行清单指定套件内的原生程序，`build/cliptools-grpc` 是配套助手副本。升级自使用符号链接的旧构建时，先运行一次 `python3 scripts/linux.py` 切换入口。跨机优先传 tar.gz，包含主程序、助手、Go 及模块许可、Blood 许可和说明。目标机仍需兼容的动态库和图形环境。
- 复用上次完整构建时给打包命令加 `--skip-build`，旧 Windows 入口用 `-SkipBuild`。程序先核对源码、平台、架构、构建参数、工具版本和既有文件，再复制整套运行文件打包。源码或依赖有变化、助手或符号损坏、缺少清单时，去掉跳过参数重新构建。

## 版本变更

`python3 scripts/build.py version` 查看当前版本。三端使用 `X.Y.Z`，每段为 0 至 65535 的十进制整数，无多余前导零。Windows 安装器的四段资源版本补末段 `0`。旧四段项目需明确选定三段版本，构建不会自动裁去第四段。

只有确定要调整版本时才执行 `python3 scripts/build.py version --set X.Y.Z`。用目标数字替换 `X.Y.Z`，Windows 将 `python3` 换成 `py -3`。该命令只原子替换 `package.blood` 的版本字段。核对差异后再运行验收和打包。后续构建失败会保留这次显式选定的版本。

## 标签发布流程

1. 在同一分支修复问题、补充测试并确定版本。升级 Blood 时核对[官方发行包](https://github.com/anomalyco/blood/releases)、`package.blood`、`package.lock` 与 [CI 安装脚本](../../scripts/ci.py)中的三端摘要、官方校验清单和 Windows 安装脚本。首次运行按锁获取依赖，锁文件被改写时验收失败。
2. 向 `main` 提交 PR，等待三个原生环境全部通过。可以从 Actions 手动运行同一工作流。每个任务先执行统一验收，Linux 与 Mac 加跑 Go 竞态检测。再复用核验过的程序打包。Windows 从便携包测试实际 EXE 和内嵌助手，安装包须使用相同 EXE 和构建标识。
3. 合并后拉取最新主线与标签。确认合并提交的文件树与通过验收的代码一致，`package.blood` 的版本与目标标签一致，且该标签尚未使用。将下列占位符替换成实际版本，并把 `MERGE_SHA` 设为合并提交。只推送这一个带注释的标签。

   ```sh
   git fetch origin main --tags
   git tag -a vX.Y.Z "$MERGE_SHA" -m "cliptools X.Y.Z"
   git push origin refs/tags/vX.Y.Z
   ```

4. 在 GitHub Actions 的 Desktop CI 中核对 `push` 事件、标签和提交。仅接受与源码版本完全一致的 `vX.Y.Z`。从运行页的 Artifacts 下载各平台产物。PR 与手动分支构建保留 7 天，标签构建保留 90 天，受仓库保留期限限制。构建任务仅有 `contents: read`。只有版本标签推送且三端均通过，才会调用 [Publish Release](../../.github/workflows/release.yml)。普通 PR 和手动运行 Desktop CI 不发布。

| 运行环境 | 分发文件 |
| --- | --- |
| Windows x64 | `cliptools-X.Y.Z-windows-x64.zip` 和 `cliptools-X.Y.Z-setup.exe` |
| macOS arm64 | `cliptools-X.Y.Z-macos.dmg` |
| Linux x86_64 | `cliptools-X.Y.Z-linux-x86_64.tar.gz` |

[发布脚本](../../scripts/release.py)使用原标签提交检查所有构建清单、平台和文件摘要，确认 Windows 两个包的构建标识和 EXE 摘要一致。只有发布任务使用 `actions: read`、`contents: write`。它先建立草稿，上传上表四个文件、对应四份 JSON 和一份汇总的 `SHA256SUMS.txt`。GitHub 返回的九个资产摘要和远端标签都核验通过后才公开给仓库读者。不发布符号、执行文件以外的中间产物或测试数据。

如上传中断，在原标签任务中重跑失败的发布作业。补发旧版本时，在 `main` 运行 Publish Release，输入该仓库 Desktop CI 已成功的标签推送运行编号 `run_id`。原始产物必须仍在保留期内。脚本只续传自己创建的同版本草稿，遇到同名不同内容或其他草稿时停止。已发布且摘要相同的版本可重复核验，不覆盖已有文件。

解开每个 Actions 外层压缩包后，先在解压目录运行 `sha256sum -c SHA256SUMS.txt`，Mac 可用 `shasum -a 256 -c SHA256SUMS.txt`，Windows 用 `Get-FileHash -Algorithm SHA256` 对照清单。再按下节核对每个分发文件与同名 JSON。三端的 `source.sha256` 应一致。工作流只收集表中的分发文件、同名清单和校验值，符号文件留在构建目录。

下载或运行环境故障可重跑同一提交。若标签发布后需要修改代码，重新走 PR 与新补丁版本流程，保留旧标签的提交指向。安装、升级、签名与公证等人工验收分开记录。

## 清单核对

[构建入口](../../scripts/build.py)把主程序、助手、许可和资源写入同一文件系统上的临时目录。打包完成后再次计算源码摘要。任何原生工具返回失败、产物不全、源码变化或打包改写运行文件都会中止切换。

- `build/cliptools-build.json` 指向最近成功的 `build/sets/<set>/`，其中也有同一份清单。`source.sha256` 对按相对路径排序的项目文件摘要表计算 SHA-256，包含未提交改动和新增源码，不依赖 Git 元数据。ZIP 本身的 SHA-256 另行记录。`source.locks` 单列 `package.lock`、`go.mod` 和 `go.sum`。Linux 构建和源码摘要共用 [source_files](../../scripts/artifacts.py) 发现新增的 Blood 命名空间，忽略构建目录与依赖缓存。新增原生源码目录或文件类型时同步检查核对范围。
- `target` 与 `tools` 记录系统、架构、编译参数及工具版本。`files` 保存资源注入和签名之后的各文件 SHA-256。`package` 指定本次生成的分发包。只构建程序时该值为空，旧分发包保留原有清单。
- 分发包旁的 `<完整文件名>.json` 是该次打包的固定记录。将两者和同一份源码交接到新目录，可运行 `python3 scripts/build.py check --package 分发包路径`，Windows 使用 `py -3`。命令核对源码与分发包摘要，无需原来的 `build/sets`。要核对本地整套运行文件，使用不带 `--package` 的 `check`。摘要用于识别文件变化，清单的可信来源和平台签名仍需另行确认。
- Windows 在注入前生成供崩溃日志使用的 `build_id`，另对最终 EXE 计算摘要。`build/symbols/<build_id>/` 保留最终 EXE、对应 PDB 和清单。新归档通过 [resolve-crash.ps1](../../installer/resolve-crash.ps1) 校验后再符号化，旧归档会提示缺少清单。PDB 只留在开发机。

## 失败与复测

输出目录同一时间只允许一个构建进程写入。新套件准备好后才更新常用路径，最后原子替换当前清单。可捕获的切换错误会回滚已替换的路径。整组常用路径逐个更新，自动化读取时以成功清单指定的套件为准。强制杀进程、掉电或磁盘故障可能中断回滚，重启后先运行 `check`，保留原套件和残留的 `.previous-*` 目录，必要时重新构建。

构建不会自动清理历史套件。Linux 进程通过自身可执行文件定位同目录的助手。清理旧目录前确认没有进程仍在使用它，并保留当前清单对应的套件、需要追溯的分发包和 Windows 符号。

1. `python3 tests/test_build.py` 用合成文件和模拟编译器覆盖版本修改、助手、主程序、资源注入、打包、切换失败、并发、同版本拒绝复用与符号匹配。Linux 完整验收另用[真实编译失败回归](../../tests/linux/build_failure.py)核对旧程序和助手。
2. 在干净副本完成本机完整验收。生成分发包，核对本地清单，再将包和同名附加 `.json` 的清单放到另一份同源副本核对。更改测试源码一行且保留版本，跳过构建应失败，原包及清单不变。
3. 在对应系统复测包内程序和原生助手。Windows 检查安装器版本、图标、字体、GUI 子系统、升级关闭及崩溃符号。Mac 检查应用包签名、挂载 DMG 后的助手与权限。Linux 在空目录解压后运行受隔离的用例 MCP 和本机协议回环。实际安装、签名、公证和对外发布分别记录。

## Mac 签名与升级

macOS 会校验应用的代码签名身份。临时签名随构建变化，系统设置中勾选的旧条目可能不再匹配新版。持续使用同一 Apple 开发团队的 Developer ID Application 身份、现有包标识和稳定安装路径。首次从临时签名切换时仍可能需要重新授权。签名不授予权限，也不包含公证。

- 本机用 `security find-identity -v -p codesigning` 确认钥匙串中有可用的 Developer ID Application 身份。将该证书的 40 位十六进制指纹设为 `CLIPTOOLS_MAC_SIGN_IDENTITY`，再执行 `bash installer/macos/build-app.sh --dmg`。先签助手再签应用，启用加固运行时和时间戳。指纹记入构建清单，变更后需要重新构建。
- GitHub Actions 使用同名仓库变量固定身份。设置对应的 Actions 机密 `CLIPTOOLS_MAC_P12_BASE64`（含私钥的加密 p12 的 Base64）与 `CLIPTOOLS_MAC_P12_PASSWORD`。仅授权可信维护者创建发布标签，限制工作流修改。仅发布标签推送时在 Mac 临时钥匙串导入证书，完成测试构建后删除，打包复用已验证的应用。请勿将证书、私钥或密码提交到仓库。
- 未启用时沿用临时签名，PR 与手动分支验收也使用临时签名。启用后若证书缺失、身份不符或签名失败，构建应失败。用 `codesign -d -r- /Applications/cliptools.app` 对照相邻正式版本的指定要求，再按[桌面验收](desktop.md)检查覆盖升级。
