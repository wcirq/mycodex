# 仓库目录与产物规划

下列目录中 `apps/`、`libs/client/`、`libs/core/`、`tests/` 和 `docs/` 已建；其他列为后续扩展预留。当前实际文件以仓库目录为准。

```text
mycodex/
├─ README.md
├─ CMakeLists.txt                 # 已有：顶层构建入口
├─ CMakePresets.json             # 后续：各平台开发/发布构建配置
├─ cmake/                        # 后续：编译选项、依赖、打包辅助
├─ apps/
│  ├─ desktop/                   # 已有：Qt Widgets 视图与本地 RPC 客户端
│  ├─ cli/                       # 已有：终端/TUI 命令与交互界面
│  ├─ backend/                   # 已有：无界面后端入口、RPC 业务分发与本机传输
│  └─ progress/                  # 已有：独立进度查看窗口，仅通过 RPC 取数据
├─ libs/
│  ├─ client/                    # 已有：TUI 与桌面共用的本机 RPC 客户端
│  ├─ core/                      # 已有：业务协调、协议适配、文件服务、SQLite
│  ├─ providers/                 # OpenAI 兼容、Anthropic、Ollama 适配
│  ├─ scheduler/                 # 定时规则与运行记录
│  ├─ workspace/                 # 文件、搜索、变更预览与路径保护
│  ├─ execution/                 # 命令进程与 Git
│  ├─ storage/                   # 配置、SQLite、迁移
│  └─ platform/                  # 凭据库与系统路径
├─ assets/                       # 后续：应用图标、QSS、界面资源
├─ translations/                 # 后续：简体中文和英文翻译
├─ docs/
│  ├─ architecture.md            # 已有：整体架构
│  ├─ repository-layout.md       # 已有：本说明
│  ├─ agents-models-and-data.md  # 已有：智能体、模型、会话与提示词
│  ├─ design-options.md          # 已有：三套桌面方案
│  ├─ scheduled-tasks.md         # 已有：定时任务与项目/会话衔接
│  ├─ prototypes/                # 已有：可审阅原型及交互说明
│  ├─ decisions/                 # 后续：重要设计决策记录
│  └─ test-plans/                # 后续：人工验收场景与平台矩阵
├─ tests/
│  ├─ core_test.cpp              # 已有：持久化、工作区和协议测试
│  ├─ agent_integration_test.cpp # 已有：模拟 API 的代理闭环测试
│  ├─ ipc_test.cpp               # 已有：真实后端进程 RPC 测试
│  ├─ unit/                      # 后续：更多无网络的核心逻辑测试
│  ├─ integration/               # 后续：模拟 API、文件系统与进程测试
│  ├─ desktop/                   # 后续：桌面交互测试
│  ├─ cli/                       # 后续：终端输入输出测试
│  ├─ scheduler/                 # 后续：时区、漏跑、重复触发测试
│  └─ fixtures/                  # 后续：受控样例项目与协议响应
├─ packaging/
│  ├─ windows/                   # 已有：包含 TUI、桌面及后端的依赖部署脚本
│  └─ linux/                     # 后续：DEB、可选 AppImage
└─ .work/                        # 仅本地生成，加入 .gitignore
   ├─ build/<platform>/<config>/ # 编译树和 CMake 中间文件
   ├─ test-results/              # 测试报告、覆盖率、失败截图
   ├─ logs/                      # 调试日志与抓取的无密钥诊断信息
   ├─ temp/                      # 临时文件与模拟工作区
   ├─ profiles/                  # 测试用独立用户配置/数据库
   ├─ scheduler/                 # 模拟触发与后台运行诊断
   └─ packages/                  # 尚未发布的安装包
```

## 保存与清理规则

| 类别 | 位置 | 版本控制 |
| --- | --- | --- |
| 已确认的原型、架构、验收标准 | `docs/` | 提交 |
| 生产源码与构建定义 | `apps/`、`libs/`、`cmake/`、顶层构建文件 | 提交 |
| 测试源码、固定样例 | `tests/` | 提交；样例不能含真实密钥 |
| 编译、测试、日志、临时数据库、未发布包 | `.work/` | 忽略；可随时清理 |
| 正式发布包与校验和 | 发布系统的版本化产物区 | 不放进 Git 源码仓库 |
| 用户会话、配置、后台作业和可选基础工具 | Windows：Qt AppData 下的应用专属根目录；Linux：XDG data 路径，详见 `runtime-layout.md` | 不在项目仓库 |
| 用户 API 密钥 | Windows 凭据管理器；Linux Secret Service / `secret-tool`；环境变量或后端进程内存 | 不写入项目配置、SQLite 或日志 |

当前测试使用临时数据目录；正式日志轮转尚未实现。Linux 凭据保存及安装包仍须在 Ubuntu 与 deepin 上分别验证，不能只依赖一台机器的编译成功。
