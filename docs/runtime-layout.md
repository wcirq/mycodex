# 用户运行目录与基础工具

Workbench 需要自己的用户目录，不能把其他产品的目录当作依赖。观察本机目录的**名称与层级**后，借鉴两点：WorkBuddy 将 Git、Python 放在版本化的工具目录中；Codex 将会话、锁、临时文件和进程记录分开放置。未读取两者的密钥、对话、日志或数据库内容，也不会修改其目录。

| 观察到的目录类别 | 可借鉴的设计 | 我们的落点 |
| --- | --- | --- |
| WorkBuddy 的 `binaries/PortableGit/versions`、`binaries/python/versions` | 基础工具按版本隔离，避免依赖系统 PATH | `tools/versions/git`、`tools/versions/python` |
| WorkBuddy 的 `tasks`、`traces`、`file-history` | 区分作业状态、诊断轨迹和文件变更 | `jobs/` 加后端事件记录；文件历史仍由业务数据库/版本控制负责 |
| Codex 的 `sessions`、`sqlite`、`turn-diff-snapshots` | 会话数据、索引和差异产物分开 | `data/` 中的 SQLite、`sessions/` 中的会话产物 |
| Codex 的 `process_manager`、`thread-writer-locks`、`tmp` | 长任务可重连，写入并发需要锁，短期文件可清理 | 作业 ID/RPC、`locks/`、`tmp/` |

新安装的默认根目录由 Qt `QStandardPaths::AppDataLocation` 定位，再统一为 `MyCodex/Workbench`。已有版本若在旧 `AppDataLocation` 下找到 `workbench.sqlite`，继续使用旧目录，避免升级后会话消失。测试和便携部署可用 `--data` 指定独立根目录；TUI、桌面和进度查看器都经同一个后端访问数据。实际平台路径以 Qt 在该机器的结果为准。

```text
MyCodex/Workbench/
├─ config/                 # 非密钥设置；密钥仍由系统凭据库保存
├─ workbench.sqlite        # 当前 SQLite 数据库（新安装）；旧安装沿用原数据库位置
├─ data/                   # 后续拆分业务数据的预留区
├─ cache/                  # 可重建的缓存与下载暂存
├─ logs/                   # 轮转诊断日志；应脱敏
├─ tmp/                    # 短期中间文件
├─ tools/versions/
│  ├─ git/<版本>/          # 可选的随包 Git
│  └─ python/<版本>/       # 可选的随包 Python
├─ jobs/                   # 后台作业状态及进度快照
├─ sessions/               # 会话相关的独立产物；正文仍在 SQLite
└─ locks/                  # 进程和写入协调锁
```

`RuntimeLayout` 负责目录创建、路径检查和发现工具；它**不下载、不安装**外部工具。用户指定绝对可执行文件路径时优先采用；指定版本时只查该版本，缺失即报错；未指定时依次查用户目录、发布包内的版本化工具及系统 `PATH`。`run_command` 和后台任务会把发现的 Git/Python 目录加入子进程 `PATH`，不改系统环境。版本名限制为单个安全目录名，候选会检查真实路径是否仍处在版本目录内，以避免符号链接绕出。
Windows 下会跳过 `WindowsApps` 中可能只是 Microsoft Store 启动别名的 `python.exe` / `python3.exe`，继续查找后面的真实解释器。

发布包可以按平台把经过验证的 Git/Python 放入 `tools/versions/`。Windows 部署脚本提供可选参数 `-ToolPayloadDir <目录>`，从该目录的 `versions/git/<版本>/`、`versions/python/<版本>/` 拷贝工具；发布时需记录版本、来源、校验和、许可证与更新方式。**当前构建没有附带或自动下载 Git/Python 二进制**；Windows、Ubuntu、deepin 应分别验证其可执行文件、依赖、补丁更新和许可证。Node 不属于运行时依赖或本目录规划。

窗口仅显示后台作业进度时，关闭窗口不应终止作业。进度应写入后端 `jobs/` 或业务数据库，并通过 RPC 按作业 ID 重新查询、订阅、显示；不把窗口进程当作作业所有者。后端与桌面退出后仍继续运行需要另行设计独立作业执行器和重连策略。
