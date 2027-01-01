# 编程工作台

使用 C++20、Qt 6、CMake 实现的本地 AI 编程工作台。`workbenchd` 是无界面业务后端；`workbench tui` 是全屏终端前端，`workbench-desktop` 是 Qt Widgets 桌面前端。没有 Node.js 或 Electron 依赖。

## 已实现

- 项目、会话、轮次、逐项事件、消息、系统提示词、模型连接、用量与定时规则保存在 SQLite；API 密钥可保存在系统凭据库，也可使用环境变量或仅在当前进程内使用。
- OpenAI 兼容 Chat Completions、Anthropic Messages、Ollama 原生 `/api/chat` 协议适配；三种协议均能解析流式回复和工具调用。
- 模型可搜索项目代码、读取文件、提出局部补丁或完整文件修改、运行命令并读取增量输出。项目内的普通文件编辑与严格识别的只读目录命令直接执行；项目外访问、删除、移动及并行写入冲突需明确确认，效果不明的命令默认等待批准。审批卡可选择单次、本次回答或当前会话授权；同程序授权只看可执行程序名，与参数无关；本会话全部免审批可跳过一般风险确认，但涉及系统或软件关键文件的破坏性命令必须连续确认三次。写入前仍检查文件哈希并原子替换。
- 智能体可在任务中提出问题；桌面版能在运行中补充指令或中断。多个会话可同时执行任务；同一项目的文件工具按路径协调写入，发生冲突时要求明确确认。桌面会话显示 Markdown 回复和可展开的任务步骤；任务结束后默认收起过程，重新打开仍可查看已保存事件。
- 在“工作流”中拖动节点、连接端口，设置模型判断条件和循环退出规则。运行时模型在允许的出口中选路，智能体按各自权限调用工具。回答旁的“工作流”回放当轮的模型请求、实际连线、工具与审批。
- TUI 与桌面版都经共享客户端库和仅限当前用户的本地 JSON 行 RPC 连接 `workbenchd`。前端不链接业务核心或数据库；也可通过 `--socket` 连接同一个已运行后端。服务端将业务分发与套接字传输分开，给后续浏览器网关留出入口。
- 定时规则绑定项目，可关联来源会话；每次运行生成独立会话并在来源会话记录通知。`schedule due` 供操作系统计划任务触发，无人值守时拒绝写入与命令。
- 长时间下载、备份等命令可由模型提出 `start_background_job`，经批准后在后端独立运行，命令用 `WB_PROGRESS:` 行报告进度。会话回答旁可显示或隐藏独立的进度窗口；关闭该窗口不会取消任务。设置中可查看应用专属目录以及版本化 Git/Python 工具的发现结果。
- 不再按固定模型调用次数暂停；界面仍显示本轮已调用次数。模型根据目标是否完成、失败是否提供新信息及是否还有合理办法决定继续或结束，用户可随时中断。旧版保存的检查点设置不再生效。
- **能力中心 → 模型连接** 提供智增增的跨厂商对话模型预设，可按厂商和输入模态筛选。同一平台的多个模型可共用一个密钥槽。也可接入其他聚合平台、厂商直连、本地 Ollama 或自定义平台。桌面输入框支持粘贴图片或本地文件、选择文件及主动截图。附件显示在输入框上方，运行中补充指令也可携带附件。详见[智增增与附件说明](docs/zhizengzeng-and-attachments.md)。

## 构建

需要 CMake 3.21+、C++20 编译器、Qt 6.5+ 的 Core、Network、Sql、Widgets 模块，以及 Qt 的 SQLite 驱动。Windows 已使用 MSVC + Qt 6.8.3 验证；deepin/Ubuntu 尚待实际编译与安装验证。

```powershell
cmake -S . -B .work/build/windows -DCMAKE_PREFIX_PATH="C:/Qt6/6.8.3/msvc2022_64"
cmake --build .work/build/windows --config Debug
$env:Path = "C:/Qt6/6.8.3/msvc2022_64/bin;" + $env:Path
ctest --test-dir .work/build/windows -C Debug --output-on-failure
& .work/build/windows/Debug/workbench-desktop.exe
```

