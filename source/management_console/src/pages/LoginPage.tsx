import { useState } from 'react'
import { ExternalLink, KeyRound, Loader2, LogIn, Settings2, ShieldCheck } from 'lucide-react'
import { toast } from 'sonner'

import { BrandMark } from '@/components/BrandMark'
import { LanguageSwitcher } from '@/components/LanguageSwitcher'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from '@/components/ui/card'
import { Input } from '@/components/ui/input'
import { Label } from '@/components/ui/label'
import { Separator } from '@/components/ui/separator'
import { Tabs, TabsContent, TabsList, TabsTrigger } from '@/components/ui/tabs'
import { Textarea } from '@/components/ui/textarea'
import { useConsole } from '@/context/ConsoleContext'
import { useI18n } from '@/i18n/I18nContext'

export function LoginPage() {
  const { t } = useI18n()
  const {
    config,
    authConfig,
    status,
    lastError,
    loginWithPassword,
    loginWithApiKey,
    loginWithOidcIdToken,
    startOidcRedirect,
    enterDemoMode,
    setConnectionDialogOpen,
  } = useConsole()

  const [username, setUsername] = useState('admin')
  const [password, setPassword] = useState('')
  const [apiKey, setApiKey] = useState('')
  const [idToken, setIdToken] = useState('')
  const [showIdTokenBox, setShowIdTokenBox] = useState(false)
  const [submitting, setSubmitting] = useState(false)
  const [errorMsg, setErrorMsg] = useState<string | null>(null)

  const handlePasswordSubmit = async (e: React.FormEvent) => {
    e.preventDefault()
    setSubmitting(true)
    setErrorMsg(null)
    try {
      await loginWithPassword(username.trim(), password)
      toast.success(t('Signed in'))
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : t('Sign in failed'))
    } finally {
      setSubmitting(false)
    }
  }

  const handleApiKeySubmit = async (e: React.FormEvent) => {
    e.preventDefault()
    setSubmitting(true)
    setErrorMsg(null)
    try {
      await loginWithApiKey(apiKey)
      toast.success(t('Session established with API Key'))
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : t('API Key verification failed'))
    } finally {
      setSubmitting(false)
    }
  }

  const handleOidcRedirect = async () => {
    setErrorMsg(null)
    try {
      await startOidcRedirect()
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : t('Unable to start OIDC sign-in'))
    }
  }

  const handleIdTokenSubmit = async (e: React.FormEvent) => {
    e.preventDefault()
    setSubmitting(true)
    setErrorMsg(null)
    try {
      await loginWithOidcIdToken(idToken)
      toast.success(t('OIDC sign-in succeeded'))
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : t('OIDC ID Token verification failed'))
    } finally {
      setSubmitting(false)
    }
  }

  return (
    <div className="relative min-h-screen w-full bg-background text-foreground flex flex-col items-center justify-center p-4">
      <LanguageSwitcher className="absolute right-4 top-4" />
      <div className="w-full max-w-[440px] space-y-5">
        {/* Brand */}
        <div className="flex flex-col items-center text-center space-y-2">
          <BrandMark className="size-11" />
          <div>
            <h1 className="text-xl font-semibold tracking-tight">FrameDAG Management Console</h1>
            <p className="text-xs text-muted-foreground mt-1">
              {t('Pure C++20 · Ed25519 JWT · Prefixed API Key · OIDC / JWKS')}
            </p>
          </div>
          <button
            type="button"
            onClick={() => setConnectionDialogOpen(true)}
            className="inline-flex items-center gap-1.5 cursor-pointer"
          >
            {status === 'connected' ? (
              <Badge variant="success" className="gap-1.5">
                <span className="size-1.5 rounded-full bg-emerald-500" />
                {t('API connected')} ({config.apiBaseUrl})
              </Badge>
            ) : status === 'checking' ? (
              <Badge variant="secondary">{t('Checking API connection...')}</Badge>
            ) : (
              <Badge variant="destructive">{t('API disconnected')}: {lastError ?? t('Click to configure')}</Badge>
            )}
          </button>
        </div>

        <Card>
          <CardHeader className="pb-4">
            <CardTitle className="text-base">{t('Sign in to Control Plane')}</CardTitle>
            <CardDescription>
              {t('Use an admin account (HttpOnly Cookie refresh), enterprise OIDC SSO, or a prefixed API Key.')}
            </CardDescription>
          </CardHeader>
          <CardContent className="space-y-4">
            <Tabs defaultValue="password">
              <TabsList className="w-full grid grid-cols-2">
                <TabsTrigger value="password" id="login-tab-password">
                  <ShieldCheck className="size-3.5" /> {t('Admin Sign-in')}
                </TabsTrigger>
                <TabsTrigger value="apikey" id="login-tab-apikey">
                  <KeyRound className="size-3.5" /> {t('API Key')}
                </TabsTrigger>
              </TabsList>

              <TabsContent value="password">
                <form onSubmit={handlePasswordSubmit} className="space-y-3.5 pt-1">
                  <div className="grid gap-1.5">
                    <Label htmlFor="login-username">{t('Username')}</Label>
                    <Input
                      id="login-username"
                      autoComplete="username"
                      value={username}
                      onChange={(e) => setUsername(e.target.value)}
                      placeholder="admin"
                      required
                    />
                  </div>
                  <div className="grid gap-1.5">
                    <Label htmlFor="login-password">{t('Password')}</Label>
                    <Input
                      id="login-password"
                      type="password"
                      autoComplete="current-password"
                      value={password}
                      onChange={(e) => setPassword(e.target.value)}
                      placeholder={t('Enter admin password')}
                      required
                    />
                  </div>
                  <Button type="submit" className="w-full" disabled={submitting} id="btn-login-submit">
                    {submitting ? <Loader2 className="size-4 animate-spin" /> : <LogIn className="size-4" />}
                    {t('Sign in')}
                  </Button>
                </form>
              </TabsContent>

              <TabsContent value="apikey">
                <form onSubmit={handleApiKeySubmit} className="space-y-3.5 pt-1">
                  <div className="grid gap-1.5">
                    <Label htmlFor="login-apikey">{t('API Key (kept in memory for this tab only)')}</Label>
                    <Input
                      id="login-apikey"
                      type="password"
                      value={apiKey}
                      onChange={(e) => setApiKey(e.target.value)}
                      placeholder="framedag_sk_..."
                      className="font-mono text-xs"
                      required
                    />
                  </div>
                  <Button type="submit" className="w-full" disabled={submitting} id="btn-apikey-login-submit">
                    {submitting ? <Loader2 className="size-4 animate-spin" /> : <KeyRound className="size-4" />}
                    {t('Verify and continue')}
                  </Button>
                </form>
              </TabsContent>
            </Tabs>

            {errorMsg && (
              <div className="rounded-md border border-destructive/30 bg-destructive/10 px-3 py-2 text-xs text-destructive">
                {errorMsg}
              </div>
            )}

            {/* OIDC / SSO */}
            {authConfig?.oidc?.enabled && (
              <>
                <Separator />
                <div className="space-y-2.5">
                  <Button
                    type="button"
                    variant="outline"
                    className="w-full"
                    onClick={() => void handleOidcRedirect()}
                    id="btn-oidc-redirect"
                  >
                    <ExternalLink className="size-4" />
                    {t('Sign in with OIDC / SSO (PKCE)')}
                  </Button>
                  <button
                    type="button"
                    onClick={() => setShowIdTokenBox((s) => !s)}
                    className="w-full text-center text-xs text-muted-foreground hover:text-foreground cursor-pointer"
                  >
                    {showIdTokenBox ? t('Hide ID Token input') : t('Or paste an OIDC ID Token')}
                  </button>
                  {showIdTokenBox && (
                    <form onSubmit={handleIdTokenSubmit} className="space-y-2">
                      <Textarea
                        value={idToken}
                        onChange={(e) => setIdToken(e.target.value)}
                        placeholder="eyJhbGciOiJSUzI1NiIs..."
                        rows={3}
                        className="font-mono text-xs"
                      />
                      <Button type="submit" variant="secondary" size="sm" className="w-full" disabled={submitting}>
                        {t('Verify ID Token and sign in')}
                      </Button>
                    </form>
                  )}
                </div>
              </>
            )}

            <Separator />

            <div className="flex items-center justify-between gap-2">
              <Button
                type="button"
                variant="ghost"
                size="sm"
                onClick={() => setConnectionDialogOpen(true)}
              >
                <Settings2 className="size-3.5" /> {t('Connection Settings')}
              </Button>
              <Button
                type="button"
                variant="ghost"
                size="sm"
                onClick={enterDemoMode}
                id="btn-enter-demo"
              >
                {t('Enter Demo Mode')}
              </Button>
            </div>
          </CardContent>
        </Card>

        <p className="text-[11px] text-center text-muted-foreground">
          {t('Credentials are never written to localStorage. The access JWT stays in memory; the refresh token is managed by an HttpOnly Cookie.')}
        </p>
      </div>
    </div>
  )
}
