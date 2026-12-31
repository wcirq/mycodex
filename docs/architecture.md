# 整体架构（设计基线）

> 本文记录完整产品的演进目标。已实现的进程结构、流式任务、凭据和功能边界以[当前实现](implementation.md)为准；更灵活的多智能体协作和独立 Git 服务属于后续规划。

## 1. 目标与边界

- 平台：Windows、deepin、Ubuntu；先规划 x86_64，ARM64 在目标系统明确后补充。
- 技术：C++20、Qt 6、CMake；桌面版采用 Qt Widgets，TUI 使用 Qt Core/Network，业务后端另使用 Qt Sql；不使用 Node.js 或 Electron。浏览器前端预留网关入口。
- 一个共享核心驱动桌面和 CLI；会话、配置、权限、模型适配与工具执行规则一致。
- 首版完成本地项目中的读代码、对话、提出文件修改、审批、执行命令、查看结果与恢复会话。
- 模型由用户自行提供 API 地址、模型 ID 和凭据；适配 OpenAI 兼容 Chat Completions、Anthropic Messages 与 Ollama 本地原生接口。其他协议通过适配器扩展，不把“兼容 OpenAI”视为全部能力都兼容。

## 2. 结构

工作流由无界面后端载入、校验并按连线执行。客户端提交节点、坐标、输出端口和连线。后端冻结当轮配置，遇到条件或循环时调用模型选择可用出口，再逐步记录实际路径。能力中心维护模型和工具配置。TUI、命令行与桌面端共用后端的判断、执行和授权逻辑。详见[工作流设计](workflow-design.md)和[工作流编辑与运行记录](workflow-visualization.md)。

```mermaid
flowchart LR
  D[Qt Widgets 桌面版] --> R[共享 RPC 客户端]
  U[终端 TUI] --> R
  R <-->|本地 JSON 行 RPC| B[workbenchd 无界面后端]
  W[浏览器前端：后续] -. 受保护的网关 .-> B
  B --> A[应用服务 / 会话协调器]
  A --> P[模型适配器接口]
  P --> O[OpenAI 兼容适配器]
  P --> H[Anthropic Messages 适配器]
  P --> L[Ollama 本地适配器]
  A --> T[工具调度与审批]
  A --> M[角色模型路由与用量账本]
  A --> R[智能体任务协调]
  T --> F[工作区文件服务]
  T --> X[命令进程服务]
  T --> G[Git 服务]
  A --> S[会话与配置存储]
  S --> K[系统凭据库]
```

桌面版与 TUI 均通过共享 RPC 客户端连接 `workbenchd`。后端通过本地套接字接收请求，`RpcService` 将业务命令与传输分开；两个前端都不直接调用业务核心。当前提供 `turnStarted`、`itemStarted`、`itemDelta`、`itemCompleted`、`turnCompleted` 及审批等事件；详见[本机 IPC 协议](ipc-events.md)。

## 3. 模块职责

| 模块 | 职责 | 关键约束 |
| --- | --- | --- |
| `apps/desktop` | 项目/会话导航、对话时间线、差异审阅、审批、设置 | 网络与工具执行不阻塞 UI 线程 |
| `apps/cli` | 交互式终端与非交互命令、审批提示、JSONL 事件输出 | 重定向输出时不写交互控制字符 |
| `apps/backend` | 无界面业务入口、RPC 命令分发与本机套接字适配 | 不读取终端交互输入；数据库只由后端打开 |
| `libs/client` | TUI 与桌面共用的连接、请求匹配和事件传递 | 不链接业务核心或 SQL |
| `libs/core` | 会话状态机、上下文组装、回合预算、事件、取消 | 不依赖 Widgets，也不感知具体供应商 |
| `libs/providers` | 协议序列化、SSE 流解析、工具调用转换、错误归一化 | 明确声明模型能力；原始响应不作为可信命令 |
| `libs/workspace` | 文件枚举、读取、候选变更、原子写入、路径校验 | 限定授权工作区，检查符号链接与并发修改 |
| `libs/execution` | 命令运行、超时、输出截断、退出码、进程取消 | 按操作风险与用户授权范围决定是否审批；记录实际程序、参数与工作目录 |
| `libs/storage` | SQLite 会话、配置元数据、事件与版本迁移 | API 密钥不进 SQLite 或日志 |
| `libs/platform` | Windows Credential Manager / Linux Secret Service、路径、终端适配 | 凭据不可用时支持环境变量或仅会话内提供密钥 |
| `libs/scheduler` | 定时规则、运行实例、去重与漏跑策略 | 复用普通会话和审批规则；无界面触发 |

Qt Network 负责 HTTP 与流式响应；Qt Core 的 QProcess 负责启动外部程序。持久化使用 SQLite（Qt Sql 驱动）。这些均是设计选型，版本和部署依赖需在实现阶段按目标发行版验证。

## 4. 一次任务的状态流