### Windows 双击运行

`Debug/` 是开发构建目录，没有随附 Qt DLL。请构建 Release 并生成包含运行依赖的目录：

```powershell
cmake --build .work/build/windows --config Release
& .\packaging\windows\deploy.ps1 -QtBin "C:\Qt6\6.8.3\msvc2022_64\bin" -UpdateExisting
```

随后双击 `.work/packages/windows-bundle/workbench-desktop.exe` 打开桌面版，或双击同目录的 `Open-TUI.cmd` 打开全屏 TUI；`Open-CLI.cmd` 用于命令式 CLI。也可在真实终端运行 `workbench.exe tui`。`workbenchd.exe` 是无界面后端，桌面版和 TUI 默认自动启动它。该目录已包含 Qt DLL、平台插件、SQLite 驱动和 `vc_redist.x64.exe`。其他 Windows 电脑若尚无 VC++ 运行库，需先运行其中的安装程序。复制给别人时应复制**整个目录**。

切换到新便携包前，先退出仍在连接旧后端的桌面端或 TUI。同一数据目录只能有一个后端；若启动时提示数据目录占用，退出旧前端后在新版启动提示框点击“重试”。请先确认旧后端没有仍在运行的任务，不要为了消除提示而强行结束任务进程。

Linux 使用相同 CMake 项目，以发行版 Qt 6 开发包配置：

```sh
cmake -S . -B .work/build/linux -DCMAKE_BUILD_TYPE=Debug
cmake --build .work/build/linux
ctest --test-dir .work/build/linux --output-on-failure
./.work/build/linux/workbench-desktop
```

TUI、桌面程序和后端程序须放在同一目录，并能加载 Qt 动态库和 `QSQLITE` 插件。当前未提供 Linux 安装包。

## 使用

### 连接模型并开始对话

1. 在桌面版打开 **能力中心 → 模型连接 → ＋ 新增模型连接**。选智增增预设，或按服务商要求填写协议、API 地址、模型 ID 和认证信息。
2. 选择 **仅保存** 可直接保存配置。选择 **保存并测试** 会额外向模型发送一条简短请求，可能产生费用。以后可在列表中选择 **测试连接** 重试。
3. 选中已启用的连接，点击 **在对话中使用**。选择项目、新建对话并发送任务。要编辑、启停或删除连接，回到 **能力中心 → 模型连接**。设置菜单保留提示词、运行目录和外观等选项。

### 按需配置工具和工作流

1. 在能力中心配置知识库、向量库、搜索引擎、只读数据库、第三方 API、MCP 和 Skills，按需启停内置工具。首次安装默认启用 Bing 公开 RSS 搜索。详见[能力中心](docs/capabilities-and-execution-flow.md)。
2. 打开“工作流”，点击条件节点查看各出口的自然语言条件。选定已配置的模型，可用“帮我查一下 PEARL 的资料”和“请修改检索代码，不要联网”分别试判。试判会把示例和节点配置发给模型，可能产生费用，只判断所选节点，不执行工具。
3. 从节点右侧的输出端口拖到目标节点。已有连线时，从同一输出端口重新拖动可改接目标。点击智能体设置模型、职责和允许的能力，检查路径并保存。保存影响所有项目的新回合。正式发送后，从该轮“工作流”核对模型选择了哪条线、工具收到了什么参数和返回了什么结果。

### 在会话中工作

