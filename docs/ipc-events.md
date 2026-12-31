# 本机 IPC 与任务事件

`workbenchd serve --socket <name>` 运行无界面的后端。Qt 桌面端与 TUI 端都通过共享客户端库连接 `QLocalSocket`，发送逐行 JSON；只有后端的 `RpcService` 调用 `Workbench` 业务层。这个协议是 Workbench 自己的协议，不声称与 Codex App Server 线协议兼容。以后添加浏览器网关时，可复用 `RpcService` 的命令和事件契约。

## 消息形状

- 请求：`{"id":1,"method":"initialize","params":{}}`
- 响应：`{"id":1,"ok":true,"result":...}` 或 `{"id":1,"ok":false,"error":"..."}`
- 服务端事件：`{"event":"itemDelta",...}`。事件不占用请求 ID。

`initialize` 返回协议版本与能力名。客户端启动后可用 `activeTasks` 查询全部活跃任务，用 `active({sessionId})` 或 `active({turnId})` 查询一项，再用 `turns` 和 `events` 补齐已持久化历史。`events` 支持 `afterId` 游标及 `limit`，每页最多 1000 条，按 ID 升序返回；传 `turnId` 时只查询该轮事件，适合长会话中的流程回放。

## 项目与会话管理

| 方法 | 参数 | 返回 | 说明 |
| --- | --- | --- | --- |
| `projects` / `project` | 无 / `{id}` | 项目列表 / 项目 | 项目包含 `id,name,path,prompt`。 |
| `addProject` | `{path,name?}` | 新项目 ID | 路径须为已存在的目录。已绑定的路径返回现有项目 ID。 |
| `renameProject` | `{projectId,name}` | `true` | 修改显示名并立即保存。 |
| `updateProject` | `{projectId,name?,path?}` | `true` | 至少传一项；路径解析为真实目录且不能与其他项目重复。当前项目运行任务时不能改路径。 |
| `deleteProject` | `{projectId}` | `true` | 删除项目下的会话、定时任务及其数据库历史；**不删除磁盘项目目录**。运行中的项目不能删除。 |
| `sessions` / `session` | `{projectId}` / `{id}` | 会话列表 / 会话 | 会话包含 `id,projectId,title,providerId,createdAt`。 |
| `addSession` | `{projectId,title?,providerId?}` | 新会话 ID | 不指定模型时使用当前首个连接。 |
| `renameSession` | `{sessionId,title}` | `true` | 修改标题并立即保存。 |
| `deleteSession` | `{sessionId}` | `true` | 删除该会话的消息、轮次、事件和用量；已关联的定时任务保留，但清空来源会话引用。运行中的会话不能删除。 |
| `branchSession` | `{sessionId,title?,throughMessageId?}` | 新会话 ID | 默认从源会话末尾分支；可指定属于该会话的用户或助手消息 ID，复制到该消息为止。新会话保留项目和模型连接。 |

分支只复制可继续对话的用户消息与没有工具调用的非空助手文字，省略工具调用中间消息、工具响应、通知及任务事件；复制的消息清除元数据。含工具调用的助手消息不能作为分支点。这样新会话可独立继续，不会把无配对的工具调用发给模型。原会话和新会话的后续消息互不影响。项目或会话删除均在 SQLite 事务中完成，并处理定时任务来源与运行记录引用。

## 工作流与能力

