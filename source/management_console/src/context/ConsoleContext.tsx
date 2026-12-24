import React, { createContext, useCallback, useContext, useEffect, useMemo, useRef, useState } from 'react'

import { FrameDAGManagementClient } from '@/lib/api'
import { randomBase64Url, sha256Base64Url } from '@/lib/jwt'
import { MockFrameDAGManagementClient } from '@/lib/mockApi'
import { useI18n } from '@/i18n/I18nContext'
import type {
  AuthConfigResponse,
  AuthMode,
  AuthUser,
  ConnectionStatus,
  EndpointConfig,
  IFrameDAGManagementClient,
} from '@/lib/types'

const STORAGE_ENDPOINT_KEY = 'framedag_console_endpoint_v2'
const STORAGE_THEME_KEY = 'framedag_console_theme_v1'
const SESSION_PKCE_VERIFIER_KEY = 'framedag_oidc_pkce_verifier'
const SESSION_PKCE_STATE_KEY = 'framedag_oidc_pkce_state'

const DEFAULT_ENDPOINT: EndpointConfig = {
  apiBaseUrl: import.meta.env.DEV ? '/framedag-api' : 'http://127.0.0.1:3000',
  portalBaseUrl: 'http://127.0.0.1:8080',
  demoMode: false,
}

type Theme = 'light' | 'dark'

interface ConsoleContextValue {
  config: EndpointConfig
  updateConfig: (next: EndpointConfig) => void
  client: IFrameDAGManagementClient
  authConfig: AuthConfigResponse | null
  authMode: AuthMode
  user: AuthUser | null
  initializing: boolean
  isAuthenticated: boolean
  status: ConnectionStatus
  latencyMs: number | null
  lastError: string | null
  loginWithPassword: (username: string, password: string) => Promise<void>
  loginWithApiKey: (apiKey: string) => Promise<void>
  loginWithOidcIdToken: (idToken: string) => Promise<void>
  startOidcRedirect: () => Promise<void>
  enterDemoMode: () => void
  logout: () => Promise<void>
  checkConnection: () => Promise<void>
  theme: Theme
  toggleTheme: () => void
  connectionDialogOpen: boolean
  setConnectionDialogOpen: (open: boolean) => void
  refreshKey: number
  triggerRefresh: () => void
  hasScope: (scope: string) => boolean
}

const ConsoleContext = createContext<ConsoleContextValue | null>(null)

function loadInitialEndpoint(): EndpointConfig {
  try {
    // Drop any legacy MAuth localStorage entry containing secrets
    localStorage.removeItem('framedag_console_config_v1')
    const raw = localStorage.getItem(STORAGE_ENDPOINT_KEY)
    if (raw) {
      const parsed = JSON.parse(raw) as Partial<EndpointConfig>
      return {
        apiBaseUrl: parsed.apiBaseUrl ?? DEFAULT_ENDPOINT.apiBaseUrl,
        portalBaseUrl: parsed.portalBaseUrl ?? DEFAULT_ENDPOINT.portalBaseUrl,
        demoMode: Boolean(parsed.demoMode),
      }
    }
  } catch {
    // ignore storage errors
  }
  return DEFAULT_ENDPOINT
}

function loadInitialTheme(): Theme {
  try {
    const saved = localStorage.getItem(STORAGE_THEME_KEY)
    if (saved === 'dark' || saved === 'light') return saved
  } catch {
    // ignore
  }
  return 'light'
}

