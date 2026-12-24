export interface EndpointConfig {
  apiBaseUrl: string
  portalBaseUrl: string
  demoMode: boolean
}

export type AuthMode = 'session' | 'api_key' | 'demo' | 'none'

export type ConnectionStatus = 'connected' | 'disconnected' | 'demo' | 'checking'

export interface OidcDiscoveryConfig {
  enabled: boolean
  issuer?: string
  clientId?: string
  authorizationEndpoint?: string
  redirectUri?: string
  scopes?: string
}

export interface AuthConfigResponse {
  issuer: string
  localEnabled: boolean
  apiKeyPrefix: string
  jwksUri: string
  oidc: OidcDiscoveryConfig
}

export interface AuthUser {
  id: string
  name: string
  role: string
  kind: 'admin_user' | 'oidc_user' | 'api_key' | string
  email?: string
  scopes: string[]
}

export interface LoginResponse {
  accessToken: string
  tokenType: string
  expiresIn: number
  user: AuthUser
}

export interface ApiKeyRecord {
  id: string
  name: string
  prefix: string
  scopes: string[]
  expiresAt: number
  revokedAt: number
  revoked: boolean
  lastUsedAt: number
  createdBy: string
  createdAt: number
  key?: string // Returned strictly once on creation
}

export interface AuditLogRecord {
  id: string
  actorId: string
  actorKind: string
  action: string
  resource: string
  statusCode: number
  createdAt: number
}

export interface MediaToggle {
  audio: boolean
  video: boolean
}

export interface RoomRole {
  role: string
  publish: MediaToggle
  subscribe: MediaToggle
}

export interface RoomView {
  label: string
  audio?: {
    format?: { codec?: string; sampleRate?: number; channelNum?: number }
    vad?: boolean
  }
  video?: {
    format?: { codec?: string; profile?: string }
    parameters?: {
      resolution?: { width: number; height: number }
      framerate?: number
      keyFrameInterval?: number
    }
  }
}

export interface RoomConfig {
  _id: string
  name: string
  inputLimit: number
  participantLimit: number
  roles: RoomRole[]
  views: RoomView[]
  mediaIn?: Record<string, unknown>
  mediaOut?: Record<string, unknown>
  [key: string]: unknown
}

export interface RoomCreatePayload {
  name: string
  options?: {
    inputLimit?: number
    participantLimit?: number
    views?: RoomView[]
    [key: string]: unknown
  }
}

export interface Participant {
  id: string
  user: string
  role: string
  permission?: {
    publish: MediaToggle
    subscribe: MediaToggle
  }
}

export interface Track {
  id: string
  type: 'audio' | 'video' | string
  status?: string
  mid?: string
  format?: { codec?: string }
}

export interface Stream {
  id: string
  type: 'forward' | 'mixed' | string
  media?: {
    tracks?: Track[]
  }
  info?: {
    owner?: string
    type?: string
    inViews?: string[]
    label?: string
  }
}

export interface ServerSubscription {
  id: string
  type?: 'recording' | 'streaming' | 'analytics' | string
  storage?: string
  url?: string
  analytics?: string
}

export interface SipCall {
  id: string
  peer: string
  type: string
  input?: string
}

export interface CascadeInfo {
  id: string
  remoteConferenceAddress: string
  remoteStreamId: string
  localStreamId: string
  status: string
}

export interface TokenRequest {
  user: string
  role: string
  preference?: {
    region?: string
    isp?: string
  }
}

export interface PrometheusMetric {
  name: string
  type: 'counter' | 'gauge' | 'histogram' | 'summary' | 'untyped'
  help: string
  value: number
  labels: Record<string, string>
  rawName: string
  source: 'management_api' | 'portal'
}

