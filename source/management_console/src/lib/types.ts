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

export interface MediaSessionRole {
  role: string
  publish: MediaToggle
  subscribe: MediaToggle
}

export interface MediaSessionView {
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

export interface MediaSessionConfig {
  _id: string
  name: string
  inputLimit: number
  endpointLimit: number
  roles: MediaSessionRole[]
  views: MediaSessionView[]
  mediaIn?: Record<string, unknown>
  mediaOut?: Record<string, unknown>
  [key: string]: unknown
}

export interface MediaSessionCreatePayload {
  name: string
  options?: {
    inputLimit?: number
    endpointLimit?: number
    views?: MediaSessionView[]
    [key: string]: unknown
  }
}

export interface Endpoint {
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

export interface MediaStream {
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

export interface ServerMediaSubscription {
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
  remoteMediaHubAddress: string
  remoteMediaStreamId: string
  localMediaStreamId: string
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
  { id: 'sessions:read', label: 'MediaSession read', desc: 'List sessions and view session details' },
  { id: 'sessions:write', label: 'MediaSession write', desc: 'Create, modify and delete sessions' },
  { id: 'endpoints:manage', label: 'MediaHub control', desc: 'Kick, mute, record, stream, AI analysis, SIP and cascading' },
  { id: 'tokens:create', label: 'Token issue', desc: 'Issue MediaSession JWT join tokens' },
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

  listMediaSessions(page?: number, perPage?: number): Promise<MediaSessionConfig[]>
  getMediaSession(sessionId: string): Promise<MediaSessionConfig>
  createMediaSession(payload: MediaSessionCreatePayload): Promise<MediaSessionConfig>
  updateMediaSession(sessionId: string, patch: Partial<MediaSessionConfig>): Promise<MediaSessionConfig>
  deleteMediaSession(sessionId: string): Promise<void>

  createToken(sessionId: string, req: TokenRequest): Promise<string>

  listEndpoints(sessionId: string): Promise<Endpoint[]>
  patchEndpoint(sessionId: string, endpointId: string, patch: Record<string, unknown>): Promise<Endpoint>
  dropEndpoint(sessionId: string, endpointId: string): Promise<void>

  listMediaStreams(sessionId: string): Promise<MediaStream[]>
  patchMediaStream(sessionId: string, mediaStreamId: string, commands: Array<Record<string, unknown>>): Promise<MediaStream>
  deleteMediaStream(sessionId: string, mediaStreamId: string): Promise<void>
  addStreamingIn(sessionId: string, payload: { url: string; transportProtocol?: string }): Promise<MediaStream>

  listRecordings(sessionId: string): Promise<ServerMediaSubscription[]>
  startRecording(sessionId: string, payload: { media: { audio?: { from: string }; video?: { from: string } }; container: string; url?: string }): Promise<ServerMediaSubscription>
  stopRecording(sessionId: string, id: string): Promise<void>

  listStreamingOuts(sessionId: string): Promise<ServerMediaSubscription[]>
  startStreamingOut(sessionId: string, payload: { media: { audio?: { from: string }; video?: { from: string } }; protocol: string; url: string }): Promise<ServerMediaSubscription>
  stopStreamingOut(sessionId: string, id: string): Promise<void>

  listAnalytics(sessionId: string): Promise<ServerMediaSubscription[]>
  startAnalytics(sessionId: string, payload: { media: { audio?: { from: string }; video?: { from: string } }; algorithm: string }): Promise<ServerMediaSubscription>
  stopAnalytics(sessionId: string, id: string): Promise<void>

  listSipCalls(sessionId: string): Promise<SipCall[]>
  makeSipCall(sessionId: string, peer: string): Promise<SipCall>
  endSipCall(sessionId: string, callId: string): Promise<void>

  listCascades(sessionId: string): Promise<CascadeInfo[]>
  startCascade(sessionId: string, payload: { remoteMediaHubAddress: string; remoteSessionId?: string; remoteMediaStreamId: string; useTls?: boolean; tlsCaFile?: string }): Promise<CascadeInfo>
  stopCascade(sessionId: string, id: string): Promise<void>
}
