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
import { useI18n } from '@/i18n/I18nContext'
import { ALL_SCOPES, type ApiKeyRecord, type AuditLogRecord } from '@/lib/types'

export function ApiKeysPage() {
  const { t, formatDate, formatDateTime } = useI18n()
  const { client, config, user, hasScope, refreshKey } = useConsole()
  const formatTimeMs = (ts: number) => (ts ? formatDateTime(ts, { hour12: false }) : '—')
  const formatExpirySec = (sec: number) => (sec ? formatDate(sec * 1000) : t('Never expires'))
  const [keys, setKeys] = useState<ApiKeyRecord[]>([])
  const [logs, setLogs] = useState<AuditLogRecord[]>([])
  const [loading, setLoading] = useState(true)
  const [error, setError] = useState<string | null>(null)

  const [createOpen, setCreateOpen] = useState(false)
  const [creating, setCreating] = useState(false)
  const [newName, setNewName] = useState('')
  const [selectedScopes, setSelectedScopes] = useState<string[]>([
    'sessions:read',
    'sessions:write',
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
      setError(err instanceof Error ? err.message : t('Failed to load API Keys'))
    } finally {
      setLoading(false)
    }
  }, [client, canManage, t])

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
      toast.error(t('Please enter an API Key name'))
      return
    }
    if (selectedScopes.length === 0) {
      toast.error(t('Select at least one permission scope'))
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
      toast.success(t('Created API Key "{name}"', { name: created.name }))
      await loadData()
    } catch (err) {
      toast.error(err instanceof Error ? t('Create failed: {error}', { error: err.message }) : t('Create failed'))
    } finally {
      setCreating(false)
    }
  }

  const handleRevoke = async (k: ApiKeyRecord) => {
    try {
      await client.revokeApiKey(k.id)
      toast.success(t('Revoked {name}', { name: k.name }))
      await loadData()
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Revoke failed'))
    }
  }

  const handleDelete = async () => {
    if (!deletingKey) return
    try {
      await client.deleteApiKey(deletingKey.id)
      toast.success(t('Deleted {name}', { name: deletingKey.name }))
      setDeletingKey(null)
      await loadData()
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Delete failed'))
    }
  }

  const apiEndpointDisplay = config.apiBaseUrl.startsWith('/')
    ? `${window.location.origin}${config.apiBaseUrl}`
    : config.apiBaseUrl

  return (
    <div className="space-y-6">
      <div className="flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
        <div>
          <h1 className="text-2xl font-semibold tracking-tight">{t('API Keys & Audit')}</h1>
          <p className="text-sm text-muted-foreground mt-1">
            {t('Issue prefixed scoped Bearer Keys (only SHA-256 hashes are stored server-side) and review management audit logs.')}
          </p>
        </div>
        {canManage && (
          <Button onClick={() => setCreateOpen(true)} id="btn-apikeys-create">
            <Plus className="size-4" />
            {t('Create API Key')}
          </Button>
        )}
      </div>

      {/* Active Principal Card */}
      <Card>
        <CardHeader className="pb-3">
          <CardTitle className="flex items-center gap-2 text-base">
            <ShieldCheck className="size-4 text-muted-foreground" />
            {t('Current Session Identity')}
          </CardTitle>
          <CardDescription>{t('Access JWTs are kept in memory only; protected requests use standard Authorization: Bearer.')}</CardDescription>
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
            {t('The current identity lacks the')} <span className="font-mono">keys:manage</span> {t('scope and cannot view or manage API Keys.')}
          </CardContent>
        </Card>
      ) : (
        <Tabs defaultValue="keys">
          <TabsList>
            <TabsTrigger value="keys" id="tab-api-keys">
              <KeyRound className="size-3.5" /> API Keys ({keys.length})
            </TabsTrigger>
            <TabsTrigger value="audit" id="tab-audit-logs">
              <History className="size-3.5" /> {t('Audit Logs')} ({logs.length})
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
                    {t('No API Keys yet. Create your first backend key in the top right.')}
                  </div>
                ) : (
                  <Table>
                    <TableHeader>
                      <TableRow>
                        <TableHead>{t('Name')}</TableHead>
                        <TableHead>{t('Prefix')}</TableHead>
                        <TableHead>Scopes</TableHead>
                        <TableHead>{t('Status / Expiry')}</TableHead>
                        <TableHead>{t('Last Used')}</TableHead>
                        <TableHead className="text-right">{t('Actions')}</TableHead>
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
                                <CopyButton value={k.prefix} label={t('Copy prefix')} />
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
                                <Badge variant="destructive">{t('Revoked')}</Badge>
                              ) : expired ? (
                                <Badge variant="warning">{t('Expired')}</Badge>
                              ) : (
                                <div className="flex flex-col gap-0.5">
                                  <Badge variant="success">{t('Active')}</Badge>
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
                                    title={t('Revoke now')}
                                  >
                                    <Ban className="size-3.5" /> {t('Revoke')}
                                  </Button>
                                )}
                                <Button
                                  variant="ghost"
                                  size="icon-sm"
                                  className="text-destructive hover:text-destructive"
                                  onClick={() => setDeletingKey(k)}
                                  title={t('Delete record')}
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
                  <div className="py-12 text-center text-sm text-muted-foreground">{t('No audit logs')}</div>
                ) : (
                  <Table>
                    <TableHeader>
                      <TableRow>
                        <TableHead>{t('Time')}</TableHead>
                        <TableHead>{t('Actor')}</TableHead>
                        <TableHead>{t('Action')}</TableHead>
                        <TableHead>{t('Resource')}</TableHead>
                        <TableHead className="text-right">{t('Status')}</TableHead>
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
              <DialogTitle>{t('Create Scoped API Key')}</DialogTitle>
              <DialogDescription>
                {t('Select only the scopes required by your backend following least privilege. The full key is shown only once after creation.')}
              </DialogDescription>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="apikey-name">{t('Key Name')}</Label>
                <Input
                  id="apikey-name"
                  placeholder={t('e.g. billing-backend-prod')}
                  value={newName}
                  onChange={(e) => setNewName(e.target.value)}
                  autoFocus
                />
              </div>

              <div className="grid gap-1.5">
                <Label>{t('Expiry')}</Label>
                <Select value={ttlChoice} onValueChange={(v) => setTtlChoice(v as typeof ttlChoice)}>
                  <SelectTrigger>
                    <SelectValue />
                  </SelectTrigger>
                  <SelectContent>
                    <SelectItem value="86400">{t('1 day')}</SelectItem>
                    <SelectItem value="604800">{t('7 days')}</SelectItem>
                    <SelectItem value="2592000">{t('30 days')}</SelectItem>
                    <SelectItem value="7776000">{t('90 days')}</SelectItem>
                    <SelectItem value="0">{t('Never expires')}</SelectItem>
                  </SelectContent>
                </Select>
              </div>

              <div className="space-y-2">
                <Label>{t('Permission Scopes')}</Label>
                <div className="rounded-lg border divide-y max-h-[240px] overflow-y-auto">
                  {ALL_SCOPES.map((sc) => (
                    <label
                      key={sc.id}
                      className="flex items-center justify-between gap-3 px-3 py-2.5 text-xs cursor-pointer"
                    >
                      <div>
                        <div className="font-medium text-foreground">
                          {t(sc.label)}{' '}
                          <span className="font-mono text-[10px] text-muted-foreground ml-1">
                            {sc.id}
                          </span>
                        </div>
                        <div className="text-muted-foreground mt-0.5">{t(sc.desc)}</div>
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
                {t('Cancel')}
              </Button>
              <Button type="submit" disabled={creating} id="btn-apikeys-create-submit">
                {creating ? t('Creating...') : t('Generate Key')}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>

      {/* One-time Reveal Dialog */}
      <Dialog open={createdKey !== null} onOpenChange={(o) => !o && setCreatedKey(null)}>
        <DialogContent className="sm:max-w-[540px]">
          <DialogHeader>
            <DialogTitle>{t('API Key Created')}</DialogTitle>
            <DialogDescription>
              {t('Copy and save the full key now. Only its SHA-256 hash is stored server-side; the plaintext cannot be viewed again after closing this dialog.')}
            </DialogDescription>
          </DialogHeader>
          {createdKey?.key && (
            <div className="space-y-3 py-2">
              <div className="space-y-1.5">
                <div className="flex items-center justify-between text-xs font-medium">
                  <span>{t('Full Bearer API Key')}</span>
                  <CopyButton value={createdKey.key} label={t('Copy API Key')} size="sm" />
                </div>
                <pre
                  id="created-api-key-value"
                  className="rounded-md border bg-muted/40 p-3 font-mono text-xs break-all whitespace-pre-wrap"
                >
                  {createdKey.key}
                </pre>
              </div>
              <div className="space-y-1.5">
                <span className="text-xs font-medium text-muted-foreground">{t('curl example')}</span>
                <pre className="rounded-md border bg-muted/20 p-3 font-mono text-[11px] overflow-x-auto">
{`curl -H "Authorization: Bearer ${createdKey.key}" \\
  "${apiEndpointDisplay}/v1/sessions"`}
                </pre>
              </div>
            </div>
          )}
          <DialogFooter>
            <Button onClick={() => setCreatedKey(null)} id="btn-apikey-saved">
              {t('I have saved it securely')}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>

      {/* Delete Confirmation */}
      <Dialog open={deletingKey !== null} onOpenChange={(o) => !o && setDeletingKey(null)}>
        <DialogContent className="sm:max-w-[420px]">
          <DialogHeader>
            <DialogTitle>{t('Delete API Key?')}</DialogTitle>
            <DialogDescription>
              {t('This will permanently delete "{name}"', { name: deletingKey?.name ?? '' })} (<span className="font-mono text-xs">{deletingKey?.prefix}…</span>).
            </DialogDescription>
          </DialogHeader>
          <DialogFooter>
            <Button variant="ghost" onClick={() => setDeletingKey(null)}>
              {t('Cancel')}
            </Button>
            <Button variant="destructive" onClick={() => void handleDelete()}>
              {t('Confirm Delete')}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  )
}