```mermaid
stateDiagram-v2
  [*] --> Ready
  Ready --> Requesting: 用户提交任务
  Requesting --> Streaming: 模型响应
  Streaming --> Requesting: 只读工具完成
  Streaming --> AwaitingApproval: 提议写文件或运行命令
  AwaitingApproval --> Executing: 用户批准
  AwaitingApproval --> Requesting: 用户拒绝，返回拒绝结果
  Executing --> Requesting: 工具结果返回模型
  Streaming --> Completed: 模型完成回复
  Requesting --> Failed: 网络或协议错误
  Executing --> Failed: 工具错误
  Requesting --> Cancelled: 用户取消
  Streaming --> Cancelled: 用户取消
```

工作区内的类型化读取与普通文件编辑可自动执行；编辑仍经文件锁、版本复核与原子写入。严格识别为只读、无路径参数的目录查看命令自动执行。效果不明的命令默认等待批准，识别出的项目外访问、删除和移动先展示具体命令及原因；审批界面展示目标路径、变更 diff、完整命令和工作目录。用户可选择批准一次、本次回答或本会话。高风险命令的较长授权只匹配同一工具、解释器、完整命令及项目根目录；模型改变目标或参数后须重新审批。会话授权可关闭。shell 以工作区为当前目录运行，但工作目录不构成访问边界。

## 5. 第三方 API 设计

一个模型配置包含：名称、协议、API 基础地址或完整端点、模型 ID、认证方式、超时、可选附加请求头、能力标记（流式、工具调用、图片、上下文长度）以及密钥引用。桌面和 CLI 读取同一份配置。完整的模型切换、智能体协作、用量显示、项目/会话关系和系统提示词方案见[专项设计](agents-models-and-data.md)。

- **连接检测**：区分 DNS/TLS/认证错误、端点错误、模型不存在与工具调用不支持；测试连接不写项目文件。
- **协议隔离**：OpenAI 兼容接口与 Anthropic Messages 分别序列化消息及工具结果，不混用字段。
- **流式输出**：增量解析事件；工具参数完整且校验通过后才提交审批。中途断流不执行不完整工具调用。
- **模型能力**：配置覆盖加探测结果；不支持工具调用的模型仅提供问答，不伪装成可执行代理。
- **成本与可靠性**：记录服务端返回的用量，未知费用不估为准确金额；超时、取消、有限重试与回合/输出上限。
- **隐私**：发送前能看到所选工作区；秘密文件通过排除规则保护；运行日志默认不保存请求正文或 API 密钥。用户查看模型调用详情时，实际请求正文保存在本机 SQLite 并随所属会话删除；它可能包含对话或工具读取到的敏感内容，应按会话数据管理。

## 6. 多平台与进程边界

桌面、TUI 与无界面后端是三个独立可执行文件。只有 `workbenchd` 链接业务核心；桌面和 TUI 默认启动同目录后端，也可通过 `--socket` 连接同一个已运行的后端。后端独占用户数据目录并使用 SQLite WAL 与事务；前端不打开数据库。执行命令时遵守目标平台的 shell、路径和编码差异；不以仅检查字符串的方式宣称具备命令沙箱。

定时任务可由系统任务机制唤起 TUI 命令，经后端运行，不要求桌面窗口保持打开；规则、独立运行会话、无人值守权限与平台差异见[定时任务设计](scheduled-tasks.md)。

### CLI 交互草案

| 命令形态（暂定） | 用途 |
| --- | --- |
| `workbench` | 在当前目录进入交互会话，显示流式消息与工具事件 |
| `workbench run "任务" --workspace <目录>` | 单次任务；有待审批操作时在终端请求确认 |
| `workbench run "任务" --json` | 逐行输出机器可读事件；无交互输入时遇到审批即返回待审批状态 |
| `workbench models` | 查看、选择及测试模型连接 |
| `workbench sessions` | 列出并恢复本地会话 |
| `workbench schedule` | 列出、暂停、立即运行及查看项目定时规则 |

CLI 与桌面版共用同一状态机和审批记录。`--json` 不输出 ANSI 控制符，结构化事件送标准输出，诊断送标准错误；退出码区分完成、等待批准、用户取消和执行失败。最终可执行文件名在产品命名确定后固定。

## 7. 交付次序

1. **M0：基础链路**：目录与构建、配置、凭据、连接检测、CLI 问答及流式事件。
2. **M1：代理闭环**：只读文件工具、候选修改、审批、原子写入、命令运行与恢复会话；桌面版完成原型中的主流程。
3. **M2：工程体验**：Git 状态与差异、项目级规则、搜索、任务历史、提示词编辑、Ollama、用量看板、Windows/deepin/Ubuntu 打包。
4. **M3：协作与自动化**：按需子智能体、同项目文件冲突协调、定时任务与项目收件箱。
5. **后续**：MCP、远程工作区及复杂多智能体控制台。具体排期依赖前阶段稳定性。

## 参考

- [Qt 6 CMake](https://doc.qt.io/qt-6/cmake-get-started.html)、[Qt Network](https://doc.qt.io/qt-6/qnetworkaccessmanager.html)、[QProcess](https://doc.qt.io/qt-6/qprocess.html)
- [Anthropic Messages 流式协议](https://platform.claude.com/docs/en/build-with-claude/streaming)
- [Qt 6 支持平台](https://doc.qt.io/qt-6/supported-platforms.html)
