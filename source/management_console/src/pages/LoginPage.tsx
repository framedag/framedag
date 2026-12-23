import { useState } from 'react'
import { ExternalLink, KeyRound, Loader2, LogIn, Settings2, ShieldCheck } from 'lucide-react'
import { toast } from 'sonner'

import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from '@/components/ui/card'
import { Input } from '@/components/ui/input'
import { Label } from '@/components/ui/label'
import { Separator } from '@/components/ui/separator'
import { Tabs, TabsContent, TabsList, TabsTrigger } from '@/components/ui/tabs'
import { Textarea } from '@/components/ui/textarea'
import { useConsole } from '@/context/ConsoleContext'

export function LoginPage() {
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
      toast.success('登录成功')
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : '登录失败')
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
      toast.success('已通过 API Key 建立会话')
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'API Key 校验失败')
    } finally {
      setSubmitting(false)
    }
  }

  const handleOidcRedirect = async () => {
    setErrorMsg(null)
    try {
      await startOidcRedirect()
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : '无法发起 OIDC 登录')
    }
  }

  const handleIdTokenSubmit = async (e: React.FormEvent) => {
    e.preventDefault()
    setSubmitting(true)
    setErrorMsg(null)
    try {
      await loginWithOidcIdToken(idToken)
      toast.success('OIDC 登录成功')
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'OIDC ID Token 校验失败')
    } finally {
      setSubmitting(false)
    }
  }

  return (
    <div className="min-h-screen w-full bg-background text-foreground flex flex-col items-center justify-center p-4">
      <div className="w-full max-w-[440px] space-y-5">
        {/* Brand */}
        <div className="flex flex-col items-center text-center space-y-2">
          <div className="flex size-10 items-center justify-center rounded-lg bg-primary text-primary-foreground text-base font-bold">
            O
          </div>
          <div>
            <h1 className="text-xl font-semibold tracking-tight">OWT Management Console</h1>
            <p className="text-xs text-muted-foreground mt-1">
              Pure C++20 · Ed25519 JWT · Prefixed API Key · OIDC / JWKS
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
                API 已连接 ({config.apiBaseUrl})
              </Badge>
            ) : status === 'checking' ? (
              <Badge variant="secondary">检测 API 连接中...</Badge>
            ) : (
              <Badge variant="destructive">API 未连接：{lastError ?? '点击配置'}</Badge>
            )}
          </button>
        </div>

        <Card>
          <CardHeader className="pb-4">
            <CardTitle className="text-base">登录控制面</CardTitle>
            <CardDescription>
              使用管理员账号（HttpOnly Cookie 续期）、企业 OIDC SSO，或前缀化 API Key 直连。
            </CardDescription>
          </CardHeader>
          <CardContent className="space-y-4">
            <Tabs defaultValue="password">
              <TabsList className="w-full grid grid-cols-2">
                <TabsTrigger value="password" id="login-tab-password">
                  <ShieldCheck className="size-3.5" /> 管理员登录
                </TabsTrigger>
                <TabsTrigger value="apikey" id="login-tab-apikey">
                  <KeyRound className="size-3.5" /> API Key 直连
                </TabsTrigger>
              </TabsList>

              <TabsContent value="password">
                <form onSubmit={handlePasswordSubmit} className="space-y-3.5 pt-1">
                  <div className="grid gap-1.5">
                    <Label htmlFor="login-username">用户名</Label>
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
                    <Label htmlFor="login-password">密码</Label>
                    <Input
                      id="login-password"
                      type="password"
                      autoComplete="current-password"
                      value={password}
                      onChange={(e) => setPassword(e.target.value)}
                      placeholder="输入管理员密码"
                      required
                    />
                  </div>
                  <Button type="submit" className="w-full" disabled={submitting} id="btn-login-submit">
                    {submitting ? <Loader2 className="size-4 animate-spin" /> : <LogIn className="size-4" />}
                    登录
                  </Button>
                </form>
              </TabsContent>

              <TabsContent value="apikey">
                <form onSubmit={handleApiKeySubmit} className="space-y-3.5 pt-1">
                  <div className="grid gap-1.5">
                    <Label htmlFor="login-apikey">API Key（仅保存在当前标签页内存）</Label>
                    <Input
                      id="login-apikey"
                      type="password"
                      value={apiKey}
                      onChange={(e) => setApiKey(e.target.value)}
                      placeholder="owt_sk_..."
                      className="font-mono text-xs"
                      required
                    />
                  </div>
                  <Button type="submit" className="w-full" disabled={submitting} id="btn-apikey-login-submit">
                    {submitting ? <Loader2 className="size-4 animate-spin" /> : <KeyRound className="size-4" />}
                    验证并进入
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
                    使用 OIDC / SSO 登录（PKCE）
                  </Button>
                  <button
                    type="button"
                    onClick={() => setShowIdTokenBox((s) => !s)}
                    className="w-full text-center text-xs text-muted-foreground hover:text-foreground cursor-pointer"
                  >
                    {showIdTokenBox ? '收起 ID Token 粘贴框' : '或直接粘贴 OIDC ID Token'}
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
                        校验 ID Token 并登录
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
                <Settings2 className="size-3.5" /> 连接设置
              </Button>
              <Button
                type="button"
                variant="ghost"
                size="sm"
                onClick={enterDemoMode}
                id="btn-enter-demo"
              >
                进入演示模式
              </Button>
            </div>
          </CardContent>
        </Card>

        <p className="text-[11px] text-center text-muted-foreground">
          所有凭据均不写入 localStorage；Access JWT 仅存内存，刷新令牌由 HttpOnly Cookie 管理。
        </p>
      </div>
    </div>
  )
}
