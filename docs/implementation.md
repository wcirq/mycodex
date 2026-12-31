# 当前实现与进程通信

## 进程边界

```mermaid
flowchart LR
    UI[workbench-desktop / Qt Widgets] --> CLIENT[workbench_client]
    TERM[workbench / TUI] --> CLIENT
    PROGRESS[workbench-progress / Qt Widgets] --> CLIENT
    CLIENT <-->|本地 JSON 行 RPC| SERVER[workbenchd / QLocalServer]
    SERVER --> SERVICE[RpcService]
    SERVICE --> JOBS[BackgroundJobManager]
    SERVICE --> CORE[workbench_core]
    WEB[浏览器前端：后续] -. HTTP/WebSocket 网关 .-> SERVICE
    CORE --> DB[Store / SQLite]
    CORE --> API[Gateway / Qt Network]
    CORE --> FS[Workspace / Qt 文件 API]
    CORE --> PROC[QProcess]
```

TUI 和桌面都只负责输入输出，通过 `workbench_client` 连接无界面的 `workbenchd`；业务与数据库由后端的 `RpcService` 和 `workbench_core` 处理。前端不链接核心库或 SQL 模块，也不直接读写项目文件。默认由前端启动同目录的后端进程；指定 `--socket` 时可以连接同一外部后端。服务端把 JSON 命令分发与 `QLocalServer` 传输拆开，后续浏览器网关可复用业务契约。两端通过一行一个 JSON 对象通信；请求包含 `id`、`method`、`params`，响应返回同一 `id`、`ok` 和 `result` 或 `error`。`initialize` 返回协议版本和能力列表。详见[前端与无界面后端边界](frontend-boundary.md)。

## 编程任务循环

1. `start` 读取工作流和能力目录，冻结本轮模型配置、节点、连线、指引和权限。`WorkflowRun` 从开始节点沿连线前进，到达条件或循环节点时把可用出口和判断要求交给模型。模型返回的出口标识必须与当前节点允许的端口一致，非法结果会终止执行。达到局部循环次数上限后直接选退出线。
2. `Gateway` 将 OpenAI 兼容 Chat Completions、Anthropic Messages 或 Ollama `/api/chat` 的增量数据解析为同一种文字、工具调用及用量结果。模型文字和命令输出实时推送。
3. 后端只把已启用且当前智能体授权的工具提供给模型，实际执行时再次检查权限。模型可以直接回答、用 `ask_user` 澄清、调用内置文件和命令工具，或访问已配置的搜索、知识库、向量检索、MCP 等能力。`start_background_job` 经批准后返回作业 ID。工具结果进入后续请求，由模型判断是否继续。
4. 局部补丁要求旧文本在文件中唯一；项目内的普通写入在文件锁与原文件 SHA256 复核后用 `QSaveFile` 原子替换。明确的项目外访问、删除、移动和任务冲突需单独确认；效果无法判断的 shell 命令默认等待批准。项目路径经规范化，类型化文件工具不能直接越界访问。
5. `ask_user` 等待用户回答，`steer` 在下一次请求前补充指令，沿用本轮图版本，后续判断仍可根据新信息选路。`interrupt` 终止当前轮次。本次回答的自动批准在轮次结束时失效，会话授权保存在当前会话，新建或分支会话默认关闭。同程序授权按命令名匹配，不比较参数。破坏系统或软件关键文件的命令仍须连续确认三次，无人值守定时任务仍拒绝写入和命令。
6. 当前智能体结束时记录其耗时、用量和结果；若有后续节点，将输出作为下一节点的可见交接上下文，按该节点的模型、提示词和工具权限继续。最终状态、快照与工具事件写入 SQLite，桌面重新打开会话后通过 `turns`、`events`、`messages` 查询并恢复时间线。

## 事件与状态

一次任务对应 `turnStarted`、若干 `itemStarted` / `itemDelta` / `itemCompleted`、最后 `turnCompleted`。事件携带 `sessionId`、`turnId`、`itemId`，以及事项类型和数据。完成状态区分 `completed`、`failed`、`interrupted`。后端另推送 `approval`、`status`、`providerTest`、`changed` 等兼容事件。

SQLite 中 `sessions` 保存会话归属，`messages` 保存供模型继续使用的对话，`turns` 保存每次任务及终态，`turn_events` 保存可回放的任务时间线，`model_call_details` 单独保存压缩后的实际模型请求快照。`usage` 累计服务端返回的 token 用量。API 密钥使用系统凭据库、环境变量或仅在运行进程中保存，不写入 SQLite。后端为每个活跃任务创建独立运行实例，允许不同会话同时运行；同一会话不能同时启动两轮。内置文件工具在同路径冲突时进入显式确认，命令占用项目级写入范围；确认等待后仍复核文件版本。