export const ALL_SCOPES = [
  { id: 'rooms:read', label: 'Room read', desc: 'List rooms and view room details' },
  { id: 'rooms:write', label: 'Room write', desc: 'Create, modify and delete rooms' },
  { id: 'participants:manage', label: 'Conference control', desc: 'Kick, mute, record, stream, AI analysis, SIP and cascading' },
  { id: 'tokens:create', label: 'Token issue', desc: 'Issue Room JWT join tokens' },
  { id: 'keys:manage', label: 'Keys & audit', desc: 'Manage API Keys and view audit logs' },
  { id: 'users:manage', label: 'User management', desc: 'Manage console administrator accounts' },
  { id: 'metrics:read', label: 'Metrics read', desc: 'Read protected monitoring metrics' },
] as const

export interface IFrameDAGManagementClient {
  checkHealth(): Promise<{ ok: boolean; latencyMs: number; error?: string }>
  getAuthConfig(): Promise<AuthConfigResponse>
  login(username: string, password: string): Promise<LoginResponse>
  exchangeOidc(payload: { code?: string; codeVerifier?: string; redirectUri?: string; idToken?: string }): Promise<LoginResponse>
  refresh(): Promise<LoginResponse>
  logout(): Promise<void>
  me(): Promise<AuthUser>

  getMetrics(): Promise<string>
  getPortalMetrics(): Promise<string>

  listApiKeys(): Promise<ApiKeyRecord[]>
  createApiKey(payload: { name: string; scopes: string[]; expiresInSec?: number }): Promise<ApiKeyRecord>
  revokeApiKey(id: string): Promise<void>
  deleteApiKey(id: string): Promise<void>
  listAuditLogs(limit?: number): Promise<AuditLogRecord[]>

  listRooms(page?: number, perPage?: number): Promise<RoomConfig[]>
  getRoom(roomId: string): Promise<RoomConfig>
  createRoom(payload: RoomCreatePayload): Promise<RoomConfig>
  updateRoom(roomId: string, patch: Partial<RoomConfig>): Promise<RoomConfig>
  deleteRoom(roomId: string): Promise<void>

  createToken(roomId: string, req: TokenRequest): Promise<string>

  listParticipants(roomId: string): Promise<Participant[]>
  patchParticipant(roomId: string, participantId: string, patch: Record<string, unknown>): Promise<Participant>
  dropParticipant(roomId: string, participantId: string): Promise<void>

  listStreams(roomId: string): Promise<Stream[]>
  patchStream(roomId: string, streamId: string, commands: Array<Record<string, unknown>>): Promise<Stream>
  deleteStream(roomId: string, streamId: string): Promise<void>
  addStreamingIn(roomId: string, payload: { url: string; transportProtocol?: string }): Promise<Stream>

  listRecordings(roomId: string): Promise<ServerSubscription[]>
  startRecording(roomId: string, payload: { media: { audio?: { from: string }; video?: { from: string } }; container: string; url?: string }): Promise<ServerSubscription>
  stopRecording(roomId: string, id: string): Promise<void>

  listStreamingOuts(roomId: string): Promise<ServerSubscription[]>
  startStreamingOut(roomId: string, payload: { media: { audio?: { from: string }; video?: { from: string } }; protocol: string; url: string }): Promise<ServerSubscription>
  stopStreamingOut(roomId: string, id: string): Promise<void>

  listAnalytics(roomId: string): Promise<ServerSubscription[]>
  startAnalytics(roomId: string, payload: { media: { audio?: { from: string }; video?: { from: string } }; algorithm: string }): Promise<ServerSubscription>
  stopAnalytics(roomId: string, id: string): Promise<void>

  listSipCalls(roomId: string): Promise<SipCall[]>
  makeSipCall(roomId: string, peer: string): Promise<SipCall>
  endSipCall(roomId: string, callId: string): Promise<void>

  listCascades(roomId: string): Promise<CascadeInfo[]>
  startCascade(roomId: string, payload: { remoteConferenceAddress: string; remoteRoomId?: string; remoteStreamId: string; useTls?: boolean; tlsCaFile?: string }): Promise<CascadeInfo>
  stopCascade(roomId: string, id: string): Promise<void>
}
