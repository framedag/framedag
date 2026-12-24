import { useCallback, useEffect, useState } from 'react'
import {
  Activity,
  AlertTriangle,
  ArrowRight,
  KeyRound,
  Plus,
  Server,
  ShieldCheck,
  Video,
} from 'lucide-react'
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
import { Skeleton } from '@/components/ui/skeleton'
import {
  Table,
  TableBody,
  TableCell,
  TableHead,
  TableHeader,
  TableRow,
} from '@/components/ui/table'
import { useConsole } from '@/context/ConsoleContext'
import { useI18n } from '@/i18n/I18nContext'
import { parsePrometheusText } from '@/lib/prometheus'
import type { ApiKeyRecord, MediaSessionConfig } from '@/lib/types'

interface OverviewPageProps {
  onOpenMediaSession: (sessionId: string) => void
  onNavigateMediaSessions: () => void
  onNavigateApiKeys: () => void
  onNavigateMetrics: () => void
}

const CLUSTER_MODULES = [
  { name: 'framedag_cluster_manager', port: '10080', role: 'Node registration, heartbeat and load balancing' },
  { name: 'framedag_webrtc_agent', port: '50051', role: 'WebRTC M161 media ingress and transport' },
  { name: 'framedag_audio_agent', port: '50052', role: 'Audio mixing and codec pipeline' },
  { name: 'framedag_video_agent', port: '50053', role: 'Video mixing and transcoding pipeline' },
  { name: 'framedag_media_hub', port: '50054', role: 'MediaSession state machine, signaling and cascading' },
  { name: 'framedag_recording_agent', port: '50055', role: 'Server-side MP4/MKV recording' },
  { name: 'framedag_streaming_agent', port: '50056', role: 'RTMP/HLS/RTSP ingest and egress' },
  { name: 'framedag_analytics_agent', port: '50057', role: 'Standalone AI video analytics process' },
  { name: 'framedag_sip_gateway', port: '50058 / 5060', role: 'SIP signaling and RTP bridging' },
  { name: 'framedag_management_api', port: '3000', role: 'Control plane REST, Ed25519 JWKS and OIDC' },
  { name: 'framedag_portal', port: '8080', role: 'WS/WSS signaling and WHIP/WHEP gateway' },
]

