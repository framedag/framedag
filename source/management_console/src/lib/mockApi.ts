import type {
  ApiKeyRecord,
  AuditLogRecord,
  AuthConfigResponse,
  AuthUser,
  CascadeInfo,
  IFrameDAGManagementClient,
  LoginResponse,
  Endpoint,
  MediaSessionConfig,
  MediaSessionCreatePayload,
  ServerMediaSubscription,
  SipCall,
  MediaStream,
  TokenRequest,
} from './types'

function b64u(obj: unknown): string {
  return btoa(JSON.stringify(obj)).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '')
}

function makeDemoJwt(sessionId: string, user: string, role: string): string {
  const now = Math.floor(Date.now() / 1000)
  return [
    b64u({ alg: 'EdDSA', typ: 'JWT', kid: 'framedag-demo-0001' }),
    b64u({
      iss: 'framedag-management-api',
      sub: user,
      jti: `tok_${Math.random().toString(16).slice(2, 10)}`,
      iat: now,
      nbf: now,
      exp: now + 600,
      video: { session: sessionId, role, sessionJoin: true, canPublish: true, canSubscribe: true },
      framedag: { host: '127.0.0.1:8080', secure: false },
    }),
    'demo_ed25519_signature',
  ].join('.')
}

const DEMO_USER: AuthUser = {
  id: 'usr_demo',
  name: 'demo-admin',
  role: 'admin',
  kind: 'admin_user',
  scopes: [
    'sessions:read',
    'sessions:write',
    'endpoints:manage',
    'tokens:create',
    'keys:manage',
    'users:manage',
    'metrics:read',
  ],
}

export class MockFrameDAGManagementClient implements IFrameDAGManagementClient {
  private apiKeys: ApiKeyRecord[] = [
    {
      id: 'a1b2c3d4e5f6',
      name: 'demo-backend',
      prefix: 'framedag_sk_a1b2c3d4e5f6',
      scopes: ['sessions:read', 'sessions:write', 'tokens:create'],
      expiresAt: 0,
      revokedAt: 0,
      revoked: false,
      lastUsedAt: Date.now() - 120_000,
      createdBy: 'demo-admin',
      createdAt: Date.now() - 86_400_000,
    },
  ]

  private auditLogs: AuditLogRecord[] = [
    {
      id: 'aud_demo1',
      actorId: 'usr_demo',
      actorKind: 'admin_user',
      action: 'auth.login',
      resource: 'demo-admin',
      statusCode: 200,
      createdAt: Date.now() - 60_000,
    },
  ]

  private sessions: MediaSessionConfig[] = [
    {
      _id: 'session_demo_001',
      name: 'all-hands-live',
      inputLimit: 20,
      endpointLimit: 100,
      roles: [
        { role: 'presenter', publish: { audio: true, video: true }, subscribe: { audio: true, video: true } },
        { role: 'viewer', publish: { audio: false, video: false }, subscribe: { audio: true, video: true } },
      ],
      views: [{ label: 'common' }],
    },
  ]

  private endpoints = new Map<string, Endpoint[]>([
    [
      'session_demo_001',
      [
        {
          id: 'p_alice',
          user: 'alice',
          role: 'presenter',
          permission: { publish: { audio: true, video: true }, subscribe: { audio: true, video: true } },
        },
      ],
    ],
  ])

  private mediaStreams = new Map<string, MediaStream[]>([
    [
      'session_demo_001',
      [
        {
          id: 's_mixed',
          type: 'mixed',
          media: {
            tracks: [
              { id: 't_a', type: 'audio', status: 'active', format: { codec: 'opus' } },
              { id: 't_v', type: 'video', status: 'active', format: { codec: 'h264' } },
            ],
          },
          info: { inViews: ['common'] },
        },
      ],
    ],
  ])

  private recordings = new Map<string, ServerMediaSubscription[]>()
  private streamingOuts = new Map<string, ServerMediaSubscription[]>()
  private analytics = new Map<string, ServerMediaSubscription[]>()
  private sipCalls = new Map<string, SipCall[]>()
  private cascades = new Map<string, CascadeInfo[]>()
  private issuedCount = 3

  async checkHealth() {
    return { ok: true, latencyMs: 5 }
  }

  async getAuthConfig(): Promise<AuthConfigResponse> {
    return {
      issuer: 'framedag-management-api',
      localEnabled: true,
      apiKeyPrefix: 'framedag_sk_',
      jwksUri: '/.well-known/jwks.json',
      oidc: { enabled: false },
    }
  }

  async login(): Promise<LoginResponse> {
    return { accessToken: 'demo-jwt', tokenType: 'Bearer', expiresIn: 900, user: DEMO_USER }
  }

  async exchangeOidc(): Promise<LoginResponse> {
    return this.login()
  }

  async refresh(): Promise<LoginResponse> {
    return this.login()
  }

  async logout(): Promise<void> {}

  async me(): Promise<AuthUser> {
    return DEMO_USER
  }

