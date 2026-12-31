# 通用执行流程与资料源

桌面端的“通用执行流程”展示任务分流、澄清、调查、模型决策、工具、审批、执行、继续判断和结束。简单问答可以直接从分流进入模型决策并结束；复杂任务可以反复调查、调用工具和调整办法。运行轨迹保存每次实际走过的节点。阶段节点的文字规则会进入后续回合的系统提示词，审批和路径边界仍由后端执行。

桌面版顶部的 **能力中心** 统一管理模型连接、内置工具、搜索引擎、知识库、向量库、只读数据库、第三方 HTTP API、MCP、Skills、网页抓取、下载和 Git 查看能力。资料源在列表中可新增、编辑、删除、启用或停用；内置工具代码随软件发布，可启停，不能在界面中删除。模型连接和通用智能体也可新增、编辑、删除、启停；已被会话或工作流引用的模型连接须解除引用后才能删除。智能体执行链中点击智能体，可设置独立模型、系统指令和可用能力清单；未指定清单时继承全部已启用能力。停用或未分配的工具不进入模型请求，后端也拒绝意外调用。

“通用执行流程”展示任务可能经过的阶段及规则；“通用智能体执行链”排列实际承担任务的智能体。每轮开始时固定配置快照，运行中修改只影响之后的新回合。历史回合的真实流程图保持只读。桌面端和 TUI 均通过相同的后端 RPC 使用配置；后续浏览器端也应复用该接口。

## 已接入的能力

| 类型 | 配置 | 调用参数 | 执行边界 |
| --- | --- | --- | --- |
| `web_search` | HTTPS 检索地址、查询参数名、GET/POST，可选密钥环境变量名 | `query` | 首次安装默认启用 Bing 公开 RSS 搜索；返回标题、摘要和来源链接，限制响应大小和超时 |
| `knowledge_http` / `vector_http` | HTTP 知识库或向量检索地址、查询参数名、GET/POST | `query` | 只允许 HTTPS 或本机 HTTP |
| `database_sqlite` | SQLite 数据库绝对路径 | `query` | 只读连接，单条 SELECT/WITH，最多 100 行 |
| `crawler` | 允许访问的 HTTPS 主机列表 | `url` | 单页抓取，移除 HTML 标签，不运行脚本 |
| `download` | 允许下载的 HTTPS 主机列表 | `url`, `path` | 只新建项目内文件；临时文件、100 MB 上限、写锁、取消 |
| `skills` | 含各子目录 `SKILL.md` 的本地目录；默认项目 `.workbench/skills` | `name` | `list` 列出技能，按名称读取文本 |
| `git` | 无 | `query` | `status`、`diff`、`log` 只读查看 |
| `mcp_stdio` | 本地程序路径、启动参数、工具名、是否只读 | `arguments` | JSON-RPC stdio；非只读调用经审批 |
| `api_http` | HTTPS 或本机 HTTP 地址、GET/POST、查询字段、可选密钥环境变量名、是否只读 | `query` | 非只读调用经审批，适合查询型第三方 API |

默认联网搜索使用 Bing 的公开 RSS 页面，不是具有稳定性承诺的商业搜索 API；可在能力中心停用或换成自有搜索 API。搜索失败会把错误返回模型，模型应告知用户而非声称资料不存在。资料源只存密钥的环境变量**名称**，不保存密钥值。配置应由用户信任的本机后端和客户端管理。外部内容作为资料传给模型，不改变应用审批规则。MCP 连接器目前调用一个预先配置的 stdio 工具；需要更多工具时可为同一服务配置多个能力项。Skills 当前配置本地目录，并读取其中的 `SKILL.md`；技能文件内容仍需通过文件编辑器管理。

## RPC

- `getExecutionFlow` 返回图定义、当前智能体链、节点规则和能力目录。
- `getCapabilityConfig` 返回 `revision`、`sources` 与 `builtinTools`。
- `saveCapabilityConfig` 接收 `config.sources`、`config.builtinTools` 与 `expectedRevision`，用版本号避免覆盖其他窗口的修改。
- `providers`、`saveProvider`、`setProviderEnabled`、`deleteProvider` 管理模型连接。通用智能体由 `getGlobalWorkflow`、`saveGlobalWorkflow` 管理；节点的 `capabilityIds` 为允许使用的工具名数组，例如 `read_file` 或 `source_docs`。
- `getGeneralFlowRules` / `saveGeneralFlowRules` 管理阶段提示规则。

命令行可以运行 `workbench capabilities show` 导出带版本号的 JSON，编辑后用 `workbench capabilities save config.json` 保存；`workbench execution-flow show` 查看当前图定义。全屏 TUI 提供 `/capabilities` 和 `/flow` 摘要命令。

示例配置：

```json
{
  "sources": [
    {
      "id": "docs",
      "kind": "knowledge_http",
      "name": "团队文档",
      "enabled": true,
      "url": "https://example.org/search",
      "queryParam": "q",
      "keyEnv": "TEAM_DOCS_TOKEN"
    },
    {
      "id": "repo",
      "kind": "git",
      "name": "当前项目 Git",
      "enabled": true
    }
  ]
}
```

当前 HTTP 资料源支持 GET 查询参数或 POST JSON 顶层字段。抓取和下载可访问允许列表中的 HTTPS 主机，也允许明确配置的本机 HTTP 主机。需要分页、专有鉴权、向量索引写入或 MCP 动态工具发现的平台，应接入对应适配器。通用图的阶段连线由后端当前执行逻辑决定；可编辑的是节点规则、能力目录和智能体链，拖动图形连线不会改变执行路径。
