import { useCallback, useEffect, useState } from 'react'
import { Ban, History, KeyRound, Plus, ShieldCheck, Trash2 } from 'lucide-react'
import { toast } from 'sonner'

import { CopyButton } from '@/components/CopyButton'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from '@/components/ui/card'
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from '@/components/ui/dialog'
import { Input } from '@/components/ui/input'
import { Label } from '@/components/ui/label'
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select'
import { Skeleton } from '@/components/ui/skeleton'
import { Switch } from '@/components/ui/switch'
import {
  Table,
  TableBody,
  TableCell,
  TableHead,
  TableHeader,
  TableRow,
} from '@/components/ui/table'
import { Tabs, TabsContent, TabsList, TabsTrigger } from '@/components/ui/tabs'
import { useConsole } from '@/context/ConsoleContext'
import { ALL_SCOPES, type ApiKeyRecord, type AuditLogRecord } from '@/lib/types'

function formatTimeMs(ts: number): string {
  if (!ts) return '—'
  return new Date(ts).toLocaleString('zh-CN', { hour12: false })
}

function formatExpirySec(sec: number): string {
  if (!sec) return '永不过期'
  return new Date(sec * 1000).toLocaleDateString('zh-CN')
}

export function ApiKeysPage() {
  const { client, config, user, hasScope, refreshKey } = useConsole()
  const [keys, setKeys] = useState<ApiKeyRecord[]>([])
  const [logs, setLogs] = useState<AuditLogRecord[]>([])
  const [loading, setLoading] = useState(true)
  const [error, setError] = useState<string | null>(null)

  const [createOpen, setCreateOpen] = useState(false)
  const [creating, setCreating] = useState(false)
  const [newName, setNewName] = useState('')
  const [selectedScopes, setSelectedScopes] = useState<string[]>([
    'rooms:read',
    'rooms:write',
    'tokens:create',
  ])
  const [ttlChoice, setTtlChoice] = useState<'0' | '86400' | '604800' | '2592000' | '7776000'>('2592000')

  const [createdKey, setCreatedKey] = useState<ApiKeyRecord | null>(null)
  const [deletingKey, setDeletingKey] = useState<ApiKeyRecord | null>(null)

  const canManage = hasScope('keys:manage')

  const loadData = useCallback(async () => {
    if (!canManage) {
      setLoading(false)
      return
    }
    setLoading(true)
    setError(null)
    try {
      const [kList, aList] = await Promise.all([
        client.listApiKeys(),
        client.listAuditLogs(80),
      ])
      setKeys(Array.isArray(kList) ? kList : [])
      setLogs(Array.isArray(aList) ? aList : [])
    } catch (err) {
      setError(err instanceof Error ? err.message : '加载 API Keys 失败')
    } finally {
      setLoading(false)
    }
  }, [client, canManage])

  useEffect(() => {
    void loadData()
  }, [loadData, refreshKey])

  const toggleScope = (scopeId: string, checked: boolean) => {
    setSelectedScopes((prev) =>
      checked ? Array.from(new Set([...prev, scopeId])) : prev.filter((s) => s !== scopeId),
    )
  }

  const handleCreate = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!newName.trim()) {
      toast.error('请输入 API Key 名称')
      return
    }
    if (selectedScopes.length === 0) {
      toast.error('请至少选择一个权限 Scope')
      return
    }
    setCreating(true)
    try {
      const created = await client.createApiKey({
        name: newName.trim(),
        scopes: selectedScopes,
        expiresInSec: Number(ttlChoice) || undefined,
      })
      setCreateOpen(false)
      setNewName('')
      setCreatedKey(created)
      toast.success(`已创建 API Key「${created.name}」`)
      await loadData()
    } catch (err) {
      toast.error(err instanceof Error ? `创建失败：${err.message}` : '创建失败')
    } finally {
      setCreating(false)
    }
  }

  const handleRevoke = async (k: ApiKeyRecord) => {
    try {
      await client.revokeApiKey(k.id)
      toast.success(`已吊销 ${k.name}`)
      await loadData()
    } catch (err) {
      toast.error(err instanceof Error ? err.message : '吊销失败')
    }
  }

  const handleDelete = async () => {
    if (!deletingKey) return
    try {
      await client.deleteApiKey(deletingKey.id)
      toast.success(`已删除 ${deletingKey.name}`)
      setDeletingKey(null)
      await loadData()
    } catch (err) {
      toast.error(err instanceof Error ? err.message : '删除失败')
    }
  }

  const apiEndpointDisplay = config.apiBaseUrl.startsWith('/')
    ? `${window.location.origin}${config.apiBaseUrl}`
    : config.apiBaseUrl

  return (
    <div className="space-y-6">
      <div className="flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
        <div>
          <h1 className="text-2xl font-semibold tracking-tight">API Keys 与审计</h1>
          <p className="text-sm text-muted-foreground mt-1">
            签发前缀化 Scoped Bearer Key（服务端仅存储 SHA-256 哈希），并查看管理操作审计记录。
          </p>
        </div>
        {canManage && (
          <Button onClick={() => setCreateOpen(true)} id="btn-apikeys-create">
            <Plus className="size-4" />
            创建 API Key
          </Button>
        )}
      </div>

      {/* Active Principal Card */}
      <Card>
        <CardHeader className="pb-3">
          <CardTitle className="flex items-center gap-2 text-base">
            <ShieldCheck className="size-4 text-muted-foreground" />
            当前会话身份
          </CardTitle>
          <CardDescription>Access JWT 仅存内存，受保护请求使用标准 Authorization: Bearer。</CardDescription>
        </CardHeader>
        <CardContent className="flex flex-wrap items-center gap-2 text-xs">
          <Badge variant="success">{user?.name ?? 'unknown'}</Badge>
          <Badge variant="outline" className="font-mono">{user?.kind}</Badge>
          <Badge variant="secondary" className="font-mono">{user?.role}</Badge>
          <div className="flex flex-wrap gap-1 ml-1">
            {(user?.scopes ?? []).map((s) => (
              <Badge key={s} variant="outline" className="font-mono text-[10px]">
                {s}
              </Badge>
            ))}
          </div>
        </CardContent>
      </Card>

      {!canManage ? (
        <Card>
          <CardContent className="py-12 text-center text-sm text-muted-foreground">
            当前身份缺少 <span className="font-mono">keys:manage</span> 权限，无法查看或管理 API Keys。
          </CardContent>
        </Card>
      ) : (
        <Tabs defaultValue="keys">
          <TabsList>
            <TabsTrigger value="keys" id="tab-api-keys">
              <KeyRound className="size-3.5" /> API Keys ({keys.length})
            </TabsTrigger>
            <TabsTrigger value="audit" id="tab-audit-logs">
              <History className="size-3.5" /> 审计日志 ({logs.length})
            </TabsTrigger>
          </TabsList>

          <TabsContent value="keys">
            <Card>
              <CardContent className="p-0">
                {loading ? (
                  <div className="space-y-3 p-6">
                    <Skeleton className="h-10 w-full" />
                    <Skeleton className="h-10 w-full" />
                  </div>
                ) : error ? (
                  <div className="py-12 text-center text-sm text-destructive">{error}</div>
                ) : keys.length === 0 ? (
                  <div className="py-12 text-center text-sm text-muted-foreground">
                    暂无 API Key，点击右上角创建首个业务后端密钥。
                  </div>
                ) : (
                  <Table>
                    <TableHeader>
                      <TableRow>
                        <TableHead>名称</TableHead>
                        <TableHead>前缀</TableHead>
                        <TableHead>Scopes</TableHead>
                        <TableHead>状态 / 过期</TableHead>
                        <TableHead>最近使用</TableHead>
                        <TableHead className="text-right">操作</TableHead>
                      </TableRow>
                    </TableHeader>
                    <TableBody>
                      {keys.map((k) => {
                        const expired = k.expiresAt > 0 && k.expiresAt * 1000 <= Date.now()
                        return (
                          <TableRow key={k.id}>
                            <TableCell className="font-medium">{k.name}</TableCell>
                            <TableCell className="font-mono text-xs text-muted-foreground">
                              <div className="flex items-center gap-1">
                                <span>{k.prefix}…</span>
                                <CopyButton value={k.prefix} label="复制前缀" />
                              </div>
                            </TableCell>
                            <TableCell>
                              <div className="flex flex-wrap gap-1 max-w-[260px]">
                                {k.scopes.map((sc) => (
                                  <Badge key={sc} variant="secondary" className="font-mono text-[10px]">
                                    {sc}
                                  </Badge>
                                ))}
                              </div>
                            </TableCell>
                            <TableCell className="text-xs">
                              {k.revoked ? (
                                <Badge variant="destructive">已吊销</Badge>
                              ) : expired ? (
                                <Badge variant="warning">已过期</Badge>
                              ) : (
                                <div className="flex flex-col gap-0.5">
                                  <Badge variant="success">有效</Badge>
                                  <span className="text-[11px] text-muted-foreground tabular-nums">
                                    {formatExpirySec(k.expiresAt)}
                                  </span>
                                </div>
                              )}
                            </TableCell>
                            <TableCell className="text-xs text-muted-foreground tabular-nums">
                              {formatTimeMs(k.lastUsedAt)}
                            </TableCell>
                            <TableCell className="text-right">
                              <div className="inline-flex items-center gap-1">
                                {!k.revoked && (
                                  <Button
                                    variant="ghost"
                                    size="sm"
                                    onClick={() => void handleRevoke(k)}
                                    title="立即吊销"
                                  >
                                    <Ban className="size-3.5" /> 吊销
                                  </Button>
                                )}
                                <Button
                                  variant="ghost"
                                  size="icon-sm"
                                  className="text-destructive hover:text-destructive"
                                  onClick={() => setDeletingKey(k)}
                                  title="删除记录"
                                >
                                  <Trash2 className="size-3.5" />
                                </Button>
                              </div>
                            </TableCell>
                          </TableRow>
                        )
                      })}
                    </TableBody>
                  </Table>
                )}
              </CardContent>
            </Card>
          </TabsContent>

          <TabsContent value="audit">
            <Card>
              <CardContent className="p-0">
                {logs.length === 0 ? (
                  <div className="py-12 text-center text-sm text-muted-foreground">暂无审计日志</div>
                ) : (
                  <Table>
                    <TableHeader>
                      <TableRow>
                        <TableHead>时间</TableHead>
                        <TableHead>操作者</TableHead>
                        <TableHead>动作</TableHead>
                        <TableHead>资源</TableHead>
                        <TableHead className="text-right">状态</TableHead>
                      </TableRow>
                    </TableHeader>
                    <TableBody>
                      {logs.map((a) => (
                        <TableRow key={a.id}>
                          <TableCell className="text-xs text-muted-foreground tabular-nums whitespace-nowrap">
                            {formatTimeMs(a.createdAt)}
                          </TableCell>
                          <TableCell className="text-xs">
                            <span className="font-mono">{a.actorId}</span>{' '}
                            <Badge variant="outline" className="font-mono text-[10px] ml-1">
                              {a.actorKind}
                            </Badge>
                          </TableCell>
                          <TableCell className="font-mono text-xs">{a.action}</TableCell>
                          <TableCell className="font-mono text-xs text-muted-foreground max-w-[240px] truncate">
                            {a.resource}
                          </TableCell>
                          <TableCell className="text-right tabular-nums">
                            <Badge variant={a.statusCode >= 400 ? 'destructive' : 'success'}>
                              {a.statusCode}
                            </Badge>
                          </TableCell>
                        </TableRow>
                      ))}
                    </TableBody>
                  </Table>
                )}
              </CardContent>
            </Card>
          </TabsContent>
        </Tabs>
      )}

      {/* Create API Key Dialog */}
      <Dialog open={createOpen} onOpenChange={setCreateOpen}>
        <DialogContent className="sm:max-w-[520px]">
          <form onSubmit={handleCreate}>
            <DialogHeader>
              <DialogTitle>创建 Scoped API Key</DialogTitle>
              <DialogDescription>
                遵循最小权限原则勾选业务后端所需 Scope。完整密钥仅在创建完成后展示一次。
              </DialogDescription>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="apikey-name">密钥名称</Label>
                <Input
                  id="apikey-name"
                  placeholder="例如：billing-backend-prod"
                  value={newName}
                  onChange={(e) => setNewName(e.target.value)}
                  autoFocus
                />
              </div>

              <div className="grid gap-1.5">
                <Label>有效期</Label>
                <Select value={ttlChoice} onValueChange={(v) => setTtlChoice(v as typeof ttlChoice)}>
                  <SelectTrigger>
                    <SelectValue />
                  </SelectTrigger>
                  <SelectContent>
                    <SelectItem value="86400">1 天</SelectItem>
                    <SelectItem value="604800">7 天</SelectItem>
                    <SelectItem value="2592000">30 天</SelectItem>
                    <SelectItem value="7776000">90 天</SelectItem>
                    <SelectItem value="0">永不过期</SelectItem>
                  </SelectContent>
                </Select>
              </div>

              <div className="space-y-2">
                <Label>权限范围（Scopes）</Label>
                <div className="rounded-lg border divide-y max-h-[240px] overflow-y-auto">
                  {ALL_SCOPES.map((sc) => (
                    <label
                      key={sc.id}
                      className="flex items-center justify-between gap-3 px-3 py-2.5 text-xs cursor-pointer"
                    >
                      <div>
                        <div className="font-medium text-foreground">
                          {sc.label}{' '}
                          <span className="font-mono text-[10px] text-muted-foreground ml-1">
                            {sc.id}
                          </span>
                        </div>
                        <div className="text-muted-foreground mt-0.5">{sc.desc}</div>
                      </div>
                      <Switch
                        checked={selectedScopes.includes(sc.id)}
                        onCheckedChange={(c) => toggleScope(sc.id, c)}
                      />
                    </label>
                  ))}
                </div>
              </div>
            </div>
            <DialogFooter>
              <Button type="button" variant="ghost" onClick={() => setCreateOpen(false)}>
                取消
              </Button>
              <Button type="submit" disabled={creating} id="btn-apikeys-create-submit">
                {creating ? '创建中...' : '生成密钥'}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>

      {/* One-time Reveal Dialog */}
      <Dialog open={createdKey !== null} onOpenChange={(o) => !o && setCreatedKey(null)}>
        <DialogContent className="sm:max-w-[540px]">
          <DialogHeader>
            <DialogTitle>API Key 已创建</DialogTitle>
            <DialogDescription>
              请立即复制保存完整密钥。服务端仅存储 SHA-256 哈希，关闭弹窗后无法再次查看明文。
            </DialogDescription>
          </DialogHeader>
          {createdKey?.key && (
            <div className="space-y-3 py-2">
              <div className="space-y-1.5">
                <div className="flex items-center justify-between text-xs font-medium">
                  <span>完整 Bearer API Key</span>
                  <CopyButton value={createdKey.key} label="复制 API Key" size="sm" />
                </div>
                <pre
                  id="created-api-key-value"
                  className="rounded-md border bg-muted/40 p-3 font-mono text-xs break-all whitespace-pre-wrap"
                >
                  {createdKey.key}
                </pre>
              </div>
              <div className="space-y-1.5">
                <span className="text-xs font-medium text-muted-foreground">curl 调用示例</span>
                <pre className="rounded-md border bg-muted/20 p-3 font-mono text-[11px] overflow-x-auto">
{`curl -H "Authorization: Bearer ${createdKey.key}" \\
  "${apiEndpointDisplay}/v1/rooms"`}
                </pre>
              </div>
            </div>
          )}
          <DialogFooter>
            <Button onClick={() => setCreatedKey(null)} id="btn-apikey-saved">
              我已安全保存
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>

      {/* Delete Confirmation */}
      <Dialog open={deletingKey !== null} onOpenChange={(o) => !o && setDeletingKey(null)}>
        <DialogContent className="sm:max-w-[420px]">
          <DialogHeader>
            <DialogTitle>确认删除 API Key？</DialogTitle>
            <DialogDescription>
              即将永久删除「{deletingKey?.name}」（<span className="font-mono text-xs">{deletingKey?.prefix}…</span>）。
            </DialogDescription>
          </DialogHeader>
          <DialogFooter>
            <Button variant="ghost" onClick={() => setDeletingKey(null)}>
              取消
            </Button>
            <Button variant="destructive" onClick={() => void handleDelete()}>
              确认删除
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  )
}
