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
import { parsePrometheusText } from '@/lib/prometheus'
import type { ApiKeyRecord, RoomConfig } from '@/lib/types'
import { formatNumber } from '@/lib/utils'

interface OverviewPageProps {
  onOpenRoom: (roomId: string) => void
  onNavigateRooms: () => void
  onNavigateApiKeys: () => void
  onNavigateMetrics: () => void
}

const CLUSTER_MODULES = [
  { name: 'framedag_cluster_manager', port: '10080', role: '节点注册、心跳与负载均衡' },
  { name: 'framedag_webrtc_agent', port: '50051', role: 'WebRTC M161 媒体接入与传输' },
  { name: 'framedag_audio_agent', port: '50052', role: '音频混音与编解码流水线' },
  { name: 'framedag_video_agent', port: '50053', role: '视频合流与转码流水线' },
  { name: 'framedag_conference_agent', port: '50054', role: '房间状态机、信令与级联' },
  { name: 'framedag_recording_agent', port: '50055', role: 'MP4/MKV 服务端录制' },
  { name: 'framedag_streaming_agent', port: '50056', role: 'RTMP/HLS/RTSP 拉流与推流' },
  { name: 'framedag_analytics_agent', port: '50057', role: '独立进程 AI 视频分析' },
  { name: 'framedag_sip_gateway', port: '50058 / 5060', role: 'SIP 信令与 RTP 桥接' },
  { name: 'framedag_management_api', port: '3000', role: '控制面 REST、Ed25519 JWKS 与 OIDC' },
  { name: 'framedag_portal', port: '8080', role: 'WS/WSS 信令与 WHIP/WHEP 网关' },
]