export function ConsoleProvider({ children }: { children: React.ReactNode }) {
  const { t } = useI18n()
  const [config, setConfig] = useState<EndpointConfig>(loadInitialEndpoint)
  const [theme, setTheme] = useState<Theme>(loadInitialTheme)
  const [authConfig, setAuthConfig] = useState<AuthConfigResponse | null>(null)
  const [authMode, setAuthMode] = useState<AuthMode>('none')
  const [user, setUser] = useState<AuthUser | null>(null)
  const [initializing, setInitializing] = useState(true)
  const [status, setStatus] = useState<ConnectionStatus>('checking')
  const [latencyMs, setLatencyMs] = useState<number | null>(null)
  const [lastError, setLastError] = useState<string | null>(null)
  const [connectionDialogOpen, setConnectionDialogOpen] = useState(false)
  const [refreshKey, setRefreshKey] = useState(0)

  // Keep bearer token strictly in memory (never written to localStorage).
  const tokenRef = useRef<string | null>(null)
  const authModeRef = useRef<AuthMode>('none')
  const refreshPromiseRef = useRef<Promise<string | null> | null>(null)

  const setSessionAuth = useCallback((mode: AuthMode, token: string | null, nextUser: AuthUser | null) => {
    authModeRef.current = mode
    tokenRef.current = token
    setAuthMode(mode)
    setUser(nextUser)
  }, [])

  const mockClient = useMemo(() => new MockFrameDAGManagementClient(), [])

  const client = useMemo<IFrameDAGManagementClient>(() => {
    if (config.demoMode) return mockClient
    return new FrameDAGManagementClient(config, {
      getBearerToken: () => tokenRef.current,
      tryRefresh: async () => {
        if (authModeRef.current !== 'session') return null
        if (refreshPromiseRef.current) return refreshPromiseRef.current
        const p = (async () => {
          try {
            const raw = new FrameDAGManagementClient(config, { getBearerToken: () => null })
            const res = await raw.refresh()
            setSessionAuth('session', res.accessToken, res.user)
            return res.accessToken
          } catch {
            setSessionAuth('none', null, null)
            return null
          } finally {
            refreshPromiseRef.current = null
          }
        })()
        refreshPromiseRef.current = p
        return p
      },
    })
  }, [config, mockClient, setSessionAuth])

  useEffect(() => {
    const root = document.documentElement
    if (theme === 'dark') root.classList.add('dark')
    else root.classList.remove('dark')
    try {
      localStorage.setItem(STORAGE_THEME_KEY, theme)
    } catch {
      // ignore
    }
  }, [theme])

  const checkConnection = useCallback(async () => {
    if (config.demoMode) {
      setStatus('demo')
      setLatencyMs(5)
      setLastError(null)
      return
    }
    setStatus('checking')
    const health = await client.checkHealth()
    setLatencyMs(health.latencyMs)
    if (!health.ok) {
      setStatus('disconnected')
      setLastError(health.error ?? t('Unable to connect to Management API'))
      return
    }
    setStatus('connected')
    setLastError(null)
  }, [client, config.demoMode, t])

  // Boot: fetch health + /v1/auth/config, handle OIDC callback if present, else try silent HttpOnly refresh
  useEffect(() => {
    let cancelled = false
    const bootstrap = async () => {
      if (config.demoMode) {
        const demoUser = await mockClient.me()
        if (cancelled) return
        setSessionAuth('demo', 'demo-jwt', demoUser)
        setAuthConfig(await mockClient.getAuthConfig())
        setStatus('demo')
        setLatencyMs(5)
        setLastError(null)
        setInitializing(false)
        return
      }

      setInitializing(true)
      const health = await client.checkHealth()
      if (cancelled) return
      setLatencyMs(health.latencyMs)
      if (!health.ok) {
        setStatus('disconnected')
        setLastError(health.error ?? t('Unable to connect to Management API'))
        setInitializing(false)
        return
      }
      setStatus('connected')
      setLastError(null)

      try {
        const ac = await client.getAuthConfig()
        if (!cancelled) setAuthConfig(ac)
      } catch {
        // leave authConfig null
      }

      // Check for OIDC Authorization Code callback (?code=...&state=...)
      const url = new URL(window.location.href)
      const code = url.searchParams.get('code')
      const state = url.searchParams.get('state')
      if (code) {
        const expectedState = sessionStorage.getItem(SESSION_PKCE_STATE_KEY)
        const verifier = sessionStorage.getItem(SESSION_PKCE_VERIFIER_KEY) ?? undefined
        sessionStorage.removeItem(SESSION_PKCE_STATE_KEY)
        sessionStorage.removeItem(SESSION_PKCE_VERIFIER_KEY)
        url.searchParams.delete('code')
        url.searchParams.delete('state')
        window.history.replaceState({}, '', url.pathname + (url.search ? url.search : '') + url.hash)

        if (!expectedState || state === expectedState) {
          try {
            const ex = await client.exchangeOidc({
              code,
              codeVerifier: verifier,
              redirectUri: window.location.origin + window.location.pathname,
            })
            if (!cancelled) {
              setSessionAuth('session', ex.accessToken, ex.user)
              setInitializing(false)
              return
            }
          } catch (err) {
            if (!cancelled) {
              setLastError(err instanceof Error ? err.message : t('OIDC sign-in failed'))
            }
          }
        }
      }

      // Silent session restore via HttpOnly Refresh Cookie
      try {
        const refreshed = await client.refresh()
        if (!cancelled) {
          setSessionAuth('session', refreshed.accessToken, refreshed.user)
        }
      } catch {
        if (!cancelled && authModeRef.current !== 'api_key') {
          setSessionAuth('none', null, null)
        }
      } finally {
        if (!cancelled) setInitializing(false)
      }
    }

    void bootstrap()
    return () => {
      cancelled = true
    }
  }, [client, config.demoMode, mockClient, setSessionAuth, t])

  const updateConfig = useCallback((next: EndpointConfig) => {
    setConfig(next)
    try {
      localStorage.setItem(STORAGE_ENDPOINT_KEY, JSON.stringify(next))
    } catch {
      // ignore
    }
    if (!next.demoMode && authModeRef.current === 'demo') {
      setSessionAuth('none', null, null)
    }
    setRefreshKey((k) => k + 1)
  }, [setSessionAuth])

  const loginWithPassword = useCallback(
    async (username: string, password: string) => {
      const res = await client.login(username, password)
      setSessionAuth('session', res.accessToken, res.user)
      setStatus('connected')
      setLastError(null)
      setRefreshKey((k) => k + 1)
    },
    [client, setSessionAuth],
  )

  const loginWithApiKey = useCallback(
    async (apiKey: string) => {
      const trimmed = apiKey.trim()
      if (!trimmed.startsWith('framedag_sk_')) {
        throw new Error(t('Invalid API Key format, expected the framedag_sk_ prefix'))
      }
      const probe = new FrameDAGManagementClient(config, { getBearerToken: () => trimmed })
      const me = await probe.me()
      setSessionAuth('api_key', trimmed, me)
      setStatus('connected')
      setLastError(null)
      setRefreshKey((k) => k + 1)
    },
    [config, setSessionAuth, t],
  )

  const loginWithOidcIdToken = useCallback(
    async (idToken: string) => {
      const res = await client.exchangeOidc({ idToken: idToken.trim() })
      setSessionAuth('session', res.accessToken, res.user)
      setStatus('connected')
      setLastError(null)
      setRefreshKey((k) => k + 1)
    },
    [client, setSessionAuth],
  )

  const startOidcRedirect = useCallback(async () => {
    const oidc = authConfig?.oidc
    if (!oidc?.enabled || !oidc.authorizationEndpoint || !oidc.clientId) {
      throw new Error(t('Server OIDC authorization_endpoint / clientId is not configured'))
    }
    const verifier = randomBase64Url(32)
    const challenge = await sha256Base64Url(verifier)
    const state = randomBase64Url(16)
    sessionStorage.setItem(SESSION_PKCE_VERIFIER_KEY, verifier)
    sessionStorage.setItem(SESSION_PKCE_STATE_KEY, state)

    const redirectUri = oidc.redirectUri || window.location.origin + window.location.pathname
    const params = new URLSearchParams({
      response_type: 'code',
      client_id: oidc.clientId,
      redirect_uri: redirectUri,
      scope: oidc.scopes || 'openid profile email',
      state,
      code_challenge: challenge,
      code_challenge_method: 'S256',
    })
    window.location.assign(`${oidc.authorizationEndpoint}?${params.toString()}`)
  }, [authConfig, t])

  const enterDemoMode = useCallback(() => {
    updateConfig({ ...config, demoMode: true })
  }, [config, updateConfig])

  const logout = useCallback(async () => {
    try {
      if (authModeRef.current === 'session' && !config.demoMode) {
        await client.logout()
      }
    } catch {
      // ignore network error on logout
    }
    if (config.demoMode) {
      updateConfig({ ...config, demoMode: false })
    }
    setSessionAuth('none', null, null)
  }, [client, config, setSessionAuth, updateConfig])

  const toggleTheme = useCallback(() => {
    setTheme((prev) => (prev === 'light' ? 'dark' : 'light'))
  }, [])

  const triggerRefresh = useCallback(() => {
    setRefreshKey((k) => k + 1)
    void checkConnection()
  }, [checkConnection])

  const hasScope = useCallback(
    (scope: string) => {
      if (!user) return false
      return user.scopes.includes('*') || user.scopes.includes(scope)
    },
    [user],
  )

  const value = useMemo<ConsoleContextValue>(
    () => ({
      config,
      updateConfig,
      client,
      authConfig,
      authMode,
      user,
      initializing,
      isAuthenticated: authMode !== 'none' && user !== null,
      status,
      latencyMs,
      lastError,
      loginWithPassword,
      loginWithApiKey,
      loginWithOidcIdToken,
      startOidcRedirect,
      enterDemoMode,
      logout,
      checkConnection,
      theme,
      toggleTheme,
      connectionDialogOpen,
      setConnectionDialogOpen,
      refreshKey,
      triggerRefresh,
      hasScope,
    }),
    [
      config,
      updateConfig,
      client,
      authConfig,
      authMode,
      user,
      initializing,
      status,
      latencyMs,
      lastError,
      loginWithPassword,
      loginWithApiKey,
      loginWithOidcIdToken,
      startOidcRedirect,
      enterDemoMode,
      logout,
      checkConnection,
      theme,
      toggleTheme,
      connectionDialogOpen,
      refreshKey,
      triggerRefresh,
      hasScope,
    ],
  )

  return <ConsoleContext.Provider value={value}>{children}</ConsoleContext.Provider>
}

export function useConsole() {
  const ctx = useContext(ConsoleContext)
  if (!ctx) throw new Error('useConsole must be used within ConsoleProvider')
  return ctx
}