- 按 `Ctrl+K` 搜索项目名称、目录路径或会话，`Ctrl+N` 新建对话，`Ctrl+B` 收起或展开侧栏。右键点击项目或会话可在系统文件管理器中打开项目目录、复制项目路径、重命名或删除记录。右键会话还可分支到新聊天。项目移动后可用「更改项目目录」重新指定位置。
- 在输入框旁切换模型，点 **管理模型** 直达能力中心的模型连接页。下方显示本会话累计 token 用量。`Ctrl+Enter` 发送，运行中可补充指令或停止任务。切换到其他会话可并行执行新任务。
- 点击过程摘要可展开分支依据、工具和智能体交接。回合结束后自动收起过程，保留回答、文件变更、后台进度和异常提示。可复制整条回答或单个代码块，也可从回答处分支到新聊天。向上翻阅时点击向下箭头可回到最新消息。
- 待审批卡列明文件或命令、确认原因和授权范围。可选择单次、本次回答或本会话授权。同程序授权只看命令名。“本会话全部免审批”覆盖一般高风险操作和并行冲突，涉及系统或软件关键文件的破坏性命令仍须连续确认三次。会话授权可随时关闭。同文件写入冲突获准后仍会复核文件版本。
- 在设置中编辑基础、全局和项目提示词，预览当前系统上下文。每轮任务固定使用启动时的版本。**设置 → 外观** 可选跟随系统、深色或浅色。详见[API 与提示词使用说明](docs/prompts-and-api.md)及[工作流编辑与运行记录](docs/workflow-visualization.md)。

### 终端使用

Windows 便携目录附带 `WORKFLOW-DESIGN.md`、`WORKFLOW-VISUALIZATION.md`、`CAPABILITIES-AND-FLOW.md` 和 `IPC-EVENTS.md`，可离线查看设计、使用说明、能力配置及接口。

### 全屏 TUI

在真实终端执行 `workbench tui`，或双击 `Open-TUI.cmd`。首次使用时输入 `/project <目录>`，例如 `/project D:\projects\demo`。选中项目后直接发送任务会创建新会话。重定向输入输出时请使用下方的命令式 CLI。

| 操作 | 快捷键 |
| --- | --- |
| 浏览、查找项目或会话 | `Tab` 或 `Ctrl+K` 打开导航，输入名称或路径筛选，`↑↓` 选择，`Enter` 打开 |
| 切换布局和主题 | 96 列起显示侧栏，`Ctrl+B` 隐藏或显示。窄屏时导航占用整页。`/theme` 切换深浅色，设置 `NO_COLOR` 可关闭配色 |
| 选择模型 | `Ctrl+P` 或 `/models`，选择后按 `Enter` 用于下一轮，也可以输入 `/model <连接 ID>` |
| 编辑输入 | `←` `→` `Home` `End` 移动光标，`Ctrl+J` 换行，`Ctrl+U` 清空。切换会话保留草稿，退出程序后清空 |
| 新建、发送、补充 | `Ctrl+N` 新建会话，`Enter` 发送或补充当前任务 |
| 阅读过程 | `↑↓` 逐行滚动，`PgUp` / `PgDn` 翻页，`Ctrl+R` 展开或收起工具过程 |
| 命令与帮助 | 输入 `/` 查看建议，`Tab` 补全，`F1` 或 `/help` 打开帮助，`Esc` 返回 |
| 刷新、停止、退出 | `Ctrl+L` 刷新，`Ctrl+C` 停止当前任务，当前会话空闲时退出 |

`/flow` 查看工作流，`/flow tools` 查看可用工具，`/flow trace` 查看最近一轮的实际路径，`/capabilities` 查看能力。

**鼠标操作**

- 单击左栏项目或会话直接切换，窄屏点击左上角「项目」打开导航。点击底部模型名称，在列表中点选下一轮使用的模型。
- 点击执行摘要单独展开或收起这一组工具，`Ctrl+R` 仍控制全部。滚轮滚动指针所在的对话、导航、模型或命令列表。上翻对话后可点击右上角「回到底部」。
- 点击输入文字定位光标。左键拖选文字后，按 `Ctrl+C`、右键或点击底部「复制」。拖选期间画面暂停跟随输出，任务继续运行。按 `Esc` 取消。复制代码时保留原始换行和缩进，去掉显示用的竖线和自动折行。
- Windows 使用系统剪贴板。Linux 优先使用 Wayland 的 `wl-copy` 或 X11 的 `xclip`、`xsel`，缺少这些程序时向支持 OSC 52 的终端请求复制。终端若拦截鼠标事件，仍可用键盘操作。