  async getMetrics(): Promise<string> {
    return [
      '# HELP framedag_mgmt_http_requests_total Total HTTP requests handled by framedag_management_api',
      '# TYPE framedag_mgmt_http_requests_total counter',
      'framedag_mgmt_http_requests_total 128',
      '# HELP framedag_mgmt_sessions_created_total Total sessions created',
      '# TYPE framedag_mgmt_sessions_created_total counter',
      `framedag_mgmt_sessions_created_total ${this.sessions.length}`,
      '# HELP framedag_mgmt_tokens_issued_total Total session access tokens issued',
      '# TYPE framedag_mgmt_tokens_issued_total counter',
      `framedag_mgmt_tokens_issued_total ${this.issuedCount}`,
    ].join('\n')
  }

  async getPortalMetrics(): Promise<string> {
    return [
      '# HELP framedag_portal_ws_connections_active Active WebSocket connections',
      '# TYPE framedag_portal_ws_connections_active gauge',
      'framedag_portal_ws_connections_active 4',
    ].join('\n')
  }

  async listApiKeys(): Promise<ApiKeyRecord[]> {
    return [...this.apiKeys]
  }

  async createApiKey(payload: {
    name: string
    scopes: string[]
    expiresInSec?: number
  }): Promise<ApiKeyRecord> {
    const id = Math.random().toString(16).slice(2, 14)
    const prefix = `framedag_sk_${id}`
    const fullKey = `${prefix}.demo_secret_${Math.random().toString(36).slice(2, 18)}`
    const rec: ApiKeyRecord = {
      id,
      name: payload.name,
      prefix,
      scopes: payload.scopes,
      expiresAt: payload.expiresInSec ? Math.floor(Date.now() / 1000) + payload.expiresInSec : 0,
      revokedAt: 0,
      revoked: false,
      lastUsedAt: 0,
      createdBy: 'demo-admin',
      createdAt: Date.now(),
      key: fullKey,
    }
    this.apiKeys.unshift({ ...rec, key: undefined })
    this.auditLogs.unshift({
      id: `aud_${Math.random().toString(16).slice(2, 10)}`,
      actorId: 'usr_demo',
      actorKind: 'admin_user',
      action: 'api_key.create',
      resource: id,
      statusCode: 200,
      createdAt: Date.now(),
    })
    return rec
  }

  async revokeApiKey(id: string): Promise<void> {
    const found = this.apiKeys.find((k) => k.id === id)
    if (found) {
      found.revoked = true
      found.revokedAt = Math.floor(Date.now() / 1000)
    }
  }

  async deleteApiKey(id: string): Promise<void> {
    this.apiKeys = this.apiKeys.filter((k) => k.id !== id)
  }

  async listAuditLogs(): Promise<AuditLogRecord[]> {
    return [...this.auditLogs]
  }

  async listMediaSessions(): Promise<MediaSessionConfig[]> {
    return [...this.sessions]
  }

  async getMediaSession(sessionId: string): Promise<MediaSessionConfig> {
    const found = this.sessions.find((r) => r._id === sessionId)
    if (!found) throw new Error('MediaSession not found')
    return { ...found }
  }

  async createMediaSession(payload: MediaSessionCreatePayload): Promise<MediaSessionConfig> {
    const session: MediaSessionConfig = {
      _id: `session_${Math.random().toString(16).slice(2, 10)}`,
      name: payload.name,
      inputLimit: payload.options?.inputLimit ?? 20,
      endpointLimit: payload.options?.endpointLimit ?? 50,
      roles: [
        { role: 'presenter', publish: { audio: true, video: true }, subscribe: { audio: true, video: true } },
        { role: 'viewer', publish: { audio: false, video: false }, subscribe: { audio: true, video: true } },
      ],
      views: payload.options?.views ?? [{ label: 'common' }],
    }
    this.sessions.unshift(session)
    return session
  }

  async updateMediaSession(sessionId: string, patch: Partial<MediaSessionConfig>): Promise<MediaSessionConfig> {
    const idx = this.sessions.findIndex((r) => r._id === sessionId)
    if (idx < 0) throw new Error('MediaSession not found')
    this.sessions[idx] = { ...this.sessions[idx], ...patch, _id: sessionId }
    return this.sessions[idx]
  }

  async deleteMediaSession(sessionId: string): Promise<void> {
    this.sessions = this.sessions.filter((r) => r._id !== sessionId)
  }

  async createToken(sessionId: string, req: TokenRequest): Promise<string> {
    this.issuedCount += 1
    return makeDemoJwt(sessionId, req.user, req.role)
  }

  async listEndpoints(sessionId: string) {
    return [...(this.endpoints.get(sessionId) ?? [])]
  }

  async patchEndpoint(sessionId: string, pid: string, patch: Record<string, unknown>) {
    const list = this.endpoints.get(sessionId) ?? []
    const found = list.find((p) => p.id === pid)
    if (!found) throw new Error('Endpoint not found')
    if (patch.permission) found.permission = patch.permission as Endpoint['permission']
    return { ...found }
  }

