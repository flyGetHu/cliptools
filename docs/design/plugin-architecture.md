# 插件体系设计 — 全面插件化架构(二期)

> 日期:2026-09-15
> 状态:**方向已确认(D1-D4 按建议锁定),P0 前两步已落地**(runtime 骨架 + 第一方剪贴板插件迁移,验收证据见 Issue #8/#9/#10)
> 前置文档:[feasibility-and-tech-selection.md](feasibility-and-tech-selection.md)(一期选型已锁定 Tauri 2 + Vue 3,本文不重开)
> 范围:把 cliptools 从"剪贴板工具"转型为"插件化效率工具平台";壳只保留能力总线 + 插件 runtime + 输入框宿主,剪贴板管理降级为第一方插件。

---

## 0. 结论先行

1. **插件形态:容器式 UI 插件(类 uTools)**。插件 = `plugin.json` manifest + 任意前端框架构建产物;宿主在主面板内创建 child webview 加载,注入 `cliptools` API。不选 Raycast 式宿主渲染(要求插件用 Vue,接入门槛高)。
2. **全面插件化**:壳不做任何"剪贴板管理"业务;系统能力(剪贴板采集、快捷键、窗口、按键模拟)以「事件 + 原语 API」形式挂在能力总线上,第一方与第三方插件消费同一套 API、走同一套权限审批——平台承诺以此兑现。
3. **"不臃肿"的四个硬保证**:Tauri 底座(已有);API 面 v0 控制在 ~12 个;插件三级生命周期默认 lazy 用完即毁;无市场也能装(本地目录 → git URL → 远期 registry)。
4. **一期代码不是包袱是地基**:`src/api/` IPC 封装、capabilities 最小化、模块化 watcher/store/hotkey/panel 直接复用为能力总线;剪贴板 UI(`src/`)整体迁入第一方插件。
5. **P0 产品形态不变**(仍是剪贴板工具),但内核换成插件 runtime——先迁移、后收敛权限、再开生态。

---

## 1. 产品形态(用户视角)

- 全局快捷键唤起**超级输入框**面板(尺寸、失焦隐藏等交互沿用一期)。
- 默认显示**第一方剪贴板插件**(列表/搜索/收藏/回贴,功能与一期一致)。
- 输入关键字(如 `json `、`ts `)→ 路由到对应插件页面,同一面板位置切换;Esc 逐级返回宿主输入框。
- 剪贴板条目右键 → 第三方插件注册的**内容动作**(翻译/二维码/编解码,P2)。
- 插件管理页:安装(本地目录/后续 git URL)、启用禁用、权限查看、卸载、常驻插件列表。

## 2. 分层架构

```
┌─ 壳(src-tauri + src 宿主)────────────────────────────┐
│ 能力总线(存量模块复用):                                │
│   watcher(剪贴板采集→事件广播)/ hotkey / panel /       │
│   paste_back(enigo)/ settings / tray / content(新)    │
│ 插件 runtime(新模块 src-tauri/src/plugin/):            │
│   manifest 解析 · 注册表(SQLite)· plugin:// 协议 ·     │
│   child webview 容器 · plugin_api 单入口 command · 鉴权  │
│ 宿主 UI(主 webview,Vue):                              │
│   超级输入框 + 关键字路由 + 插件管理页 + 设置             │
└──────────────┬─────────────────────────────────────┘
               │ plugin:// 静态资源 + plugin_api(受权限控制)
┌──────────────┴─────────────────────────────────────┐
│ 插件(child webview × N,按需创建):                    │
│   plugins/clipboard(第一方,persistent)               │
│   第三方插件(lazy / keepalive)                       │
└────────────────────────────────────────────────────┘
```

### 2.1 插件运行时

- **容器**:Tauri 2 一窗口多 webview。插件页为主面板窗口的 child webview,label 规则 `plugin:<plugin-id>`;宿主列表 ↔ 插件页切换即 webview 显隐,窗口形态(无边框/失焦隐藏)不变。
- **资源加载**:Rust 注册 `plugin://` 自定义协议。`plugin://<id>/assets/index.html` → 查注册表得插件根目录,normalize 后必须仍以其根目录为前缀(防路径穿越),按扩展名给 content-type。
- **API 注入**:插件 webview 的 initialization script 先于页面脚本执行,提供 `window.__cliptools_invoke(domain, method, args)`;内部走 Tauri invoke 到 **`plugin_api` 单入口 command**。单入口的好处:鉴权集中一处、capability 只需放行这一个 command。SDK(`@cliptools/api`)把 `domain.method` 包装成带 TS 类型的友好函数。

### 2.1.1 实现期关键发现(2026-09-15,P0 落地时踩坑,后续维护必读)

1. **child webview 需要 tauri `unstable` feature**(`WebviewBuilder` / `add_child` / `Manager::get_webview` 均受 cfg 门控)。升级 tauri 大版本需复核。
2. **插件 URL 必须是 `plugin://localhost/<插件id>/<路径>`,host 不能用插件 id**。Windows 上 wry 将其映射为 `http://plugin.localhost/<id>/…`;tauri 的 `is_local_url` 只认 `<协议名>.localhost` 域名——host 写插件 id 时页面被判 Remote origin,capability(local context)永不匹配,invoke 全拒(报 `Plugin not found`)。
3. **webview label 字符集不允许 `.`**(仅字母数字与 `- / : _`)。插件 id 的 `.` 统一映射为 `/`(id 字符集不含 `/`,可逆):`plugin:com/cliptools/clipboard`。
4. **涉 webview/窗口操作的 command 必须 async**:同步 command 在主线程执行,主线程内同步 `add_child` 会等 WebView2 初始化 → 等主线程消息循环 → 死锁(整壳冻结,所有 invoke 挂起)。`open_plugin` / `reload_plugin` / `send_plugin_key` / `plugin_api` 均已 async 化。
5. **`add_child` 之后主窗口的 `get_webview_window("main")` 返回 None**(窗口变为「Window + 多 webview」结构,合并视图失效),取主窗口一律用 `get_window("main")`。
6. **插件目录名与 manifest id 不要求一致**(第三方分发时目录名不可控),`plugin://` 资源定位一律经注册表(manifest id → root 目录),不做 `plugins/<id>` 目录约定。
7. ACL 实测行为:自有 command 对 local origin 且应用未定义 ACL manifest 时放行;`plugin:` 前缀 command 一律查 ACL。插件页可无 npm 依赖直接 `window.__TAURI_INTERNALS__.invoke`(SDK 只是薄封装)。

### 2.2 生命周期(三级)

| 级别 | 行为 | 适用 |
|------|------|------|
| `lazy`(默认) | 关键字触发才创建 webview,退出即销毁 | 绝大多数工具插件 |
| `keepalive` | 退出隐藏保活,闲置 N 分钟回收 | 频繁使用、有状态 |
| `persistent` | 随壳启动常驻,隐藏时仍收事件 | 第一方剪贴板;需敏感权限,设置页可见可管 |

剪贴板插件为 persistent:快捷键唤起时页面早已就绪,零冷启动,体验与一期无差。

### 2.3 权限模型(双层)

1. **IPC 通道层(Tauri capability)**:插件 webview 只授 `plugin_api` 单入口调用权,不授 `core:default` 之外任何系统能力;宿主主窗口维持现有最小面。
2. **业务层(Rust 查表)**:`plugin_api` command 从 webview label 解析出 plugin-id → 查 manifest 声明的权限表 → 未声明即拒绝。权限分两档:
   - 普通:`clipboard:read`、`clipboard:write`、`storage`
   - 敏感(安装/启用时 UI 醒目确认):`clipboard:event`(订阅复制事件)、`input:paste`(模拟按键回贴)、`shell:open`

### 2.4 大内容与性能(吸取 f038c33 教训)

- 剪贴板**事件只带元数据**:`{ contentRef, kinds, size, hash, sourceApp?, ts }`,内容本体落壳侧 content blob 目录。
- 插件按 `contentRef` 拉取,文本默认只取前 500 字符预览、图片按需拉缩略/全量——禁止把大内容塞进事件通道。
- 列表渲染沿用一期窗口化方案。

## 3. plugin.json 规范 v0

```jsonc
{
  "id": "com.cliptools.clipboard",        // 反向域名,唯一,安装时冲突检测
  "name": "剪贴板历史",
  "version": "0.1.0",
  "cliptoolsApi": "0",                    // API 大版本,壳做兼容判断
  "main": "dist/index.html",              // 相对插件根目录
  "persistent": true,                     // 生命周期声明;keepalive 字段预留
  "keywords": [                           // 关键字路由;宿主默认插件可无 keywords
    { "command": "json", "description": "JSON 格式化" }
  ],
  "permissions": ["clipboard:read", "clipboard:write", "storage", "clipboard:event"]
}
```

## 4. 插件 API 面 v0(单入口 `plugin_api`,按域分发)

| 域.方法 | 权限 | 说明 |
|---------|------|------|
| `lifecycle.onEnter(cb)` / `lifecycle.onExit(cb)` | — | 进入载荷含触发关键字与透传文本 |
| `lifecycle.closeSelf()` | — | 退出插件页回宿主 |
| `panel.hide()` | — | 面板失焦隐藏同款,用完即走 |
| `clipboard.read()` | clipboard:read | 当前剪贴板(文本/HTML/图片) |
| `clipboard.write(payload)` | clipboard:write | 写剪贴板 |
| `clipboard.onEvent(cb)` | clipboard:event(敏感) | 复制事件,仅元数据 |
| `content.get(ref, { previewOnly })` | clipboard:event 或 clipboard:read | 按句柄拉内容,previewOnly=true 时文本截断 500 字符 |
| `storage.get/set/remove/keys` | storage | 插件隔离 KV,配额 50MB(超额写入拒绝;清理策略 P2)+ 超额清理策略 |
| `storage.putBlob/getBlob` | storage | 大内容落盘(图片等) |
| `input.paste()` | input:paste(敏感) | 写剪贴板+隐藏面板+模拟 Ctrl/Cmd+V(P0 仅第一方) |
| `shell.openUrl(url)` | shell:open | P1 再开 |

P0 明确**不进** v0:窗口创建、任意 shell 执行、文件系统、网络请求 API。加能力必须先过"第一方是否真的需要 + 第三方场景是否普遍"两问。

## 5. 第一方剪贴板插件(迁移方案)

- **归插件**:历史 UI/搜索/收藏/去重置顶/上限清理逻辑、数据归属(用 storage + blob 存历史)。
- **留壳**:watcher 采集与隐私过滤(Concealed 约定等)、hotkey、panel、paste_back 原语——它们是能力总线的一部分。
- **仓库布局**(monorepo,同仓库管理):

```
plugins/clipboard/        # 第一方插件前端(plugin.json + src/)
plugins/hello-json/       # P1 示例插件,兼作接入体验试金石
src/                      # 壳宿主 UI(输入框/路由/插件管理/设置)
src-tauri/src/plugin/     # runtime:manifest / registry / protocol / container / acl
```

- **P0 分两步走**,控制回归风险:
  1. 先建 runtime,把 `src/` 现有 UI 迁入插件容器,第一方插件暂全量信任(能力直连既有 command);
  2. 再收敛为走 `plugin_api` 权限通道,补齐事件化(contentRef 化)改造。

**P0 过渡期风险与归属(实现时确认,2026-09-15)**:
- 直连信任未限定第一方:Tauri ACL 对 local origin 的自有 command 不设防(§2.1.1.7),任何放入 plugins/ 的插件在 P0 过渡期都可直连全部自有 command。本地插件 = 用户主动放置,信任模型类似浏览器扩展开发模式;**第三步收敛时消除**,为 P0 第三步的首要任务。
- `storage.putBlob/getBlob` 与 `content.get`(按句柄取内容)随第三步数据迁移一并实现(P0 第一方数据仍走直连 command,不经大内容通道)。
- `input:paste` P0 一律拒绝在 manifest 声明(第一方回贴走壳 command 直连);第三步引入第一方信任机制(manifest firstParty 字段或 id 白名单)后再评估。
- Esc 逐级返回宿主输入框(§1)待关键字路由插件出现后实现(P1 关键字完整体验);P0 仅默认插件,Esc = 隐藏面板,与一期一致。
- keepalive 生命周期、开发期插件热重载(reload)均属 P1。

## 6. 快速接入(开发者体验,P1 重点)

1. **本地 dev 模式**:插件管理页"加载本地插件目录",宿主 watch 变更自动重载 webview + 自动开 devtools——插件开发就是一个 `pnpm dev`。
2. **模板仓库**:`pnpm create cliptools-plugin`(degit 模板,含 Vite 配置、manifest、示例代码)。
3. **SDK 包 `@cliptools/api`**:类型完整的 TS 声明 + 运行时薄封装,模板内置。
4. **示例插件 2-3 个**(时间戳转换 / Base64 / JSON 格式化),作为接入文档的活样例。
5. **分发**:本地目录(P1)→ git URL 安装(P3)→ registry/市场(远期,不在本设计范围承诺)。

## 7. 分期

| 阶段 | 内容 | 出口标准 |
|------|------|---------|
| P0 插件地基 | runtime 四件套(manifest/注册表/协议/容器)、plugin_api + 权限查表、content 服务、剪贴板 UI 迁入第一方插件 | 产品形态与一期一致,一期 10 条验收全过;插件管理页可加载本地插件 |
| P1 接入闭环 | dev 热重载、SDK、模板、示例插件、关键字路由完整体验 | 一个新插件从模板到跑通 ≤ 10 分钟 |
| P2 扩展点 | 内容动作(右键)、内容渲染器、权限审批 UI 完善 | 第三方插件可注册条目动作 |
| P3 分发 | git URL 安装、更新检查 | 无市场形成生态 |

## 8. 风险与应对

| 风险 | 等级 | 应对 |
|------|------|------|
| 迁移回归面大(一期功能全量重验) | 高 | P0 拆两步(先直连后收敛);一期 10 条验收清单全量重跑 |
| 大内容 IPC 性能反复 | 中 | §2.4 事件元数据化 + previewOnly 为默认;压测脚本复用 cliptools-perf |
| Tauri child webview 平台差异(WebView2 多 webview 一窗口) | 中 | P0 第一周先做技术验证 spike:多 webview 创建/显隐/事件,不过则降级为独立 WebviewWindow 方案 |
| plugin_api 单入口序列化两层 JSON 开销 | 低 | 工具面板非高频通道;实测不行再按域拆 command |
| 敏感权限被恶意插件滥用 | 中 | 敏感档安装确认 + persistent 插件设置页可见;P0 input:paste 仅第一方 |
| 全面插件化导致壳 API 面失控膨胀 | 中 | §4 的两问准入;API 版本字段 + 变更日志 |

## 9. 待确认决策

| # | 问题 | 建议 |
|---|------|------|
| D1 | 剪贴板事件只带元数据、内容按句柄拉取(§2.4)是否接受 | 接受,这是性能底线 |
| D2 | `input:paste` P0 是否对第三方开放 | 不开放,P2 再议 |
| D3 | 第一方插件同仓库 monorepo | 同仓库 |
| D4 | P0 验收清单(§10)确认后 P0 才开工 | 按此执行 |

## 10. P0 验收清单(草案)

1. 壳启动后,剪贴板插件(persistent)自动就绪;快捷键唤起 → 列表首屏延迟与迁移前无可感差异(<50ms 增量)
2. 一期 10 条验收清单全部重跑通过(复测,含隐私不入库、收藏、上限、回贴时序)
3. 复制大文本(5MB)→ 事件通道仅元数据;列表滚动/搜索无卡顿(cliptools-perf 压测对比迁移前基线)
4. 插件管理页加载本地插件目录 → 关键字触发进入/退出正常,Esc 返回宿主
5. 未声明权限的 API 调用被拒绝并有明确错误;敏感权限启用时 UI 有确认
6. `plugin://` 访问插件根目录之外的路径被拒(路径穿越测试)
7. 停用/卸载剪贴板插件 → 面板退化为空输入框,壳不崩溃、快捷键仍可用
8. 退出应用无残留 webview/进程;常驻内存较迁移前增量 ≤ 20MB

---

## 决策记录(2026-09-15,方向已确认,细节待 D1-D4)

| 问题 | 决定 | 影响 |
|------|------|------|
| 插件运行时形态 | **容器式 UI 插件**(child webview + 注入 API) | 排除 Raycast 式宿主渲染;接入门槛最低 |
| 剪贴板与插件边界 | **全面插件化**:壳只留能力总线 + runtime + 输入框宿主 | 剪贴板功能成第一方插件;引入 §2.4/§2.2 两个专门设计(大内容、常驻) |
| 是否兼容 uTools 插件 | 不兼容(沿用一期决策) | 自建轻量生态 |