| RPC | 参数 | 行为 |
| --- | --- | --- |
| `getGlobalWorkflow` | `{}` | 所有项目共享的工作流，未保存时返回默认定义。 |
| `getDefaultWorkflow` | `{preset?}` | `direct` 单智能体、`team` 三步协作、`specialists` 按当前能力分工、`loop` 循环改进。返回草稿，尚未保存。 |
| `getWorkflow` | `{projectId}` | 当前项目生效的定义，优先使用已保存的全局工作流，其次为旧项目配置，再次为默认定义。 |
| `previewWorkflow` | `{trigger?,projectId?,definition?}` | 读取并校验草稿或已保存的图，列出候选节点权限。不会发送任务内容或调用模型。 |
| `testWorkflowDecision` | `{definition,trigger,prompt,nodeId,providerId}` | 异步调用一次模型试判指定的条件或循环节点。返回 `{testId}`，结果由 `workflowDecisionTest` 事件发回。 |
| `saveGlobalWorkflow` | `{definition,expectedRevision}` | 校验引用及版本，返回新定义。影响所有项目后续回合。 |
| `saveWorkflow` | `{projectId,definition,expectedRevision}` | 旧版项目接口，仅写项目配置，不能覆盖已保存的全局工作流。 |
| `getCapabilityConfig` | `{}` | 返回 `revision`、`sources` 和 `builtinTools`。 |
| `saveCapabilityConfig` | `{config,expectedRevision}` | 按独立版本保存完整能力配置，删除前需解除工作流中的显式引用。 |

`providers`、`saveProvider`、`setProviderEnabled`、`deleteProvider` 管理模型连接。`getExecutionFlow`、`getGeneralFlowRules`、`saveGeneralFlowRules` 保留给兼容客户端。编辑器通过 `saveGlobalWorkflow` 一次保存工作流和阶段规则。如果提交了 `definition.rules`，必须同时传回原 `definition.ruleRevision`。版本冲突时重新读取并合并修改。

### 工作流定义

版本 2 使用 `graphVersion: 2`、`nodes` 和 `edges`。每个节点都有唯一的 `id`、`type`、`name` 和画布坐标 `x,y`。每条边都有 `from,to,port`，同一来源的每个输出端口只能连到一个目标，允许不同端口汇合。节点数组顺序和坐标不参与执行。

| 节点类型 | 输出 | 约束 |
| --- | --- | --- |
| `start` | `next` | 唯一起点，无入边。 |
| `agent` | `next` | `providerId` 为空时继承会话模型。可设置 `enabled,prompt,tools,capabilityIds`，停用节点沿下一条线跳过。 |
| `condition` | 至少两个不同的 `port` | `label` 填自然语言条件，`enabled` 默认开启，`trigger` 可为 `any,chat,schedule`。按触发方式过滤后，由模型从可用出口中选择一个。 |
| `loop` | `body`、`exit` | `prompt` 填继续条件。每轮此节点的 `body` 累计最多进入 `maxIterations` 次，取值为 1 至 1000 的整数。达到上限沿 `exit` 继续，不再调用判断模型。 |
| `end` | 无 | 唯一终点，发布最后一次智能体答复。 |

`start` 和 `agent` 省略端口时按 `next` 处理。条件和循环节点也可指定 `providerId`，禁止调用工具。所有节点须从开始可达，所有可执行的结束路径须有启用的智能体。去掉循环的 `body` 连线后不能有环。循环体必须经过启用的智能体并能回到对应循环节点。

工具可用范围是已启用的能力与当前智能体 `capabilityIds` 的交集。省略列表时继承全部，空数组或 `tools=false` 时关闭工具。外部能力使用 `source_<id>`，内置工具使用工具名。旧定义会在读取时转换为节点和连线。请勿在版本 2 定义中混入旧的 `routes` 或 `fallback`。

### 静态校验和模型试判

客户端可从 `initialize` 返回的 `capabilities` 检查版本。`workflowGraphV2` 表示支持可执行的节点和连线，`workflowDecisionTestV1` 表示支持单节点模型试判。连接较早的后端时，请先升级后端，再编辑新版工作流。

