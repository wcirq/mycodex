# 前端与无界面后端边界

## 进程与职责

| 程序 | 职责 | 允许依赖 |
| --- | --- | --- |
| `workbenchd` | 运行任务、模型与工具、审批、项目与会话、定时规则、SQLite；提供本机 RPC | `workbench_core`、Qt Core/Network/Sql |
| `workbench` | 终端命令和交互会话：解析输入、显示流式输出与审批、发送 RPC | `workbench_client`、Qt Core/Network |
| `workbench-desktop` | Qt Widgets 页面：显示会话、工作流、能力中心和审批卡，发送 RPC | `workbench_client`、Qt Core/Network/Widgets |
| `workbench-progress` | 单个后台任务的独立进度窗口；关闭只停止查看，不取消任务 | `workbench_client`、Qt Core/Network/Widgets |
| 浏览器前端（后续） | 浏览器中的页面与交互 | HTTP/WebSocket 网关；不直接访问本地套接字或数据库 |

后端进程不读取终端输入，也不渲染 TUI 或桌面界面。前端不构造 `Workbench`、不打开 SQLite、不调用工作区文件工具。终端中的 `/stop`、运行中补充、审批选择和问题回答由 TUI 转为 `interrupt`、`steer`、`approve`、`answerQuestion` 等 RPC；后端执行与记录状态。

```mermaid
flowchart LR
    TUI[workbench / TUI] --> CLIENT[workbench_client]
    QT[workbench-desktop / Qt Widgets] --> CLIENT
    PROGRESS[workbench-progress / Qt Widgets] --> CLIENT
    CLIENT <-->|本机 JSON 行 RPC + 事件| LOCAL[QLocalServer 适配器]
    LOCAL --> SERVICE[RpcService]
    WEB[浏览器前端：后续] -. HTTP/WebSocket .-> GATEWAY[浏览器网关：后续]
    GATEWAY -. 同一命令与事件契约 .-> SERVICE
    SERVICE --> CORE[workbench_core]
    CORE --> DB[(SQLite)]
    CORE --> TOOLS[模型、文件、命令]
    SERVICE --> JOBS[后台任务管理器与进度记录]
```

`RpcService` 接收 JSON 请求并产生响应和事件；本机套接字只负责连接和逐行 JSON 帧。因此后续网关可以复用同一业务契约，不应再复制项目、会话、任务或审批逻辑。浏览器不能直接连接 `QLocalSocket`；网关需单独处理身份验证、来源限制、跨站请求保护和本机端口暴露范围。当前版本仅实现本机适配器，没有开启 HTTP 服务。

## 启动和共享

桌面版默认启动同目录的 `workbenchd`，CLI/TUI 的普通命令也可启动自己管理的后端。若要让两个前端操作同一个活跃任务，先启动一个后端，再让两个前端连接同一个套接字：

```text
workbenchd serve --socket my-workbench --data <数据目录>
workbench --socket my-workbench projects
workbench-desktop --socket my-workbench
```

通过 `--socket` 连接时，数据目录由已运行的后端决定，前端不打开该目录。前端退出不应关闭自己没有启动的后端。默认的临时套接字会随所属前端退出。一个后端可管理多个活跃轮次；多个前端可订阅同一事件流，并在连接时通过 `activeTasks`、按会话查询的 `active`、`turns` 和 `events` 补齐状态。批准、回答和停止操作须携带目标 `turnId`，避免影响另一任务。

## 契约演进

客户端先调用 `initialize`，读取 `protocolVersion` 与 `capabilities`。请求使用 `id`、`method`、`params`，响应使用相同 `id` 和 `ok/result/error`；推送事件有 `event` 字段。新增浏览器网关时应保留这些语义，包括轮次 ID、事件游标、审批的轮次校验、分页详情和错误响应。协议字段详见[本机 IPC 与任务事件](ipc-events.md)。
