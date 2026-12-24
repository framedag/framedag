# FrameDAG Management Console

**FrameDAG**（Pure C++20 WebRTC 媒体服务器）的 Web 管理控制台，位于 `framedag` 仓库的 `source/management_console/` 目录下，基于 **Vite + React 19 + TypeScript + Tailwind CSS v4 + shadcn/ui** 构建。前端构建完全独立，不向 C++20 服务端引入任何 Node.js 运行时或 CMake 依赖。

## 鉴权架构（已彻底移除 MAuth）

控制台与服务端全面采用标准 **Bearer Token / HttpOnly Cookie / RFC 7519 JWT / OIDC-JWKS** 体系：

- **管理员登录 (`POST /v1/auth/login`)**：服务端使用 OpenSSL `EVP_PBE_scrypt` 加盐存储密码哈希；登录成功后签发 **15 分钟 Ed25519 Access JWT**（前端仅保存在内存中，**绝不写入 `localStorage`**）+ **7 天 `HttpOnly; SameSite=Lax` Refresh Cookie**（数据库存 SHA-256 哈希，每次刷新自动轮换并吊销旧会话）。
- **OIDC / JWKS 外部登录 (`POST /v1/auth/oidc/exchange`)**：支持 OIDC Discovery（`/.well-known/openid-configuration`）、`EdDSA` / `RS256` / `ES256` JWKS 公钥验签、Authorization Code + PKCE 跳转登录、直接粘贴 ID Token 登录，以及服务端直接校验 OIDC Bearer JWT（支持 `role_claim` 与 `allowed_emails` 映射 Scope）。
- **前缀化 Scoped API Key (`Authorization: Bearer framedag_sk_<id>.<secret>`)**：面向业务后端的 S2S 鉴权，数据库仅存 `key_prefix` 与 `SHA-256(secret)`，创建时明文展示一次，支持最小权限 Scope、过期时间、最近使用时间与一键吊销。
- **MediaSession Access JWT (`POST /v1/sessions/:session/tokens`)**：签发标准 **Ed25519 (`EdDSA`) JWT**（含 `video` 权限声明与 `framedag.host`/`framedag.secure`）；`framedag_management_api` 暴露 `/.well-known/jwks.json` 供 `framedag_portal` 本地无状态验签，并通过受内部 Token 保护的 `POST /internal/tokens/consume` 执行一次性 `jti` 消费防重放。

## 功能特性

- **登录页 (`LoginPage`)**：支持管理员账号密码登录、API Key 内存直连、OIDC / SSO（PKCE 跳转与 ID Token 粘贴）及演示模式。
- **集群总览 (`OverviewPage`)**：KPI 指标卡（活跃会话数、API Keys 数、API 请求总数、已签发令牌数）、会话快速入口与 11 个原生 C++20 服务组件拓扑清单。
- **会话管理 (`MediaSessionsPage`)**：支持检索、创建会话（可选默认混流视图）、可视化角色权限矩阵编辑与原始 JSON 编辑（`PUT /v1/sessions/:session`）、删除确认。
- **单会话工作台 (`MediaSessionDetailPage`)**：5 个工作台标签页：
  - **参会者**：在线参会者列表、角色/权限徽章、权限调整与踢出。
  - **媒体流**：`forward` / `mixed` 轨道管理、静音/暂停视频、删除流、外部拉流接入 (`POST /streaming-ins`)。
  - **录制与推流**：服务端 MP4/MKV 录制与 RTMP/RTSP/HLS 转推输出。
  - **扩展能力**：独立 AI 视频分析 (`framedag_analytics_agent`)、SIP 呼叫桥接 (`framedag_sip_gateway`)、跨集群级联 (`cascades`)。
  - **令牌与 WHIP/WHEP**：签发标准 Ed25519 MediaSession JWT、实时解码展示 Header / Payload / 过期时间，并生成 WHIP/WHEP `curl` 接入命令。
- **API Keys 与审计 (`ApiKeysPage`)**：创建带精细 Scope 与有效期的 `framedag_sk_...` 密钥、一次性展示与 `curl` 示例、吊销/删除密钥，以及操作审计日志列表。
- **监控指标 (`MetricsPage`)**：抓取并解析 `framedag_management_api`（默认 `:3000/metrics`）与 `framedag_portal`（默认 `:8080/metrics`）暴露的 Prometheus 指标。
- **演示模式 & 明暗双主题**：支持无后端本地预览及 Zinc 浅色/深色主题切换。
- **i18n 双语**：默认英文，支持 **English / 简体中文** 切换（登录页与顶栏均提供语言切换器），选择写入 `localStorage.framedag_locale`，并同步 `<html lang>`。中文文案位于 `src/i18n/zh.ts`，新增文案使用英文原文作为 key 调用 `t(...)`。

## 本地开发与构建

```bash
# 安装依赖
npm install

# 启动开发服务器 (默认 http://127.0.0.1:5173)
# 开发模式下通过同源代理 /framedag-api -> http://127.0.0.1:3000 访问 Management API
# （自动重写 HttpOnly Refresh Cookie Path 至 /framedag-api/v1/auth）
npm run dev

# 类型检查与生产构建 (输出至 dist/)
npm run build
```

## 连接真实 C++20 后端

1. 启动 `framedag_management_api`（若未指定 `--admin-password` 或 `FRAMEDAG_ADMIN_PASSWORD`，首次启动会自动生成随机管理员密码并打印一次）：

```bash
LD_LIBRARY_PATH=<framedag>/build/source/core/rtc_adapter \
  <framedag>/build/source/management_api/cpp/framedag_management_api \
  --ip 127.0.0.1 --port 3000 --db framedag_management.db \
  --admin-user admin --admin-password 'ChangeMeNow!123'
```

2. 启用 OIDC 登录（示例）：

```bash
framedag_management_api --config management_api.toml
```

```toml
[auth]
issuer = "framedag-management-api"
signing_key_file = "./keys/framedag_ed25519.pem"
internal_token = "replace-with-random-internal-secret"

[oidc]
enabled = true
issuer = "https://idp.example.com/realms/framedag"
client_id = "framedag-console"
redirect_uri = "http://127.0.0.1:5173/"
role_claim = "roles"
admin_role_value = "framedag-admin"
default_scopes = ["sessions:read", "sessions:write", "endpoints:manage", "tokens:create"]
```

3. 生产托管也可以直接用 `framedag_management_api --demo-dir $(pwd)/dist`。
