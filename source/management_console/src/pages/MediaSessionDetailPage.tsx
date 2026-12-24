import { useCallback, useEffect, useState } from 'react'
import {
  ArrowLeft,
  Brain,
  Disc3,
  Globe2,
  Info,
  KeyRound,
  PhoneCall,
  Plus,
  Radio,
  RefreshCw,
  Shield,
  Trash2,
  Users,
  Video,
  Volume2,
  VolumeX,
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
import { ApiError } from '@/lib/api'
import { decodeJwt, type DecodedJwtResult } from '@/lib/jwt'
import type {
  CascadeInfo,
  Endpoint,
  MediaSessionConfig,
  ServerMediaSubscription,
  SipCall,
  MediaStream,
} from '@/lib/types'

interface MediaSessionDetailPageProps {
  sessionId: string
  onBack: () => void
}

function isMediaHubUnavailable(err: unknown): boolean {
  if (err instanceof ApiError && err.status === 503) return true
  if (err instanceof Error && /503|MediaHub agent unavailable/i.test(err.message)) return true
  return false
}

export function MediaSessionDetailPage({ sessionId, onBack }: MediaSessionDetailPageProps) {
  const { t, formatTime } = useI18n()
  const { client, config, refreshKey } = useConsole()
  const [activeTab, setActiveTab] = useState('endpoints')

  const [session, setMediaSession] = useState<MediaSessionConfig | null>(null)
  const [loadingMediaSession, setLoadingMediaSession] = useState(true)
  const [sessionError, setMediaSessionError] = useState<string | null>(null)

  const [agentOffline, setAgentOffline] = useState(false)
  const [endpoints, setEndpoints] = useState<Endpoint[]>([])
  const [mediaStreams, setMediaStreams] = useState<MediaStream[]>([])
  const [recordings, setRecordings] = useState<ServerMediaSubscription[]>([])
  const [streamingOuts, setStreamingOuts] = useState<ServerMediaSubscription[]>([])
  const [analytics, setAnalytics] = useState<ServerMediaSubscription[]>([])
  const [sipCalls, setSipCalls] = useState<SipCall[]>([])
  const [cascades, setCascades] = useState<CascadeInfo[]>([])
  const [loadingLive, setLoadingLive] = useState(false)

  // Token state
  const [tokenUser, setTokenUser] = useState('alice')
  const [tokenRole, setTokenRole] = useState('presenter')
  const [tokenRegion, setTokenRegion] = useState('')
  const [tokenIsp, setTokenIsp] = useState('')
  const [minting, setMinting] = useState(false)
  const [mintedToken, setMintedToken] = useState('')
  const [decodedToken, setDecodedToken] = useState<DecodedJwtResult | null>(null)

  // Edit Endpoint Permission Dialog
  const [editingPart, setEditingPart] = useState<Endpoint | null>(null)
  const [permPubAudio, setPermPubAudio] = useState(true)
  const [permPubVideo, setPermPubVideo] = useState(true)
  const [permSubAudio, setPermSubAudio] = useState(true)
  const [permSubVideo, setPermSubVideo] = useState(true)
  const [savingPerm, setSavingPerm] = useState(false)

  // Streaming In Dialog
  const [streamInOpen, setStreamInOpen] = useState(false)
  const [streamInUrl, setStreamInUrl] = useState('')
  const [streamInTransport, setStreamInTransport] = useState('tcp')
  const [addingStreamIn, setAddingStreamIn] = useState(false)

  // Recording Dialog
  const [recOpen, setRecOpen] = useState(false)
  const [recContainer, setRecContainer] = useState('mp4')
  const [recStreamId, setRecStreamId] = useState('')
  const [recUrl, setRecUrl] = useState('')
  const [startingRec, setStartingRec] = useState(false)

  // Streaming Out Dialog
  const [outOpen, setOutOpen] = useState(false)
  const [outProtocol, setOutProtocol] = useState('rtmp')
  const [outStreamId, setOutStreamId] = useState('')
  const [outUrl, setOutUrl] = useState('')
  const [startingOut, setStartingOut] = useState(false)

  // Analytics Dialog
  const [anaOpen, setAnaOpen] = useState(false)
  const [anaStreamId, setAnaStreamId] = useState('')
  const [anaAlgo, setAnaAlgo] = useState('face-detection')
  const [startingAna, setStartingAna] = useState(false)

  // SIP Call Dialog
  const [sipOpen, setSipOpen] = useState(false)
  const [sipPeer, setSipPeer] = useState('')
  const [callingSip, setCallingSip] = useState(false)

  // Cascade Dialog
  const [casOpen, setCasOpen] = useState(false)
  const [casAddr, setCasAddr] = useState('')
  const [casRemoteMediaSession, setCasRemoteMediaSession] = useState('')
  const [casRemoteStream, setCasRemoteStream] = useState('')
  const [casUseTls, setCasUseTls] = useState(false)
  const [startingCas, setStartingCas] = useState(false)

  const loadMediaSession = useCallback(async () => {
    setLoadingMediaSession(true)
    setMediaSessionError(null)
    try {
      const r = await client.getMediaSession(sessionId)
      setMediaSession(r)
      if (r.roles && r.roles.length > 0) {
        setTokenRole((prev) => (r.roles.some((x) => x.role === prev) ? prev : r.roles[0].role))
      }
    } catch (err) {
      setMediaSessionError(err instanceof Error ? err.message : t('Failed to load session details'))
    } finally {
      setLoadingMediaSession(false)
    }
  }, [client, sessionId, t])

  const loadLiveState = useCallback(async () => {
    setLoadingLive(true)
    let offline = false
    const safeList = async <T,>(fn: () => Promise<T[]>): Promise<T[]> => {
      try {
        const res = await fn()
        return Array.isArray(res) ? res : []
      } catch (err) {
        if (isMediaHubUnavailable(err)) offline = true
        return []
      }
    }

    try {
      const [p, s, r, o, a, sip, cas] = await Promise.all([
        safeList(() => client.listEndpoints(sessionId)),
        safeList(() => client.listMediaStreams(sessionId)),
        safeList(() => client.listRecordings(sessionId)),
        safeList(() => client.listStreamingOuts(sessionId)),
        safeList(() => client.listAnalytics(sessionId)),
        safeList(() => client.listSipCalls(sessionId)),
        safeList(() => client.listCascades(sessionId)),
      ])
      setAgentOffline(offline)
      setEndpoints(p)
      setMediaStreams(s)
      setRecordings(r)
      setStreamingOuts(o)
      setAnalytics(a)
      setSipCalls(sip)
      setCascades(cas)
      if (s.length > 0) {
        setRecStreamId((prev) => prev || s[0].id)
        setOutStreamId((prev) => prev || s[0].id)
        setAnaStreamId((prev) => prev || s[0].id)
      }
    } finally {
      setLoadingLive(false)
    }
  }, [client, sessionId])

  useEffect(() => {
    void loadMediaSession()
    void loadLiveState()
  }, [loadMediaSession, loadLiveState, refreshKey])

  const handleMintToken = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!tokenUser.trim()) {
      toast.error(t('Please enter a username'))
      return
    }
    setMinting(true)
    try {
      const token = await client.createToken(sessionId, {
        user: tokenUser.trim(),
        role: tokenRole.trim() || 'presenter',
        ...(tokenRegion.trim() || tokenIsp.trim()
          ? { preference: { ...(tokenRegion.trim() ? { region: tokenRegion.trim() } : {}), ...(tokenIsp.trim() ? { isp: tokenIsp.trim() } : {}) } }
          : {}),
      })
      setMintedToken(token.trim())
      setDecodedToken(decodeJwt(token.trim()))
      toast.success(t('Token issued'))
    } catch (err) {
      toast.error(err instanceof Error ? t('Issue failed: {error}', { error: err.message }) : t('Issue failed'))
    } finally {
      setMinting(false)
    }
  }

  const openEditPerm = (p: Endpoint) => {
    setEditingPart(p)
    setPermPubAudio(p.permission?.publish?.audio ?? true)
    setPermPubVideo(p.permission?.publish?.video ?? true)
    setPermSubAudio(p.permission?.subscribe?.audio ?? true)
    setPermSubVideo(p.permission?.subscribe?.video ?? true)
  }

  const handleSavePerm = async () => {
    if (!editingPart) return
    setSavingPerm(true)
    try {
      await client.patchEndpoint(sessionId, editingPart.id, {
        permission: {
          publish: { audio: permPubAudio, video: permPubVideo },
          subscribe: { audio: permSubAudio, video: permSubVideo },
        },
      })
      toast.success(t('Endpoint permissions updated'))
      setEditingPart(null)
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? t('Update failed: {error}', { error: err.message }) : t('Update failed'))
    } finally {
      setSavingPerm(false)
    }
  }

  const handleDropEndpoint = async (p: Endpoint) => {
    try {
      await client.dropEndpoint(sessionId, p.id)
      toast.success(t('Removed endpoint "{user}"', { user: p.user }))
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? t('Remove failed: {error}', { error: err.message }) : t('Remove failed'))
    }
  }

  const handleToggleTrack = async (stream: MediaStream, trackType: 'audio' | 'video', nextActive: boolean) => {
    try {
      await client.patchMediaStream(sessionId, stream.id, [
        {
          op: 'replace',
          path: `/media/${trackType}/status`,
          value: nextActive ? 'active' : 'inactive',
        },
      ])
      toast.success(nextActive ? t('Resumed {type} track', { type: trackType }) : t('Muted/stopped {type} track', { type: trackType }))
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? t('Operation failed: {error}', { error: err.message }) : t('Operation failed'))
    }
  }

  const handleDeleteMediaStream = async (mediaStreamId: string) => {
    try {
      await client.deleteMediaStream(sessionId, mediaStreamId)
      toast.success(t('Media stream deleted'))
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? t('Delete failed: {error}', { error: err.message }) : t('Delete failed'))
    }
  }

  const handleAddMediaStreamingIn = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!streamInUrl.trim()) {
      toast.error(t('Please enter a source URL'))
      return
    }
    setAddingStreamIn(true)
    try {
      await client.addStreamingIn(sessionId, {
        url: streamInUrl.trim(),
        transportProtocol: streamInTransport,
      })
      toast.success(t('External stream input added'))
      setStreamInOpen(false)
      setStreamInUrl('')
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? t('Ingest failed: {error}', { error: err.message }) : t('Ingest failed'))
    } finally {
      setAddingStreamIn(false)
    }
  }

  const handleStartRecording = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!recStreamId.trim()) {
      toast.error(t('Select or enter a source stream ID'))
      return
    }
    setStartingRec(true)
    try {
      await client.startRecording(sessionId, {
        container: recContainer,
        media: { audio: { from: recStreamId.trim() }, video: { from: recStreamId.trim() } },
        ...(recUrl.trim() ? { url: recUrl.trim() } : {}),
      })
      toast.success(t('Server-side recording started'))
      setRecOpen(false)
      setRecUrl('')
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? t('Failed to start recording: {error}', { error: err.message }) : t('Failed to start recording'))
    } finally {
      setStartingRec(false)
    }
  }

  const handleStartStreamingOut = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!outStreamId.trim() || !outUrl.trim()) {
      toast.error(t('Enter a source stream ID and target stream URL'))
      return
    }
    setStartingOut(true)
    try {
      await client.startStreamingOut(sessionId, {
        protocol: outProtocol,
        url: outUrl.trim(),
        media: { audio: { from: outStreamId.trim() }, video: { from: outStreamId.trim() } },
      })
      toast.success(t('Streaming output started'))
      setOutOpen(false)
      setOutUrl('')
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? t('Failed to start streaming: {error}', { error: err.message }) : t('Failed to start streaming'))
    } finally {
      setStartingOut(false)
    }
  }

  const handleStartAnalytics = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!anaStreamId.trim() || !anaAlgo.trim()) {
      toast.error(t('Enter a source stream ID and analytics algorithm'))
      return
    }
    setStartingAna(true)
    try {
      await client.startAnalytics(sessionId, {
        algorithm: anaAlgo.trim(),
        media: { video: { from: anaStreamId.trim() } },
      })
      toast.success(t('AI video analytics task started'))
      setAnaOpen(false)
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? t('Failed to start analytics: {error}', { error: err.message }) : t('Failed to start analytics'))
    } finally {
      setStartingAna(false)
    }
  }

  const handleMakeSipCall = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!sipPeer.trim()) {
      toast.error(t('Please enter a SIP peer URI'))
      return
    }
    setCallingSip(true)
    try {
      await client.makeSipCall(sessionId, sipPeer.trim())
      toast.success(t('SIP call initiated'))
      setSipOpen(false)
      setSipPeer('')
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? t('SIP call failed: {error}', { error: err.message }) : t('SIP call failed'))
    } finally {
      setCallingSip(false)
    }
  }

  const handleStartCascade = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!casAddr.trim() || !casRemoteStream.trim()) {
      toast.error(t('Enter a remote cluster address and remote stream ID'))
      return
    }
    setStartingCas(true)
    try {
      await client.startCascade(sessionId, {
        remoteMediaHubAddress: casAddr.trim(),
        ...(casRemoteMediaSession.trim() ? { remoteSessionId: casRemoteMediaSession.trim() } : {}),
        remoteMediaStreamId: casRemoteStream.trim(),
        useTls: casUseTls,
      })
      toast.success(t('Cross-cluster cascade established'))
      setCasOpen(false)
      setCasAddr('')
      setCasRemoteMediaSession('')
      setCasRemoteStream('')
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? t('Cascade failed: {error}', { error: err.message }) : t('Cascade failed'))
    } finally {
      setStartingCas(false)
    }
  }

  const whipUrl = `${config.portalBaseUrl}/whip/${encodeURIComponent(sessionId)}`
  const whepUrl = `${config.portalBaseUrl}/whep/${encodeURIComponent(sessionId)}`

  return (
    <div className="space-y-6">
      {/* Header */}
      <div className="flex flex-col gap-3 sm:flex-row sm:items-start sm:justify-between">
        <div className="space-y-1.5 min-w-0">
          <button
            type="button"
            onClick={onBack}
            className="inline-flex items-center gap-1.5 text-xs text-muted-foreground hover:text-foreground cursor-pointer"
          >
            <ArrowLeft className="size-3.5" /> {t('Back to MediaSessions')}
          </button>
          {loadingMediaSession ? (
            <Skeleton className="h-8 w-56" />
          ) : sessionError ? (
            <h1 className="text-xl font-semibold text-destructive">{t('Failed to load session: {error}', { error: sessionError })}</h1>
          ) : (
            <div className="flex flex-wrap items-center gap-2.5">
              <h1 className="text-2xl font-semibold tracking-tight">{session?.name ?? sessionId}</h1>
              <Badge variant="outline" className="font-mono text-xs gap-1">
                {sessionId}
              </Badge>
              <CopyButton value={sessionId} label={t('Copy session ID')} />
            </div>
          )}
          {session && (
            <p className="text-xs text-muted-foreground tabular-nums">
              {t('Endpoints {endpoints} · Inputs {inputs} · Roles {roles} · Views {views}', {
                endpoints: session.endpointLimit,
                inputs: session.inputLimit,
                roles: session.roles?.map((r) => r.role).join(', ') || t('Default'),
                views: session.views?.map((v) => v.label).join(', ') || t('None'),
              })}
            </p>
          )}
        </div>

        <div className="flex items-center gap-2 shrink-0">
          <Button variant="outline" size="sm" onClick={() => void loadLiveState()} disabled={loadingLive}>
            <RefreshCw className={`size-3.5 ${loadingLive ? 'animate-spin' : ''}`} />
            {t('Refresh Status')}
          </Button>
          <Button size="sm" onClick={() => setActiveTab('tokens')} id="btn-quick-mint-tab">
            <KeyRound className="size-3.5" />
            {t('Issue Token')}
          </Button>
        </div>
      </div>

      {/* Agent Offline Notice */}
      {agentOffline && (
        <div className="flex items-start gap-3 rounded-lg border border-amber-500/30 bg-amber-500/10 px-4 py-3 text-xs text-amber-800 dark:text-amber-300">
          <Info className="size-4 mt-0.5 shrink-0" />
          <div className="space-y-0.5">
            <div className="font-medium">{t('MediaHub Agent is not connected (HTTP 503)')}</div>
            <div className="opacity-90">
              {t('Management features (session config, token issuance, service credentials, metrics) remain available. Endpoints, live media streams, recording, streaming, AI analytics, SIP and cascading become available after starting framedag_media_hub.')}
            </div>
          </div>
        </div>
      )}

      {/* 5-Tab Workbench */}
      <Tabs value={activeTab} onValueChange={setActiveTab}>
        <TabsList>
          <TabsTrigger value="endpoints" id="tab-endpoints">
            <Users className="size-3.5" /> {t('Endpoints')} ({endpoints.length})
          </TabsTrigger>
          <TabsTrigger value="media-streams" id="tab-mediaStreams">
            <Video className="size-3.5" /> {t('Media Streams')} ({mediaStreams.length})
          </TabsTrigger>
          <TabsTrigger value="egress" id="tab-egress">
            <Disc3 className="size-3.5" /> {t('Recording & Streaming')} ({recordings.length + streamingOuts.length})
          </TabsTrigger>
          <TabsTrigger value="extensions" id="tab-extensions">
            <Brain className="size-3.5" /> {t('Extensions')} ({analytics.length + sipCalls.length + cascades.length})
          </TabsTrigger>
          <TabsTrigger value="tokens" id="tab-tokens">
            <KeyRound className="size-3.5" /> {t('Tokens & WHIP/WHEP')}
          </TabsTrigger>
        </TabsList>

        {/* Tab 1: Endpoints */}
        <TabsContent value="endpoints">
          <Card>
            <CardHeader className="pb-3">
              <CardTitle className="text-base">{t('Online Endpoints')}</CardTitle>
              <CardDescription>{t('View connected clients, roles and audio/video publish and subscribe permissions')}</CardDescription>
            </CardHeader>
            <CardContent className="p-0">
              {endpoints.length === 0 ? (
                <div className="py-12 text-center text-sm text-muted-foreground">
                  {agentOffline ? t('MediaHub Agent is offline; online endpoints cannot be queried') : t('No online endpoints in this session')}
                </div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>{t('User')}</TableHead>
                      <TableHead>{t('Endpoint ID')}</TableHead>
                      <TableHead>{t('Role')}</TableHead>
                      <TableHead>{t('Permissions')}</TableHead>
                      <TableHead className="text-right">{t('Actions')}</TableHead>
                    </TableRow>
                  </TableHeader>
                  <TableBody>
                    {endpoints.map((p) => (
                      <TableRow key={p.id}>
                        <TableCell className="font-medium">{p.user}</TableCell>
                        <TableCell className="font-mono text-xs text-muted-foreground">{p.id}</TableCell>
                        <TableCell>
                          <Badge variant="secondary">{p.role}</Badge>
                        </TableCell>
                        <TableCell>
                          <div className="flex flex-wrap gap-1 text-[10px]">
                            <Badge variant={p.permission?.publish?.audio ? 'success' : 'outline'}>
                              {t('Pub A')}
                            </Badge>
                            <Badge variant={p.permission?.publish?.video ? 'success' : 'outline'}>
                              {t('Pub V')}
                            </Badge>
                            <Badge variant={p.permission?.subscribe?.audio ? 'info' : 'outline'}>
                              {t('Sub A')}
                            </Badge>
                            <Badge variant={p.permission?.subscribe?.video ? 'info' : 'outline'}>
                              {t('Sub V')}
                            </Badge>
                          </div>
                        </TableCell>
                        <TableCell className="text-right">
                          <div className="inline-flex items-center gap-1">
                            <Button variant="ghost" size="sm" onClick={() => openEditPerm(p)}>
                              <Shield className="size-3.5" /> {t('Permissions')}
                            </Button>
                            <Button
                              variant="ghost"
                              size="icon-sm"
                              className="text-destructive hover:text-destructive"
                              onClick={() => void handleDropEndpoint(p)}
                              title={t('Kick from session')}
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
        </TabsContent>

        {/* Tab 2: MediaStreams */}
        <TabsContent value="media-streams">
          <Card>
            <CardHeader className="flex flex-row items-center justify-between gap-2 pb-3">
              <div>
                <CardTitle className="text-base">{t('Media Streams')}</CardTitle>
                <CardDescription>{t('Manage forward/mixed stream track state or ingest external RTSP/RTMP sources')}</CardDescription>
              </div>
              <Button size="sm" onClick={() => setStreamInOpen(true)} disabled={agentOffline}>
                <Plus className="size-3.5" /> {t('Streaming In')}
              </Button>
            </CardHeader>
            <CardContent className="p-0">
              {mediaStreams.length === 0 ? (
                <div className="py-12 text-center text-sm text-muted-foreground">
                  {agentOffline ? t('MediaHub Agent is offline; live media streams cannot be queried') : t('No active media streams in this session')}
                </div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>{t('MediaStream ID')}</TableHead>
                      <TableHead>{t('Type')}</TableHead>
                      <TableHead>{t('Tracks')}</TableHead>
                      <TableHead>{t('Views')}</TableHead>
                      <TableHead className="text-right">{t('Actions')}</TableHead>
                    </TableRow>
                  </TableHeader>
                  <TableBody>
                    {mediaStreams.map((st) => {
                      const audioTrack = st.media?.tracks?.find((t) => t.type === 'audio')
                      const videoTrack = st.media?.tracks?.find((t) => t.type === 'video')
                      const audioActive = audioTrack?.status !== 'inactive'
                      const videoActive = videoTrack?.status !== 'inactive'
                      return (
                        <TableRow key={st.id}>
                          <TableCell className="font-mono text-xs">
                            <div className="flex items-center gap-1">
                              <span className="truncate max-w-[160px]">{st.id}</span>
                              <CopyButton value={st.id} label={t('Copy stream ID')} />
                            </div>
                          </TableCell>
                          <TableCell>
                            <Badge variant={st.type === 'mixed' ? 'info' : 'secondary'}>
                              {st.type}
                            </Badge>
                          </TableCell>
                          <TableCell>
                            <div className="flex flex-wrap gap-1">
                              {(st.media?.tracks ?? []).map((t) => (
                                <Badge
                                  key={t.id}
                                  variant={t.status === 'inactive' ? 'outline' : 'secondary'}
                                  className="font-mono text-[10px]"
                                >
                                  {t.type}:{t.format?.codec ?? 'unknown'}
                                </Badge>
                              ))}
                            </div>
                          </TableCell>
                          <TableCell>
                            <div className="flex flex-wrap gap-1">
                              {(st.info?.inViews ?? []).map((v) => (
                                <Badge key={v} variant="outline" className="font-mono text-[10px]">
                                  {v}
                                </Badge>
                              ))}
                            </div>
                          </TableCell>
                          <TableCell className="text-right">
                            <div className="inline-flex items-center gap-1">
                              {audioTrack && (
                                <Button
                                  variant="ghost"
                                  size="icon-sm"
                                  onClick={() => void handleToggleTrack(st, 'audio', !audioActive)}
                                  title={audioActive ? t('Mute audio') : t('Resume audio')}
                                >
                                  {audioActive ? (
                                    <Volume2 className="size-3.5" />
                                  ) : (
                                    <VolumeX className="size-3.5 text-muted-foreground" />
                                  )}
                                </Button>
                              )}
                              {videoTrack && (
                                <Button
                                  variant="ghost"
                                  size="sm"
                                  onClick={() => void handleToggleTrack(st, 'video', !videoActive)}
                                >
                                  {videoActive ? t('Pause video') : t('Resume video')}
                                </Button>
                              )}
                              <Button
                                variant="ghost"
                                size="icon-sm"
                                className="text-destructive hover:text-destructive"
                                onClick={() => void handleDeleteMediaStream(st.id)}
                                title={t('Delete stream')}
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

        {/* Tab 3: Egress (Recordings + Streaming Outs) */}
        <TabsContent value="egress" className="space-y-4">
          <Card>
            <CardHeader className="flex flex-row items-center justify-between gap-2 pb-3">
              <div>
                <CardTitle className="text-base flex items-center gap-2">
                  <Disc3 className="size-4 text-muted-foreground" /> {t('Server Recording')}
                </CardTitle>
                <CardDescription>{t('Record session audio/video streams to MP4 / MKV files')}</CardDescription>
              </div>
              <Button size="sm" onClick={() => setRecOpen(true)} disabled={agentOffline}>
                <Plus className="size-3.5" /> {t('Start Recording')}
              </Button>
            </CardHeader>
            <CardContent className="p-0">
              {recordings.length === 0 ? (
                <div className="py-8 text-center text-sm text-muted-foreground">{t('No active recording tasks')}</div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>{t('Task ID')}</TableHead>
                      <TableHead>{t('Storage Path / URL')}</TableHead>
                      <TableHead className="text-right">{t('Actions')}</TableHead>
                    </TableRow>
                  </TableHeader>
                  <TableBody>
                    {recordings.map((r) => (
                      <TableRow key={r.id}>
                        <TableCell className="font-mono text-xs">{r.id}</TableCell>
                        <TableCell className="font-mono text-xs text-muted-foreground">
                          {r.storage ?? r.url ?? '—'}
                        </TableCell>
                        <TableCell className="text-right">
                          <Button
                            variant="ghost"
                            size="sm"
                            className="text-destructive"
                            onClick={async () => {
                              try {
                                await client.stopRecording(sessionId, r.id)
                                toast.success(t('Recording stopped'))
                                await loadLiveState()
                              } catch (err) {
                                toast.error(err instanceof Error ? err.message : t('Stop failed'))
                              }
                            }}
                          >
                            {t('Stop')}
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
            <CardHeader className="flex flex-row items-center justify-between gap-2 pb-3">
              <div>
                <CardTitle className="text-base flex items-center gap-2">
                  <Radio className="size-4 text-muted-foreground" /> {t('Streaming Out')}
                </CardTitle>
                <CardDescription>{t('Forward session media streams to RTMP / HLS / RTSP CDNs')}</CardDescription>
              </div>
              <Button size="sm" onClick={() => setOutOpen(true)} disabled={agentOffline}>
                <Plus className="size-3.5" /> {t('Start Streaming')}
              </Button>
            </CardHeader>
            <CardContent className="p-0">
              {streamingOuts.length === 0 ? (
                <div className="py-8 text-center text-sm text-muted-foreground">{t('No active streaming tasks')}</div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>{t('Task ID')}</TableHead>
                      <TableHead>{t('Target URL')}</TableHead>
                      <TableHead className="text-right">{t('Actions')}</TableHead>
                    </TableRow>
                  </TableHeader>
                  <TableBody>
                    {streamingOuts.map((o) => (
                      <TableRow key={o.id}>
                        <TableCell className="font-mono text-xs">{o.id}</TableCell>
                        <TableCell className="font-mono text-xs text-muted-foreground">{o.url ?? '—'}</TableCell>
                        <TableCell className="text-right">
                          <Button
                            variant="ghost"
                            size="sm"
                            className="text-destructive"
                            onClick={async () => {
                              try {
                                await client.stopStreamingOut(sessionId, o.id)
                                toast.success(t('Streaming stopped'))
                                await loadLiveState()
                              } catch (err) {
                                toast.error(err instanceof Error ? err.message : t('Stop failed'))
                              }
                            }}
                          >
                            {t('Stop')}
                          </Button>
                        </TableCell>
                      </TableRow>
                    ))}
                  </TableBody>
                </Table>
              )}
            </CardContent>
          </Card>
        </TabsContent>

        {/* Tab 4: Extensions (Analytics, SIP, Cascades) */}
        <TabsContent value="extensions" className="space-y-4">
          <Card>
            <CardHeader className="flex flex-row items-center justify-between gap-2 pb-3">
              <div>
                <CardTitle className="text-base flex items-center gap-2">
                  <Brain className="size-4 text-muted-foreground" /> {t('AI Video Analytics')}
                </CardTitle>
                <CardDescription>{t('Runs analytics pipelines in the standalone framedag_analytics_agent process')}</CardDescription>
              </div>
              <Button size="sm" onClick={() => setAnaOpen(true)} disabled={agentOffline}>
                <Plus className="size-3.5" /> {t('Start Analytics')}
              </Button>
            </CardHeader>
            <CardContent className="p-0">
              {analytics.length === 0 ? (
                <div className="py-8 text-center text-sm text-muted-foreground">{t('No running analytics tasks')}</div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>{t('Task ID')}</TableHead>
                      <TableHead>{t('Algorithm')}</TableHead>
                      <TableHead className="text-right">{t('Actions')}</TableHead>
                    </TableRow>
                  </TableHeader>
                  <TableBody>
                    {analytics.map((a) => (
                      <TableRow key={a.id}>
                        <TableCell className="font-mono text-xs">{a.id}</TableCell>
                        <TableCell>
                          <Badge variant="secondary" className="font-mono text-xs">
                            {a.analytics ?? 'default'}
                          </Badge>
                        </TableCell>
                        <TableCell className="text-right">
                          <Button
                            variant="ghost"
                            size="sm"
                            className="text-destructive"
                            onClick={async () => {
                              try {
                                await client.stopAnalytics(sessionId, a.id)
                                toast.success(t('Analytics task stopped'))
                                await loadLiveState()
                              } catch (err) {
                                toast.error(err instanceof Error ? err.message : t('Stop failed'))
                              }
                            }}
                          >
                            {t('Stop')}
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
            <CardHeader className="flex flex-row items-center justify-between gap-2 pb-3">
              <div>
                <CardTitle className="text-base flex items-center gap-2">
                  <PhoneCall className="size-4 text-muted-foreground" /> {t('SIP Call Bridging')}
                </CardTitle>
                <CardDescription>{t('Place or manage in-session SIP calls through framedag_sip_gateway')}</CardDescription>
              </div>
              <Button size="sm" onClick={() => setSipOpen(true)} disabled={agentOffline}>
                <Plus className="size-3.5" /> {t('Place Call')}
              </Button>
            </CardHeader>
            <CardContent className="p-0">
              {sipCalls.length === 0 ? (
                <div className="py-8 text-center text-sm text-muted-foreground">{t('No active SIP calls')}</div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>{t('Call ID')}</TableHead>
                      <TableHead>{t('Peer URI')}</TableHead>
                      <TableHead>{t('Direction')}</TableHead>
                      <TableHead className="text-right">{t('Actions')}</TableHead>
                    </TableRow>
                  </TableHeader>
                  <TableBody>
                    {sipCalls.map((c) => (
                      <TableRow key={c.id}>
                        <TableCell className="font-mono text-xs">{c.id}</TableCell>
                        <TableCell className="font-mono text-xs">{c.peer}</TableCell>
                        <TableCell>
                          <Badge variant="outline">{c.type}</Badge>
                        </TableCell>
                        <TableCell className="text-right">
                          <Button
                            variant="ghost"
                            size="sm"
                            className="text-destructive"
                            onClick={async () => {
                              try {
                                await client.endSipCall(sessionId, c.id)
                                toast.success(t('SIP call ended'))
                                await loadLiveState()
                              } catch (err) {
                                toast.error(err instanceof Error ? err.message : t('Hang up failed'))
                              }
                            }}
                          >
                            {t('Hang Up')}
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
            <CardHeader className="flex flex-row items-center justify-between gap-2 pb-3">
              <div>
                <CardTitle className="text-base flex items-center gap-2">
                  <Globe2 className="size-4 text-muted-foreground" /> {t('Cross-Cluster Cascading')}
                </CardTitle>
                <CardDescription>{t('Subscribe to media streams from a remote FrameDAG cluster into this session')}</CardDescription>
              </div>
              <Button size="sm" onClick={() => setCasOpen(true)} disabled={agentOffline}>
                <Plus className="size-3.5" /> {t('Create Cascade')}
              </Button>
            </CardHeader>
            <CardContent className="p-0">
              {cascades.length === 0 ? (
                <div className="py-8 text-center text-sm text-muted-foreground">{t('No active cascade connections')}</div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>{t('Cascade ID')}</TableHead>
                      <TableHead>{t('Remote Address')}</TableHead>
                      <TableHead>{t('Remote Media Stream ID')}</TableHead>
                      <TableHead>{t('Status')}</TableHead>
                      <TableHead className="text-right">{t('Actions')}</TableHead>
                    </TableRow>
                  </TableHeader>
                  <TableBody>
                    {cascades.map((c) => (
                      <TableRow key={c.id}>
                        <TableCell className="font-mono text-xs">{c.id}</TableCell>
                        <TableCell className="font-mono text-xs">{c.remoteMediaHubAddress}</TableCell>
                        <TableCell className="font-mono text-xs">{c.remoteMediaStreamId}</TableCell>
                        <TableCell>
                          <Badge variant={c.status === 'active' ? 'success' : 'secondary'}>
                            {c.status}
                          </Badge>
                        </TableCell>
                        <TableCell className="text-right">
                          <Button
                            variant="ghost"
                            size="sm"
                            className="text-destructive"
                            onClick={async () => {
                              try {
                                await client.stopCascade(sessionId, c.id)
                                toast.success(t('Cascade disconnected'))
                                await loadLiveState()
                              } catch (err) {
                                toast.error(err instanceof Error ? err.message : t('Disconnect failed'))
                              }
                            }}
                          >
                            {t('Disconnect')}
                          </Button>
                        </TableCell>
                      </TableRow>
                    ))}
                  </TableBody>
                </Table>
              )}
            </CardContent>
          </Card>
        </TabsContent>

        {/* Tab 5: Tokens & WHIP/WHEP */}
        <TabsContent value="tokens" className="space-y-4">
          <div className="grid grid-cols-1 gap-4 xl:grid-cols-2">
            <Card>
              <CardHeader>
                <CardTitle className="text-base">{t('Issue One-Time Join Token')}</CardTitle>
                <CardDescription>{t('Calls POST /v1/sessions/:session/tokens to generate a standard Ed25519 (EdDSA) MediaSession JWT')}</CardDescription>
              </CardHeader>
              <CardContent>
                <form onSubmit={handleMintToken} className="space-y-4">
                  <div className="grid grid-cols-1 gap-3 sm:grid-cols-2">
                    <div className="grid gap-1.5">
                      <Label htmlFor="tok-user">{t('Username')}</Label>
                      <Input
                        id="tok-user"
                        value={tokenUser}
                        onChange={(e) => setTokenUser(e.target.value)}
                        placeholder="alice"
                      />
                    </div>
                    <div className="grid gap-1.5">
                      <Label htmlFor="tok-role">{t('Role')}</Label>
                      <Input
                        id="tok-role"
                        value={tokenRole}
                        onChange={(e) => setTokenRole(e.target.value)}
                        placeholder="presenter"
                      />
                    </div>
                  </div>
                  <div className="grid grid-cols-1 gap-3 sm:grid-cols-2">
                    <div className="grid gap-1.5">
                      <Label htmlFor="tok-region">{t('Region preference (optional)')}</Label>
                      <Input
                        id="tok-region"
                        value={tokenRegion}
                        onChange={(e) => setTokenRegion(e.target.value)}
                        placeholder="ap-east"
                      />
                    </div>
                    <div className="grid gap-1.5">
                      <Label htmlFor="tok-isp">{t('ISP preference (optional)')}</Label>
                      <Input
                        id="tok-isp"
                        value={tokenIsp}
                        onChange={(e) => setTokenIsp(e.target.value)}
                        placeholder="ct"
                      />
                    </div>
                  </div>
                  <Button type="submit" disabled={minting} id="btn-mint-token">
                    <KeyRound className="size-4" />
                    {minting ? t('Issuing...') : t('Generate MediaSession JWT')}
                  </Button>
                </form>

                {mintedToken && (
                  <div className="mt-5 space-y-3 border-t pt-4">
                    <div className="flex items-center justify-between gap-2">
                      <div className="flex items-center gap-2">
                        <span className="text-xs font-medium">MediaSession JWT (EdDSA / Ed25519)</span>
                        {decodedToken?.expiresAt && (
                          <Badge variant={decodedToken.isExpired ? 'destructive' : 'success'} className="text-[10px]">
                            {decodedToken.isExpired ? t('Expired') : t('Expires at {time}', { time: formatTime(decodedToken.expiresAt) })}
                          </Badge>
                        )}
                      </div>
                      <CopyButton value={mintedToken} label={t('Copy JWT')} size="sm" />
                    </div>
                    <pre
                      id="minted-token-output"
                      className="rounded-md border bg-muted/40 p-3 font-mono text-[11px] break-all whitespace-pre-wrap"
                    >
                      {mintedToken}
                    </pre>
                    {decodedToken && (
                      <div className="space-y-3">
                        <div className="space-y-1.5">
                          <span className="text-xs font-medium text-muted-foreground">JWT Header</span>
                          <pre
                            id="decoded-jwt-header"
                            className="rounded-md border bg-muted/20 p-3 font-mono text-[11px] overflow-x-auto"
                          >
                            {JSON.stringify(decodedToken.header, null, 2)}
                          </pre>
                        </div>
                        <div className="space-y-1.5">
                          <span className="text-xs font-medium text-muted-foreground">JWT Payload</span>
                          <pre
                            id="decoded-jwt-payload"
                            className="rounded-md border bg-muted/20 p-3 font-mono text-[11px] overflow-x-auto"
                          >
                            {JSON.stringify(decodedToken.payload, null, 2)}
                          </pre>
                        </div>
                      </div>
                    )}
                  </div>
                )}
              </CardContent>
            </Card>

            <Card>
              <CardHeader>
                <CardTitle className="text-base">{t('WHIP / WHEP Commands')}</CardTitle>
                <CardDescription>{t('Publish or pull media streams using standard WebRTC HTTP through the Portal gateway')}</CardDescription>
              </CardHeader>
              <CardContent className="space-y-4">
                <div className="space-y-1.5">
                  <div className="flex items-center justify-between text-xs font-medium">
                    <span>{t('WHIP Publish Endpoint')}</span>
                    <CopyButton value={whipUrl} label={t('Copy URL')} size="sm" />
                  </div>
                  <pre className="rounded-md border bg-muted/40 p-2.5 font-mono text-[11px] overflow-x-auto">
{`curl -X POST "${whipUrl}" \\
  -H "Authorization: Bearer ${mintedToken ? mintedToken.slice(0, 24) + '...' : '<TOKEN>'}" \\
  -H "Content-Type: application/sdp" \\
  --data-binary @offer.sdp`}
                  </pre>
                </div>

                <div className="space-y-1.5">
                  <div className="flex items-center justify-between text-xs font-medium">
                    <span>{t('WHEP Pull Endpoint')}</span>
                    <CopyButton value={whepUrl} label={t('Copy URL')} size="sm" />
                  </div>
                  <pre className="rounded-md border bg-muted/40 p-2.5 font-mono text-[11px] overflow-x-auto">
{`curl -X POST "${whepUrl}" \\
  -H "Authorization: Bearer ${mintedToken ? mintedToken.slice(0, 24) + '...' : '<TOKEN>'}" \\
  -H "Content-Type: application/sdp" \\
  --data-binary @offer.sdp`}
                  </pre>
                </div>
              </CardContent>
            </Card>
          </div>
        </TabsContent>
      </Tabs>

      {/* Dialog: Edit Endpoint Permissions */}
      <Dialog open={editingPart !== null} onOpenChange={(o) => !o && setEditingPart(null)}>
        <DialogContent className="sm:max-w-[400px]">
          <DialogHeader>
            <DialogTitle>{t('Adjust Endpoint Permissions')}</DialogTitle>
            <DialogDescription>
              {editingPart?.user}（<span className="font-mono text-xs">{editingPart?.id}</span>）
            </DialogDescription>
          </DialogHeader>
          <div className="space-y-3 py-2 text-sm">
            <label className="flex items-center justify-between">
              <span>{t('Allow audio publish')}</span>
              <Switch checked={permPubAudio} onCheckedChange={setPermPubAudio} />
            </label>
            <label className="flex items-center justify-between">
              <span>{t('Allow video publish')}</span>
              <Switch checked={permPubVideo} onCheckedChange={setPermPubVideo} />
            </label>
            <label className="flex items-center justify-between">
              <span>{t('Allow audio subscribe')}</span>
              <Switch checked={permSubAudio} onCheckedChange={setPermSubAudio} />
            </label>
            <label className="flex items-center justify-between">
              <span>{t('Allow video subscribe')}</span>
              <Switch checked={permSubVideo} onCheckedChange={setPermSubVideo} />
            </label>
          </div>
          <DialogFooter>
            <Button variant="ghost" onClick={() => setEditingPart(null)}>
              {t('Cancel')}
            </Button>
            <Button onClick={handleSavePerm} disabled={savingPerm}>
              {savingPerm ? t('Saving...') : t('Save')}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>

      {/* Dialog: Streaming In */}
      <Dialog open={streamInOpen} onOpenChange={setStreamInOpen}>
        <DialogContent className="sm:max-w-[440px]">
          <form onSubmit={handleAddMediaStreamingIn}>
            <DialogHeader>
              <DialogTitle>{t('External MediaStream In (Streaming In)')}</DialogTitle>
              <DialogDescription>{t('Supports RTSP / RTMP / HTTP-FLV source URLs')}</DialogDescription>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="in-url">{t('Source URL')}</Label>
                <Input
                  id="in-url"
                  placeholder="rtsp://192.168.1.10:554/stream"
                  value={streamInUrl}
                  onChange={(e) => setStreamInUrl(e.target.value)}
                  className="font-mono text-xs"
                />
              </div>
              <div className="grid gap-1.5">
                <Label>{t('Transport Protocol')}</Label>
                <Select value={streamInTransport} onValueChange={setStreamInTransport}>
                  <SelectTrigger>
                    <SelectValue />
                  </SelectTrigger>
                  <SelectContent>
                    <SelectItem value="tcp">TCP</SelectItem>
                    <SelectItem value="udp">UDP</SelectItem>
                  </SelectContent>
                </Select>
              </div>
            </div>
            <DialogFooter>
              <Button type="button" variant="ghost" onClick={() => setStreamInOpen(false)}>
                {t('Cancel')}
              </Button>
              <Button type="submit" disabled={addingStreamIn}>
                {addingStreamIn ? t('Adding...') : t('Add MediaStream')}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>

      {/* Dialog: Start Recording */}
      <Dialog open={recOpen} onOpenChange={setRecOpen}>
        <DialogContent className="sm:max-w-[440px]">
          <form onSubmit={handleStartRecording}>
            <DialogHeader>
              <DialogTitle>{t('Start Server Recording')}</DialogTitle>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="rec-stream">{t('Source Media Stream ID')}</Label>
                <Input
                  id="rec-stream"
                  value={recStreamId}
                  onChange={(e) => setRecStreamId(e.target.value)}
                  placeholder="stream-id"
                  className="font-mono text-xs"
                />
              </div>
              <div className="grid gap-1.5">
                <Label>{t('Container Format')}</Label>
                <Select value={recContainer} onValueChange={setRecContainer}>
                  <SelectTrigger>
                    <SelectValue />
                  </SelectTrigger>
                  <SelectContent>
                    <SelectItem value="mp4">MP4</SelectItem>
                    <SelectItem value="mkv">MKV</SelectItem>
                  </SelectContent>
                </Select>
              </div>
              <div className="grid gap-1.5">
                <Label htmlFor="rec-url">{t('Output path (optional)')}</Label>
                <Input
                  id="rec-url"
                  value={recUrl}
                  onChange={(e) => setRecUrl(e.target.value)}
                  placeholder="/var/framedag/recordings/output.mp4"
                  className="font-mono text-xs"
                />
              </div>
            </div>
            <DialogFooter>
              <Button type="button" variant="ghost" onClick={() => setRecOpen(false)}>
                {t('Cancel')}
              </Button>
              <Button type="submit" disabled={startingRec}>
                {startingRec ? t('Starting...') : t('Start Recording')}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>

      {/* Dialog: Start Streaming Out */}
      <Dialog open={outOpen} onOpenChange={setOutOpen}>
        <DialogContent className="sm:max-w-[440px]">
          <form onSubmit={handleStartStreamingOut}>
            <DialogHeader>
              <DialogTitle>{t('Start Streaming Output')}</DialogTitle>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="out-stream">{t('Source Media Stream ID')}</Label>
                <Input
                  id="out-stream"
                  value={outStreamId}
                  onChange={(e) => setOutStreamId(e.target.value)}
                  className="font-mono text-xs"
                />
              </div>
              <div className="grid gap-1.5">
                <Label>{t('Protocol')}</Label>
                <Select value={outProtocol} onValueChange={setOutProtocol}>
                  <SelectTrigger>
                    <SelectValue />
                  </SelectTrigger>
                  <SelectContent>
                    <SelectItem value="rtmp">RTMP</SelectItem>
                    <SelectItem value="rtsp">RTSP</SelectItem>
                    <SelectItem value="hls">HLS</SelectItem>
                  </SelectContent>
                </Select>
              </div>
              <div className="grid gap-1.5">
                <Label htmlFor="out-url">{t('Target MediaStream URL')}</Label>
                <Input
                  id="out-url"
                  value={outUrl}
                  onChange={(e) => setOutUrl(e.target.value)}
                  placeholder="rtmp://live.example.com/app/stream"
                  className="font-mono text-xs"
                />
              </div>
            </div>
            <DialogFooter>
              <Button type="button" variant="ghost" onClick={() => setOutOpen(false)}>
                {t('Cancel')}
              </Button>
              <Button type="submit" disabled={startingOut}>
                {startingOut ? t('Starting...') : t('Start Streaming')}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>

      {/* Dialog: Start Analytics */}
      <Dialog open={anaOpen} onOpenChange={setAnaOpen}>
        <DialogContent className="sm:max-w-[440px]">
          <form onSubmit={handleStartAnalytics}>
            <DialogHeader>
              <DialogTitle>{t('Start AI Analytics Task')}</DialogTitle>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="ana-stream">{t('Source Video Media Stream ID')}</Label>
                <Input
                  id="ana-stream"
                  value={anaStreamId}
                  onChange={(e) => setAnaStreamId(e.target.value)}
                  className="font-mono text-xs"
                />
              </div>
              <div className="grid gap-1.5">
                <Label htmlFor="ana-algo">{t('Analytics Plugin Name')}</Label>
                <Input
                  id="ana-algo"
                  value={anaAlgo}
                  onChange={(e) => setAnaAlgo(e.target.value)}
                  placeholder="face-detection"
                  className="font-mono text-xs"
                />
              </div>
            </div>
            <DialogFooter>
              <Button type="button" variant="ghost" onClick={() => setAnaOpen(false)}>
                {t('Cancel')}
              </Button>
              <Button type="submit" disabled={startingAna}>
                {startingAna ? t('Starting...') : t('Start')}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>

      {/* Dialog: Make SIP Call */}
      <Dialog open={sipOpen} onOpenChange={setSipOpen}>
        <DialogContent className="sm:max-w-[440px]">
          <form onSubmit={handleMakeSipCall}>
            <DialogHeader>
              <DialogTitle>{t('Place SIP Call')}</DialogTitle>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="sip-peer">{t('Peer SIP URI')}</Label>
                <Input
                  id="sip-peer"
                  value={sipPeer}
                  onChange={(e) => setSipPeer(e.target.value)}
                  placeholder="sip:1001@pbx.example.com"
                  className="font-mono text-xs"
                />
              </div>
            </div>
            <DialogFooter>
              <Button type="button" variant="ghost" onClick={() => setSipOpen(false)}>
                {t('Cancel')}
              </Button>
              <Button type="submit" disabled={callingSip}>
                {callingSip ? t('Calling...') : t('Dial')}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>

      {/* Dialog: Start Cascade */}
      <Dialog open={casOpen} onOpenChange={setCasOpen}>
        <DialogContent className="sm:max-w-[460px]">
          <form onSubmit={handleStartCascade}>
            <DialogHeader>
              <DialogTitle>{t('Create Cross-Cluster Cascade')}</DialogTitle>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="cas-addr">{t('Remote MediaHub Address')}</Label>
                <Input
                  id="cas-addr"
                  value={casAddr}
                  onChange={(e) => setCasAddr(e.target.value)}
                  placeholder="10.0.0.2:50054"
                  className="font-mono text-xs"
                />
              </div>
              <div className="grid gap-1.5">
                <Label htmlFor="cas-session">{t('Remote MediaSession ID (optional)')}</Label>
                <Input
                  id="cas-session"
                  value={casRemoteMediaSession}
                  onChange={(e) => setCasRemoteMediaSession(e.target.value)}
                  className="font-mono text-xs"
                />
              </div>
              <div className="grid gap-1.5">
                <Label htmlFor="cas-stream">{t('Remote Media Stream ID')}</Label>
                <Input
                  id="cas-stream"
                  value={casRemoteStream}
                  onChange={(e) => setCasRemoteStream(e.target.value)}
                  className="font-mono text-xs"
                />
              </div>
              <label className="flex items-center justify-between text-sm">
                <span>{t('Enable TLS encrypted transport')}</span>
                <Switch checked={casUseTls} onCheckedChange={setCasUseTls} />
              </label>
            </div>
            <DialogFooter>
              <Button type="button" variant="ghost" onClick={() => setCasOpen(false)}>
                {t('Cancel')}
              </Button>
              <Button type="submit" disabled={startingCas}>
                {startingCas ? t('Connecting...') : t('Create Cascade')}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>
    </div>
  )
}
