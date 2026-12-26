---
name: cliptools-http
description: 根据接口代码、接口文档或 cURL，在 cliptools 的 API 项目库查找、创建或完整替换 HTTP 测试请求，准备断言、联调用例和批测分组。也适用于该项目库中的 WebSocket 和 gRPC 用例。普通 HTTP 编程、实际发送请求或单独管理密钥时跳过。
---

# 在 cliptools 准备接口用例

使用本机 API 项目库 MCP（`--mcp`）。它只有 `list_requests` 和 `save_request`，不能发送请求、读取响应、读取已保存的完整请求或列出环境值。只需给方案或草稿时不写库。缺少工具时，可在 API 窗口「接入 MCP」复制 Codex 命令或 MCP JSON 后重新连接，核对可执行文件与数据目录是否一致。

## 先确定要保存什么

1. 根据当前项目的路由、参数、鉴权和响应定义确定方法、相对地址、请求体和可验证的预期。使用合成数据。没有依据的断言留空，不把猜测写成接口契约。
2. 用 `list_requests` 查询目标项目，例如 `{"project":"商城"}`。返回全库字符串 `revision` 和匹配的 `requests`，每项只有 `path`、`method`。沿用现有目录与名称，路径格式为 `项目/可选目录/用例名`。同一次任务可共用一个短 `group`，便于在「Agent 更新」核对。
3. 新建时调用 `save_request`，省略 `revision`，避免误覆盖。**同名写入会完整替换请求和断言。** 只有任务明确要求替换且能重建完整内容时，才传最新 `revision`。只要求改一处而缺原始定义时，保留原件，说明所缺的脱敏定义或提供独立草稿。不要用路径和方法猜出原请求。
4. 成功结果含 `path`、新 `revision` 和 `sent:false`。多次写入串行使用最新版本。冲突或结果不明先重列，不能从路径证明正文完全一致，不盲目覆盖或重复创建。

## 示例

以下是一次新建的 `save_request` 参数。按实际接口调整路径、变量和断言。

```json
{
  "path": "商城/订单/查询已有订单",
  "group": "订单查询联调",
  "request": {
    "method": "GET",
    "url": "{{baseUrl}}/orders/{{orderId}}",
    "auth": {"kind": "bearer", "token": "{{token}}"},
    "headers": [{"name": "Accept", "value": "application/json"}]
  },
  "expectStatus": "200",
  "expectJson": {"path": "$.status", "value": "\"ready\""}
}
```

- `request` 至少包含 `method`、`url`。查询参数放在 URL。JSON 正文用 `bodyType: "raw"`，`body` 传序列化后的字符串，按接口设置 Content-Type。表单用 `bodyType: "form"` 与 `form`，格式同 `headers`，不要同时传 `body`。
- `expectStatus`、`expectText`、`expectJson` 与 `request` 同级。状态码用字符串，文本是字面子串。JSON 断言比较一个标量，`value` 是 JSON 原文的字符串表示。例中比较字符串 `ready`，数值 42 则写 `"42"`，布尔值写 `"true"`。
- WebSocket 用 `WS`，状态码 `"101"`，不填 JSON 断言。gRPC 用 `GRPC`，地址包含服务和方法，状态码范围为 `"0"` 到 `"16"`。本地 `.proto` 在桌面指定。不要禁用 TLS 校验。
- 源材料中的地址、令牌、Cookie、账号密码、业务敏感值都替换成项目变量或合成样例，检查 URL、头、表单、正文、断言及名称。敏感请求头用完整占位符或 `Bearer {{token}}`。不要为准备测试而读取真实密钥。同一任务若另需查询引用、维护密钥或给项目启动命令注入变量，再用 `$cliptools-vault` 处理那部分。API 环境不会自动从 KDBX 取值。

交付时列出新增或替换的路径、待补变量，以及未发送的状态。在桌面「Agent 更新」核对内容和目标环境后可手动发送或批测。另有执行任务时单独核对可用工具、授权和副作用，不能把保存成功当成接口已测通。