export function OverviewPage({
  onOpenMediaSession,
  onNavigateMediaSessions,
  onNavigateApiKeys,
  onNavigateMetrics,
}: OverviewPageProps) {
  const { t, formatNumber: formatLocaleNumber } = useI18n()
  const formatNumber = (n: number) =>
    Math.abs(n) >= 1000 ? formatLocaleNumber(n, { maximumFractionDigits: 2 }) : Number.isInteger(n) ? String(n) : n.toFixed(2)
  const { client, user, status, lastError, refreshKey, setConnectionDialogOpen, enterDemoMode, hasScope } =
    useConsole()

  const [loading, setLoading] = useState(true)
  const [sessions, setMediaSessions] = useState<MediaSessionConfig[]>([])
  const [apiKeys, setApiKeys] = useState<ApiKeyRecord[]>([])
  const [apiRequests, setApiRequests] = useState<number>(0)
  const [tokensIssued, setTokensIssued] = useState<number>(0)
  const [loadError, setLoadError] = useState<string | null>(null)

  const [createOpen, setCreateOpen] = useState(false)
  const [creating, setCreating] = useState(false)
  const [newName, setNewName] = useState('')
  const [newEndpointLimit, setNewEndpointLimit] = useState('50')
  const [newInputLimit, setNewInputLimit] = useState('20')

  const fetchOverview = useCallback(async () => {
    setLoading(true)
    setLoadError(null)
    try {
      const [sessionRes, keyRes, metricsRes] = await Promise.allSettled([
        client.listMediaSessions(1, 50),
        hasScope('keys:manage') ? client.listApiKeys() : Promise.resolve([]),
        client.getMetrics(),
      ])

      if (sessionRes.status === 'fulfilled') {
        setMediaSessions(Array.isArray(sessionRes.value) ? sessionRes.value : [])
      } else {
        setMediaSessions([])
        setLoadError(sessionRes.reason instanceof Error ? sessionRes.reason.message : t('Failed to load sessions'))
      }

      if (keyRes.status === 'fulfilled') {
        setApiKeys(Array.isArray(keyRes.value) ? keyRes.value : [])
      } else {
        setApiKeys([])
      }

      if (metricsRes.status === 'fulfilled') {
        const parsed = parsePrometheusText(metricsRes.value, 'management_api')
        const reqTotal = parsed
          .filter((m) => m.name.includes('http_requests_total'))
          .reduce((sum, m) => sum + m.value, 0)
        const tokTotal = parsed
          .filter((m) => m.name.includes('tokens_issued') || m.name.includes('token_issued'))
          .reduce((sum, m) => sum + m.value, 0)
        setApiRequests(reqTotal)
        setTokensIssued(tokTotal)
      }
    } finally {
      setLoading(false)
    }
  }, [client, hasScope, t])

  useEffect(() => {
    void fetchOverview()
  }, [fetchOverview, refreshKey])

  const handleQuickCreateMediaSession = async (e: React.FormEvent) => {
    e.preventDefault()
    const name = newName.trim()
    if (!name) {
      toast.error(t('Please enter a session name'))
      return
    }
    setCreating(true)
    try {
      const created = await client.createMediaSession({
        name,
        options: {
          endpointLimit: Number(newEndpointLimit) || 50,
          inputLimit: Number(newInputLimit) || 20,
        },
      })
      toast.success(t('Created session "{name}"', { name: created.name }))
      setCreateOpen(false)
      setNewName('')
      await fetchOverview()
    } catch (err) {
      toast.error(err instanceof Error ? t('Create failed: {error}', { error: err.message }) : t('Failed to create session'))
    } finally {
      setCreating(false)
    }
  }

  return (
    <div className="space-y-6">
      {/* Header */}
      <div className="flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
        <div>
          <h1 className="text-2xl font-semibold tracking-tight">{t('Cluster Overview')}</h1>
          <p className="text-sm text-muted-foreground mt-1">
            {t('Monitor the pure C++20 FrameDAG control plane, active sessions and service credential summary.')}
          </p>
        </div>
        <div className="flex items-center gap-2">
          <Button variant="outline" onClick={() => setConnectionDialogOpen(true)}>
            <ShieldCheck className="size-4" />
            {t('Connection Settings')}
          </Button>
          <Button onClick={() => setCreateOpen(true)} id="btn-overview-create-session">
            <Plus className="size-4" />
            {t('Create MediaSession')}
          </Button>
        </div>
      </div>

      {/* Disconnected Alert Banner */}
      {status === 'disconnected' && (
        <div className="flex flex-col gap-3 rounded-lg border border-destructive/30 bg-destructive/5 p-4 sm:flex-row sm:items-center sm:justify-between">
          <div className="flex items-start gap-3">
            <AlertTriangle className="size-4 text-destructive mt-0.5 shrink-0" />
            <div className="space-y-0.5 text-sm">
              <div className="font-medium text-foreground">{t('Unable to connect to Management API')}</div>
              <div className="text-xs text-muted-foreground">
                {lastError ?? loadError ?? t('Check the API URL, CORS configuration or sign-in state.')}
              </div>
            </div>
          </div>
          <div className="flex items-center gap-2 shrink-0">
            <Button size="sm" variant="outline" onClick={() => setConnectionDialogOpen(true)}>
              {t('Configure Endpoint')}
            </Button>
            <Button
              size="sm"
              onClick={enterDemoMode}
              id="btn-enable-demo"
            >
              {t('Enable Demo Mode')}
            </Button>
          </div>
        </div>
      )}

      {/* KPI Strip */}
      <div className="grid grid-cols-1 gap-4 sm:grid-cols-2 xl:grid-cols-4">
        <Card>
          <CardHeader className="pb-2">
            <CardDescription className="flex items-center justify-between">
              <span>{t('Active MediaSessions')}</span>
              <Video className="size-4 text-muted-foreground" />
            </CardDescription>
            <CardTitle className="text-2xl tabular-nums">
              {loading ? <Skeleton className="h-8 w-16" /> : formatNumber(sessions.length)}
            </CardTitle>
          </CardHeader>
          <CardContent>
            <button
              type="button"
              onClick={onNavigateMediaSessions}
              className="text-xs text-muted-foreground hover:text-foreground inline-flex items-center gap-1 cursor-pointer"
            >
              {t('Open MediaSession Management')} <ArrowRight className="size-3" />
            </button>
          </CardContent>
        </Card>

        <Card>
          <CardHeader className="pb-2">
            <CardDescription className="flex items-center justify-between">
              <span>API Keys</span>
              <KeyRound className="size-4 text-muted-foreground" />
            </CardDescription>
            <CardTitle className="text-2xl tabular-nums">
              {loading ? (
                <Skeleton className="h-8 w-16" />
              ) : hasScope('keys:manage') ? (
                formatNumber(apiKeys.length)
              ) : (
                '—'
              )}
            </CardTitle>
          </CardHeader>
          <CardContent>
            <button
              type="button"
              onClick={onNavigateApiKeys}
              className="text-xs text-muted-foreground hover:text-foreground inline-flex items-center gap-1 cursor-pointer"
            >
              {t('Manage Scoped API Keys')} <ArrowRight className="size-3" />
            </button>
          </CardContent>
        </Card>

        <Card>
          <CardHeader className="pb-2">
            <CardDescription className="flex items-center justify-between">
              <span>{t('Total API Requests')}</span>
              <Activity className="size-4 text-muted-foreground" />
            </CardDescription>
            <CardTitle className="text-2xl tabular-nums">
              {loading ? <Skeleton className="h-8 w-20" /> : formatNumber(apiRequests)}
            </CardTitle>
          </CardHeader>
          <CardContent>
            <button
              type="button"
              onClick={onNavigateMetrics}
              className="text-xs text-muted-foreground hover:text-foreground inline-flex items-center gap-1 cursor-pointer"
            >
              {t('View Prometheus Metrics')} <ArrowRight className="size-3" />
            </button>
          </CardContent>
        </Card>

        <Card>
          <CardHeader className="pb-2">
            <CardDescription className="flex items-center justify-between">
              <span>{t('Tokens Issued')}</span>
              <ShieldCheck className="size-4 text-muted-foreground" />
            </CardDescription>
            <CardTitle className="text-2xl tabular-nums">
              {loading ? <Skeleton className="h-8 w-16" /> : formatNumber(tokensIssued)}
            </CardTitle>
          </CardHeader>
          <CardContent>
            <span className="text-xs text-muted-foreground">
              {t('Current identity')}: <span className="font-mono">{user?.name ?? '—'}</span>
            </span>
          </CardContent>
        </Card>
      </div>

      {/* Main Split: MediaSessions Quick Table + Architecture */}
      <div className="grid grid-cols-1 gap-6 xl:grid-cols-3">
        <Card className="xl:col-span-2">
          <CardHeader className="flex flex-row items-center justify-between gap-2 pb-3">
            <div>
              <CardTitle>{t('Quick MediaSession Access')}</CardTitle>
              <CardDescription className="mt-1">{t('Open any session to manage endpoints, media streams, recording and tokens')}</CardDescription>
            </div>
            <Button variant="ghost" size="sm" onClick={onNavigateMediaSessions}>
              {t('All MediaSessions')} <ArrowRight className="size-3.5" />
            </Button>
          </CardHeader>
          <CardContent className="p-0">
            {loading ? (
              <div className="space-y-3 p-6 pt-2">
                <Skeleton className="h-10 w-full" />
                <Skeleton className="h-10 w-full" />
                <Skeleton className="h-10 w-full" />
              </div>
            ) : sessions.length === 0 ? (
              <div className="flex flex-col items-center justify-center py-12 text-center px-6">
                <Video className="size-8 text-muted-foreground/50 mb-2" />
                <p className="text-sm font-medium">{t('No sessions yet')}</p>
                <p className="text-xs text-muted-foreground mt-1 mb-4">
                  {t('Create a meeting session to issue tokens and connect WebRTC / WHIP / WHEP streams.')}
                </p>
                <Button size="sm" onClick={() => setCreateOpen(true)}>
                  <Plus className="size-3.5" /> {t('Create First MediaSession')}
                </Button>
              </div>
            ) : (
              <Table>
                <TableHeader>
                  <TableRow>
                    <TableHead>{t('MediaSession Name')}</TableHead>
                    <TableHead>{t('MediaSession ID')}</TableHead>
                    <TableHead className="text-right">{t('Limits')}</TableHead>
                    <TableHead className="text-right">{t('Views')}</TableHead>
                    <TableHead className="text-right">{t('Actions')}</TableHead>
                  </TableRow>
                </TableHeader>
                <TableBody>
                  {sessions.slice(0, 6).map((session) => (
                    <TableRow key={session._id}>
                      <TableCell className="font-medium">{session.name}</TableCell>
                      <TableCell>
                        <div className="flex items-center gap-1 font-mono text-xs text-muted-foreground">
                          <span className="max-w-[140px] truncate">{session._id}</span>
                          <CopyButton value={session._id} label={t('Copy session ID')} />
                        </div>
                      </TableCell>
                      <TableCell className="text-right tabular-nums text-xs text-muted-foreground">
                        {session.endpointLimit} / {session.inputLimit}
                      </TableCell>
                      <TableCell className="text-right tabular-nums">
                        <Badge variant="secondary">{session.views?.length ?? 0}</Badge>
                      </TableCell>
                      <TableCell className="text-right">
                        <Button
                          variant="outline"
                          size="sm"
                          onClick={() => onOpenMediaSession(session._id)}
                        >
                          {t('Workbench')}
                        </Button>
                      </TableCell>
                    </TableRow>
                  ))}
                </TableBody>
              </Table>
            )}
          </CardContent>
        </Card>

        <Card>
          <CardHeader className="pb-3">
            <CardTitle className="flex items-center gap-2">
              <Server className="size-4 text-muted-foreground" />
              {t('C++20 Service Topology')}
            </CardTitle>
            <CardDescription>{t('11 independent native binary service components')}</CardDescription>
          </CardHeader>
          <CardContent className="p-0">
            <div className="divide-y">
              {CLUSTER_MODULES.map((mod) => (
                <div
                  key={mod.name}
                  className="flex items-center justify-between gap-3 px-6 py-2.5 text-xs"
                >
                  <div className="min-w-0">
                    <div className="font-mono font-medium text-foreground truncate">{mod.name}</div>
                    <div className="text-muted-foreground truncate mt-0.5">{t(mod.role)}</div>
                  </div>
                  <Badge variant="outline" className="font-mono text-[10px] shrink-0 tabular-nums">
                    :{mod.port}
                  </Badge>
                </div>
              ))}
            </div>
          </CardContent>
        </Card>
      </div>

      {/* Quick Create MediaSession Dialog */}
      <Dialog open={createOpen} onOpenChange={setCreateOpen}>
        <DialogContent className="sm:max-w-[440px]">
          <form onSubmit={handleQuickCreateMediaSession}>
            <DialogHeader>
              <DialogTitle>{t('Create Meeting MediaSession')}</DialogTitle>
              <DialogDescription>
                {t('Calls POST /v1/sessions to create a session with default presenter and viewer role permissions.')}
              </DialogDescription>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="quick-session-name">{t('MediaSession Name')}</Label>
                <Input
                  id="quick-session-name"
                  placeholder={t('e.g. weekly-standup')}
                  value={newName}
                  onChange={(e) => setNewName(e.target.value)}
                  autoFocus
                />
              </div>
              <div className="grid grid-cols-2 gap-3">
                <div className="grid gap-1.5">
                  <Label htmlFor="quick-part-limit">{t('Endpoint Limit')}</Label>
                  <Input
                    id="quick-part-limit"
                    type="number"
                    min={1}
                    value={newEndpointLimit}
                    onChange={(e) => setNewEndpointLimit(e.target.value)}
                  />
                </div>
                <div className="grid gap-1.5">
                  <Label htmlFor="quick-input-limit">{t('Input Limit')}</Label>
                  <Input
                    id="quick-input-limit"
                    type="number"
                    min={1}
                    value={newInputLimit}
                    onChange={(e) => setNewInputLimit(e.target.value)}
                  />
                </div>
              </div>
            </div>
            <DialogFooter>
              <Button type="button" variant="ghost" onClick={() => setCreateOpen(false)}>
                {t('Cancel')}
              </Button>
              <Button type="submit" disabled={creating} id="btn-submit-quick-session">
                {creating ? t('Creating...') : t('Create')}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>
    </div>
  )
}
