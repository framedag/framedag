import type {
  ApiKeyRecord,
  AuditLogRecord,
  AuthConfigResponse,
  AuthUser,
  CascadeInfo,
  EndpointConfig,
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

  // Rooms
  listRooms(page = 1, perPage = 100): Promise<RoomConfig[]> {
    return this.request<RoomConfig[]>(`/v1/rooms?page=${page}&per_page=${perPage}`)
  }

  getRoom(roomId: string): Promise<RoomConfig> {
    return this.request<RoomConfig>(`/v1/rooms/${encodeURIComponent(roomId)}`)
  }

  createRoom(payload: RoomCreatePayload): Promise<RoomConfig> {
    return this.request<RoomConfig>('/v1/rooms', { method: 'POST', body: payload })
  }

  updateRoom(roomId: string, patch: Partial<RoomConfig>): Promise<RoomConfig> {
    return this.request<RoomConfig>(`/v1/rooms/${encodeURIComponent(roomId)}`, {
      method: 'PUT',
      body: patch,
    })
  }

  async deleteRoom(roomId: string): Promise<void> {
    await this.request<string>(`/v1/rooms/${encodeURIComponent(roomId)}`, {
      method: 'DELETE',
      expectText: true,
    })
  }

  // Room JWT Token
  createToken(roomId: string, req: TokenRequest): Promise<string> {
    return this.request<string>(`/v1/rooms/${encodeURIComponent(roomId)}/tokens`, {
      method: 'POST',
      body: req,
      expectText: true,
    })
  }

  // Participants
  listParticipants(roomId: string): Promise<Participant[]> {
    return this.request<Participant[]>(`/v1/rooms/${encodeURIComponent(roomId)}/participants`)
  }

  patchParticipant(
    roomId: string,
    participantId: string,
    patch: Record<string, unknown>,
  ): Promise<Participant> {
    return this.request<Participant>(
      `/v1/rooms/${encodeURIComponent(roomId)}/participants/${encodeURIComponent(participantId)}`,
      { method: 'PATCH', body: patch },
    )
  }

  async dropParticipant(roomId: string, participantId: string): Promise<void> {
    await this.request<string>(
      `/v1/rooms/${encodeURIComponent(roomId)}/participants/${encodeURIComponent(participantId)}`,
      { method: 'DELETE', expectText: true },
    )
  }

  // Streams
  listStreams(roomId: string): Promise<Stream[]> {
    return this.request<Stream[]>(`/v1/rooms/${encodeURIComponent(roomId)}/streams`)
  }

  patchStream(
    roomId: string,
    streamId: string,
    commands: Array<Record<string, unknown>>,
  ): Promise<Stream> {
    return this.request<Stream>(
      `/v1/rooms/${encodeURIComponent(roomId)}/streams/${encodeURIComponent(streamId)}`,
      { method: 'PATCH', body: commands },
    )
  }

  async deleteStream(roomId: string, streamId: string): Promise<void> {
    await this.request<string>(
      `/v1/rooms/${encodeURIComponent(roomId)}/streams/${encodeURIComponent(streamId)}`,
      { method: 'DELETE', expectText: true },
    )
  }

  addStreamingIn(
    roomId: string,
    payload: { url: string; transportProtocol?: string },
  ): Promise<Stream> {
    return this.request<Stream>(`/v1/rooms/${encodeURIComponent(roomId)}/streaming-ins`, {
      method: 'POST',
      body: payload,
    })
  }

  // Recordings
  listRecordings(roomId: string): Promise<ServerSubscription[]> {
    return this.request<ServerSubscription[]>(`/v1/rooms/${encodeURIComponent(roomId)}/recordings`)
  }

  startRecording(
    roomId: string,
    payload: {
      media: { audio?: { from: string }; video?: { from: string } }
      container: string
      url?: string
    },
  ): Promise<ServerSubscription> {
    return this.request<ServerSubscription>(`/v1/rooms/${encodeURIComponent(roomId)}/recordings`, {
      method: 'POST',
      body: payload,
    })
  }

  async stopRecording(roomId: string, id: string): Promise<void> {
    await this.request<string>(
      `/v1/rooms/${encodeURIComponent(roomId)}/recordings/${encodeURIComponent(id)}`,
      { method: 'DELETE', expectText: true },
    )
  }

  // Streaming Outs
  listStreamingOuts(roomId: string): Promise<ServerSubscription[]> {
    return this.request<ServerSubscription[]>(
      `/v1/rooms/${encodeURIComponent(roomId)}/streaming-outs`,
    )
  }

  startStreamingOut(
    roomId: string,
    payload: {
      media: { audio?: { from: string }; video?: { from: string } }
      protocol: string
      url: string
    },
  ): Promise<ServerSubscription> {
    return this.request<ServerSubscription>(
      `/v1/rooms/${encodeURIComponent(roomId)}/streaming-outs`,
      { method: 'POST', body: payload },
    )
  }

  async stopStreamingOut(roomId: string, id: string): Promise<void> {
    await this.request<string>(
      `/v1/rooms/${encodeURIComponent(roomId)}/streaming-outs/${encodeURIComponent(id)}`,
      { method: 'DELETE', expectText: true },
    )
  }

  // Analytics
  listAnalytics(roomId: string): Promise<ServerSubscription[]> {
    return this.request<ServerSubscription[]>(`/v1/rooms/${encodeURIComponent(roomId)}/analytics`)
  }

  startAnalytics(
    roomId: string,
    payload: { media: { audio?: { from: string }; video?: { from: string } }; algorithm: string },
  ): Promise<ServerSubscription> {
    return this.request<ServerSubscription>(`/v1/rooms/${encodeURIComponent(roomId)}/analytics`, {
      method: 'POST',
      body: payload,
    })
  }

  async stopAnalytics(roomId: string, id: string): Promise<void> {
    await this.request<string>(
      `/v1/rooms/${encodeURIComponent(roomId)}/analytics/${encodeURIComponent(id)}`,
      { method: 'DELETE', expectText: true },
    )
  }

  // SIP Calls
  listSipCalls(roomId: string): Promise<SipCall[]> {
    return this.request<SipCall[]>(`/v1/rooms/${encodeURIComponent(roomId)}/sipcalls`)
  }

  makeSipCall(roomId: string, peer: string): Promise<SipCall> {
    return this.request<SipCall>(`/v1/rooms/${encodeURIComponent(roomId)}/sipcalls`, {
      method: 'POST',
      body: { peer },
    })
  }

  async endSipCall(roomId: string, callId: string): Promise<void> {
    await this.request<string>(
      `/v1/rooms/${encodeURIComponent(roomId)}/sipcalls/${encodeURIComponent(callId)}`,
      { method: 'DELETE', expectText: true },
    )
  }

  // Cascades
  listCascades(roomId: string): Promise<CascadeInfo[]> {
    return this.request<CascadeInfo[]>(`/v1/rooms/${encodeURIComponent(roomId)}/cascades`)
  }

  startCascade(
    roomId: string,
    payload: {
      remoteConferenceAddress: string
      remoteRoomId?: string
      remoteStreamId: string
      useTls?: boolean
      tlsCaFile?: string
    },
  ): Promise<CascadeInfo> {
    return this.request<CascadeInfo>(`/v1/rooms/${encodeURIComponent(roomId)}/cascades`, {
      method: 'POST',
      body: payload,
    })
  }

  async stopCascade(roomId: string, id: string): Promise<void> {
    await this.request<string>(
      `/v1/rooms/${encodeURIComponent(roomId)}/cascades/${encodeURIComponent(id)}`,
      { method: 'DELETE', expectText: true },
    )
  }
}