- `previewWorkflow` 优先采用传入的 `definition`，未提供时按项目或全局读取。返回 `graphVersion,trigger,agents,requiresDecision,reason,revision,ruleRevision,capabilityRevision`。每位候选智能体包含 `id,name,providerId,capabilityIds,sourceNames,mayRequireApproval`。结果描述已配置的候选项，不代表实际访问顺序。不会判断用户意图。
- `testWorkflowDecision` 使用调用方传入的 `providerId` 和 `prompt` 示例，以及草稿中的节点指引、可选出口、目标职责与可用工具名称。触发方式取 `chat` 或 `schedule`。不发送项目历史或附件，不创建回合，不调用工具。服务商可能计费。
- 客户端按 `testId` 关联异步的 `workflowDecisionTest` 事件。检查 `ok,error`，成功时读取 `port,label,reason,to`，用量字段为 `inputTokens,outputTokens`。草稿或示例变更后应忽略旧结果。
- 模型须返回单个 JSON 对象，例如 `{"port":"knowledge","reason":"用户要求查证公开资料"}`。出口必须属于当前节点且可用。无效端口、非 JSON 输出或调用工具均会使此次判断失败，后端不会自行猜测出口。

## 会话与流

`start({sessionId,prompt,providerId?,autoApprove?})` 返回 `{turnId}`。后端可同时运行最多 8 个不同会话的轮次；同一会话已有任务时拒绝再次 `start`，可用 `steer` 补充。交互任务中的项目内类型化读取与正常文件写入可直接执行；简单、可明确判断为只读且无路径参数的目录命令也可直接执行。其余命令按风险分类：效果无法确认的命令默认等待批准；识别出的项目外访问、删除或移动操作须先展示具体命令与原因。`autoApprove` 仅影响当前轮的普通待审批操作，不预先批准其他高风险命令、文件或命令冲突及用户问题；无人值守定时任务仍拒绝写入和命令。`active` 返回当前轮和会话的授权状态；`activeTasks` 返回带 `sessionId`、`turnId`、`projectId`、`workspaceRoot`、`pendingName` 的数组。运行时事件有：

| 事件 | 核心字段 | 用途 |
| --- | --- | --- |
| `turnStarted` | `sessionId`, `turnId` | 开始轮次 |
| `itemStarted` | `sessionId`, `turnId`, `itemId`, `type`, `data` | 创建消息或工具项 |
| `itemDelta` | `sessionId`, `turnId`, `itemId`, `type`, `delta` | 增量文字或命令输出 |
| `itemCompleted` | `sessionId`, `turnId`, `itemId`, `type`, `data` | 确认最终内容与状态 |
| `turnCompleted` | `sessionId`, `turnId`, `status`, `reason` | `completed`、`failed` 或 `interrupted` |

`assistantDelta` 和 `toolDelta` 是旧界面使用的兼容事件；新界面应以 `item*` 为准，避免重复显示。`changed`、`status`、`approval`、`finished` 也保留给现有客户端；多任务模式下这些事件携带所属 `sessionId` 和 `turnId`，前端只能更新对应会话。没有选择参数的 `active` 只适用于零个或一个活跃任务；多个任务时须按会话或轮次查询。

`turns({sessionId})` 返回轮次摘要。`events({sessionId,turnId?,afterId?,limit?})` 返回持久化事件，记录为 `{id,turnId,sessionId,type,data,createdAt}`；历史事件类型使用 `turn.started`、`turn.approvalModeChanged`、`item.started`、`item.delta`、`item.completed`、`turn.completed` 等名称。客户端按 `itemId` 合并增量和最终项；最终项优先。

工作流的持久化事件按单轮查询。客户端按当轮快照呈现配置，按事件确认实际执行，避免把尚未执行的步骤标成已完成。

