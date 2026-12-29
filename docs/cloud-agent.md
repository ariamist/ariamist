# Ami 接入指南

Ariamist 是 [A2A 1.0](https://a2a-protocol.org/latest/specification/) 客户端。在「设置 → Ami」管理自行部署或第三方提供的服务，在左侧栏打开「Ami」进入独立聊天页。Ami 只使用 A2A，未连接时显示「连接 Ami」入口。

## 本地试用

在仓库根目录运行以下命令，只需要 Python 3。

```sh
python3 examples/cloud_agent.py
```

在左侧栏打开「Ami」，点击「连接 Ami」或右上角的设置按钮，输入 `http://127.0.0.1:8765`，点击「连接」。核对名称和地址，令牌留空，返回 Ami，输入消息并按 Enter 发送，Shift+Enter 换行。示例会在约 6 秒后原样返回文字，也可以在此期间取消。示例只在本机回环地址监听，任务放在内存中，退出时清除。它用于演示协议，没有推理、鉴权和部署能力。

## 服务端约定

1. 用户可填写服务根地址或完整的公开名片 URL。根地址会补上 `/.well-known/agent-card.json`。名片 GET 请求不带令牌。名片需提供名称和至少一个同源的 1.0 JSONRPC 接口。完整示例见 [cloud_agent.py](../examples/cloud_agent.py)。
2. 服务应使用 HTTPS。本机开发可用回环 HTTP。地址不允许带用户名、密码、查询串或片段。客户端不跟随重定向，只选择与名片同源的端点。Web 端还需要服务允许浏览器跨域访问和请求头。
3. 客户端以 POST 调用端点，使用 `Content-Type: application/json` 和 `A2A-Version: 1.0`，可按用户输入附加 `Authorization: Bearer <token>`。每次请求使用独立的字符串 ID。响应须为 HTTP 200、合法 JSON-RPC 2.0 且回显相同的 ID。单次请求超时 20 秒，响应上限 1 MiB。
4. `SendMessage` 提交一个用户文本部分并设置 `returnImmediately`。只发送当前输入的文字和远端会话或任务标识，不附加聊天历史、工作区文件、模型密钥或本机工具权限。服务可直接返回 `result.message`，也可返回 `result.task`。
5. 对于已提交或执行中的任务，当前可见的对话每隔约 3 秒通过 `GetTask` 请求进度。用户也可以手动查询，或通过 `CancelTask` 请求取消。两者的参数均为 `{"id":"任务 ID"}`，返回的 `result` 直接是任务对象。只有服务端确认后才显示已取消。网络失败会停止轮询，提交不会自动重发。提交结果不明时请先在服务端核对，避免重复执行。
6. 客户端显示状态消息和产物中的文本。服务返回的 `contextId` 会用于同一对话后续的 `message.contextId`。若服务未提供上下文标识，客户端不会自行回传历史。
7. 需要输入或授权时暂停轮询，可手动查询或取消。收到 `TASK_STATE_INPUT_REQUIRED` 后直接回复会附带 `message.taskId` 继续该任务。收到 `TASK_STATE_AUTH_REQUIRED` 后请在服务端完成授权并查询进度。当前不支持 OAuth 授权、文件传输、推送订阅和远程控制。

### 请求示例

```json
{
  "jsonrpc": "2.0",
  "id": "request-1",
  "method": "SendMessage",
  "params": {
    "message": {
      "role": "ROLE_USER",
      "messageId": "request-1",
      "parts": [{"text": "请给出单元测试计划"}]
    },
    "configuration": {"returnImmediately": true}
  }
}
```

### 响应示例

```json
{
  "jsonrpc": "2.0",
  "id": "request-1",
  "result": {
    "task": {
      "id": "task-1",
      "contextId": "context-1",
      "status": {"state": "TASK_STATE_WORKING"}
    }
  }
}
```

服务可以在任务完成时返回 `TASK_STATE_COMPLETED`，并将文本放入 `artifacts[].parts[].text`。接入方可以替换示例的回显逻辑，保留任务接口，把执行交给自己的云服务。

## 数据和生命周期

本地设置保存各服务的名称和公开接口地址。令牌、草稿和聊天记录按接口隔离，仅在当前进程中保留。移除连接会同时清除该服务的本地聊天记录。

点击「新对话」可以独立开始另一项任务。通过「历史对话」回到之前的对话。切换服务、对话或离开页面会暂停原对话的自动查询，返回时恢复。移除连接前需完成或取消该服务正在执行的任务。

退出应用会清除本地任务 ID、输入和结果，远端任务可能继续执行。如需终止任务，请先取消并确认状态。请自行核实远程服务的身份、费用和数据留存方式。
