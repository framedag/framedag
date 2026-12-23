import type {
  ApiKeyRecord,
  AuditLogRecord,
  AuthConfigResponse,
  AuthUser,
  CascadeInfo,
  IFrameDAGManagementClient,
  LoginResponse,
  Participant,
  RoomConfig,
  RoomCreatePayload,
  ServerSubscription,
  SipCall,
  Stream,
  TokenRequest,
} from './types'

function b64u(obj: unknown): string {
  return btoa(JSON.stringify(obj)).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '')
}

function makeDemoJwt(roomId: string, user: string, role: string): string {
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
      video: { room: roomId, role, roomJoin: true, canPublish: true, canSubscribe: true },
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
    'rooms:read',
    'rooms:write',
    'participants:manage',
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
      scopes: ['rooms:read', 'rooms:write', 'tokens:create'],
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

  private rooms: RoomConfig[] = [
    {
      _id: 'room_demo_001',
      name: 'all-hands-live',
      inputLimit: 20,
      participantLimit: 100,
      roles: [
        { role: 'presenter', publish: { audio: true, video: true }, subscribe: { audio: true, video: true } },
        { role: 'viewer', publish: { audio: false, video: false }, subscribe: { audio: true, video: true } },
      ],
      views: [{ label: 'common' }],
    },
  ]

  private participants = new Map<string, Participant[]>([
    [
      'room_demo_001',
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

  private streams = new Map<string, Stream[]>([
    [
      'room_demo_001',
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

  private recordings = new Map<string, ServerSubscription[]>()
  private streamingOuts = new Map<string, ServerSubscription[]>()
  private analytics = new Map<string, ServerSubscription[]>()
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
      '# HELP framedag_mgmt_rooms_created_total Total rooms created',
      '# TYPE framedag_mgmt_rooms_created_total counter',
      `framedag_mgmt_rooms_created_total ${this.rooms.length}`,
      '# HELP framedag_mgmt_tokens_issued_total Total room access tokens issued',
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

  async listRooms(): Promise<RoomConfig[]> {
    return [...this.rooms]
  }

  async getRoom(roomId: string): Promise<RoomConfig> {
    const found = this.rooms.find((r) => r._id === roomId)
    if (!found) throw new Error('Room not found')
    return { ...found }
  }

  async createRoom(payload: RoomCreatePayload): Promise<RoomConfig> {
    const room: RoomConfig = {
      _id: `room_${Math.random().toString(16).slice(2, 10)}`,
      name: payload.name,
      inputLimit: payload.options?.inputLimit ?? 20,
      participantLimit: payload.options?.participantLimit ?? 50,
      roles: [
        { role: 'presenter', publish: { audio: true, video: true }, subscribe: { audio: true, video: true } },
        { role: 'viewer', publish: { audio: false, video: false }, subscribe: { audio: true, video: true } },
      ],
      views: payload.options?.views ?? [{ label: 'common' }],
    }
    this.rooms.unshift(room)
    return room
  }

  async updateRoom(roomId: string, patch: Partial<RoomConfig>): Promise<RoomConfig> {
    const idx = this.rooms.findIndex((r) => r._id === roomId)
    if (idx < 0) throw new Error('Room not found')
    this.rooms[idx] = { ...this.rooms[idx], ...patch, _id: roomId }
    return this.rooms[idx]
  }

  async deleteRoom(roomId: string): Promise<void> {
    this.rooms = this.rooms.filter((r) => r._id !== roomId)
  }

  async createToken(roomId: string, req: TokenRequest): Promise<string> {
    this.issuedCount += 1
    return makeDemoJwt(roomId, req.user, req.role)
  }

  async listParticipants(roomId: string) {
    return [...(this.participants.get(roomId) ?? [])]
  }

  async patchParticipant(roomId: string, pid: string, patch: Record<string, unknown>) {
    const list = this.participants.get(roomId) ?? []
    const found = list.find((p) => p.id === pid)
    if (!found) throw new Error('Participant not found')
    if (patch.permission) found.permission = patch.permission as Participant['permission']
    return { ...found }
  }

  async dropParticipant(roomId: string, pid: string) {
    this.participants.set(roomId, (this.participants.get(roomId) ?? []).filter((p) => p.id !== pid))
  }

  async listStreams(roomId: string) {
    return [...(this.streams.get(roomId) ?? [])]
  }

  async patchStream(roomId: string, sid: string) {
    const list = this.streams.get(roomId) ?? []
    const found = list.find((s) => s.id === sid)
    if (!found) throw new Error('Stream not found')
    return { ...found }
  }

  async deleteStream(roomId: string, sid: string) {
    this.streams.set(roomId, (this.streams.get(roomId) ?? []).filter((s) => s.id !== sid))
  }

  async addStreamingIn(roomId: string, payload: { url: string }) {
    const st: Stream = {
      id: `s_in_${Math.random().toString(16).slice(2, 8)}`,
      type: 'forward',
      media: { tracks: [{ id: 't_v', type: 'video', status: 'active', format: { codec: 'h264' } }] },
      info: { label: payload.url },
    }
    const list = this.streams.get(roomId) ?? []
    list.push(st)
    this.streams.set(roomId, list)
    return st
  }

  async listRecordings(roomId: string) {
    return [...(this.recordings.get(roomId) ?? [])]
  }
  async startRecording(roomId: string, payload: { container: string; url?: string }) {
    const rec: ServerSubscription = { id: `rec_${Math.random().toString(16).slice(2, 8)}`, storage: payload.url ?? `/recordings/demo.${payload.container}` }
    const list = this.recordings.get(roomId) ?? []
    list.push(rec)
    this.recordings.set(roomId, list)
    return rec
  }
  async stopRecording(roomId: string, id: string) {
    this.recordings.set(roomId, (this.recordings.get(roomId) ?? []).filter((x) => x.id !== id))
  }

  async listStreamingOuts(roomId: string) {
    return [...(this.streamingOuts.get(roomId) ?? [])]
  }
  async startStreamingOut(roomId: string, payload: { url: string }) {
    const out: ServerSubscription = { id: `out_${Math.random().toString(16).slice(2, 8)}`, url: payload.url }
    const list = this.streamingOuts.get(roomId) ?? []
    list.push(out)
    this.streamingOuts.set(roomId, list)
    return out
  }
  async stopStreamingOut(roomId: string, id: string) {
    this.streamingOuts.set(roomId, (this.streamingOuts.get(roomId) ?? []).filter((x) => x.id !== id))
  }

  async listAnalytics(roomId: string) {
    return [...(this.analytics.get(roomId) ?? [])]
  }
  async startAnalytics(roomId: string, payload: { algorithm: string }) {
    const a: ServerSubscription = { id: `ana_${Math.random().toString(16).slice(2, 8)}`, analytics: payload.algorithm }
    const list = this.analytics.get(roomId) ?? []
    list.push(a)
    this.analytics.set(roomId, list)
    return a
  }
  async stopAnalytics(roomId: string, id: string) {
    this.analytics.set(roomId, (this.analytics.get(roomId) ?? []).filter((x) => x.id !== id))
  }

  async listSipCalls(roomId: string) {
    return [...(this.sipCalls.get(roomId) ?? [])]
  }
  async makeSipCall(roomId: string, peer: string) {
    const c: SipCall = { id: `sip_${Math.random().toString(16).slice(2, 8)}`, peer, type: 'dial-out' }
    const list = this.sipCalls.get(roomId) ?? []
    list.push(c)
    this.sipCalls.set(roomId, list)
    return c
  }
  async endSipCall(roomId: string, id: string) {
    this.sipCalls.set(roomId, (this.sipCalls.get(roomId) ?? []).filter((x) => x.id !== id))
  }

  async listCascades(roomId: string) {
    return [...(this.cascades.get(roomId) ?? [])]
  }
  async startCascade(roomId: string, payload: { remoteConferenceAddress: string; remoteStreamId: string }) {
    const c: CascadeInfo = {
      id: `cas_${Math.random().toString(16).slice(2, 8)}`,
      remoteConferenceAddress: payload.remoteConferenceAddress,
      remoteStreamId: payload.remoteStreamId,
      localStreamId: 's_cas_local',
      status: 'active',
    }
    const list = this.cascades.get(roomId) ?? []
    list.push(c)
    this.cascades.set(roomId, list)
    return c
  }
  async stopCascade(roomId: string, id: string) {
    this.cascades.set(roomId, (this.cascades.get(roomId) ?? []).filter((x) => x.id !== id))
  }
}
