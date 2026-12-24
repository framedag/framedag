import { useCallback, useEffect, useMemo, useState } from 'react'
import { Edit3, FolderOpen, Plus, Search, Trash2, Video } from 'lucide-react'
import { toast } from 'sonner'

import { CopyButton } from '@/components/CopyButton'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Card, CardContent } from '@/components/ui/card'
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
import { Textarea } from '@/components/ui/textarea'
import { useConsole } from '@/context/ConsoleContext'
import { useI18n } from '@/i18n/I18nContext'
import type { MediaSessionConfig, MediaSessionRole, MediaSessionView } from '@/lib/types'

interface MediaSessionsPageProps {
  onOpenMediaSession: (sessionId: string) => void
}

export function MediaSessionsPage({ onOpenMediaSession }: MediaSessionsPageProps) {
  const { t } = useI18n()
  const { client, refreshKey } = useConsole()
  const [sessions, setMediaSessions] = useState<MediaSessionConfig[]>([])
  const [loading, setLoading] = useState(true)
  const [search, setSearch] = useState('')
  const [error, setError] = useState<string | null>(null)

  // Create Dialog
  const [createOpen, setCreateOpen] = useState(false)
  const [creating, setCreating] = useState(false)
  const [createName, setCreateName] = useState('')
  const [createEndpointLimit, setCreateEndpointLimit] = useState('50')
  const [createInputLimit, setCreateInputLimit] = useState('20')
  const [createMixLabel, setCreateMixLabel] = useState('')

  // Edit Dialog
  const [editingMediaSession, setEditingMediaSession] = useState<MediaSessionConfig | null>(null)
  const [editTab, setEditTab] = useState('visual')
  const [editName, setEditName] = useState('')
  const [editEndpointLimit, setEditEndpointLimit] = useState('50')
  const [editInputLimit, setEditInputLimit] = useState('20')
  const [editRoles, setEditRoles] = useState<MediaSessionRole[]>([])
  const [editJson, setEditJson] = useState('')
  const [savingEdit, setSavingEdit] = useState(false)

  // Delete Confirm Dialog
  const [deletingMediaSession, setDeletingMediaSession] = useState<MediaSessionConfig | null>(null)
  const [deleting, setDeleting] = useState(false)

  const loadMediaSessions = useCallback(async () => {
    setLoading(true)
    setError(null)
    try {
      const list = await client.listMediaSessions(1, 200)
      setMediaSessions(Array.isArray(list) ? list : [])
    } catch (err) {
      setError(err instanceof Error ? err.message : t('Failed to load sessions'))
      setMediaSessions([])
    } finally {
      setLoading(false)
    }
  }, [client, t])

  useEffect(() => {
    void loadMediaSessions()
  }, [loadMediaSessions, refreshKey])

  const filteredMediaSessions = useMemo(() => {
    const q = search.trim().toLowerCase()
    if (!q) return sessions
    return sessions.filter(
      (r) => r.name.toLowerCase().includes(q) || r._id.toLowerCase().includes(q),
    )
  }, [sessions, search])

  const handleCreate = async (e: React.FormEvent) => {
    e.preventDefault()
    const name = createName.trim()
    if (!name) {
      toast.error(t('Please enter a session name'))
      return
    }
    setCreating(true)
    try {
      const views: MediaSessionView[] | undefined = createMixLabel.trim()
        ? [
            {
              label: createMixLabel.trim(),
              audio: { format: { codec: 'opus', sampleRate: 48000, channelNum: 2 }, vad: true },
              video: {
                format: { codec: 'h264', profile: 'CB' },
                parameters: {
                  resolution: { width: 1280, height: 720 },
                  framerate: 30,
                  keyFrameInterval: 100,
                },
              },
            },
          ]
        : undefined
      const created = await client.createMediaSession({
        name,
        options: {
          endpointLimit: Number(createEndpointLimit) || 50,
          inputLimit: Number(createInputLimit) || 20,
          ...(views ? { views } : {}),
        },
      })
      toast.success(t('MediaSession "{name}" created', { name: created.name }))
      setCreateOpen(false)
      setCreateName('')
      setCreateMixLabel('')
      await loadMediaSessions()
    } catch (err) {
      toast.error(err instanceof Error ? t('Create failed: {error}', { error: err.message }) : t('Create failed'))
    } finally {
      setCreating(false)
    }
  }

  const openEdit = (session: MediaSessionConfig) => {
    setEditingMediaSession(session)
    setEditTab('visual')
    setEditName(session.name)
    setEditEndpointLimit(String(session.endpointLimit))
    setEditInputLimit(String(session.inputLimit))
    setEditRoles(
      Array.isArray(session.roles)
        ? session.roles.map((r) => ({
            role: r.role,
            publish: { audio: Boolean(r.publish?.audio), video: Boolean(r.publish?.video) },
            subscribe: { audio: Boolean(r.subscribe?.audio), video: Boolean(r.subscribe?.video) },
          }))
        : [],
    )
    setEditJson(JSON.stringify(session, null, 2))
  }

  const toggleRolePermission = (
    idx: number,
    section: 'publish' | 'subscribe',
    kind: 'audio' | 'video',
    checked: boolean,
  ) => {
    setEditRoles((prev) => {
      const next = prev.map((item, i) =>
        i === idx
          ? {
              ...item,
              [section]: { ...item[section], [kind]: checked },
            }
          : item,
      )
      return next
    })
  }

  const handleSaveEdit = async () => {
    if (!editingMediaSession) return
    setSavingEdit(true)
    try {
      let patch: Partial<MediaSessionConfig>
      if (editTab === 'json') {
        patch = JSON.parse(editJson) as Partial<MediaSessionConfig>
      } else {
        patch = {
          name: editName.trim() || editingMediaSession.name,
          endpointLimit: Number(editEndpointLimit) || editingMediaSession.endpointLimit,
          inputLimit: Number(editInputLimit) || editingMediaSession.inputLimit,
          roles: editRoles,
        }
      }
      await client.updateMediaSession(editingMediaSession._id, patch)
      toast.success(t('MediaSession configuration updated'))
      setEditingMediaSession(null)
      await loadMediaSessions()
    } catch (err) {
      toast.error(err instanceof Error ? t('Update failed: {error}', { error: err.message }) : t('Update failed'))
    } finally {
      setSavingEdit(false)
    }
  }

  const handleConfirmDelete = async () => {
    if (!deletingMediaSession) return
    setDeleting(true)
    try {
      await client.deleteMediaSession(deletingMediaSession._id)
      toast.success(t('MediaSession "{name}" deleted', { name: deletingMediaSession.name }))
      setDeletingMediaSession(null)
      await loadMediaSessions()
    } catch (err) {
      toast.error(err instanceof Error ? t('Delete failed: {error}', { error: err.message }) : t('Delete failed'))
    } finally {
      setDeleting(false)
    }
  }

  return (
    <div className="space-y-6">
      {/* Header */}
      <div className="flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
        <div>
          <h1 className="text-2xl font-semibold tracking-tight">{t('MediaSession Management')}</h1>
          <p className="text-sm text-muted-foreground mt-1">
            {t('Manage meeting session configuration, role permissions and mixed views, and open the per-session workbench.')}
          </p>
        </div>
        <Button onClick={() => setCreateOpen(true)} id="btn-sessions-create">
          <Plus className="size-4" />
          {t('Create MediaSession')}
        </Button>
      </div>

      {/* Filter Toolbar */}
      <div className="flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
        <div className="relative w-full sm:max-w-sm">
          <Search className="size-4 text-muted-foreground absolute left-3 top-1/2 -translate-y-1/2" />
          <Input
            placeholder={t('Search by session name or _id...')}
            value={search}
            onChange={(e) => setSearch(e.target.value)}
            className="pl-9"
            id="input-sessions-search"
          />
        </div>
        <div className="text-xs text-muted-foreground tabular-nums">
          {t('{shown} / {total} sessions', { shown: filteredMediaSessions.length, total: sessions.length })}
        </div>
      </div>

      {/* Table Card */}
      <Card>
        <CardContent className="p-0">
          {loading ? (
            <div className="space-y-3 p-6">
              <Skeleton className="h-10 w-full" />
              <Skeleton className="h-10 w-full" />
              <Skeleton className="h-10 w-full" />
            </div>
          ) : error ? (
            <div className="py-12 text-center px-6">
              <p className="text-sm font-medium text-destructive">{t('Load failed: {error}', { error })}</p>
              <Button variant="outline" size="sm" className="mt-3" onClick={() => void loadMediaSessions()}>
                {t('Retry')}
              </Button>
            </div>
          ) : filteredMediaSessions.length === 0 ? (
            <div className="flex flex-col items-center justify-center py-14 text-center px-6">
              <Video className="size-8 text-muted-foreground/50 mb-2" />
              <p className="text-sm font-medium">{search ? t('No matching sessions') : t('No sessions')}</p>
              <p className="text-xs text-muted-foreground mt-1 mb-4">
                {search ? t('Try clearing filters or using a different keyword.') : t('Click the button in the top right to create your first meeting session.')}
              </p>
              {!search && (
                <Button size="sm" onClick={() => setCreateOpen(true)}>
                  <Plus className="size-3.5" /> {t('Create MediaSession')}
                </Button>
              )}
            </div>
          ) : (
            <Table>
              <TableHeader>
                <TableRow>
                  <TableHead>{t('Name')}</TableHead>
                  <TableHead>{t('MediaSession ID')}</TableHead>
                  <TableHead className="text-right">{t('Endpoints')}</TableHead>
                  <TableHead className="text-right">{t('Inputs')}</TableHead>
                  <TableHead className="text-right">{t('Roles')}</TableHead>
                  <TableHead>{t('Mixed Views')}</TableHead>
                  <TableHead className="text-right">{t('Actions')}</TableHead>
                </TableRow>
              </TableHeader>
              <TableBody>
                {filteredMediaSessions.map((session) => (
                  <TableRow key={session._id}>
                    <TableCell className="font-medium">{session.name}</TableCell>
                    <TableCell>
                      <div className="flex items-center gap-1 font-mono text-xs text-muted-foreground">
                        <span className="max-w-[160px] truncate">{session._id}</span>
                        <CopyButton value={session._id} label={t('Copy session ID')} />
                      </div>
                    </TableCell>
                    <TableCell className="text-right tabular-nums">{session.endpointLimit}</TableCell>
                    <TableCell className="text-right tabular-nums">{session.inputLimit}</TableCell>
                    <TableCell className="text-right tabular-nums">
                      <Badge variant="outline">{session.roles?.length ?? 0}</Badge>
                    </TableCell>
                    <TableCell>
                      <div className="flex flex-wrap gap-1">
                        {session.views && session.views.length > 0 ? (
                          session.views.map((v) => (
                            <Badge key={v.label} variant="secondary" className="font-mono text-[11px]">
                              {v.label}
                            </Badge>
                          ))
                        ) : (
                          <span className="text-xs text-muted-foreground">—</span>
                        )}
                      </div>
                    </TableCell>
                    <TableCell className="text-right">
                      <div className="inline-flex items-center gap-1">
                        <Button
                          variant="outline"
                          size="sm"
                          onClick={() => onOpenMediaSession(session._id)}
                          id={`btn-enter-session-${session._id}`}
                        >
                          <FolderOpen className="size-3.5" />
                          {t('Enter')}
                        </Button>
                        <Button
                          variant="ghost"
                          size="icon-sm"
                          onClick={() => openEdit(session)}
                          title={t('Edit configuration')}
                        >
                          <Edit3 className="size-3.5" />
                        </Button>
                        <Button
                          variant="ghost"
                          size="icon-sm"
                          onClick={() => setDeletingMediaSession(session)}
                          className="text-destructive hover:text-destructive"
                          title={t('Delete session')}
                        >
                          <Trash2 className="size-3.5" />
                        </Button>
                      </div>
                    </TableCell>
                  </TableRow>
                ))}
              </TableBody>
            </Table>
          )}
        </CardContent>
      </Card>

      {/* Create MediaSession Dialog */}
      <Dialog open={createOpen} onOpenChange={setCreateOpen}>
        <DialogContent className="sm:max-w-[460px]">
          <form onSubmit={handleCreate}>
            <DialogHeader>
              <DialogTitle>{t('Create MediaSession')}</DialogTitle>
              <DialogDescription>{t('After creation, issue tokens or edit full role/view configuration in the workbench.')}</DialogDescription>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="session-create-name">{t('MediaSession Name')}</Label>
                <Input
                  id="session-create-name"
                  placeholder={t('e.g. demo-session')}
                  value={createName}
                  onChange={(e) => setCreateName(e.target.value)}
                  autoFocus
                />
              </div>
              <div className="grid grid-cols-2 gap-3">
                <div className="grid gap-1.5">
                  <Label htmlFor="session-create-part">{t('Endpoint Limit')}</Label>
                  <Input
                    id="session-create-part"
                    type="number"
                    min={1}
                    value={createEndpointLimit}
                    onChange={(e) => setCreateEndpointLimit(e.target.value)}
                  />
                </div>
                <div className="grid gap-1.5">
                  <Label htmlFor="session-create-input">{t('Input Limit')}</Label>
                  <Input
                    id="session-create-input"
                    type="number"
                    min={1}
                    value={createInputLimit}
                    onChange={(e) => setCreateInputLimit(e.target.value)}
                  />
                </div>
              </div>
              <div className="grid gap-1.5">
                <Label htmlFor="session-create-view">{t('Initial mixed view label (optional)')}</Label>
                <Input
                  id="session-create-view"
                  placeholder={t('e.g. common (leave empty to skip the default mixed view)')}
                  value={createMixLabel}
                  onChange={(e) => setCreateMixLabel(e.target.value)}
                  className="font-mono text-xs"
                />
              </div>
            </div>
            <DialogFooter>
              <Button type="button" variant="ghost" onClick={() => setCreateOpen(false)}>
                {t('Cancel')}
              </Button>
              <Button type="submit" disabled={creating} id="btn-sessions-create-submit">
                {creating ? t('Creating...') : t('Create')}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>

      {/* Edit MediaSession Dialog */}
      <Dialog open={editingMediaSession !== null} onOpenChange={(open) => !open && setEditingMediaSession(null)}>
        <DialogContent className="sm:max-w-[600px]">
          <DialogHeader>
            <DialogTitle>{t('Edit MediaSession Configuration')}</DialogTitle>
            <DialogDescription className="font-mono text-xs">{editingMediaSession?._id}</DialogDescription>
          </DialogHeader>

          <Tabs value={editTab} onValueChange={setEditTab}>
            <TabsList>
              <TabsTrigger value="visual">{t('Visual Form')}</TabsTrigger>
              <TabsTrigger value="json">{t('Raw JSON')}</TabsTrigger>
            </TabsList>

            <TabsContent value="visual" className="space-y-4">
              <div className="grid gap-1.5">
                <Label htmlFor="session-edit-name">{t('MediaSession Name')}</Label>
                <Input
                  id="session-edit-name"
                  value={editName}
                  onChange={(e) => setEditName(e.target.value)}
                />
              </div>
              <div className="grid grid-cols-2 gap-3">
                <div className="grid gap-1.5">
                  <Label htmlFor="session-edit-part">{t('Endpoint Limit')}</Label>
                  <Input
                    id="session-edit-part"
                    type="number"
                    min={1}
                    value={editEndpointLimit}
                    onChange={(e) => setEditEndpointLimit(e.target.value)}
                  />
                </div>
                <div className="grid gap-1.5">
                  <Label htmlFor="session-edit-input">{t('Input Limit')}</Label>
                  <Input
                    id="session-edit-input"
                    type="number"
                    min={1}
                    value={editInputLimit}
                    onChange={(e) => setEditInputLimit(e.target.value)}
                  />
                </div>
              </div>

              <div className="space-y-2">
                <Label>{t('Role Permission Matrix')}</Label>
                {editRoles.length === 0 ? (
                  <p className="text-xs text-muted-foreground rounded-md border p-3">{t('No custom roles')}</p>
                ) : (
                  <div className="rounded-lg border divide-y">
                    {editRoles.map((r, idx) => (
                      <div key={r.role} className="grid grid-cols-1 gap-2 p-3 sm:grid-cols-5 sm:items-center text-xs">
                        <div className="font-mono font-medium sm:col-span-1">{r.role}</div>
                        <label className="flex items-center justify-between sm:justify-start gap-2">
                          <span className="text-muted-foreground">{t('Publish Audio')}</span>
                          <Switch
                            checked={r.publish.audio}
                            onCheckedChange={(c) => toggleRolePermission(idx, 'publish', 'audio', c)}
                          />
                        </label>
                        <label className="flex items-center justify-between sm:justify-start gap-2">
                          <span className="text-muted-foreground">{t('Publish Video')}</span>
                          <Switch
                            checked={r.publish.video}
                            onCheckedChange={(c) => toggleRolePermission(idx, 'publish', 'video', c)}
                          />
                        </label>
                        <label className="flex items-center justify-between sm:justify-start gap-2">
                          <span className="text-muted-foreground">{t('Subscribe Audio')}</span>
                          <Switch
                            checked={r.subscribe.audio}
                            onCheckedChange={(c) => toggleRolePermission(idx, 'subscribe', 'audio', c)}
                          />
                        </label>
                        <label className="flex items-center justify-between sm:justify-start gap-2">
                          <span className="text-muted-foreground">{t('Subscribe Video')}</span>
                          <Switch
                            checked={r.subscribe.video}
                            onCheckedChange={(c) => toggleRolePermission(idx, 'subscribe', 'video', c)}
                          />
                        </label>
                      </div>
                    ))}
                  </div>
                )}
              </div>
            </TabsContent>

            <TabsContent value="json">
              <Textarea
                value={editJson}
                onChange={(e) => setEditJson(e.target.value)}
                rows={14}
                className="font-mono text-xs"
              />
            </TabsContent>
          </Tabs>

          <DialogFooter>
            <Button variant="ghost" onClick={() => setEditingMediaSession(null)}>
              {t('Cancel')}
            </Button>
            <Button onClick={handleSaveEdit} disabled={savingEdit}>
              {savingEdit ? t('Saving...') : t('Save Configuration')}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>

      {/* Delete MediaSession Confirmation */}
      <Dialog open={deletingMediaSession !== null} onOpenChange={(open) => !open && setDeletingMediaSession(null)}>
        <DialogContent className="sm:max-w-[420px]">
          <DialogHeader>
            <DialogTitle>{t('Delete session?')}</DialogTitle>
            <DialogDescription>
              {t('This will delete session "{name}"', { name: deletingMediaSession?.name ?? '' })} (<span className="font-mono text-xs">{deletingMediaSession?._id}</span>). {t('This action cannot be undone.')}
            </DialogDescription>
          </DialogHeader>
          <DialogFooter>
            <Button variant="ghost" onClick={() => setDeletingMediaSession(null)}>
              {t('Cancel')}
            </Button>
            <Button variant="destructive" onClick={handleConfirmDelete} disabled={deleting}>
              {deleting ? t('Deleting...') : t('Confirm Delete')}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  )
}
