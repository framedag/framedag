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
import type { RoomConfig, RoomRole, RoomView } from '@/lib/types'

interface RoomsPageProps {
  onOpenRoom: (roomId: string) => void
}

export function RoomsPage({ onOpenRoom }: RoomsPageProps) {
  const { t } = useI18n()
  const { client, refreshKey } = useConsole()
  const [rooms, setRooms] = useState<RoomConfig[]>([])
  const [loading, setLoading] = useState(true)
  const [search, setSearch] = useState('')
  const [error, setError] = useState<string | null>(null)

  // Create Dialog
  const [createOpen, setCreateOpen] = useState(false)
  const [creating, setCreating] = useState(false)
  const [createName, setCreateName] = useState('')
  const [createParticipantLimit, setCreateParticipantLimit] = useState('50')
  const [createInputLimit, setCreateInputLimit] = useState('20')
  const [createMixLabel, setCreateMixLabel] = useState('')

  // Edit Dialog
  const [editingRoom, setEditingRoom] = useState<RoomConfig | null>(null)
  const [editTab, setEditTab] = useState('visual')
  const [editName, setEditName] = useState('')
  const [editParticipantLimit, setEditParticipantLimit] = useState('50')
  const [editInputLimit, setEditInputLimit] = useState('20')
  const [editRoles, setEditRoles] = useState<RoomRole[]>([])
  const [editJson, setEditJson] = useState('')
  const [savingEdit, setSavingEdit] = useState(false)

  // Delete Confirm Dialog
  const [deletingRoom, setDeletingRoom] = useState<RoomConfig | null>(null)
  const [deleting, setDeleting] = useState(false)

  const loadRooms = useCallback(async () => {
    setLoading(true)
    setError(null)
    try {
      const list = await client.listRooms(1, 200)
      setRooms(Array.isArray(list) ? list : [])
    } catch (err) {
      setError(err instanceof Error ? err.message : t('Failed to load rooms'))
      setRooms([])
    } finally {
      setLoading(false)
    }
  }, [client, t])

  useEffect(() => {
    void loadRooms()
  }, [loadRooms, refreshKey])

  const filteredRooms = useMemo(() => {
    const q = search.trim().toLowerCase()
    if (!q) return rooms
    return rooms.filter(
      (r) => r.name.toLowerCase().includes(q) || r._id.toLowerCase().includes(q),
    )
  }, [rooms, search])

  const handleCreate = async (e: React.FormEvent) => {
    e.preventDefault()
    const name = createName.trim()
    if (!name) {
      toast.error(t('Please enter a room name'))
      return
    }
    setCreating(true)
    try {
      const views: RoomView[] | undefined = createMixLabel.trim()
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
      const created = await client.createRoom({
        name,
        options: {
          participantLimit: Number(createParticipantLimit) || 50,
          inputLimit: Number(createInputLimit) || 20,
          ...(views ? { views } : {}),
        },
      })
      toast.success(t('Room "{name}" created', { name: created.name }))
      setCreateOpen(false)
      setCreateName('')
      setCreateMixLabel('')
      await loadRooms()
    } catch (err) {
      toast.error(err instanceof Error ? t('Create failed: {error}', { error: err.message }) : t('Create failed'))
    } finally {
      setCreating(false)
    }
  }

  const openEdit = (room: RoomConfig) => {
    setEditingRoom(room)
    setEditTab('visual')
    setEditName(room.name)
    setEditParticipantLimit(String(room.participantLimit))
    setEditInputLimit(String(room.inputLimit))
    setEditRoles(
      Array.isArray(room.roles)
        ? room.roles.map((r) => ({
            role: r.role,
            publish: { audio: Boolean(r.publish?.audio), video: Boolean(r.publish?.video) },
            subscribe: { audio: Boolean(r.subscribe?.audio), video: Boolean(r.subscribe?.video) },
          }))
        : [],
    )
    setEditJson(JSON.stringify(room, null, 2))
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
    if (!editingRoom) return
    setSavingEdit(true)
    try {
      let patch: Partial<RoomConfig>
      if (editTab === 'json') {
        patch = JSON.parse(editJson) as Partial<RoomConfig>
      } else {
        patch = {
          name: editName.trim() || editingRoom.name,
          participantLimit: Number(editParticipantLimit) || editingRoom.participantLimit,
          inputLimit: Number(editInputLimit) || editingRoom.inputLimit,
          roles: editRoles,
        }
      }
      await client.updateRoom(editingRoom._id, patch)
      toast.success(t('Room configuration updated'))
      setEditingRoom(null)
      await loadRooms()
    } catch (err) {
      toast.error(err instanceof Error ? t('Update failed: {error}', { error: err.message }) : t('Update failed'))
    } finally {
      setSavingEdit(false)
    }
  }

  const handleConfirmDelete = async () => {
    if (!deletingRoom) return
    setDeleting(true)
    try {
      await client.deleteRoom(deletingRoom._id)
      toast.success(t('Room "{name}" deleted', { name: deletingRoom.name }))
      setDeletingRoom(null)
      await loadRooms()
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
          <h1 className="text-2xl font-semibold tracking-tight">{t('Room Management')}</h1>
          <p className="text-sm text-muted-foreground mt-1">
            {t('Manage meeting room configuration, role permissions and mixed views, and open the per-room workbench.')}
          </p>
        </div>
        <Button onClick={() => setCreateOpen(true)} id="btn-rooms-create">
          <Plus className="size-4" />
          {t('Create Room')}
        </Button>
      </div>

      {/* Filter Toolbar */}
      <div className="flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
        <div className="relative w-full sm:max-w-sm">
          <Search className="size-4 text-muted-foreground absolute left-3 top-1/2 -translate-y-1/2" />
          <Input
            placeholder={t('Search by room name or _id...')}
            value={search}
            onChange={(e) => setSearch(e.target.value)}
            className="pl-9"
            id="input-rooms-search"
          />
        </div>
        <div className="text-xs text-muted-foreground tabular-nums">
          {t('{shown} / {total} rooms', { shown: filteredRooms.length, total: rooms.length })}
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
              <Button variant="outline" size="sm" className="mt-3" onClick={() => void loadRooms()}>
                {t('Retry')}
              </Button>
            </div>
          ) : filteredRooms.length === 0 ? (
            <div className="flex flex-col items-center justify-center py-14 text-center px-6">
              <Video className="size-8 text-muted-foreground/50 mb-2" />
              <p className="text-sm font-medium">{search ? t('No matching rooms') : t('No rooms')}</p>
              <p className="text-xs text-muted-foreground mt-1 mb-4">
                {search ? t('Try clearing filters or using a different keyword.') : t('Click the button in the top right to create your first meeting room.')}
              </p>
              {!search && (
                <Button size="sm" onClick={() => setCreateOpen(true)}>
                  <Plus className="size-3.5" /> {t('Create Room')}
                </Button>
              )}
            </div>
          ) : (
            <Table>
              <TableHeader>
                <TableRow>
                  <TableHead>{t('Name')}</TableHead>
                  <TableHead>{t('Room ID')}</TableHead>
                  <TableHead className="text-right">{t('Participants')}</TableHead>
                  <TableHead className="text-right">{t('Inputs')}</TableHead>
                  <TableHead className="text-right">{t('Roles')}</TableHead>
                  <TableHead>{t('Mixed Views')}</TableHead>
                  <TableHead className="text-right">{t('Actions')}</TableHead>
                </TableRow>
              </TableHeader>
              <TableBody>
                {filteredRooms.map((room) => (
                  <TableRow key={room._id}>
                    <TableCell className="font-medium">{room.name}</TableCell>
                    <TableCell>
                      <div className="flex items-center gap-1 font-mono text-xs text-muted-foreground">
                        <span className="max-w-[160px] truncate">{room._id}</span>
                        <CopyButton value={room._id} label={t('Copy room ID')} />
                      </div>
                    </TableCell>
                    <TableCell className="text-right tabular-nums">{room.participantLimit}</TableCell>
                    <TableCell className="text-right tabular-nums">{room.inputLimit}</TableCell>
                    <TableCell className="text-right tabular-nums">
                      <Badge variant="outline">{room.roles?.length ?? 0}</Badge>
                    </TableCell>
                    <TableCell>
                      <div className="flex flex-wrap gap-1">
                        {room.views && room.views.length > 0 ? (
                          room.views.map((v) => (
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
                          onClick={() => onOpenRoom(room._id)}
                          id={`btn-enter-room-${room._id}`}
                        >
                          <FolderOpen className="size-3.5" />
                          {t('Enter')}
                        </Button>
                        <Button
                          variant="ghost"
                          size="icon-sm"
                          onClick={() => openEdit(room)}
                          title={t('Edit configuration')}
                        >
                          <Edit3 className="size-3.5" />
                        </Button>
                        <Button
                          variant="ghost"
                          size="icon-sm"
                          onClick={() => setDeletingRoom(room)}
                          className="text-destructive hover:text-destructive"
                          title={t('Delete room')}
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

      {/* Create Room Dialog */}
      <Dialog open={createOpen} onOpenChange={setCreateOpen}>
        <DialogContent className="sm:max-w-[460px]">
          <form onSubmit={handleCreate}>
            <DialogHeader>
              <DialogTitle>{t('Create Room')}</DialogTitle>
              <DialogDescription>{t('After creation, issue tokens or edit full role/view configuration in the workbench.')}</DialogDescription>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="room-create-name">{t('Room Name')}</Label>
                <Input
                  id="room-create-name"
                  placeholder={t('e.g. demo-conference')}
                  value={createName}
                  onChange={(e) => setCreateName(e.target.value)}
                  autoFocus
                />
              </div>
              <div className="grid grid-cols-2 gap-3">
                <div className="grid gap-1.5">
                  <Label htmlFor="room-create-part">{t('Participant Limit')}</Label>
                  <Input
                    id="room-create-part"
                    type="number"
                    min={1}
                    value={createParticipantLimit}
                    onChange={(e) => setCreateParticipantLimit(e.target.value)}
                  />
                </div>
                <div className="grid gap-1.5">
                  <Label htmlFor="room-create-input">{t('Input Limit')}</Label>
                  <Input
                    id="room-create-input"
                    type="number"
                    min={1}
                    value={createInputLimit}
                    onChange={(e) => setCreateInputLimit(e.target.value)}
                  />
                </div>
              </div>
              <div className="grid gap-1.5">
                <Label htmlFor="room-create-view">{t('Initial mixed view label (optional)')}</Label>
                <Input
                  id="room-create-view"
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
              <Button type="submit" disabled={creating} id="btn-rooms-create-submit">
                {creating ? t('Creating...') : t('Create')}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>

      {/* Edit Room Dialog */}
      <Dialog open={editingRoom !== null} onOpenChange={(open) => !open && setEditingRoom(null)}>
        <DialogContent className="sm:max-w-[600px]">
          <DialogHeader>
            <DialogTitle>{t('Edit Room Configuration')}</DialogTitle>
            <DialogDescription className="font-mono text-xs">{editingRoom?._id}</DialogDescription>
          </DialogHeader>

          <Tabs value={editTab} onValueChange={setEditTab}>
            <TabsList>
              <TabsTrigger value="visual">{t('Visual Form')}</TabsTrigger>
              <TabsTrigger value="json">{t('Raw JSON')}</TabsTrigger>
            </TabsList>

            <TabsContent value="visual" className="space-y-4">
              <div className="grid gap-1.5">
                <Label htmlFor="room-edit-name">{t('Room Name')}</Label>
                <Input
                  id="room-edit-name"
                  value={editName}
                  onChange={(e) => setEditName(e.target.value)}
                />
              </div>
              <div className="grid grid-cols-2 gap-3">
                <div className="grid gap-1.5">
                  <Label htmlFor="room-edit-part">{t('Participant Limit')}</Label>
                  <Input
                    id="room-edit-part"
                    type="number"
                    min={1}
                    value={editParticipantLimit}
                    onChange={(e) => setEditParticipantLimit(e.target.value)}
                  />
                </div>
                <div className="grid gap-1.5">
                  <Label htmlFor="room-edit-input">{t('Input Limit')}</Label>
                  <Input
                    id="room-edit-input"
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
            <Button variant="ghost" onClick={() => setEditingRoom(null)}>
              {t('Cancel')}
            </Button>
            <Button onClick={handleSaveEdit} disabled={savingEdit}>
              {savingEdit ? t('Saving...') : t('Save Configuration')}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>

      {/* Delete Room Confirmation */}
      <Dialog open={deletingRoom !== null} onOpenChange={(open) => !open && setDeletingRoom(null)}>
        <DialogContent className="sm:max-w-[420px]">
          <DialogHeader>
            <DialogTitle>{t('Delete room?')}</DialogTitle>
            <DialogDescription>
              {t('This will delete room "{name}"', { name: deletingRoom?.name ?? '' })} (<span className="font-mono text-xs">{deletingRoom?._id}</span>). {t('This action cannot be undone.')}
            </DialogDescription>
          </DialogHeader>
          <DialogFooter>
            <Button variant="ghost" onClick={() => setDeletingRoom(null)}>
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
