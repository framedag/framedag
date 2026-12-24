import type {
  ApiKeyRecord,
  AuditLogRecord,
  AuthConfigResponse,
  AuthUser,
  CascadeInfo,
  EndpointConfig,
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
import { normalizeBaseUrl } from './utils'

export class ApiError extends Error {
  status: number

  constructor(status: number, message: string) {
    super(message)
    this.name = 'ApiError'
    this.status = status
  }
}

export interface ClientAuthHooks {
  getBearerToken: () => string | null
  tryRefresh?: () => Promise<string | null>
}

export class FrameDAGManagementClient implements IFrameDAGManagementClient {
  private readonly apiBase: string
  private readonly portalBase: string
  private readonly hooks: ClientAuthHooks

  constructor(config: EndpointConfig, hooks: ClientAuthHooks) {
    this.apiBase = normalizeBaseUrl(config.apiBaseUrl)
    this.portalBase = normalizeBaseUrl(config.portalBaseUrl)
    this.hooks = hooks
  }

  private async request<T>(
    path: string,
    options: {
      method?: string
      body?: unknown
      auth?: boolean
      expectText?: boolean
      base?: string
      credentials?: RequestCredentials
      retried?: boolean
    } = {},
  ): Promise<T> {
    const {
      method = 'GET',
      body,
      auth = true,
      expectText = false,
      base = this.apiBase,
      credentials = 'include',
      retried = false,
    } = options
    const headers: Record<string, string> = {}

    if (auth) {
      const tok = this.hooks.getBearerToken()
      if (tok) {
        headers.Authorization = `Bearer ${tok}`
      }
    }
    if (body !== undefined) {
      headers['Content-Type'] = 'application/json'
    }

    const res = await fetch(`${base}${path}`, {
      method,
      headers,
      credentials,
      body: body !== undefined ? JSON.stringify(body) : undefined,
    })

    if (res.status === 401 && auth && !retried && this.hooks.tryRefresh) {
      const refreshed = await this.hooks.tryRefresh()
      if (refreshed) {
        return this.request<T>(path, { ...options, retried: true })
      }
    }

    const text = await res.text()
    if (!res.ok) {
      let msg = text || `HTTP ${res.status}`
      try {
        const parsed = JSON.parse(text)
        if (typeof parsed?.error === 'string') msg = parsed.error
        else if (typeof parsed?.error?.message === 'string') msg = parsed.error.message
      } catch {
        // Keep raw text
      }
      throw new ApiError(res.status, msg)
    }

    if (expectText) return text as unknown as T
    if (!text) return undefined as T
    return JSON.parse(text) as T
  }

  async checkHealth(): Promise<{ ok: boolean; latencyMs: number; error?: string }> {
    const t0 = performance.now()
    try {
      await this.request('/health', { auth: false })
      return { ok: true, latencyMs: Math.round(performance.now() - t0) }
    } catch (err) {
      return {
        ok: false,
        latencyMs: Math.round(performance.now() - t0),
        error: err instanceof Error ? err.message : String(err),
      }
    }
  }

  getAuthConfig(): Promise<AuthConfigResponse> {
    return this.request<AuthConfigResponse>('/v1/auth/config', { auth: false })
  }

  login(username: string, password: string): Promise<LoginResponse> {
    return this.request<LoginResponse>('/v1/auth/login', {
      method: 'POST',
      auth: false,
      body: { username, password },
    })
  }

  exchangeOidc(payload: {
    code?: string
    codeVerifier?: string
    redirectUri?: string
    idToken?: string
  }): Promise<LoginResponse> {
    return this.request<LoginResponse>('/v1/auth/oidc/exchange', {
      method: 'POST',
      auth: false,
      body: payload,
    })
  }

  refresh(): Promise<LoginResponse> {
    return this.request<LoginResponse>('/v1/auth/refresh', {
      method: 'POST',
      auth: false,
      retried: true,
    })
  }

  async logout(): Promise<void> {
    await this.request('/v1/auth/logout', { method: 'POST', auth: false })
  }

  me(): Promise<AuthUser> {
    return this.request<AuthUser>('/v1/auth/me')
  }

  getMetrics(): Promise<string> {
    return this.request<string>('/metrics', { auth: false, expectText: true, credentials: 'omit' })
  }

  getPortalMetrics(): Promise<string> {
    return this.request<string>('/metrics', {
      auth: false,
      expectText: true,
      base: this.portalBase,
      credentials: 'omit',
    })
  }

  // API Keys & Audit Logs
  listApiKeys(): Promise<ApiKeyRecord[]> {
    return this.request<ApiKeyRecord[]>('/v1/api-keys')
  }

  createApiKey(payload: {
    name: string
    scopes: string[]
    expiresInSec?: number
  }): Promise<ApiKeyRecord> {
    return this.request<ApiKeyRecord>('/v1/api-keys', { method: 'POST', body: payload })
  }

  async revokeApiKey(id: string): Promise<void> {
    await this.request(`/v1/api-keys/${encodeURIComponent(id)}/revoke`, { method: 'POST' })
  }

  async deleteApiKey(id: string): Promise<void> {
    await this.request(`/v1/api-keys/${encodeURIComponent(id)}`, { method: 'DELETE' })
  }

  listAuditLogs(limit = 100): Promise<AuditLogRecord[]> {
    return this.request<AuditLogRecord[]>(`/v1/audit-logs?limit=${limit}`)
  }

  // MediaSessions
  listMediaSessions(page = 1, perPage = 100): Promise<MediaSessionConfig[]> {
    return this.request<MediaSessionConfig[]>(`/v1/sessions?page=${page}&per_page=${perPage}`)
  }

  getMediaSession(sessionId: string): Promise<MediaSessionConfig> {
    return this.request<MediaSessionConfig>(`/v1/sessions/${encodeURIComponent(sessionId)}`)
  }

  createMediaSession(payload: MediaSessionCreatePayload): Promise<MediaSessionConfig> {
    return this.request<MediaSessionConfig>('/v1/sessions', { method: 'POST', body: payload })
  }

  updateMediaSession(sessionId: string, patch: Partial<MediaSessionConfig>): Promise<MediaSessionConfig> {
    return this.request<MediaSessionConfig>(`/v1/sessions/${encodeURIComponent(sessionId)}`, {
      method: 'PUT',
      body: patch,
    })
  }

  async deleteMediaSession(sessionId: string): Promise<void> {
    await this.request<string>(`/v1/sessions/${encodeURIComponent(sessionId)}`, {
      method: 'DELETE',
      expectText: true,
    })
  }

  // MediaSession JWT Token
  createToken(sessionId: string, req: TokenRequest): Promise<string> {
    return this.request<string>(`/v1/sessions/${encodeURIComponent(sessionId)}/tokens`, {
      method: 'POST',
      body: req,
      expectText: true,
    })
  }

  // Endpoints
  listEndpoints(sessionId: string): Promise<Endpoint[]> {
    return this.request<Endpoint[]>(`/v1/sessions/${encodeURIComponent(sessionId)}/endpoints`)
  }

  patchEndpoint(
    sessionId: string,
    endpointId: string,
    patch: Record<string, unknown>,
  ): Promise<Endpoint> {
    return this.request<Endpoint>(
      `/v1/sessions/${encodeURIComponent(sessionId)}/endpoints/${encodeURIComponent(endpointId)}`,
      { method: 'PATCH', body: patch },
    )
  }

  async dropEndpoint(sessionId: string, endpointId: string): Promise<void> {
    await this.request<string>(
      `/v1/sessions/${encodeURIComponent(sessionId)}/endpoints/${encodeURIComponent(endpointId)}`,
      { method: 'DELETE', expectText: true },
    )
  }

  // MediaStreams
  listMediaStreams(sessionId: string): Promise<MediaStream[]> {
    return this.request<MediaStream[]>(`/v1/sessions/${encodeURIComponent(sessionId)}/media-streams`)
  }

  patchMediaStream(
    sessionId: string,
    mediaStreamId: string,
    commands: Array<Record<string, unknown>>,
  ): Promise<MediaStream> {
    return this.request<MediaStream>(
      `/v1/sessions/${encodeURIComponent(sessionId)}/media-streams/${encodeURIComponent(mediaStreamId)}`,
      { method: 'PATCH', body: commands },
    )
  }

  async deleteMediaStream(sessionId: string, mediaStreamId: string): Promise<void> {
    await this.request<string>(
      `/v1/sessions/${encodeURIComponent(sessionId)}/media-streams/${encodeURIComponent(mediaStreamId)}`,
      { method: 'DELETE', expectText: true },
    )
  }

  addStreamingIn(
    sessionId: string,
    payload: { url: string; transportProtocol?: string },
  ): Promise<MediaStream> {
    return this.request<MediaStream>(`/v1/sessions/${encodeURIComponent(sessionId)}/streaming-ins`, {
      method: 'POST',
      body: payload,
    })
  }

  // Recordings
  listRecordings(sessionId: string): Promise<ServerMediaSubscription[]> {
    return this.request<ServerMediaSubscription[]>(`/v1/sessions/${encodeURIComponent(sessionId)}/recordings`)
  }

  startRecording(
    sessionId: string,
    payload: {
      media: { audio?: { from: string }; video?: { from: string } }
      container: string
      url?: string
    },
  ): Promise<ServerMediaSubscription> {
    return this.request<ServerMediaSubscription>(`/v1/sessions/${encodeURIComponent(sessionId)}/recordings`, {
      method: 'POST',
      body: payload,
    })
  }

  async stopRecording(sessionId: string, id: string): Promise<void> {
    await this.request<string>(
      `/v1/sessions/${encodeURIComponent(sessionId)}/recordings/${encodeURIComponent(id)}`,
      { method: 'DELETE', expectText: true },
    )
  }

  // Streaming Outs
  listStreamingOuts(sessionId: string): Promise<ServerMediaSubscription[]> {
    return this.request<ServerMediaSubscription[]>(
      `/v1/sessions/${encodeURIComponent(sessionId)}/streaming-outs`,
    )
  }

  startStreamingOut(
    sessionId: string,
    payload: {
      media: { audio?: { from: string }; video?: { from: string } }
      protocol: string
      url: string
    },
  ): Promise<ServerMediaSubscription> {
    return this.request<ServerMediaSubscription>(
      `/v1/sessions/${encodeURIComponent(sessionId)}/streaming-outs`,
      { method: 'POST', body: payload },
    )
  }

  async stopStreamingOut(sessionId: string, id: string): Promise<void> {
    await this.request<string>(
      `/v1/sessions/${encodeURIComponent(sessionId)}/streaming-outs/${encodeURIComponent(id)}`,
      { method: 'DELETE', expectText: true },
    )
  }

  // Analytics
  listAnalytics(sessionId: string): Promise<ServerMediaSubscription[]> {
    return this.request<ServerMediaSubscription[]>(`/v1/sessions/${encodeURIComponent(sessionId)}/analytics`)
  }

  startAnalytics(
    sessionId: string,
    payload: { media: { audio?: { from: string }; video?: { from: string } }; algorithm: string },
  ): Promise<ServerMediaSubscription> {
    return this.request<ServerMediaSubscription>(`/v1/sessions/${encodeURIComponent(sessionId)}/analytics`, {
      method: 'POST',
      body: payload,
    })
  }

  async stopAnalytics(sessionId: string, id: string): Promise<void> {
    await this.request<string>(
      `/v1/sessions/${encodeURIComponent(sessionId)}/analytics/${encodeURIComponent(id)}`,
      { method: 'DELETE', expectText: true },
    )
  }

  // SIP Calls
  listSipCalls(sessionId: string): Promise<SipCall[]> {
    return this.request<SipCall[]>(`/v1/sessions/${encodeURIComponent(sessionId)}/sipcalls`)
  }

  makeSipCall(sessionId: string, peer: string): Promise<SipCall> {
    return this.request<SipCall>(`/v1/sessions/${encodeURIComponent(sessionId)}/sipcalls`, {
      method: 'POST',
      body: { peer },
    })
  }

  async endSipCall(sessionId: string, callId: string): Promise<void> {
    await this.request<string>(
      `/v1/sessions/${encodeURIComponent(sessionId)}/sipcalls/${encodeURIComponent(callId)}`,
      { method: 'DELETE', expectText: true },
    )
  }

  // Cascades
  listCascades(sessionId: string): Promise<CascadeInfo[]> {
    return this.request<CascadeInfo[]>(`/v1/sessions/${encodeURIComponent(sessionId)}/cascades`)
  }

  startCascade(
    sessionId: string,
    payload: {
      remoteMediaHubAddress: string
      remoteSessionId?: string
      remoteMediaStreamId: string
      useTls?: boolean
      tlsCaFile?: string
    },
  ): Promise<CascadeInfo> {
    return this.request<CascadeInfo>(`/v1/sessions/${encodeURIComponent(sessionId)}/cascades`, {
      method: 'POST',
      body: payload,
    })
  }

  async stopCascade(sessionId: string, id: string): Promise<void> {
    await this.request<string>(
      `/v1/sessions/${encodeURIComponent(sessionId)}/cascades/${encodeURIComponent(id)}`,
      { method: 'DELETE', expectText: true },
    )
  }
}
