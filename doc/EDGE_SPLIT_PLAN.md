# FrameDAG Edge 拆分方案（Portal / Edge API / Console）

> 状态：已完成拆分（2026-12-25）
>
> 目标：将对外接入与管理面从 `framedag` 媒体核心仓库拆分为独立 git 仓库 **`framedag-edge`**。

## 1. 目标架构

### framedag（媒体核心仓库）

职责：媒体处理、媒体分发、媒体会话编排、内部集群调度。

保留：

- `source/core/`：媒体管线、Internal transport、RTC adapter、公共基础库
- 媒体服务 proto 契约统一维护在独立 `framedag-contracts` 仓库，`framedag` 通过 `FRAMEDAG_CONTRACTS_ROOT` 消费
- `source/cluster_manager/`：内部 Cluster Manager
- `source/agent/`：WebRTC / Audio / Video / MediaHub / Recording / Streaming / SIP
- `tests/`：媒体核心、Agent、MediaHub、集群与级联测试
- 媒体核心启动脚本与镜像

移除并迁移：

- `source/portal/`
- `source/api/`
- `source/console/`
- `demo/`（浏览器测试台）
- 管理面/Portal 相关测试
- `source/core/auth/`、`source/core/net/`（仅管理面与 Portal 使用的 auth/net 能力）

### framedag-edge（独立仓库）

职责：对外信令入口、管理 API、管理控制台、认证授权、会话 Token 管理。

```text
framedag-edge/
├── portal/                 # WebSocket / WHIP / WHEP 信令网关
├── api/         # HTTP REST + SQLite + JWT/OIDC + Token
├── console/     # React/Vite 管理控制台
├── demo/                   # 浏览器测试 Demo
├── contracts/              # 指向独立 framedag-contracts 仓库的说明
├── sdk/                    # edge 使用的 framedag SDK/公共能力
│   ├── common/             # CliParse, logger, Metrics
│   ├── auth/               # Crypto, JWT, JWKS
│   ├── net/                # NetHttp, CrowBridge
│   └── cluster/            # ClusterWorkerClient
├── third_party/            # asio / crow / ixwebsocket
├── tests/                  # Edge API / Portal / Console 集成测试
├── scripts/                # start_edge.sh、测试脚本
├── docs/
└── CMakeLists.txt
```

## 2. 边界与契约

- `framedag-edge` 只通过以下契约访问媒体核心：
  - gRPC proto：`cluster_manager.proto`、`media_hub.proto`、`access_agent.proto`、`format.proto`
  - Portal 注册为 Cluster Worker（`purpose="portal"`）
  - Edge API 通过 Cluster Manager/MediaHub gRPC 管理会话与媒体流
- 认证契约：
  - Edge API 负责签发 MediaSession JWT（Ed25519）、JWKS、API Key、OIDC；
  - Portal 通过 `/internal/tokens/consume` 与 `/.well-known/jwks.json` 校验会话 Token；
  - 内部接口使用共享 `FRAMEDAG_INTERNAL_TOKEN`。
- `framedag-edge` 不直接依赖媒体 Agent 的实现头文件；集成测试可选链接 framedag 构建目录中的媒体库。
- proto 契约统一维护在独立 `framedag-contracts` 仓库中，`framedag`、`framedag-edge`、`framedag-platform` 均通过 `FRAMEDAG_CONTRACTS_ROOT` 直接引用。

## 3. 分阶段执行计划

### Phase 0：方案落盘

- 本文档写入仓库，记录架构边界、目录结构、契约和拆分步骤。

### Phase A：同仓库整理边界（当前）

- 在 framedag 仓库内建立 `edge/` 子项目目录：
  - `edge/portal/`
  - `edge/api/`
  - `edge/console/`
  - `edge/demo/`
  - `edge/contracts/`（proto 说明，实际契约来自 `framedag-contracts`）
  - `edge/sdk/`（auth / net / cluster / common 子集）
  - `edge/tests/`
- 将管理面/Portal 及其测试、SDK 依赖收敛到 `edge/` 子项目；
- 保持 framedag 主构建与测试可通过；
- 明确 framedag 媒体核心不再引用管理面/Portal 私有代码。

### Phase B：拆分为独立 git 仓库

- 创建独立仓库 `framedag-edge`（与 framedag、framedag-platform 同级）；
- 迁移 `edge/` 下全部内容及独立 CMake 构建；
- 从 framedag 仓库删除 `edge/` 与残留引用；
- framedag 媒体核心启动脚本/镜像只启动媒体服务；
- framedag-edge 提供独立的启动脚本与镜像，连接 Cluster Manager/MediaHub；
- 更新 platform e2e 脚本：同时启动 framedag 媒体核心与 framedag-edge 服务。

### Phase C：验证与提交

- framedag：构建 + 媒体核心 CTest 全通过
- framedag-edge：构建 + edge CTest 全通过 + Console 构建通过
- framedag-platform：构建 + CTest + e2e 全通过
- 三个仓库分别提交

## 4. 当前状态

- [x] 方案文档落盘
- [x] Phase A：同仓库整理 `edge/` 边界与 SDK/契约
- [x] Phase B：创建独立 `framedag-edge` 仓库并移除 framedag 中 edge 目录
- [ ] Phase C：三仓库验证与提交
