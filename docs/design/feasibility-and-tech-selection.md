# 类 uTools 桌面工具 — 一期(剪贴板)可行性分析与技术选型

> 日期:2026-09-14
> 范围:一期做剪贴板历史管理(监听、全局快捷键、搜索、回贴),平台覆盖 Windows + macOS;"类 uTools"的插件体系为二期以后方向,本文仅在选型时考虑其对架构的影响。

---

## 0. 结论先行

1. **可行性:没有技术死角。** 剪贴板监听、全局快捷键、uTools 式唤起窗口三大核心能力,在 Windows/macOS 双平台均有成熟方案,且被大量现有产品验证(uTools、rubick、CopyQ、Maccy、Ditto)。真正的难点在工程细节(焦点时序、富格式兼容、签名分发),不在"能不能做"。
2. **选型(已锁定,2026-09-14):Tauri 2 + Rust + Vue 3。** 依据:不兼容 uTools 插件、接受维护少量 Rust、不需要 Linux → 资源占用与安全模型优先,Tauri 2 胜出。Electron 方案仅作为对比记录保留(见 §3)。
3. **粘贴回原应用(F4)进一期**:macOS 需辅助功能授权引导,Windows 免授权。
4. **macOS 分发策略**:暂无 Apple Developer 账号 → 开发期用未签名包自测(本机 `xattr -cr` 放行);对外分发 mac 版前再购账号(99 美元/年);一期可先发 Windows 版,mac 自动更新等功能待有账号后再启用。
5. **工作量粗估**:20–30 人日(不熟悉 Rust 取上限)。

---

## 1. 一期需求假设(待确认)

| # | 能力 | 说明 |
|---|------|------|
| F1 | 剪贴板历史 | 自动记录复制的文本/图片/HTML/RTF/文件列表,去重置顶,上限可配(默认 500 条) |
| F2 | 全局快捷键 | 可自定义,唤起/隐藏主面板(默认如 `Alt+Space` 之类,可改) |
| F3 | 搜索 | 面板内模糊/拼音搜索,回车选中 |
| F4 | 粘贴回原应用 | 选中条目后直接粘回唤起前的活动窗口(体验关键项,见 2.4) |
| F5 | 持久化 | 历史落盘,重启不丢;收藏条目不随上限清理 |
| F6 | 开机自启 + 托盘常驻 | 双平台 |
| F7 | 隐私 | 密码管理器标记的"隐蔽"剪贴板内容不入库;支持一键清空历史 |

**一期非目标**:插件市场、云同步/多设备、OCR、截图取词——但选型必须为插件体系留好架构口子。

---

## 2. 核心技术可行性逐项分析

### 2.1 剪贴板监听(核心中的核心)

**平台机制真相:**

- **Windows**:系统提供事件 API `AddClipboardFormatListener`,原生应用可纯事件驱动。
- **macOS**:`NSPasteboard` **没有任何变更通知 API**,唯一标准做法是轮询 `changeCount`(读一个整数,开销可忽略)。原生剪贴板管理器(Maccy、Paste 等)全部这么实现,macOS 上的"轮询"不是妥协,是官方唯一路径。

**两条技术路线下的落点:**

