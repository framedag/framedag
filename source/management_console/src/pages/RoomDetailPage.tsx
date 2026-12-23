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
import { ApiError } from '@/lib/api'
import { decodeJwt, type DecodedJwtResult } from '@/lib/jwt'
import type {
  CascadeInfo,
  Participant,
  RoomConfig,
  ServerSubscription,
  SipCall,
  Stream,
} from '@/lib/types'

interface RoomDetailPageProps {
  roomId: string
  onBack: () => void
}

function isConferenceUnavailable(err: unknown): boolean {
  if (err instanceof ApiError && err.status === 503) return true
  if (err instanceof Error && /503|conference agent unavailable/i.test(err.message)) return true
  return false
}

export function RoomDetailPage({ roomId, onBack }: RoomDetailPageProps) {
  const { client, config, refreshKey } = useConsole()
  const [activeTab, setActiveTab] = useState('participants')

  const [room, setRoom] = useState<RoomConfig | null>(null)
  const [loadingRoom, setLoadingRoom] = useState(true)
  const [roomError, setRoomError] = useState<string | null>(null)

  const [agentOffline, setAgentOffline] = useState(false)
  const [participants, setParticipants] = useState<Participant[]>([])
  const [streams, setStreams] = useState<Stream[]>([])
  const [recordings, setRecordings] = useState<ServerSubscription[]>([])
  const [streamingOuts, setStreamingOuts] = useState<ServerSubscription[]>([])
  const [analytics, setAnalytics] = useState<ServerSubscription[]>([])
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

  // Edit Participant Permission Dialog
  const [editingPart, setEditingPart] = useState<Participant | null>(null)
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
  const [casRemoteRoom, setCasRemoteRoom] = useState('')
  const [casRemoteStream, setCasRemoteStream] = useState('')
  const [casUseTls, setCasUseTls] = useState(false)
  const [startingCas, setStartingCas] = useState(false)

  const loadRoom = useCallback(async () => {
    setLoadingRoom(true)
    setRoomError(null)
    try {
      const r = await client.getRoom(roomId)
      setRoom(r)
      if (r.roles && r.roles.length > 0) {
        setTokenRole((prev) => (r.roles.some((x) => x.role === prev) ? prev : r.roles[0].role))
      }
    } catch (err) {
      setRoomError(err instanceof Error ? err.message : '加载房间详情失败')
    } finally {
      setLoadingRoom(false)
    }
  }, [client, roomId])

  const loadLiveState = useCallback(async () => {
    setLoadingLive(true)
    let offline = false
    const safeList = async <T,>(fn: () => Promise<T[]>): Promise<T[]> => {
      try {
        const res = await fn()
        return Array.isArray(res) ? res : []
      } catch (err) {
        if (isConferenceUnavailable(err)) offline = true
        return []
      }
    }

    try {
      const [p, s, r, o, a, sip, cas] = await Promise.all([
        safeList(() => client.listParticipants(roomId)),
        safeList(() => client.listStreams(roomId)),
        safeList(() => client.listRecordings(roomId)),
        safeList(() => client.listStreamingOuts(roomId)),
        safeList(() => client.listAnalytics(roomId)),
        safeList(() => client.listSipCalls(roomId)),
        safeList(() => client.listCascades(roomId)),
      ])
      setAgentOffline(offline)
      setParticipants(p)
      setStreams(s)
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
  }, [client, roomId])

  useEffect(() => {
    void loadRoom()
    void loadLiveState()
  }, [loadRoom, loadLiveState, refreshKey])

  const handleMintToken = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!tokenUser.trim()) {
      toast.error('请输入用户名')
      return
    }
    setMinting(true)
    try {
      const token = await client.createToken(roomId, {
        user: tokenUser.trim(),
        role: tokenRole.trim() || 'presenter',
        ...(tokenRegion.trim() || tokenIsp.trim()
          ? { preference: { ...(tokenRegion.trim() ? { region: tokenRegion.trim() } : {}), ...(tokenIsp.trim() ? { isp: tokenIsp.trim() } : {}) } }
          : {}),
      })
      setMintedToken(token.trim())
      setDecodedToken(decodeJwt(token.trim()))
      toast.success('令牌签发成功')
    } catch (err) {
      toast.error(err instanceof Error ? `签发失败：${err.message}` : '签发失败')
    } finally {
      setMinting(false)
    }
  }

  const openEditPerm = (p: Participant) => {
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
      await client.patchParticipant(roomId, editingPart.id, {
        permission: {
          publish: { audio: permPubAudio, video: permPubVideo },
          subscribe: { audio: permSubAudio, video: permSubVideo },
        },
      })
      toast.success('已更新参会者权限')
      setEditingPart(null)
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? `更新失败：${err.message}` : '更新失败')
    } finally {
      setSavingPerm(false)
    }
  }

  const handleDropParticipant = async (p: Participant) => {
    try {
      await client.dropParticipant(roomId, p.id)
      toast.success(`已移除参会者「${p.user}」`)
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? `移除失败：${err.message}` : '移除失败')
    }
  }

  const handleToggleTrack = async (stream: Stream, trackType: 'audio' | 'video', nextActive: boolean) => {
    try {
      await client.patchStream(roomId, stream.id, [
        {
          op: 'replace',
          path: `/media/${trackType}/status`,
          value: nextActive ? 'active' : 'inactive',
        },
      ])
      toast.success(`${nextActive ? '已恢复' : '已静音/关闭'} ${trackType} 轨道`)
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? `操作失败：${err.message}` : '操作失败')
    }
  }

  const handleDeleteStream = async (streamId: string) => {
    try {
      await client.deleteStream(roomId, streamId)
      toast.success('已删除媒体流')
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? `删除失败：${err.message}` : '删除失败')
    }
  }

  const handleAddStreamingIn = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!streamInUrl.trim()) {
      toast.error('请输入拉流地址')
      return
    }
    setAddingStreamIn(true)
    try {
      await client.addStreamingIn(roomId, {
        url: streamInUrl.trim(),
        transportProtocol: streamInTransport,
      })
      toast.success('已添加外部拉流')
      setStreamInOpen(false)
      setStreamInUrl('')
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? `拉流失败：${err.message}` : '拉流失败')
    } finally {
      setAddingStreamIn(false)
    }
  }

  const handleStartRecording = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!recStreamId.trim()) {
      toast.error('请选择或输入源流 ID')
      return
    }
    setStartingRec(true)
    try {
      await client.startRecording(roomId, {
        container: recContainer,
        media: { audio: { from: recStreamId.trim() }, video: { from: recStreamId.trim() } },
        ...(recUrl.trim() ? { url: recUrl.trim() } : {}),
      })
      toast.success('已启动服务端录制')
      setRecOpen(false)
      setRecUrl('')
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? `启动录制失败：${err.message}` : '启动录制失败')
    } finally {
      setStartingRec(false)
    }
  }

  const handleStartStreamingOut = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!outStreamId.trim() || !outUrl.trim()) {
      toast.error('请填写源流 ID 与目标推流地址')
      return
    }
    setStartingOut(true)
    try {
      await client.startStreamingOut(roomId, {
        protocol: outProtocol,
        url: outUrl.trim(),
        media: { audio: { from: outStreamId.trim() }, video: { from: outStreamId.trim() } },
      })
      toast.success('已启动转推输出')
      setOutOpen(false)
      setOutUrl('')
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? `启动推流失败：${err.message}` : '启动推流失败')
    } finally {
      setStartingOut(false)
    }
  }

  const handleStartAnalytics = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!anaStreamId.trim() || !anaAlgo.trim()) {
      toast.error('请填写源流 ID 与分析算法')
      return
    }
    setStartingAna(true)
    try {
      await client.startAnalytics(roomId, {
        algorithm: anaAlgo.trim(),
        media: { video: { from: anaStreamId.trim() } },
      })
      toast.success('已启动 AI 视频分析任务')
      setAnaOpen(false)
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? `启动分析失败：${err.message}` : '启动分析失败')
    } finally {
      setStartingAna(false)
    }
  }

  const handleMakeSipCall = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!sipPeer.trim()) {
      toast.error('请输入 SIP 对端 URI')
      return
    }
    setCallingSip(true)
    try {
      await client.makeSipCall(roomId, sipPeer.trim())
      toast.success('已发起 SIP 呼叫')
      setSipOpen(false)
      setSipPeer('')
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? `SIP 呼叫失败：${err.message}` : 'SIP 呼叫失败')
    } finally {
      setCallingSip(false)
    }
  }

  const handleStartCascade = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!casAddr.trim() || !casRemoteStream.trim()) {
      toast.error('请填写远端集群地址与远端流 ID')
      return
    }
    setStartingCas(true)
    try {
      await client.startCascade(roomId, {
        remoteConferenceAddress: casAddr.trim(),
        ...(casRemoteRoom.trim() ? { remoteRoomId: casRemoteRoom.trim() } : {}),
        remoteStreamId: casRemoteStream.trim(),
        useTls: casUseTls,
      })
      toast.success('已建立跨集群级联')
      setCasOpen(false)
      setCasAddr('')
      setCasRemoteRoom('')
      setCasRemoteStream('')
      await loadLiveState()
    } catch (err) {
      toast.error(err instanceof Error ? `级联失败：${err.message}` : '级联失败')
    } finally {
      setStartingCas(false)
    }
  }

  const whipUrl = `${config.portalBaseUrl}/whip/${encodeURIComponent(roomId)}`
  const whepUrl = `${config.portalBaseUrl}/whep/${encodeURIComponent(roomId)}`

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
            <ArrowLeft className="size-3.5" /> 返回房间列表
          </button>
          {loadingRoom ? (
            <Skeleton className="h-8 w-56" />
          ) : roomError ? (
            <h1 className="text-xl font-semibold text-destructive">加载房间失败：{roomError}</h1>
          ) : (
            <div className="flex flex-wrap items-center gap-2.5">
              <h1 className="text-2xl font-semibold tracking-tight">{room?.name ?? roomId}</h1>
              <Badge variant="outline" className="font-mono text-xs gap-1">
                {roomId}
              </Badge>
              <CopyButton value={roomId} label="复制房间 ID" />
            </div>
          )}
          {room && (
            <p className="text-xs text-muted-foreground tabular-nums">
              参会上限 {room.participantLimit} · 推流上限 {room.inputLimit} · 角色{' '}
              {room.roles?.map((r) => r.role).join(', ') || '默认'} · 视图{' '}
              {room.views?.map((v) => v.label).join(', ') || '无'}
            </p>
          )}
        </div>

        <div className="flex items-center gap-2 shrink-0">
          <Button variant="outline" size="sm" onClick={() => void loadLiveState()} disabled={loadingLive}>
            <RefreshCw className={`size-3.5 ${loadingLive ? 'animate-spin' : ''}`} />
            刷新状态
          </Button>
          <Button size="sm" onClick={() => setActiveTab('tokens')} id="btn-quick-mint-tab">
            <KeyRound className="size-3.5" />
            签发令牌
          </Button>
        </div>
      </div>

      {/* Agent Offline Notice */}
      {agentOffline && (
        <div className="flex items-start gap-3 rounded-lg border border-amber-500/30 bg-amber-500/10 px-4 py-3 text-xs text-amber-800 dark:text-amber-300">
          <Info className="size-4 mt-0.5 shrink-0" />
          <div className="space-y-0.5">
            <div className="font-medium">Conference Agent 当前未连接（HTTP 503）</div>
            <div className="opacity-90">
              管理面（房间配置、令牌签发、服务凭证、监控指标）均可正常使用；参会者、实时媒体流、录制、推流、AI 分析、SIP 与级联功能在启动 framedag_conference_agent 后自动可用。
            </div>
          </div>
        </div>
      )}

      {/* 5-Tab Workbench */}
      <Tabs value={activeTab} onValueChange={setActiveTab}>
        <TabsList>
          <TabsTrigger value="participants" id="tab-participants">
            <Users className="size-3.5" /> 参会者 ({participants.length})
          </TabsTrigger>
          <TabsTrigger value="streams" id="tab-streams">
            <Video className="size-3.5" /> 媒体流 ({streams.length})
          </TabsTrigger>
          <TabsTrigger value="egress" id="tab-egress">
            <Disc3 className="size-3.5" /> 录制与推流 ({recordings.length + streamingOuts.length})
          </TabsTrigger>
          <TabsTrigger value="extensions" id="tab-extensions">
            <Brain className="size-3.5" /> 扩展能力 ({analytics.length + sipCalls.length + cascades.length})
          </TabsTrigger>
          <TabsTrigger value="tokens" id="tab-tokens">
            <KeyRound className="size-3.5" /> 令牌与 WHIP/WHEP
          </TabsTrigger>
        </TabsList>

        {/* Tab 1: Participants */}
        <TabsContent value="participants">
          <Card>
            <CardHeader className="pb-3">
              <CardTitle className="text-base">在线参会者</CardTitle>
              <CardDescription>查看当前加入房间的客户端、角色及音视频发布/订阅权限</CardDescription>
            </CardHeader>
            <CardContent className="p-0">
              {participants.length === 0 ? (
                <div className="py-12 text-center text-sm text-muted-foreground">
                  {agentOffline ? 'Conference Agent 离线，暂无法查询在线参会者' : '当前房间暂无在线参会者'}
                </div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>用户</TableHead>
                      <TableHead>参会者 ID</TableHead>
                      <TableHead>角色</TableHead>
                      <TableHead>权限</TableHead>
                      <TableHead className="text-right">操作</TableHead>
                    </TableRow>
                  </TableHeader>
                  <TableBody>
                    {participants.map((p) => (
                      <TableRow key={p.id}>
                        <TableCell className="font-medium">{p.user}</TableCell>
                        <TableCell className="font-mono text-xs text-muted-foreground">{p.id}</TableCell>
                        <TableCell>
                          <Badge variant="secondary">{p.role}</Badge>
                        </TableCell>
                        <TableCell>
                          <div className="flex flex-wrap gap-1 text-[10px]">
                            <Badge variant={p.permission?.publish?.audio ? 'success' : 'outline'}>
                              发·音
                            </Badge>
                            <Badge variant={p.permission?.publish?.video ? 'success' : 'outline'}>
                              发·视
                            </Badge>
                            <Badge variant={p.permission?.subscribe?.audio ? 'info' : 'outline'}>
                              收·音
                            </Badge>
                            <Badge variant={p.permission?.subscribe?.video ? 'info' : 'outline'}>
                              收·视
                            </Badge>
                          </div>
                        </TableCell>
                        <TableCell className="text-right">
                          <div className="inline-flex items-center gap-1">
                            <Button variant="ghost" size="sm" onClick={() => openEditPerm(p)}>
                              <Shield className="size-3.5" /> 权限
                            </Button>
                            <Button
                              variant="ghost"
                              size="icon-sm"
                              className="text-destructive hover:text-destructive"
                              onClick={() => void handleDropParticipant(p)}
                              title="踢出房间"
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

        {/* Tab 2: Streams */}
        <TabsContent value="streams">
          <Card>
            <CardHeader className="flex flex-row items-center justify-between gap-2 pb-3">
              <div>
                <CardTitle className="text-base">房间媒体流</CardTitle>
                <CardDescription>管理 forward/mixed 流轨道状态，或从外部 RTSP/RTMP 拉流接入</CardDescription>
              </div>
              <Button size="sm" onClick={() => setStreamInOpen(true)} disabled={agentOffline}>
                <Plus className="size-3.5" /> 拉流接入 (Streaming In)
              </Button>
            </CardHeader>
            <CardContent className="p-0">
              {streams.length === 0 ? (
                <div className="py-12 text-center text-sm text-muted-foreground">
                  {agentOffline ? 'Conference Agent 离线，暂无法查询实时媒体流' : '当前房间暂无活跃媒体流'}
                </div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>流 ID</TableHead>
                      <TableHead>类型</TableHead>
                      <TableHead>音视频轨道</TableHead>
                      <TableHead>视图</TableHead>
                      <TableHead className="text-right">操作</TableHead>
                    </TableRow>
                  </TableHeader>
                  <TableBody>
                    {streams.map((st) => {
                      const audioTrack = st.media?.tracks?.find((t) => t.type === 'audio')
                      const videoTrack = st.media?.tracks?.find((t) => t.type === 'video')
                      const audioActive = audioTrack?.status !== 'inactive'
                      const videoActive = videoTrack?.status !== 'inactive'
                      return (
                        <TableRow key={st.id}>
                          <TableCell className="font-mono text-xs">
                            <div className="flex items-center gap-1">
                              <span className="truncate max-w-[160px]">{st.id}</span>
                              <CopyButton value={st.id} label="复制流 ID" />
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
                                  title={audioActive ? '静音音频' : '恢复音频'}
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
                                  {videoActive ? '暂停视频' : '恢复视频'}
                                </Button>
                              )}
                              <Button
                                variant="ghost"
                                size="icon-sm"
                                className="text-destructive hover:text-destructive"
                                onClick={() => void handleDeleteStream(st.id)}
                                title="删除流"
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
                  <Disc3 className="size-4 text-muted-foreground" /> 服务端录制
                </CardTitle>
                <CardDescription>将房间音视频流录制为 MP4 / MKV 文件</CardDescription>
              </div>
              <Button size="sm" onClick={() => setRecOpen(true)} disabled={agentOffline}>
                <Plus className="size-3.5" /> 开始录制
              </Button>
            </CardHeader>
            <CardContent className="p-0">
              {recordings.length === 0 ? (
                <div className="py-8 text-center text-sm text-muted-foreground">暂无进行中的录制任务</div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>任务 ID</TableHead>
                      <TableHead>存储路径 / URL</TableHead>
                      <TableHead className="text-right">操作</TableHead>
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
                                await client.stopRecording(roomId, r.id)
                                toast.success('已停止录制')
                                await loadLiveState()
                              } catch (err) {
                                toast.error(err instanceof Error ? err.message : '停止失败')
                              }
                            }}
                          >
                            停止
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
                  <Radio className="size-4 text-muted-foreground" /> 转推输出 (Streaming Out)
                </CardTitle>
                <CardDescription>将房间媒体流转推至 RTMP / HLS / RTSP CDN</CardDescription>
              </div>
              <Button size="sm" onClick={() => setOutOpen(true)} disabled={agentOffline}>
                <Plus className="size-3.5" /> 启动推流
              </Button>
            </CardHeader>
            <CardContent className="p-0">
              {streamingOuts.length === 0 ? (
                <div className="py-8 text-center text-sm text-muted-foreground">暂无进行中的推流任务</div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>任务 ID</TableHead>
                      <TableHead>目标地址</TableHead>
                      <TableHead className="text-right">操作</TableHead>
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
                                await client.stopStreamingOut(roomId, o.id)
                                toast.success('已停止推流')
                                await loadLiveState()
                              } catch (err) {
                                toast.error(err instanceof Error ? err.message : '停止失败')
                              }
                            }}
                          >
                            停止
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
                  <Brain className="size-4 text-muted-foreground" /> AI 视频分析 (Analytics)
                </CardTitle>
                <CardDescription>挂载独立进程 framedag_analytics_agent 执行智能分析流水线</CardDescription>
              </div>
              <Button size="sm" onClick={() => setAnaOpen(true)} disabled={agentOffline}>
                <Plus className="size-3.5" /> 启动分析
              </Button>
            </CardHeader>
            <CardContent className="p-0">
              {analytics.length === 0 ? (
                <div className="py-8 text-center text-sm text-muted-foreground">暂无运行中的分析任务</div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>任务 ID</TableHead>
                      <TableHead>算法</TableHead>
                      <TableHead className="text-right">操作</TableHead>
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
                                await client.stopAnalytics(roomId, a.id)
                                toast.success('已停止分析任务')
                                await loadLiveState()
                              } catch (err) {
                                toast.error(err instanceof Error ? err.message : '停止失败')
                              }
                            }}
                          >
                            停止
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
                  <PhoneCall className="size-4 text-muted-foreground" /> SIP 呼叫桥接
                </CardTitle>
                <CardDescription>通过 framedag_sip_gateway 呼出或管理会议内 SIP 终端</CardDescription>
              </div>
              <Button size="sm" onClick={() => setSipOpen(true)} disabled={agentOffline}>
                <Plus className="size-3.5" /> 发起呼叫
              </Button>
            </CardHeader>
            <CardContent className="p-0">
              {sipCalls.length === 0 ? (
                <div className="py-8 text-center text-sm text-muted-foreground">暂无活跃 SIP 呼叫</div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>呼叫 ID</TableHead>
                      <TableHead>对端 URI</TableHead>
                      <TableHead>方向</TableHead>
                      <TableHead className="text-right">操作</TableHead>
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
                                await client.endSipCall(roomId, c.id)
                                toast.success('已挂断 SIP 呼叫')
                                await loadLiveState()
                              } catch (err) {
                                toast.error(err instanceof Error ? err.message : '挂断失败')
                              }
                            }}
                          >
                            挂断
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
                  <Globe2 className="size-4 text-muted-foreground" /> 跨集群级联 (Cascading)
                </CardTitle>
                <CardDescription>订阅远端 FrameDAG 集群的媒体流并引入当前房间</CardDescription>
              </div>
              <Button size="sm" onClick={() => setCasOpen(true)} disabled={agentOffline}>
                <Plus className="size-3.5" /> 建立级联
              </Button>
            </CardHeader>
            <CardContent className="p-0">
              {cascades.length === 0 ? (
                <div className="py-8 text-center text-sm text-muted-foreground">暂无活跃级联连接</div>
              ) : (
                <Table>
                  <TableHeader>
                    <TableRow>
                      <TableHead>级联 ID</TableHead>
                      <TableHead>远端地址</TableHead>
                      <TableHead>远端流 ID</TableHead>
                      <TableHead>状态</TableHead>
                      <TableHead className="text-right">操作</TableHead>
                    </TableRow>
                  </TableHeader>
                  <TableBody>
                    {cascades.map((c) => (
                      <TableRow key={c.id}>
                        <TableCell className="font-mono text-xs">{c.id}</TableCell>
                        <TableCell className="font-mono text-xs">{c.remoteConferenceAddress}</TableCell>
                        <TableCell className="font-mono text-xs">{c.remoteStreamId}</TableCell>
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
                                await client.stopCascade(roomId, c.id)
                                toast.success('已断开级联')
                                await loadLiveState()
                              } catch (err) {
                                toast.error(err instanceof Error ? err.message : '断开失败')
                              }
                            }}
                          >
                            断开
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
                <CardTitle className="text-base">签发一次性入会令牌</CardTitle>
                <CardDescription>调用 POST /v1/rooms/:room/tokens 生成标准 Ed25519 (EdDSA) Room JWT</CardDescription>
              </CardHeader>
              <CardContent>
                <form onSubmit={handleMintToken} className="space-y-4">
                  <div className="grid grid-cols-1 gap-3 sm:grid-cols-2">
                    <div className="grid gap-1.5">
                      <Label htmlFor="tok-user">用户名</Label>
                      <Input
                        id="tok-user"
                        value={tokenUser}
                        onChange={(e) => setTokenUser(e.target.value)}
                        placeholder="alice"
                      />
                    </div>
                    <div className="grid gap-1.5">
                      <Label htmlFor="tok-role">角色</Label>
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
                      <Label htmlFor="tok-region">区域偏好（可选）</Label>
                      <Input
                        id="tok-region"
                        value={tokenRegion}
                        onChange={(e) => setTokenRegion(e.target.value)}
                        placeholder="ap-east"
                      />
                    </div>
                    <div className="grid gap-1.5">
                      <Label htmlFor="tok-isp">运营商偏好（可选）</Label>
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
                    {minting ? '签发中...' : '生成 Room JWT'}
                  </Button>
                </form>

                {mintedToken && (
                  <div className="mt-5 space-y-3 border-t pt-4">
                    <div className="flex items-center justify-between gap-2">
                      <div className="flex items-center gap-2">
                        <span className="text-xs font-medium">Room JWT (EdDSA / Ed25519)</span>
                        {decodedToken?.expiresAt && (
                          <Badge variant={decodedToken.isExpired ? 'destructive' : 'success'} className="text-[10px]">
                            {decodedToken.isExpired ? '已过期' : `过期于 ${decodedToken.expiresAt.toLocaleTimeString('zh-CN')}`}
                          </Badge>
                        )}
                      </div>
                      <CopyButton value={mintedToken} label="复制 JWT" size="sm" />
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
                <CardTitle className="text-base">WHIP / WHEP 接入命令</CardTitle>
                <CardDescription>使用标准 WebRTC HTTP 协议推流或拉流（基于 Portal 网关）</CardDescription>
              </CardHeader>
              <CardContent className="space-y-4">
                <div className="space-y-1.5">
                  <div className="flex items-center justify-between text-xs font-medium">
                    <span>WHIP 推流端点</span>
                    <CopyButton value={whipUrl} label="复制 URL" size="sm" />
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
                    <span>WHEP 拉流端点</span>
                    <CopyButton value={whepUrl} label="复制 URL" size="sm" />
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

      {/* Dialog: Edit Participant Permissions */}
      <Dialog open={editingPart !== null} onOpenChange={(o) => !o && setEditingPart(null)}>
        <DialogContent className="sm:max-w-[400px]">
          <DialogHeader>
            <DialogTitle>调整参会者权限</DialogTitle>
            <DialogDescription>
              {editingPart?.user}（<span className="font-mono text-xs">{editingPart?.id}</span>）
            </DialogDescription>
          </DialogHeader>
          <div className="space-y-3 py-2 text-sm">
            <label className="flex items-center justify-between">
              <span>允许发布音频</span>
              <Switch checked={permPubAudio} onCheckedChange={setPermPubAudio} />
            </label>
            <label className="flex items-center justify-between">
              <span>允许发布视频</span>
              <Switch checked={permPubVideo} onCheckedChange={setPermPubVideo} />
            </label>
            <label className="flex items-center justify-between">
              <span>允许订阅音频</span>
              <Switch checked={permSubAudio} onCheckedChange={setPermSubAudio} />
            </label>
            <label className="flex items-center justify-between">
              <span>允许订阅视频</span>
              <Switch checked={permSubVideo} onCheckedChange={setPermSubVideo} />
            </label>
          </div>
          <DialogFooter>
            <Button variant="ghost" onClick={() => setEditingPart(null)}>
              取消
            </Button>
            <Button onClick={handleSavePerm} disabled={savingPerm}>
              {savingPerm ? '保存中...' : '保存'}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>

      {/* Dialog: Streaming In */}
      <Dialog open={streamInOpen} onOpenChange={setStreamInOpen}>
        <DialogContent className="sm:max-w-[440px]">
          <form onSubmit={handleAddStreamingIn}>
            <DialogHeader>
              <DialogTitle>外部拉流接入 (Streaming In)</DialogTitle>
              <DialogDescription>支持 RTSP / RTMP / HTTP-FLV 等媒体源地址</DialogDescription>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="in-url">源流地址</Label>
                <Input
                  id="in-url"
                  placeholder="rtsp://192.168.1.10:554/stream"
                  value={streamInUrl}
                  onChange={(e) => setStreamInUrl(e.target.value)}
                  className="font-mono text-xs"
                />
              </div>
              <div className="grid gap-1.5">
                <Label>传输协议</Label>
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
                取消
              </Button>
              <Button type="submit" disabled={addingStreamIn}>
                {addingStreamIn ? '接入中...' : '确认拉流'}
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
              <DialogTitle>启动服务端录制</DialogTitle>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="rec-stream">源流 ID</Label>
                <Input
                  id="rec-stream"
                  value={recStreamId}
                  onChange={(e) => setRecStreamId(e.target.value)}
                  placeholder="stream-id"
                  className="font-mono text-xs"
                />
              </div>
              <div className="grid gap-1.5">
                <Label>封装格式</Label>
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
                <Label htmlFor="rec-url">输出路径（可选）</Label>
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
                取消
              </Button>
              <Button type="submit" disabled={startingRec}>
                {startingRec ? '启动中...' : '开始录制'}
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
              <DialogTitle>启动转推输出</DialogTitle>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="out-stream">源流 ID</Label>
                <Input
                  id="out-stream"
                  value={outStreamId}
                  onChange={(e) => setOutStreamId(e.target.value)}
                  className="font-mono text-xs"
                />
              </div>
              <div className="grid gap-1.5">
                <Label>协议</Label>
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
                <Label htmlFor="out-url">推流目标 URL</Label>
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
                取消
              </Button>
              <Button type="submit" disabled={startingOut}>
                {startingOut ? '启动中...' : '启动推流'}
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
              <DialogTitle>启动 AI 分析任务</DialogTitle>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="ana-stream">源视频流 ID</Label>
                <Input
                  id="ana-stream"
                  value={anaStreamId}
                  onChange={(e) => setAnaStreamId(e.target.value)}
                  className="font-mono text-xs"
                />
              </div>
              <div className="grid gap-1.5">
                <Label htmlFor="ana-algo">算法插件名称</Label>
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
                取消
              </Button>
              <Button type="submit" disabled={startingAna}>
                {startingAna ? '启动中...' : '确认启动'}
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
              <DialogTitle>发起 SIP 呼叫</DialogTitle>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="sip-peer">对端 SIP URI</Label>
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
                取消
              </Button>
              <Button type="submit" disabled={callingSip}>
                {callingSip ? '呼叫中...' : '拨号'}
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
              <DialogTitle>建立跨集群级联</DialogTitle>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="cas-addr">远端 Conference 地址</Label>
                <Input
                  id="cas-addr"
                  value={casAddr}
                  onChange={(e) => setCasAddr(e.target.value)}
                  placeholder="10.0.0.2:50054"
                  className="font-mono text-xs"
                />
              </div>
              <div className="grid gap-1.5">
                <Label htmlFor="cas-room">远端房间 ID（可选）</Label>
                <Input
                  id="cas-room"
                  value={casRemoteRoom}
                  onChange={(e) => setCasRemoteRoom(e.target.value)}
                  className="font-mono text-xs"
                />
              </div>
              <div className="grid gap-1.5">
                <Label htmlFor="cas-stream">远端流 ID</Label>
                <Input
                  id="cas-stream"
                  value={casRemoteStream}
                  onChange={(e) => setCasRemoteStream(e.target.value)}
                  className="font-mono text-xs"
                />
              </div>
              <label className="flex items-center justify-between text-sm">
                <span>启用 TLS 加密传输</span>
                <Switch checked={casUseTls} onCheckedChange={setCasUseTls} />
              </label>
            </div>
            <DialogFooter>
              <Button type="button" variant="ghost" onClick={() => setCasOpen(false)}>
                取消
              </Button>
              <Button type="submit" disabled={startingCas}>
                {startingCas ? '连接中...' : '建立级联'}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>
    </div>
  )
}