  async dropEndpoint(sessionId: string, pid: string) {
    this.endpoints.set(sessionId, (this.endpoints.get(sessionId) ?? []).filter((p) => p.id !== pid))
  }

  async listMediaStreams(sessionId: string) {
    return [...(this.mediaStreams.get(sessionId) ?? [])]
  }

  async patchMediaStream(sessionId: string, sid: string) {
    const list = this.mediaStreams.get(sessionId) ?? []
    const found = list.find((s) => s.id === sid)
    if (!found) throw new Error('MediaStream not found')
    return { ...found }
  }

  async deleteMediaStream(sessionId: string, sid: string) {
    this.mediaStreams.set(sessionId, (this.mediaStreams.get(sessionId) ?? []).filter((s) => s.id !== sid))
  }

  async addStreamingIn(sessionId: string, payload: { url: string }) {
    const st: MediaStream = {
      id: `s_in_${Math.random().toString(16).slice(2, 8)}`,
      type: 'forward',
      media: { tracks: [{ id: 't_v', type: 'video', status: 'active', format: { codec: 'h264' } }] },
      info: { label: payload.url },
    }
    const list = this.mediaStreams.get(sessionId) ?? []
    list.push(st)
    this.mediaStreams.set(sessionId, list)
    return st
  }

  async listRecordings(sessionId: string) {
    return [...(this.recordings.get(sessionId) ?? [])]
  }
  async startRecording(sessionId: string, payload: { container: string; url?: string }) {
    const rec: ServerMediaSubscription = { id: `rec_${Math.random().toString(16).slice(2, 8)}`, storage: payload.url ?? `/recordings/demo.${payload.container}` }
    const list = this.recordings.get(sessionId) ?? []
    list.push(rec)
    this.recordings.set(sessionId, list)
    return rec
  }
  async stopRecording(sessionId: string, id: string) {
    this.recordings.set(sessionId, (this.recordings.get(sessionId) ?? []).filter((x) => x.id !== id))
  }

  async listStreamingOuts(sessionId: string) {
    return [...(this.streamingOuts.get(sessionId) ?? [])]
  }
  async startStreamingOut(sessionId: string, payload: { url: string }) {
    const out: ServerMediaSubscription = { id: `out_${Math.random().toString(16).slice(2, 8)}`, url: payload.url }
    const list = this.streamingOuts.get(sessionId) ?? []
    list.push(out)
    this.streamingOuts.set(sessionId, list)
    return out
  }
  async stopStreamingOut(sessionId: string, id: string) {
    this.streamingOuts.set(sessionId, (this.streamingOuts.get(sessionId) ?? []).filter((x) => x.id !== id))
  }

  async listAnalytics(sessionId: string) {
    return [...(this.analytics.get(sessionId) ?? [])]
  }
  async startAnalytics(sessionId: string, payload: { algorithm: string }) {
    const a: ServerMediaSubscription = { id: `ana_${Math.random().toString(16).slice(2, 8)}`, analytics: payload.algorithm }
    const list = this.analytics.get(sessionId) ?? []
    list.push(a)
    this.analytics.set(sessionId, list)
    return a
  }
  async stopAnalytics(sessionId: string, id: string) {
    this.analytics.set(sessionId, (this.analytics.get(sessionId) ?? []).filter((x) => x.id !== id))
  }

  async listSipCalls(sessionId: string) {
    return [...(this.sipCalls.get(sessionId) ?? [])]
  }
  async makeSipCall(sessionId: string, peer: string) {
    const c: SipCall = { id: `sip_${Math.random().toString(16).slice(2, 8)}`, peer, type: 'dial-out' }
    const list = this.sipCalls.get(sessionId) ?? []
    list.push(c)
    this.sipCalls.set(sessionId, list)
    return c
  }
  async endSipCall(sessionId: string, id: string) {
    this.sipCalls.set(sessionId, (this.sipCalls.get(sessionId) ?? []).filter((x) => x.id !== id))
  }

  async listCascades(sessionId: string) {
    return [...(this.cascades.get(sessionId) ?? [])]
  }
  async startCascade(sessionId: string, payload: { remoteMediaHubAddress: string; remoteMediaStreamId: string }) {
    const c: CascadeInfo = {
      id: `cas_${Math.random().toString(16).slice(2, 8)}`,
      remoteMediaHubAddress: payload.remoteMediaHubAddress,
      remoteMediaStreamId: payload.remoteMediaStreamId,
      localMediaStreamId: 's_cas_local',
      status: 'active',
    }
    const list = this.cascades.get(sessionId) ?? []
    list.push(c)
    this.cascades.set(sessionId, list)
    return c
  }
  async stopCascade(sessionId: string, id: string) {
    this.cascades.set(sessionId, (this.cascades.get(sessionId) ?? []).filter((x) => x.id !== id))
  }
}