| 事件 | 记录内容 |
| --- | --- |
| `turn.started` | 本轮输入、初始模型等。首次判断尚未发生，不应据此推断最终路径。 |
| `workflow.snapshot` | `definition` 包含本轮的图和生效的工具权限，附 `revision`。 |
| `execution_flow.snapshot` / `capability.snapshot` | 前者的 `definition.agentWorkflow` 存完整工作流，后者的 `config` 存本轮能力配置。 |
| `workflow.transition` | 每次经过的连线及 `nodeId,agentId,nodeType,visit,from,port,to,forced`。循环另有 `iteration,maxIterations`。`forced=true` 表示达到上限后沿退出线继续。 |
| `workflow.route` | 条件或循环选择的 `routeId,routeName,reason,nodeId,to,trigger`，及当次指向的智能体和配置版本。单轮可能出现多次。 |
| `workflow.skipped` / `workflow.end` | 记录跳过的停用节点或到达终点时发布的答复 ID。 |
| `execution_flow.node` / `agent.started` / `agent.completed` / `agent.failed` | 阶段和智能体实际运行状态，工具事项以 `agentId` 关联。 |
| `workflow.handoff` | 智能体交接的 `from,to,step`。 |
| `turn.completed` | 本轮终态。 |

同一节点可能多次出现。`nodeId` 始终标识原节点，`visit` 是访问序号。第一次的 `agentId` 为原 ID，之后为 `nodeId@2`、`nodeId@3` 等。应按访问实例而非静态节点合并事件。

智能体内部图从同一轮持久事件还原。`item.started` / `item.completed` 的 `type=assistant` 对应一次实际模型请求，开始项记录模型连接、模型名和步数，完成项记录状态、耗时及服务端返回的 token 用量；`type=tool` / `question` 对应工具执行或提问。`gate.requested` / `gate.resolved` 以相同 `itemId` 关联写入、命令的审批或用户提问，记录等待、批准、拒绝、回答及中断状态，不存储隐藏推理或 API 密钥。旧历史缺少这些新字段时，只按已有事项事件展示。

待审批的 `pending` / `active.pending` 及推送事件包含操作 `name`、目标 `target`、`itemId`、执行智能体 `agentName`；`agentName` 只是归属标识，审批对象是具体文件或命令。`approvalCategory`、`riskReason`、`approvalScopeHint` 和 `requiresExplicitApproval` 说明为什么暂停以及可选择的授权范围。文件操作还包含 `absoluteTarget`、`isNewFile`、前后文本，命令操作包含 `command`、`shell`、`timeoutMs` 和工作目录。`start_background_job` 另含 `title`，批准后立即返回任务 ID，作业继续运行。桌面端应按 `name` 判断操作种类，不能用 `newContent` 字段是否存在判断，因为所有待审批对象都有该字段。

同项目并行任务要修改同一路径时，后端按规范化路径协调文件写入。另一任务占用写入范围时，`pending.name` 为 `file_conflict`；同项目命令与文件写入或另一命令冲突时为 `command_conflict`。审批数据包含 `conflictingSessionId`、`conflictingTurnId`、`conflictingItemId`。这两类冲突即使本轮启用了自动批准也要显式 `approve({accepted,turnId})`；同意后等待写入范围释放，文件工具重新读取并核对版本，拒绝则取消本次操作。`approveTurn` 不能代替冲突确认。内置文件工具受路径锁保护；已获批准的命令及其子进程可能写入项目外路径，后端无法为这些外部写入提供逐文件锁。

`modelCallDetail({itemId,bodyOffset?,bodyLimit?})` 按事项 ID 读取一次模型调用的请求快照。返回模型与供应商、去除凭据参数的端点、调用时的 `systemPrompt`、本轮 `turnPrompt`、最近输入的 `latestInput` / `latestInputRole`，以及 `requestBodyText`（实际供应商请求 JSON 的当前片段）、`requestBodyChars`、`bodyNextOffset`、`hasMore`。`bodyLimit` 最大 400000 字，客户端按下一偏移继续读取。为控制单条 RPC 大小，超长 `turnPrompt` 或 `latestInput` 会附带截断标记；完整内容仍可从请求正文分页查看。模型答案与工具调用仍取同一 `itemId` 的 `item.completed` 事件；旧回合没有快照时返回空结果，不能用当前提示词代替历史值。请求头和 API 密钥不写入该记录；请求正文可能包含用户或工具提供的敏感内容，随会话一起删除。