工作流和阶段规则各有修订号。后端在同一事务中检查版本、节点、连线、路径可达性、循环出口和能力引用。`workflow.snapshot` 存本轮图及有效权限，`execution_flow.snapshot` 保留原配置，`capability.snapshot` 保存能力目录。`workflow.transition` 记录实际经过的连线，`workflow.route` 记录选择，重复访问以 `nodeId` 和 `visit` 区分。新保存的工作流用于所有项目的后续回合。首次保存前，旧项目仍可沿用各自配置。详见[工作流设计](workflow-design.md)。

## 界面与命令行

桌面版显示项目/会话、活跃任务数、模型和用量，以及支持 Markdown 的会话内容。设置→外观可选择跟随系统、深色或浅色，导航选择、失焦与悬浮状态都指定可读的前景和背景。运行事项直接归入对应回合：进行中显示简短进度，可展开查看命令、工具输出与文件差异；结束后过程默认收起，最终回复保持可见。历史会话通过持久化事件恢复这些详情。运行中可补充指令、回答问题、批准或拒绝具体操作、停止任务；其他会话可同时开始任务。审批卡明确展示待执行的操作、需要批准的原因和范围，智能体名称只是执行归属；可选择单次、本次回答或本会话授权，并能关闭会话授权。高风险命令的较长授权仅覆盖卡片所列的同一命令。事项增量只更新所属回合和临时回复；后端事件后的历史查询排入 UI 事件循环，避免在套接字回调内嵌套同步 RPC。

后台长任务按项目、会话和轮次关联，进度与日志尾部存于应用目录的 `jobs/`。会话中可显示或隐藏独立的 `workbench-progress` 窗口；该窗口只查看状态，明确点“取消任务”才调用 `cancelJob`。关闭后端会终止这些任务，重启后遗留的运行记录标记为已中断。Git/Python 可按版本放入应用的 `tools/versions/` 或发布目录；设置菜单可查看实际发现路径。

项目和会话的创建、重命名、删除由桌面经 RPC 请求业务后端。项目还可更新其绑定目录；删除项目记录不删除磁盘上的工作目录。会话可在末尾或选定消息处创建新分支，保留来源项目与模型连接，并在新会话中继续工作。

顶部“工作流”通过 `getGlobalWorkflow`、`previewWorkflow`、`saveGlobalWorkflow` 读取、预览和保存草稿。画布支持移动节点、改接输出端口、编辑条件和循环。`previewWorkflow` 仅静态校验。显式的 `testWorkflowDecision` 单次试判会把示例与决策节点配置交给模型，不执行工具。能力中心单独管理模型连接和能力目录。每轮回答旁的“工作流”通过 `events` 按轮读取历史，点击智能体查看模型、工具、审批、交接和结果，点击模型调用可查询 `modelCallDetail`。历史缺少事件时仅展示已有记录，不套用最新配置。详见[工作流编辑与运行记录](workflow-visualization.md)。

`workbench tui` 是全屏终端入口：可浏览项目和会话、查看流式输出、发送或补充任务、处理中断与审批。`/flow` 显示工作流，`/flow tools` 查看可用能力，`/flow trace` 回看最近一轮，`/capabilities` 查看能力。命令式 `chat`/`run` 仍可用于脚本和逐行会话。两者均经 RPC 工作；`workbenchd serve` 是独立后端入口，`schedule due` 供操作系统任务计划触发。

固定次数的模型调用检查点已停用，旧设置不再生效。后端继续记录每轮已调用次数，但不按次数暂停或强制失败。模型在每次工具结果之后评估目标是否完成、失败是否带来新信息，以及是否还有合理且获授权的方法；合理办法用尽时应主动结束并总结已尝试的方法、结果与建议。用户仍可中断任务；API/网络错误和单次请求超时按各自错误路径处理。模型判断并不能保证避免所有无效循环，运行时应关注用量。

## 当前限制

- 最多 8 个不同会话的活跃轮次。单轮可以多次选择分支、进入循环、回到先前节点，每次只沿一条连线前进，暂不支持轮内并行智能体。内置文件工具使用写入协调。命令可触及项目外文件，仍需人工审阅。
- 搜索使用本地文本扫描，对文件数量、大小和结果数有限制；没有语义索引。
- 超长会话使用确定性的历史窗口，可能省略较早的工具输出；没有自动语义摘要，也没有自动识别所有第三方 API 的工具能力。
- Windows 已构建和测试；deepin、Ubuntu 尚需在目标系统上验证 Qt 依赖与打包。
