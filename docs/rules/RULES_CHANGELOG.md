# cliptools 协作规则变更

| 日期 | 操作 | 文件 | 原因（确认人） |
| --- | --- | --- | --- |
| 2027-01-01 | 修订 | [项目协作](../../AGENTS.md)、[升级评审](../playbook/desktop.md#blood-升级评审) | 按项目所有者要求升级 Blood 与官方包至 0.0.29，记录 URL 和 HTML 兼容性差异。 |
| 2026-12-30 | 修订 | [项目协作](../../AGENTS.md)、[升级评审](../playbook/desktop.md#blood-升级评审) | 按项目所有者要求，语言升级时逐版核对上游能力，评估替换自有实现并记录验证范围。 |
| 2026-12-30 | 修订 | [项目协作](../../AGENTS.md)、[桌面验收](../playbook/desktop.md) | 按项目所有者要求将 Blood 与官方 UI 依赖升级至 0.0.28。 |
| 2026-12-29 | 修订 | [项目协作](../../AGENTS.md)、[桌面验收](../playbook/desktop.md) | 按项目所有者要求升级 Blood 0.0.26，加入剪贴板快捷收藏和全局唤起验收 |
| 2026-12-27 | 修订 | [手动更新](../playbook/desktop.md#手动更新)、[原生回归](../../tests/update_client.py) | 按项目所有者要求统一使用系统浏览器打开私有仓库发布页，移除应用内 CLI 查询和每日检查，保留标签自动发布 |
| 2026-12-27 | 新增 | 正式版检查与提醒、原生进程回归（已由手动更新替代） | 按项目所有者要求统一三端更新提醒，明确自动检查开关、私有仓库登录和退出清理 |
| 2026-12-27 | 修订 | [标签发布流程](../playbook/build.md#标签发布流程)、[发布任务](../../.github/workflows/release.yml) | 按项目所有者要求在三端构建通过后自动发布，补发时核对原标签、提交、原始产物和校验文件 |
| 2026-12-27 | 修订 | [标签发布流程](../playbook/build.md#标签发布流程)、[桌面验收](../playbook/desktop.md#三端验收)、[Desktop CI](../../.github/workflows/ci.yml) | 按项目所有者要求升级 Blood 至 0.0.24，统一锁文件校验、PR 三端验收与版本标签打包 |
| 2026-12-27 | 修订 | [原生接口与权限回归](../playbook/desktop.md#原生接口与权限回归)、[统一脚本](../../scripts/verify.py)、[开发 Skill](../../.agents/skills/cliptools-cross-platform/SKILL.md) | 按项目所有者确认的 B4、B5 顺序补齐协议、取消、权限和实际窗口回归，区分单测、打包程序与目标系统实测 |
| 2026-12-27 | 修订 | [项目协作](../../AGENTS.md)、[构建手册](../playbook/build.md)、[开发 Skill](../../.agents/skills/cliptools-cross-platform/SKILL.md)、[三端验收](../playbook/desktop.md#三端验收) | 按项目所有者确认的 B2 顺序分离构建、版本和打包，增加源码与最终产物核对、失败回滚及符号校验 |
| 2026-12-27 | 修订 | [项目协作](../../AGENTS.md)、[桌面验收](../playbook/desktop.md#三端验收)、[开发 Skill](../../.agents/skills/cliptools-cross-platform/SKILL.md)、[统一脚本](../../scripts/verify.py) | 按项目所有者要求统一 macOS、Windows 与 Linux 的能力范围、隔离、故障回归和同源交接 |
| 2026-12-27 | 新增 | 密钥库（0.2.41 已移除）、[接口用例](../../skills/cliptools-http/SKILL.md) | 按用途区分密钥授权与仅保存接口用例，供其他项目调用（项目所有者） |
| 2026-12-27 | 修订 | [项目协作](../../AGENTS.md)、[同步工具](../../scripts/sync_skills.py) | 项目维护使用说明，Agent 修改后同步两份 Codex 全局副本并校验（项目所有者） |
| 2026-12-26 | 修订 | [AGENTS.md](../../AGENTS.md) | 更新原 Windows 单端说明，明确一份源码、Mac 开发与 Windows 真机验收分工（项目所有者） |
| 2026-12-26 | 新增 | [桌面端经验](../playbook/desktop.md) | 记录工具入口取舍、焦点和数据隔离、双端验证步骤（项目所有者） |
| 2026-12-26 | 新增 | [cliptools-cross-platform](../../.agents/skills/cliptools-cross-platform/SKILL.md) | 复用接入与交接流程，按链接清单检查两端原生接口（项目所有者） |