固定模型调用检查点已停用。后端仍在 active 中返回 modelCallsUsed，供前端显示本轮已用次数；modelCallBudget 为 0。旧版 getModelCallCheckpoint 返回 0，setModelCallCheckpoint 返回停用错误，continueModelCalls 仅保留兼容入口，不会再产生 model_budget 暂停。模型依据任务进展与工具结果决定结束，用户可通过 interrupt 中断。

每次模型请求只读取有界的近期对话视图，原始 SQLite 消息不删改。省略较早内容时，`turn.historyWindowed` 只记录原始、发送的字符数及省略消息数；请求快照仍保存实际发送的正文。工具调用与返回按完整配对保留，无法完整保留时整组省略并给模型提供简短说明。字符预算并非供应商的精确 token 限额，单条超长输入或不同模型的上下文限制仍可能导致供应商拒绝请求。

## 后台任务与运行环境

`jobs({sessionId?})` 返回后台作业摘要；`job({jobId})` 返回当前状态、百分比、阶段、详情和受限日志尾部；`cancelJob({jobId})` 明确取消作业。`jobUpdated` 和 `jobFinished` 推送作业归属字段 `projectId`、`sessionId`、`turnId`、`jobId`。进度窗口关闭只断开查看器，不调用取消。`runtimeInfo` 返回应用目录、Git/Python 发现路径和已安装版本；它不安装工具。

## 中途交互

- `steer({sessionId,text,turnId?})`：向仍在运行的轮次追加用户指示。
- `interrupt({turnId?})`：取消当前轮次；旧方法 `cancel` 仍可用。
- `pending`：读取待审批动作或 `ask_user` 问题。`approval` 事件也会推送同一信息。
- `approve({accepted,turnId?})`：批准或拒绝一次待执行操作。
- `approveTurn({turnId})` 批准当前操作，在本轮自动批准后续普通操作。对可按程序授权的高风险命令，按可执行程序名匹配，忽略参数变化。轮次结束或中断即失效。
- `approveSession({turnId})`：批准当前操作，并为所属会话开启自动批准普通操作。若当前是明确的高风险命令，附加的会话授权按可执行程序名匹配，忽略参数变化。后续轮次沿用，直至关闭或删除该会话；新建或分支的会话默认关闭。
- `sessionAutoApprove({sessionId})` / `setSessionAutoApprove({sessionId,enabled})`：查询、开启或关闭当前会话的普通操作自动批准。状态保存在本机 SQLite；关闭时也清除该会话为相同高风险命令保存的授权。界面应始终提供可见的关闭入口。另一任务的写入冲突与 `ask_user` 不能通过这些接口自动放行。
- `answerQuestion({answer,turnId?})`：答复 `ask_user`。可选的 `turnId` 用于防止对旧轮次误操作。
- `continueModelCalls({turnId,additional?})`：旧版兼容入口；固定次数暂停停用后不会再有可继续的检查点。

后端将完整会话消息和类型化任务事件分开存储。SQLite 的 `turns`、`turn_events` 表支持界面重新打开后回放；事件流中的临时输出不是模型上下文的唯一来源，模型对话仍以 `messages` 为准。

命令经系统 shell 运行，项目工作目录不是操作系统沙箱。默认自动执行只覆盖严格匹配的只读命令；命令风险识别无法证明任意 shell 脚本的副作用或访问范围。用户开启本轮或会话自动批准后，不明命令可被自动执行。已识别的高风险命令可选择单次或同程序授权；同程序授权仅匹配可执行程序名，参数变化不会重新询问。涉及系统目录或本软件关键文件的破坏性命令不受自动授权影响，后端要求连续三次确认。

- `approveSessionAll({turnId})`：批准当前一般操作，并为当前会话开启后续一般操作免审批；系统或软件关键文件的破坏性命令不能调用此方法越过三次确认。`setSessionFullAutoApprove({sessionId,enabled})` 用于开启或关闭该模式。