- **Electron**:主进程不暴露剪贴板事件 API,行业通行做法是每 300–800ms 轮询 `clipboard.readText()` 做指纹比对,变化后才读取图片等大对象。uTools 类产品普遍如此,CPU 占用可忽略。读能力是内置强项:`readText / readHTML / readRTF / readImage / readBuffer(format)` 全有。
- **Tauri 2**:官方 `tauri-plugin-clipboard-manager` **只有读写、没有监听事件**(官方 issue #2582 明确)。落点两个:
  - 社区插件 [`tauri-plugin-clipboard`](https://crates.io/crates/tauri-plugin-clipboard):支持 text/html/rtf/files/image + **更新监听**(Windows 走原生 listener,macOS 走 changeCount 轮询);
  - 或基于 [`clipboard-rs`](https://crates.io/crates/clipboard-rs)(支持 HTML/RTF/文件列表)自写约 200–300 行监听层,彻底掌控。
  - 注意:Rust 最流行的 [arboard](https://github.com/1Password/arboard)(官方插件底层)**只支持纯文本和图片**,富格式必须换 clipboard-rs,这是 Tauri 路线的一个隐性约束。

**数据类型支持矩阵(两平台汇总):**

| 类型 | 可行性 | 备注 |
|------|--------|------|
| 纯文本 | 完全可行 | 双平台稳定 |
| 图片 | 完全可行 | 注意大图截断存储(如 >5MB 存文件不入库) |
| HTML/RTF | 可行 | Electron 内置;Tauri 需 clipboard-rs/社区插件 |
| 文件列表(Explorer/Finder 复制) | Windows 可行(CF_HDROP);macOS 降级处理 | macOS Finder 复制走"承诺"机制,一期建议只记录路径字符串,完整文件列表回贴放二期 |

**隐私约定(一期就应做,否则密码管理器用户会直接卸载):**

- Windows:密码管理器(1Password/Bitwarden 等)会写入 `Clipboard Viewer Ignore`、`ExcludeClipboardContentFromMonitorProcessing` 等剪贴板格式,检测到即跳过记录(Electron 用 `clipboard.availableFormats()` 可查;clipboard-rs 同样可枚举格式)。
- macOS:约定 UTI 为 `org.nspasteboard.ConcealedType`(见 nspasteboard.org),检测到即跳过。

### 2.2 全局快捷键

- Electron 内置 `globalShortcut`,Tauri 官方 `tauri-plugin-global-shortcut`,底层分别是 Win32 `RegisterHotKey` 和 macOS Carbon `RegisterEventHotKey`——**双平台都无需管理员权限、无需辅助功能权限**,成熟度无差别。
- 自定义快捷键 = 设置界面改键 + 重新注册,注册失败(键被占用)时 API 会返回失败,据此提示用户换键即可。
- 已知坑(都有成熟应对):Windows 睡眠唤醒后偶发注册失效→唤醒事件里重注册;独占全屏游戏可能吞键→文档说明即可。

### 2.3 uTools 式窗口体验

需求:无边框、轻透明、快捷键唤起后居中(或跟随鼠标)、**失焦自动隐藏**、不出现在任务栏/Dock、macOS 上显示于所有空间(含全屏桌面)。

| 能力 | Electron | Tauri 2 |
|------|----------|---------|
| 无边框/透明 | `frame:false + transparent` | `decorations:false + transparent` |
| Windows 隐藏任务栏 | `skipTaskbar` | `skipTaskbar` |
| macOS 隐藏 Dock 图标 | `app.dock.hide()` | `activationPolicy: Accessory` |
| 所有工作区可见(mac) | `setVisibleOnAllWorkspaces` | `set_visible_on_all_workspaces` |
| 失焦隐藏 | `blur` 事件 | `onBlur` 事件 |

两家都完整支持。坑集中在多屏 DPI、macOS 刘海安全区、独占全屏之上的浮层——均为打磨成本,不是方案风险。

### 2.4 粘贴回原应用(F4,强烈建议一期做)

- 原理:面板隐藏 → 等焦点回到之前的应用(约 50–150ms 时序等待)→ 把选中条目写回剪贴板 → 模拟按下 Cmd/Ctrl+V。
- **macOS 需要用户授予"辅助功能"权限**(模拟按键的前提),需做首次引导流程;Windows 无需任何权限。
- 实现:Electron 用 `@nut-tree/nut-js`(维护中、有预编译,robotjs 已老勿用);Tauri 用 Rust `enigo` crate,链路更干净。这一点 Tauri 略优。
- 若一期砍掉此功能,用户需手动 Ctrl+V,体验明显打折,macOS 也就无需辅助功能授权——是个产品决策点。

### 2.5 存储与性能

- SQLite 存元数据(内容 hash、类型、来源应用、时间、收藏标记)+ 图片/大文本 blob 落文件目录,库里只存路径。
- 去重:xxhash/sha1 指纹,同内容重复复制 → 置顶不新增。
- 搜索:本地模糊匹配(几百~几千条毫秒级),无需搜索引擎级方案。
- Electron 用 `better-sqlite3`(同步 API,注意按 Electron 版本 rebuild);Tauri 用 `rusqlite` 或 `tauri-plugin-sql`。

### 2.6 分发、签名与自动更新

| 事项 | Windows | macOS |
|------|---------|-------|
| 不签名后果 | SmartScreen 警告(个人项目可接受) | Gatekeeper 直接拦截,基本没法分发 |
| 签名成本 | OV 证书数百元/年、EV 数千元/年(可选) | **必须** Apple Developer 账号,99 美元/年 |
| 自动更新 | electron-updater / tauri-plugin-updater,均可对接 GitHub Releases | 同左,macOS 更新包还需重新公证 |

签名/公证可用 GitHub Actions 的 macos runner 免费CI 完成。这是两条路线**共同**的成本,不构成选型差异,但要有预算预期。

### 2.7 权限清单(用户侧感知)

| 能力 | Windows | macOS |
|------|---------|-------|
| 剪贴板读写 | 无需授权 | 无需授权 |
| 全局快捷键 | 无需授权 | 无需授权 |
| 开机自启 | 无需(写 HKCU 注册表) | 无需(登录项) |
| 粘贴回原应用 | 无需授权 | **需辅助功能权限** |

结论:不做 F4 时,双平台都可以做到"安装即用、零授权弹窗";做 F4 则 macOS 多一次性引导。

---

## 3. 技术选型

### 3.1 候选框架对比

| 维度 | Electron | Tauri 2 | Flutter Desktop | Qt (C++) | Avalonia (.NET) |
|------|----------|---------|-----------------|-----------|-----------------|
| 剪贴板能力 | 内置最全(含事件轮询方案成熟) | 官方弱/社区补齐 | 需自写 platform channel | 原生最强 | 需 P/Invoke,mac 侧难 |
| 全局快捷键 | 内置 | 官方插件 | 第三方包 | 原生 | mac 侧难 |
| 窗口控制 | 全支持 | 全支持 | 一般 | 全支持 | 一般 |
| 包体积 | 90–200MB | 5–15MB | 25–50MB | 30–80MB | 30–60MB |
| 常驻内存(量级) | 150–300MB | 60–150MB | 100–200MB | 50–150MB | 80–200MB |
| 前端技术 | 任意 Web 栈 | 任意 Web 栈 | Dart | C++/QML | C# |
| 类 uTools 先例 | **uTools、rubick、dtools** | 无直接先例(espanso 证明 Rust 全局工具可行) | 无 | CopyQ | 无 |
| uTools 插件兼容 | **可行**(rubick 已验证) | 不可行 | 不可行 | 不可行 | 不可行 |

Flutter/Qt/Avalonia 在"剪贴板富格式 + 全局快捷键 + 轻量面板"这个组合上都要自写不少平台代码,且与 Web 前端生态隔离,直接排除。**实质是 Electron vs Tauri 之争。**

### 3.2 Electron vs Tauri 2 决策表

| 你的情况 | 选择 |
|----------|------|
| 二期想**直接兼容 uTools 插件生态**(白嫖现有几百个插件) | Electron(唯一解,参考 [rubick](https://github.com/rubickCenter/rubick)、[dtools](https://github.com/wangrongding/dtools)) |
| 团队全前端/Java,不想碰 Rust,要最快出活 | Electron |
| 不在意包体积内存,只求稳和快 | Electron |
| 在意资源占用(常驻工具,内存是天天看的) | Tauri 2 |
| 想自建插件体系,看重安全模型(插件最小权限) | Tauri 2(capabilities 权限模型天然适合) |
| 愿意写/维护少量 Rust(监听层约 300 行) | Tauri 2 |

**默认推荐**:

- **若不追求 uTools 插件兼容 → Tauri 2**。常驻后台工具对内存敏感,Tauri 体积/内存减半、攻击面小、capabilities 权限模型为二期插件沙箱打了底;剪贴板监听的短板已被社区插件/clipboard-rs 补齐,风险可控(最坏情况 vendor 社区插件源码自维护,量不大)。
- **若要 uTools 插件兼容或团队坚决不想碰 Rust → Electron**。成熟度天花板,先例充分,rubick 证明了整条路;代价就是资源占用,而 uTools 用户已被教育过这个代价。

### 3.3 推荐技术栈明细(两条路线共用前端)

| 层 | Tauri 2 路线 | Electron 路线 |
|----|--------------|---------------|
| 外壳 | Tauri 2 + Rust | Electron + Node 主进程 |
| 剪贴板 | tauri-plugin-clipboard 或 clipboard-rs 自写 | 内置 clipboard + 轮询 |
| 快捷键 | tauri-plugin-global-shortcut | 内置 globalShortcut |
| 模拟粘贴 | Rust enigo | @nut-tree/nut-js |
| 存储 | rusqlite | better-sqlite3 |
| 自启 | tauri-plugin-autostart | app.setLoginItemSettings |
| 自动更新 | tauri-plugin-updater | electron-updater |
| 前端 | **Vue 3 + TypeScript + Vite + Pinia** | 同左 |
| UI 组件 | Naive UI 或 shadcn-vue(深色轻量风格贴合 uTools 审美) | 同左 |

### 3.4 一期架构草图

```
┌─ 外壳层 ─────────────────────────────┐
│ 剪贴板监听服务(常驻:轮询/原生事件)      │
│ 快捷键服务(注册/重注册/冲突提示)        │
│ 面板窗口管理(唤起定位/失焦隐藏/多屏)    │
│ 粘贴回贴(hide→等待焦点→写剪贴板→模拟V) │
│ 存储服务(SQLite + blob 文件,去重/LRU) │
└──────────────┬───────────────────────┘
               │ IPC(命令 + 事件)
┌──────────────┴───────────────────────┐
│ 面板 UI(Vue3):列表/搜索/预览/收藏/设置 │
└──────────────────────────────────────┘
```

二期插件体系预留:插件 = 独立前端包 + 受限命令白名单(Tauri 用 capabilities 表达;Electron 用 contextIsolation + preload 暴露白名单 API),一期只需保证"面板 UI 与外壳能力之间走显式 IPC 边界",不提前做任何插件运行时。

---

## 4. 主要风险与应对

| 风险 | 等级 | 应对 |
|------|------|------|
| 粘贴回贴的焦点时序抖动(偶发粘到面板自己) | 中 | 隐藏后延迟 + 焦点确认再发键;提供"仅复制不回贴"开关兜底 |
| macOS Finder 文件复制是承诺机制,完整回贴难 | 中 | 一期文件列表仅记录/回放路径文本,完整文件回贴二期 |
| tauri-plugin-clipboard 为社区维护 | 中 | 代码量小,可 vendor 自维护;或直接 clipboard-rs 自写 |
| macOS 无开发者账号则无法分发 | 高(若发 mac 版) | 先买账号(99 美元/年);开发期可用未签名包自测 |
| Electron 内存观感差 | 低 | 一期功能简单,实测一般 150–250MB,可接受 |
| 剪贴板敏感信息泄露担忧 | 中 | 本地存储 + Concealed 约定 + 一键清空 + 可选退出不落盘模式 |

---

## 5. 一期验收清单(草案,实现前请确认/补充)

1. Windows 10/11 与 macOS 13+ 安装、启动、托盘常驻正常
2. 复制纯文本/图片/带格式文本 → 500ms 内入历史;重复内容去重置顶
3. 快捷键唤起/隐藏;面板失焦自动隐藏;快捷键可自定义,冲突时有明确提示
4. 搜索命中历史(模糊匹配);回车 = 复制回剪贴板
5. 直接粘回原应用(含从面板隐藏到焦点切回原应用的时序稳定);macOS 首次使用有辅助功能授权引导
6. 重启后历史与收藏保留;条数上限生效
7. 1Password/Bitwarden 复制密码时**不入历史**
8. 开机自启开关双平台生效
9. 空闲 CPU≈0;常驻内存 Electron ≤300MB / Tauri ≤150MB
10. 退出无残留进程;历史可一键清空

---

## 6. 工作量粗估(单人全栈)

| 阶段 | Electron | Tauri 2 |
|------|----------|---------|
| MVP(监听+历史+快捷键+搜索+持久化) | 8–10 人日 | 10–14 人日 |
| 回贴 + 自启 + 托盘 + 设置 | 3–4 人日 | 3–5 人日 |
| 双平台打磨(多屏/DPI/时序)+ 打包签名公证 + 自动更新 | 4–6 人日 | 5–8 人日 |
| **合计** | **15–20 人日** | **20–30 人日** |

---

## 7. 决策记录(2026-09-14,用户已确认)

| 问题 | 决定 | 对结论的影响 |
|------|------|--------------|
| 二期是否兼容 uTools 插件生态? | **不需要**,自建轻量功能即可 | 排除 Electron 的决定性优势,选型倒向 Tauri 2 |
| 粘贴回原应用是否一期必须? | **必须** | enigo + macOS 辅助功能授权引导进一期范围 |
| 能否接受维护少量 Rust? | **接受** | Tauri 2 路线无障碍,剪贴板监听层可自写掌控 |
| 是否需要 Linux? | 暂不需要 | 平台范围锁定 Windows + macOS |
| 是否已有 Apple Developer 账号? | 没有 | 开发期未签名包自测;对外发 mac 版前需购账号;一期可先发 Windows 版 |

---

## 参考链接

- [Tauri 官方剪贴板插件无监听事件(issue #2582)](https://github.com/tauri-apps/plugins-workspace/issues/2582)
- [tauri-plugin-clipboard(社区,含监听+富格式)](https://crates.io/crates/tauri-plugin-clipboard)
- [clipboard-rs(Rust,支持 HTML/RTF/文件列表)](https://crates.io/crates/clipboard-rs)
- [arboard(Rust,仅文本+图片)](https://github.com/1Password/arboard)
- [rubick(开源 uTools 替代,Electron,插件兼容)](https://github.com/rubickCenter/rubick)
- [dtools(同类 Electron 工具箱)](https://github.com/wangrongding/dtools)
- [nspasteboard.org(macOS 剪贴板隐私约定)](https://nspasteboard.org)
