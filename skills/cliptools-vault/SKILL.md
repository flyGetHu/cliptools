---
name: cliptools-vault
description: 在各项目用 cliptools 个人密钥库查询凭据用途、维护密钥与项目引用，或给本地启动和测试命令注入环境变量。适用于排查已接入项目缺少凭据。普通 dotenv 语法、其他密码管理器、只准备 HTTP 用例时跳过。
---

# 使用 cliptools 密钥库

先区分目标。查引用只需要元数据，启动程序优先用 `run`，维护条目才写入。用户在本机授权一次后，按已授权任务直接操作，无需为每次读写重复确认。客户端授权不扩大任务范围，也不代表允许调用外部服务或修改生产配置。

## 找到正确的条目

- 使用本机 `cliptools-vault` 的 `--vault-mcp` 工具。先看实际可用工具和参数。旧版 API 项目库 `--mcp` 不提供密钥工具。Skill 本身不建立连接。
- 已知项目和环境时，先调用 `project_secrets`，例如 `{"project":"shop","environment":"dev"}`。只选取匹配环境的 `bindings`，同一条目可能还有别处的引用。按名称或变量名查用 `secret_search` 的 `query`，查指定条目用 `secret_usage` 的 `id`。只有确需总览时用 `secret_list`。
- 列表每页 32 条，`page` 从 0 开始，按 `total` 判断是否还有结果。用条目 `id` 定位，名称可以重复。优先根据项目已有配置名、启动目录及用户指定的环境区分候选，不能确定时只问缺失的那一项。不要从目录名猜生产环境。
- `bindings` 是登记的引用，`last` 是本机最近一次取值或维护。不要据此断言项目实际发起过请求、服务认证成功或没有其他使用方。仅本人和已归档条目对 MCP 不可见。

## 给项目使用

先核对原启动命令、工作目录及其读取环境的方式。只把密钥交给当前任务信任的程序及其子进程。首次使用在桌面「密钥 → 项目目录」关联本机实际启动目录和项目环境，MCP 绑定变量不会替你关联目录。进入该目录执行命令。

```sh
cliptools run -- npm run dev
cliptools run -- python -m pytest
```

`cliptools` 代表本机应用的可执行文件。未配置 PATH 时用「项目目录 → 复制启动命令」带出的完整路径。Mac 用应用包内的 `Contents/MacOS/cliptools`。Windows PowerShell 用 `&` 调用打包好的 EXE，批处理入口可接 `run -- cmd.exe /d /c npm run dev`。

- 只需验证注入时，在已知可信运行时检查变量存在和退出码。例如 `cliptools run -- node -e 'process.exit(process.env.DB_PASSWORD ? 0 : 1)'`。不要打印值、环境全集或带凭据的连接串。
- `run` 只注入该目录绑定的可用变量。既有 `.env` 可以保留普通参数，文件仍由框架加载。遇到重名检查框架覆盖顺序。已运行的 IDE 和服务需要按实际启动入口重新启动。
- 仅在用户要求生成文件且项目只读文件时使用 `cliptools env --output .env.local`。这会创建明文快照，须已被 Git 忽略、未跟踪且目标不存在。另支持 `.env`、`.env.cliptools`。不覆盖原文件，不自动轮换。不要自行扫描、迁移或清理其他项目、Shell 和系统凭据。

## 直接读取和维护

确需明文且用途与接收方已获授权时，才用 `secret_get` 指定 `id` 和必要的 `field`。默认 `Password`，账号是 `UserName`，自定义值形如 `Field.extra`。明文会经过 MCP 客户端与模型上下文。不要把值放入回复、命令行参数、代码、日志、截图、持久化笔记或 API 测试用例。任务只是让程序取值时无需先读明文。

每次修改带上**密钥库**最新的字符串 `revision`。后续修改可沿用上次成功返回的新版本。

| 目标 | 工具与参数 |
| --- | --- |
| 新增 | `secret_set` 传 `name`、`value`，可选 `kind`、`username`、`notes`。先查重。缺值时可引导用户在桌面安全输入，勿索要主密码或授权令牌。 |
| 修改或轮换 | `secret_set` 带 `id`，只传需要改的字段。更新密钥用 `value`，自定义值另传 `field`。先核对共享引用，更新库不会替你轮换服务商端的凭据。 |
| 绑定或解绑 | `secret_bind` / `secret_unbind` 传 `id`、`project`、`environment`、`variable` 及对应 `field`。解绑使用原绑定的准确字段。 |
| 归档 | `secret_archive` 传 `id`，仅适用于无引用条目。不要擅自解绑来完成归档。恢复在桌面完成。 |

写后用 `secret_usage`、`project_secrets` 或搜索复核。版本冲突或写入结果未知时先重查，不盲目重放。锁库时请用户在本机解锁。未授权时由用户在「密钥 → 接入 MCP」复制配置到个人客户端并重新连接。不要自行读取配置中的令牌、尝试解密文件或绕过「仅本人」限制。

若同一任务还要准备接口用例，按 `$cliptools-http` 保存 `{{token}}` 等占位符。KDBX 项目绑定与 API 窗口的环境分开管理。