导航中的 `*` 表示正在运行，`!` 表示等待回答或审批。审批时可翻页查看风险原因、完整命令、目标和文件变更。按 `0` 拒绝、`1` 批准一次。允许扩大范围的操作还会显示 `2` 本轮、`3` 本会话、`4` 本会话一般操作免审批。以屏幕列出的范围为准，关键文件破坏性操作仍需三次确认。

```text
workbench model add openai MyAPI https://example.com/v1 my-model MY_API_KEY
workbench model key <provider-id> MY_API_KEY
workbench model test <provider-id>
workbench run D:/projects/sample "检查并修复构建错误" --model <provider-id>
workbench projects
workbench project rename <project-id> 新名称
workbench project path <project-id> D:/projects/other
workbench project delete <project-id>
workbench workflow show global
workbench workflow show <project-id>
workbench workflow preview global chat
workbench workflow preview <project-id> schedule
workbench workflow save global workflow.json
workbench capabilities show
workbench capabilities save config.json
workbench sessions <project-id>
workbench session rename <session-id> 新标题
workbench session approval <session-id> [on|off]
workbench session branch <session-id> [新标题] [--through <message-id>]
workbench session delete <session-id>
workbench chat <session-id>
workbench jobs <session-id>
workbench job <job-id>
workbench job cancel <job-id>
workbench runtime
workbench schedule add <project-id> 1440 日常检查 "检查项目并报告风险" --model <provider-id>
workbench schedule due
```

使用 `workbench --help` 查看完整命令。`--data <目录>` 可指定独立数据目录。长期自动触发需在 Windows 任务计划程序或 Linux systemd 用户计时器中定期执行 `workbench schedule due`；当前程序不会自行注册系统任务。

要让 TUI 和桌面版共享同一个正在运行的任务，可手动启动后端，然后分别连接其套接字：

```text
workbenchd serve --socket my-workbench --data <数据目录>
workbench --socket my-workbench projects
workbench-desktop --socket my-workbench
```

同一个数据目录由一个后端进程管理。浏览器前端的接入边界见[前端与无界面后端](docs/frontend-boundary.md)；当前没有启用浏览器服务。

## 当前边界

本版支持多个会话并行执行，单个会话一次运行一轮。工作流每次沿一条连线前进，可在多个位置判断条件、回到循环节点或汇入同一智能体。每次模型判断都会产生一次模型请求。单个循环有可配置的次数上限，达到后沿退出线继续。文件锁覆盖内置文件工具；命令按项目协调，但用户批准的命令或其子进程仍可能写入其他路径。关闭进度窗口不会停止后台任务；后端正常退出会终止后台任务，重启后旧运行记录会标为已中断。Linux 后端异常崩溃后外部进程可能仍在执行，需核实。尚未实现轮内并行智能体、自动模型能力探测、价格估算、安装包和 Linux 平台验证。用量依赖模型服务返回的 token 计数；未返回时标记为未知。代码搜索对项目文本文件有数量和大小上限，局部补丁要求旧片段唯一。定时规则当前按分钟间隔运行。

## 文档

- [当前实现与进程通信](docs/implementation.md)
- [前端与无界面后端](docs/frontend-boundary.md)
- [API 与提示词使用说明](docs/prompts-and-api.md)
- [工作流设计](docs/workflow-design.md)
- [工作流编辑与运行记录](docs/workflow-visualization.md)
- [能力中心与工具配置](docs/capabilities-and-execution-flow.md)
- [架构演进设计](docs/architecture.md)
- [目录规划](docs/repository-layout.md)
- [用户运行目录与基础工具](docs/runtime-layout.md)
- [后台任务与进度窗口](docs/background-jobs.md)
- [多智能体与模型设计](docs/agents-models-and-data.md)
- [定时任务设计](docs/scheduled-tasks.md)
- [三套桌面原型](docs/design-options.md)
- [桌面线框图](docs/prototypes/desktop-wireframe.svg)
- [Qt 授权与发布核对](docs/licensing-and-deployment.md)