export function OverviewPage({
  onOpenRoom,
  onNavigateRooms,
  onNavigateApiKeys,
  onNavigateMetrics,
}: OverviewPageProps) {
  const { client, user, status, lastError, refreshKey, setConnectionDialogOpen, enterDemoMode, hasScope } =
    useConsole()

  const [loading, setLoading] = useState(true)
  const [rooms, setRooms] = useState<RoomConfig[]>([])
  const [apiKeys, setApiKeys] = useState<ApiKeyRecord[]>([])
  const [apiRequests, setApiRequests] = useState<number>(0)
  const [tokensIssued, setTokensIssued] = useState<number>(0)
  const [loadError, setLoadError] = useState<string | null>(null)

  const [createOpen, setCreateOpen] = useState(false)
  const [creating, setCreating] = useState(false)
  const [newName, setNewName] = useState('')
  const [newParticipantLimit, setNewParticipantLimit] = useState('50')
  const [newInputLimit, setNewInputLimit] = useState('20')

  const fetchOverview = useCallback(async () => {
    setLoading(true)
    setLoadError(null)
    try {
      const [roomRes, keyRes, metricsRes] = await Promise.allSettled([
        client.listRooms(1, 50),
        hasScope('keys:manage') ? client.listApiKeys() : Promise.resolve([]),
        client.getMetrics(),
      ])

      if (roomRes.status === 'fulfilled') {
        setRooms(Array.isArray(roomRes.value) ? roomRes.value : [])
      } else {
        setRooms([])
        setLoadError(roomRes.reason instanceof Error ? roomRes.reason.message : '加载房间失败')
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
  }, [client, hasScope])

  useEffect(() => {
    void fetchOverview()
  }, [fetchOverview, refreshKey])

  const handleQuickCreateRoom = async (e: React.FormEvent) => {
    e.preventDefault()
    const name = newName.trim()
    if (!name) {
      toast.error('请输入房间名称')
      return
    }
    setCreating(true)
    try {
      const created = await client.createRoom({
        name,
        options: {
          participantLimit: Number(newParticipantLimit) || 50,
          inputLimit: Number(newInputLimit) || 20,
        },
      })
      toast.success(`已创建房间「${created.name}」`)
      setCreateOpen(false)
      setNewName('')
      await fetchOverview()
    } catch (err) {
      toast.error(err instanceof Error ? `创建失败：${err.message}` : '创建房间失败')
    } finally {
      setCreating(false)
    }
  }

  return (
    <div className="space-y-6">
      {/* Header */}
      <div className="flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
        <div>
          <h1 className="text-2xl font-semibold tracking-tight">集群总览</h1>
          <p className="text-sm text-muted-foreground mt-1">
            查看 pure C++20 FrameDAG 控制面状态、活跃房间与服务凭证摘要。
          </p>
        </div>
        <div className="flex items-center gap-2">
          <Button variant="outline" onClick={() => setConnectionDialogOpen(true)}>
            <ShieldCheck className="size-4" />
            连接设置
          </Button>
          <Button onClick={() => setCreateOpen(true)} id="btn-overview-create-room">
            <Plus className="size-4" />
            创建房间
          </Button>
        </div>
      </div>

      {/* Disconnected Alert Banner */}
      {status === 'disconnected' && (
        <div className="flex flex-col gap-3 rounded-lg border border-destructive/30 bg-destructive/5 p-4 sm:flex-row sm:items-center sm:justify-between">
          <div className="flex items-start gap-3">
            <AlertTriangle className="size-4 text-destructive mt-0.5 shrink-0" />
            <div className="space-y-0.5 text-sm">
              <div className="font-medium text-foreground">无法连接到 Management API</div>
              <div className="text-xs text-muted-foreground">
                {lastError ?? loadError ?? '请检查 API 地址、CORS 或登录状态。'}
              </div>
            </div>
          </div>
          <div className="flex items-center gap-2 shrink-0">
            <Button size="sm" variant="outline" onClick={() => setConnectionDialogOpen(true)}>
              配置端点
            </Button>
            <Button
              size="sm"
              onClick={enterDemoMode}
              id="btn-enable-demo"
            >
              启用演示模式
            </Button>
          </div>
        </div>
      )}

      {/* KPI Strip */}
      <div className="grid grid-cols-1 gap-4 sm:grid-cols-2 xl:grid-cols-4">
        <Card>
          <CardHeader className="pb-2">
            <CardDescription className="flex items-center justify-between">
              <span>活跃房间数</span>
              <Video className="size-4 text-muted-foreground" />
            </CardDescription>
            <CardTitle className="text-2xl tabular-nums">
              {loading ? <Skeleton className="h-8 w-16" /> : formatNumber(rooms.length)}
            </CardTitle>
          </CardHeader>
          <CardContent>
            <button
              type="button"
              onClick={onNavigateRooms}
              className="text-xs text-muted-foreground hover:text-foreground inline-flex items-center gap-1 cursor-pointer"
            >
              进入房间管理 <ArrowRight className="size-3" />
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
              管理 Scoped API Keys <ArrowRight className="size-3" />
            </button>
          </CardContent>
        </Card>

        <Card>
          <CardHeader className="pb-2">
            <CardDescription className="flex items-center justify-between">
              <span>API 请求总数</span>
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
              查看 Prometheus 指标 <ArrowRight className="size-3" />
            </button>
          </CardContent>
        </Card>

        <Card>
          <CardHeader className="pb-2">
            <CardDescription className="flex items-center justify-between">
              <span>已签发令牌数</span>
              <ShieldCheck className="size-4 text-muted-foreground" />
            </CardDescription>
            <CardTitle className="text-2xl tabular-nums">
              {loading ? <Skeleton className="h-8 w-16" /> : formatNumber(tokensIssued)}
            </CardTitle>
          </CardHeader>
          <CardContent>
            <span className="text-xs text-muted-foreground">
              当前身份：<span className="font-mono">{user?.name ?? '—'}</span>
            </span>
          </CardContent>
        </Card>
      </div>

      {/* Main Split: Rooms Quick Table + Architecture */}
      <div className="grid grid-cols-1 gap-6 xl:grid-cols-3">
        <Card className="xl:col-span-2">
          <CardHeader className="flex flex-row items-center justify-between gap-2 pb-3">
            <div>
              <CardTitle>房间快速入口</CardTitle>
              <CardDescription className="mt-1">点击任意房间进入参会者、媒体流、录制与令牌工作台</CardDescription>
            </div>
            <Button variant="ghost" size="sm" onClick={onNavigateRooms}>
              全部房间 <ArrowRight className="size-3.5" />
            </Button>
          </CardHeader>
          <CardContent className="p-0">
            {loading ? (
              <div className="space-y-3 p-6 pt-2">
                <Skeleton className="h-10 w-full" />
                <Skeleton className="h-10 w-full" />
                <Skeleton className="h-10 w-full" />
              </div>
            ) : rooms.length === 0 ? (
              <div className="flex flex-col items-center justify-center py-12 text-center px-6">
                <Video className="size-8 text-muted-foreground/50 mb-2" />
                <p className="text-sm font-medium">暂无房间</p>
                <p className="text-xs text-muted-foreground mt-1 mb-4">
                  创建一个会议房间后即可签发令牌并接入 WebRTC / WHIP / WHEP 流。
                </p>
                <Button size="sm" onClick={() => setCreateOpen(true)}>
                  <Plus className="size-3.5" /> 创建首个房间
                </Button>
              </div>
            ) : (
              <Table>
                <TableHeader>
                  <TableRow>
                    <TableHead>房间名称</TableHead>
                    <TableHead>房间 ID</TableHead>
                    <TableHead className="text-right">上限</TableHead>
                    <TableHead className="text-right">视图</TableHead>
                    <TableHead className="text-right">操作</TableHead>
                  </TableRow>
                </TableHeader>
                <TableBody>
                  {rooms.slice(0, 6).map((room) => (
                    <TableRow key={room._id}>
                      <TableCell className="font-medium">{room.name}</TableCell>
                      <TableCell>
                        <div className="flex items-center gap-1 font-mono text-xs text-muted-foreground">
                          <span className="max-w-[140px] truncate">{room._id}</span>
                          <CopyButton value={room._id} label="复制房间 ID" />
                        </div>
                      </TableCell>
                      <TableCell className="text-right tabular-nums text-xs text-muted-foreground">
                        {room.participantLimit} / {room.inputLimit}
                      </TableCell>
                      <TableCell className="text-right tabular-nums">
                        <Badge variant="secondary">{room.views?.length ?? 0}</Badge>
                      </TableCell>
                      <TableCell className="text-right">
                        <Button
                          variant="outline"
                          size="sm"
                          onClick={() => onOpenRoom(room._id)}
                        >
                          工作台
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
              C++20 服务拓扑
            </CardTitle>
            <CardDescription>11 个独立原生二进制服务组件</CardDescription>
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
                    <div className="text-muted-foreground truncate mt-0.5">{mod.role}</div>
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

      {/* Quick Create Room Dialog */}
      <Dialog open={createOpen} onOpenChange={setCreateOpen}>
        <DialogContent className="sm:max-w-[440px]">
          <form onSubmit={handleQuickCreateRoom}>
            <DialogHeader>
              <DialogTitle>创建会议房间</DialogTitle>
              <DialogDescription>
                调用 POST /v1/rooms 创建新房间，默认包含 presenter 与 viewer 角色权限。
              </DialogDescription>
            </DialogHeader>
            <div className="grid gap-4 py-4">
              <div className="grid gap-1.5">
                <Label htmlFor="quick-room-name">房间名称</Label>
                <Input
                  id="quick-room-name"
                  placeholder="例如：weekly-standup"
                  value={newName}
                  onChange={(e) => setNewName(e.target.value)}
                  autoFocus
                />
              </div>
              <div className="grid grid-cols-2 gap-3">
                <div className="grid gap-1.5">
                  <Label htmlFor="quick-part-limit">参会人数上限</Label>
                  <Input
                    id="quick-part-limit"
                    type="number"
                    min={1}
                    value={newParticipantLimit}
                    onChange={(e) => setNewParticipantLimit(e.target.value)}
                  />
                </div>
                <div className="grid gap-1.5">
                  <Label htmlFor="quick-input-limit">推流路数上限</Label>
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
                取消
              </Button>
              <Button type="submit" disabled={creating} id="btn-submit-quick-room">
                {creating ? '创建中...' : '确认创建'}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>
    </div>
  )
}
