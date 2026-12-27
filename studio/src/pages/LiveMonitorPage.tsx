// Copyright (C) <2026> FrameDAG Platform
//
// SPDX-License-Identifier: Apache-2.0

import { useCallback, useEffect, useRef, useState } from 'react'
import {
  ArrowDown,
  ArrowLeft,
  ArrowRight,
  ArrowUp,
  Ban,
  Camera,
  Eraser,
  GitBranch,
  Maximize2,
  Minimize2,
  Move,
  Play,
  Plus,
  Save,
  Send,
  ShieldCheck,
  Square,
  Trash2,
  Wifi,
  WifiOff,
  Zap,
  ZoomIn,
  ZoomOut,
} from 'lucide-react'
import { toast } from 'sonner'
import { PageHeader } from '@/components/PageHeader'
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
import { Switch } from '@/components/ui/switch'
import {
  buildOverlayWsUrl,
  controlDevicePtz,
  fetchDatasets,
  fetchDeployments,
  fetchStreams,
  fireTrigger,
  patchDeploymentNode,
  sendDebugFrameToDataset,
  setDeploymentOverride,
  startDeployment,
  stopDeployment,
} from '@/lib/api'
import { useI18n } from '@/i18n/I18nContext'
import type { DatasetInfo, DeploymentInfo, OverlayFrameMessage, StreamInfo } from '@/lib/types'

interface RoiZone {
  name: string
  points: [number, number][]
  debounce_ms?: number
}

interface Props {
  initialDeploymentId?: string
  onEditPipeline?: (pipelineId: string) => void
  onSelectDeploymentUrl?: (depId: string) => void
}

export function LiveMonitorPage({
  initialDeploymentId,
  onEditPipeline,
  onSelectDeploymentUrl,
}: Props) {
  const { t } = useI18n()
  const [deployments, setDeployments] = useState<DeploymentInfo[]>([])
  const [streams, setStreams] = useState<StreamInfo[]>([])
  const [selectedId, setSelectedId] = useState<string>(initialDeploymentId ?? '')
  const [wsState, setWsState] = useState<'disconnected' | 'connected' | 'reconnecting'>('disconnected')
  const [frame, setFrame] = useState<OverlayFrameMessage | null>(null)
  const [drawMode, setDrawMode] = useState(false)
  const [roiPoints, setRoiPoints] = useState<[number, number][]>([])
  const [roiZoneName, setRoiZoneName] = useState('')
  const [roiDebounceMs, setRoiDebounceMs] = useState(1000)
  const [zones, setZones] = useState<RoiZone[]>([])
  const [zonesSyncedForDep, setZonesSyncedForDep] = useState<string>('')
  const [ptzOpen, setPtzOpen] = useState(true)
  const [ptzBusy, setPtzBusy] = useState(false)
  const [isFullscreen, setIsFullscreen] = useState(false)

  // Capture frame -> Dataset dialog state
  const [captureOpen, setCaptureOpen] = useState(false)
  const [captureDatasets, setCaptureDatasets] = useState<DatasetInfo[]>([])
  const [captureDatasetId, setCaptureDatasetId] = useState('')
  const [captureBusy, setCaptureBusy] = useState(false)

  const canvasRef = useRef<HTMLCanvasElement | null>(null)
  const videoCardRef = useRef<HTMLDivElement | null>(null)
  const imgRef = useRef<HTMLImageElement | null>(null)
  const draggingVertexRef = useRef<number | null>(null)

  const loadDeps = useCallback(async () => {
    try {
      const [list, sList] = await Promise.all([
        fetchDeployments(),
        fetchStreams().catch(() => [] as StreamInfo[]),
      ])
      setDeployments(list)
      setStreams(sList)
      if (!selectedId && list.length > 0) {
        setSelectedId(initialDeploymentId || list[0].id)
      }
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to load deployments'))
    }
  }, [initialDeploymentId, selectedId, t])

  useEffect(() => {
    void loadDeps()
  }, [loadDeps])

  useEffect(() => {
    if (initialDeploymentId) setSelectedId(initialDeploymentId)
  }, [initialDeploymentId])

  useEffect(() => {
    const onFsChange = () => setIsFullscreen(Boolean(document.fullscreenElement))
    document.addEventListener('fullscreenchange', onFsChange)
    return () => document.removeEventListener('fullscreenchange', onFsChange)
  }, [])

  // Esc exits ROI draw mode
  useEffect(() => {
    if (!drawMode) return
    const onKeyDown = (e: KeyboardEvent) => {
      if (e.key === 'Escape') {
        setDrawMode(false)
      }
    }
    window.addEventListener('keydown', onKeyDown)
    return () => window.removeEventListener('keydown', onKeyDown)
  }, [drawMode])

  const selectedDep = deployments.find((d) => d.id === selectedId)
  const boundStream = selectedDep?.streamId
    ? streams.find((s) => s.id === selectedDep.streamId)
    : undefined

  // Seed local multi-zone list once per deployment from live frame annotations
  useEffect(() => {
    if (!selectedId || zonesSyncedForDep === selectedId) return
    const incoming = frame?.annotations?.zones
    if (incoming && incoming.length > 0) {
      setZones(incoming.map((z) => ({ name: z.name, points: z.points })))
      setZonesSyncedForDep(selectedId)
    }
  }, [frame?.annotations?.zones, selectedId, zonesSyncedForDep])

  useEffect(() => {
    setZones([])
    setRoiPoints([])
    setZonesSyncedForDep('')
  }, [selectedId])

  const handleSelectDeployment = (depId: string) => {
    setSelectedId(depId)
    onSelectDeploymentUrl?.(depId)
  }

  const handlePtz = async (
    action: 'up' | 'down' | 'left' | 'right' | 'zoom_in' | 'zoom_out' | 'stop',
  ) => {
    if (!boundStream?.deviceId) return
    setPtzBusy(true)
    try {
      const res = await controlDevicePtz(boundStream.deviceId, { action, speed: 4 })
      if (!res.ok) toast.error(res.message || t('PTZ command failed'))
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('PTZ control failed'))
    } finally {
      setPtzBusy(false)
    }
  }

  // WebSocket with exponential backoff auto-reconnect
  useEffect(() => {
    if (!selectedId || selectedDep?.status !== 'running') {
      setWsState('disconnected')
      return
    }
    let cancelled = false
    let attempt = 0
    let retryTimer: number | null = null
    let ws: WebSocket | null = null

    const connect = () => {
      if (cancelled) return
      ws = new WebSocket(buildOverlayWsUrl(selectedId))
      ws.onopen = () => {
        attempt = 0
        if (!cancelled) setWsState('connected')
      }
      ws.onmessage = (evt) => {
        try {
          const msg = JSON.parse(String(evt.data)) as OverlayFrameMessage
          if (!cancelled) setFrame(msg)
        } catch {
          // ignore malformed packet
        }
      }
      ws.onclose = () => {
        if (cancelled) return
        setWsState('reconnecting')
        const delay = Math.min(15000, 1000 * 2 ** attempt)
        attempt += 1
        retryTimer = window.setTimeout(connect, delay)
      }
      ws.onerror = () => {
        ws?.close()
      }
    }

    connect()
    return () => {
      cancelled = true
      if (retryTimer !== null) window.clearTimeout(retryTimer)
      ws?.close()
      setWsState('disconnected')
    }
  }, [selectedId, selectedDep?.status])

  // Draw frame + vector annotations + interactive ROI polygons on Canvas
  useEffect(() => {
    const canvas = canvasRef.current
    if (!canvas || !frame) return
    const ctx = canvas.getContext('2d')
    if (!ctx) return

    const w = frame.width || 640
    const h = frame.height || 360
    if (canvas.width !== w || canvas.height !== h) {
      canvas.width = w
      canvas.height = h
    }

    const paintOverlay = () => {
      const anns = frame.annotations ?? {}
      const renderZones = zones.length > 0 ? zones : anns.zones ?? []

      for (const z of renderZones) {
        if (z.points.length < 3) continue
        ctx.save()
        ctx.beginPath()
        ctx.moveTo(z.points[0][0], z.points[0][1])
        for (let i = 1; i < z.points.length; i++) ctx.lineTo(z.points[i][0], z.points[i][1])
        ctx.closePath()
        ctx.fillStyle = 'rgba(245, 158, 11, 0.14)'
        ctx.fill()
        ctx.lineWidth = 2
        ctx.strokeStyle = '#f59e0b'
        ctx.stroke()
        ctx.font = '12px ui-monospace, monospace'
        ctx.fillStyle = '#fef3c7'
        ctx.fillText(z.name, z.points[0][0] + 6, Math.max(14, z.points[0][1] + 16))
        ctx.restore()
      }

      for (const d of anns.detections ?? []) {
        const [x1, y1, x2, y2] = d.bbox
        ctx.save()
        ctx.strokeStyle = d.label === 'defect' ? '#ef4444' : '#10b981'
        ctx.lineWidth = 2
        ctx.strokeRect(x1, y1, x2 - x1, y2 - y1)
        const tag = `${d.label ?? 'obj'}${d.track_id && d.track_id > 0 ? ` #${d.track_id}` : ''} ${
          d.score !== undefined ? `${(d.score * 100).toFixed(0)}%` : ''
        }`
        ctx.font = '11px ui-monospace, monospace'
        const tw = ctx.measureText(tag).width + 8
        ctx.fillStyle = d.label === 'defect' ? '#ef4444' : '#10b981'
        ctx.fillRect(x1, Math.max(0, y1 - 18), tw, 18)
        ctx.fillStyle = '#ffffff'
        ctx.fillText(tag, x1 + 4, Math.max(12, y1 - 5))
        ctx.restore()
      }

      if (roiPoints.length > 0) {
        ctx.save()
        ctx.beginPath()
        ctx.moveTo(roiPoints[0][0], roiPoints[0][1])
        for (let i = 1; i < roiPoints.length; i++) ctx.lineTo(roiPoints[i][0], roiPoints[i][1])
        if (roiPoints.length >= 3) ctx.closePath()
        ctx.fillStyle = 'rgba(16, 185, 129, 0.14)'
        if (roiPoints.length >= 3) ctx.fill()
        ctx.strokeStyle = '#10b981'
        ctx.lineWidth = 2
        ctx.setLineDash([6, 4])
        ctx.stroke()
        ctx.setLineDash([])
        for (const [px, py] of roiPoints) {
          ctx.beginPath()
          ctx.arc(px, py, 6, 0, Math.PI * 2)
          ctx.fillStyle = '#10b981'
          ctx.fill()
          ctx.lineWidth = 1.5
          ctx.strokeStyle = '#ffffff'
          ctx.stroke()
        }
        ctx.restore()
      }
    }

    if (frame.previewJpegBase64) {
      if (!imgRef.current) imgRef.current = new Image()
      const img = imgRef.current
      img.onload = () => {
        ctx.drawImage(img, 0, 0, w, h)
        paintOverlay()
      }
      img.src = `data:image/jpeg;base64,${frame.previewJpegBase64}`
    } else {
      ctx.fillStyle = '#09090b'
      ctx.fillRect(0, 0, w, h)
      paintOverlay()
    }
  }, [frame, roiPoints, zones])

  const getCanvasPoint = (e: React.MouseEvent<HTMLCanvasElement>): [number, number] | null => {
    const canvas = canvasRef.current
    if (!canvas) return null
    const rect = canvas.getBoundingClientRect()
    const sx = canvas.width / rect.width
    const sy = canvas.height / rect.height
    return [
      Math.max(0, Math.min(canvas.width, Math.round((e.clientX - rect.left) * sx))),
      Math.max(0, Math.min(canvas.height, Math.round((e.clientY - rect.top) * sy))),
    ]
  }

  const handleCanvasMouseDown = (e: React.MouseEvent<HTMLCanvasElement>) => {
    if (!drawMode || e.button !== 0) return
    const pt = getCanvasPoint(e)
    if (!pt) return
    const hitIdx = roiPoints.findIndex(
      ([px, py]) => Math.hypot(px - pt[0], py - pt[1]) <= 12,
    )
    if (hitIdx >= 0) {
      draggingVertexRef.current = hitIdx
      return
    }
    setRoiPoints((pts) => [...pts, pt])
  }

  const handleCanvasMouseMove = (e: React.MouseEvent<HTMLCanvasElement>) => {
    if (draggingVertexRef.current === null) return
    const pt = getCanvasPoint(e)
    if (!pt) return
    const idx = draggingVertexRef.current
    setRoiPoints((pts) => pts.map((p, i) => (i === idx ? pt : p)))
  }

  const handleCanvasMouseUp = () => {
    draggingVertexRef.current = null
  }

  const handleCanvasContextMenu = (e: React.MouseEvent<HTMLCanvasElement>) => {
    if (!drawMode || roiPoints.length === 0) return
    e.preventDefault()
    setRoiPoints((pts) => pts.slice(0, -1))
  }

  const pushZonesUpdate = async (nextZones: RoiZone[]) => {
    if (!selectedId) return
    try {
      const zoneNodeId =
        selectedDep?.dag.nodes.find((n) => n.type === 'rule.polygon_zone')?.id ?? 'zone'
      const res = await patchDeploymentNode(selectedId, zoneNodeId, {
        debounce_ms: Math.max(0, roiDebounceMs || 0),
        zones: nextZones.map((z) => ({ name: z.name, points: z.points })),
      })
      setZones(nextZones)
      setZonesSyncedForDep(selectedId)
      toast.success(
        res.liveUpdated
          ? t('ROI hot-updated without interrupting the stream')
          : t('ROI saved to deployment configuration'),
      )
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('ROI hot update failed'))
    }
  }

  const handleAddAndApplyRoi = async () => {
    if (roiPoints.length < 3) {
      toast.error(t('Click at least 3 vertices on the image'))
      return
    }
    const name = roiZoneName.trim() || `${t('Zone')} ${zones.length + 1}`
    const nextZones = [...zones, { name, points: roiPoints, debounce_ms: roiDebounceMs }]
    await pushZonesUpdate(nextZones)
    setRoiPoints([])
    setRoiZoneName('')
    setDrawMode(false)
  }

  const handleRemoveZone = async (index: number) => {
    const nextZones = zones.filter((_, i) => i !== index)
    await pushZonesUpdate(nextZones)
  }

  const handleToggleFullscreen = async () => {
    try {
      if (document.fullscreenElement) {
        await document.exitFullscreen()
      } else if (videoCardRef.current?.requestFullscreen) {
        await videoCardRef.current.requestFullscreen()
      }
    } catch {
      // ignore fullscreen errors in unsupported browsers
    }
  }

  const handleOpenCaptureDialog = async () => {
    if (!frame?.previewJpegBase64) {
      toast.error(t('No live frame available to capture'))
      return
    }
    setCaptureOpen(true)
    try {
      const list = await fetchDatasets()
      setCaptureDatasets(list)
      if (!captureDatasetId && list[0]) setCaptureDatasetId(list[0].id)
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to load datasets'))
    }
  }

  const handleCaptureToDataset = async () => {
    if (!captureDatasetId || !frame?.previewJpegBase64) return
    setCaptureBusy(true)
    try {
      const anns = Array.isArray(frame.annotations?.detections)
        ? (frame.annotations.detections as unknown as Record<string, unknown>[])
        : []
      const res = await sendDebugFrameToDataset({
        datasetId: captureDatasetId,
        imageBase64: frame.previewJpegBase64,
        annotations: anns,
        pipelineId: selectedDep?.pipelineId,
        width: frame.width || 640,
        height: frame.height || 360,
      })
      toast.success(
        t('Captured frame to dataset draft version ({versionId})', { versionId: res.versionId }),
      )
      setCaptureOpen(false)
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to capture frame'))
    } finally {
      setCaptureBusy(false)
    }
  }

  const handleToggleRun = async () => {
    if (!selectedDep) return
    try {
      if (selectedDep.status === 'running') {
        await stopDeployment(selectedDep.id)
        toast.success(t('Task stopped'))
      } else {
        await startDeployment(selectedDep.id)
        toast.success(t('Task started'))
      }
      await loadDeps()
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to toggle run state'))
    }
  }

  const handleOverride = async (mode: 'force_on' | 'suppress' | 'clear') => {
    if (!selectedDep) return
    try {
      await setDeploymentOverride(selectedDep.id, mode, 1800)
      const labels = {
        force_on: t('Forced on for 30 minutes'),
        suppress: t('Maintenance suppression enabled for 30 minutes'),
        clear: t('Manual override cleared; policy auto-scheduling restored'),
      }
      toast.success(labels[mode])
      await loadDeps()
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to set override'))
    }
  }

  const handleTestTrigger = async () => {
    if (!selectedDep) return
    try {
      const res = await fireTrigger({
        eventType: 'plc_trigger',
        source: 'monitor_ui',
        streamId: selectedDep.streamId,
        deploymentId: selectedDep.id,
        payload: { test: true },
      })
      toast.success(t('Test trigger event sent ({count} deployments matched)', { count: res.matchedDeployments.length }))
      await loadDeps()
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to send test trigger'))
    }
  }

  const activationState = frame?.activationState || selectedDep?.activationState || 'active'
  const activationReason = frame?.activationReason || selectedDep?.activationReason || ''
  const alertEnabled = frame?.alertEnabled ?? true

  const activationBadgeEl = (() => {
    switch (activationState.toUpperCase()) {
      case 'MANUAL_FORCE_ON':
      case 'FORCED_ON':
        return <Badge variant="info">{t('Forced On')}</Badge>
      case 'STANDBY':
        return <Badge variant="warning">{t('Standby')}</Badge>
      case 'MANUAL_SUPPRESSED':
      case 'SUPPRESSED':
        return <Badge variant="secondary">{t('Maintenance Muted')}</Badge>
      case 'SUSPENDED_OFFLINE':
        return <Badge variant="destructive">{t('Suspended (Stream Offline)')}</Badge>
      case 'ACTIVE':
      default:
        return <Badge variant="success">{t('Active')}</Badge>
    }
  })()

  const judgement = frame?.annotations?.judgement
  const isOk = judgement ? (judgement.ok ?? judgement.pass ?? true) : null
  const nodeTimingEntries: Array<{ node_id: string; duration_us: number }> = (!frame?.nodeTimings
    ? []
    : Array.isArray(frame.nodeTimings)
      ? frame.nodeTimings
      : Object.entries(frame.nodeTimings).map(([node_id, duration_us]) => ({
          node_id,
          duration_us: Number(duration_us) || 0,
        }))
  ).sort((a, b) => b.duration_us - a.duration_us)

  const totalLatencyUs = Math.max(
    1,
    nodeTimingEntries.reduce((sum, item) => sum + item.duration_us, 0),
  )

  return (
    <div className="space-y-4">
      <PageHeader
        title={t('Live Monitor & Overlays')}
        description={t('Watch live overlay frames, activation policy state and per-node latency')}
        actions={
          <>
            <Select value={selectedId} onValueChange={handleSelectDeployment}>
              <SelectTrigger className="h-8 w-[min(240px,56vw)] text-xs">
                <SelectValue placeholder={t('Select a deployment')} />
              </SelectTrigger>
              <SelectContent>
                {deployments.map((d) => (
                  <SelectItem key={d.id} value={d.id}>
                    {d.name} ({d.status === 'running' ? t('Running') : t('Stopped')})
                  </SelectItem>
                ))}
              </SelectContent>
            </Select>
            <Badge
              variant={
                wsState === 'connected'
                  ? 'success'
                  : wsState === 'reconnecting'
                    ? 'warning'
                    : 'outline'
              }
            >
              {wsState === 'connected' ? <Wifi className="h-3 w-3" /> : <WifiOff className="h-3 w-3" />}
              {wsState === 'connected'
                ? t('WS Connected')
                : wsState === 'reconnecting'
                  ? t('Reconnecting...')
                  : t('Disconnected')}
            </Badge>
            <div className="flex h-8 items-center gap-2 rounded-control bg-surface px-2.5 shadow-btn">
              <Switch id="roi-draw" checked={drawMode} onCheckedChange={setDrawMode} />
              <Label htmlFor="roi-draw" className="cursor-pointer text-xs">
                {t('Draw ROI Polygon')}
              </Label>
            </div>
            <Button
              variant="outline"
              size="sm"
              className="h-8 text-xs"
              disabled={!frame?.previewJpegBase64}
              onClick={() => void handleOpenCaptureDialog()}
            >
              <Camera className="h-3.5 w-3.5" />
              <span className="hidden sm:inline">{t('Capture Frame')}</span>
            </Button>
            {selectedDep && onEditPipeline && (
              <Button
                variant="outline"
                size="sm"
                className="h-8 text-xs"
                onClick={() => onEditPipeline(selectedDep.pipelineId)}
              >
                <GitBranch className="h-3.5 w-3.5" />
                <span className="hidden md:inline">{t('Edit Pipeline')}</span>
              </Button>
            )}
            <Button
              variant="outline"
              size="icon-sm"
              className="h-8 w-8"
              onClick={() => void handleToggleFullscreen()}
              title={isFullscreen ? t('Exit Fullscreen') : t('Fullscreen')}
            >
              {isFullscreen ? <Minimize2 className="h-3.5 w-3.5" /> : <Maximize2 className="h-3.5 w-3.5" />}
            </Button>
            {selectedDep && (
              <Button variant="outline" size="sm" className="h-8 text-xs" onClick={() => void handleToggleRun()}>
                {selectedDep.status === 'running' ? (
                  <>
                    <Square className="h-3.5 w-3.5" />
                    {t('Stop')}
                  </>
                ) : (
                  <>
                    <Play className="h-3.5 w-3.5" />
                    {t('Start')}
                  </>
                )}
              </Button>
            )}
          </>
        }
      />

      {drawMode && (
        <div className="flex flex-wrap items-center justify-between gap-2 rounded-control border border-brand/40 bg-brand-tint/60 px-3 py-2 text-xs">
          <div className="text-ink">
            <strong>{t('ROI Draw Mode')}:</strong>{' '}
            {t('Click to add vertex · Drag vertex to adjust · Right-click to undo · Esc to exit')}
          </div>
          <div className="flex flex-wrap items-center gap-2">
            <Input
              className="h-7 w-36 bg-surface text-xs"
              placeholder={t('Zone name...')}
              value={roiZoneName}
              onChange={(e) => setRoiZoneName(e.target.value)}
            />
            <Input
              type="number"
              className="h-7 w-24 bg-surface text-xs font-mono"
              value={roiDebounceMs}
              onChange={(e) => setRoiDebounceMs(Number(e.target.value) || 0)}
              title={t('Debounce (ms)')}
            />
            {roiPoints.length > 0 && (
              <Button variant="outline" size="sm" className="h-7 text-xs" onClick={() => setRoiPoints([])}>
                <Eraser className="h-3 w-3" />
                {t('Clear')} ({roiPoints.length})
              </Button>
            )}
            <Button
              size="sm"
              className="h-7 bg-brand text-white hover:bg-brand-ink dark:text-zinc-950 text-xs"
              disabled={roiPoints.length < 3}
              onClick={() => void handleAddAndApplyRoi()}
            >
              <Save className="h-3 w-3" />
              {t('Add & Hot Update')}
            </Button>
          </div>
        </div>
      )}

      <div className="grid grid-cols-1 items-start gap-4 lg:grid-cols-4">
        <Card ref={videoCardRef} className="overflow-hidden lg:col-span-3">
          <CardContent className="relative flex min-h-[520px] items-center justify-center bg-zinc-950 p-0">
            {frame ? (
              <canvas
                ref={canvasRef}
                onMouseDown={handleCanvasMouseDown}
                onMouseMove={handleCanvasMouseMove}
                onMouseUp={handleCanvasMouseUp}
                onMouseLeave={handleCanvasMouseUp}
                onContextMenu={handleCanvasContextMenu}
                className={`max-h-[70vh] w-full object-contain ${drawMode ? 'cursor-crosshair' : ''}`}
              />
            ) : (
              <div className="flex max-w-xs flex-col items-center gap-3 px-6 text-center">
                <span className="flex size-11 items-center justify-center rounded-control bg-white/5 text-zinc-300 ring-1 ring-white/10">
                  <WifiOff className="size-5" />
                </span>
                <div className="space-y-1">
                  <p className="text-[13px] font-medium text-zinc-200">
                    {selectedDep?.status === 'running'
                      ? t('Waiting for the first engine frame...')
                      : t('Start or select a running deployment first')}
                  </p>
                  <p className="text-[11.5px] leading-relaxed text-zinc-500">
                    {t('Overlay frames stream over WebSocket once an inference deployment is running.')}
                  </p>
                </div>
              </div>
            )}
          </CardContent>
        </Card>

        <div className="space-y-4">
          {/* Multi-Zone ROI List */}
          <Card>
            <CardHeader className="flex flex-row items-center justify-between pb-2 space-y-0">
              <CardTitle className="text-sm">{t('ROI Zones')} ({zones.length})</CardTitle>
              <Button
                variant="outline"
                size="sm"
                className="h-6 px-2 text-[11px]"
                onClick={() => setDrawMode((v) => !v)}
              >
                <Plus className="size-3" />
                {t('Add')}
              </Button>
            </CardHeader>
            <CardContent className="space-y-1.5 text-xs">
              {zones.length === 0 ? (
                <p className="text-[11px] text-ink-3">
                  {t('Toggle Draw ROI Polygon to define named monitoring zones.')}
                </p>
              ) : (
                zones.map((z, idx) => (
                  <div
                    key={`${z.name}-${idx}`}
                    className="flex items-center justify-between gap-2 rounded-chip bg-inset px-2.5 py-1.5 shadow-hairline"
                  >
                    <div className="min-w-0">
                      <div className="truncate font-medium text-ink">{z.name}</div>
                      <div className="font-mono text-[10px] text-ink-3">
                        {z.points.length} {t('vertices')}
                        {z.debounce_ms !== undefined ? ` · ${z.debounce_ms}ms` : ''}
                      </div>
                    </div>
                    <Button
                      variant="ghost"
                      size="icon-sm"
                      className="size-6 text-red hover:bg-red-tint"
                      onClick={() => void handleRemoveZone(idx)}
                      title={t('Remove zone')}
                    >
                      <Trash2 className="size-3" />
                    </Button>
                  </div>
                ))
              )}
            </CardContent>
          </Card>

          <Card>
            <CardHeader className="pb-2">
              <CardTitle className="text-sm">{t('Per-Node Latency')}</CardTitle>
              {nodeTimingEntries[0] && (
                <CardDescription className="font-mono text-[11px]">
                  {t('Bottleneck')}: {nodeTimingEntries[0].node_id} (
                  {Math.round((nodeTimingEntries[0].duration_us / totalLatencyUs) * 100)}%)
                </CardDescription>
              )}
            </CardHeader>
            <CardContent className="space-y-2">
              {nodeTimingEntries.length === 0 ? (
                <p className="text-xs text-muted-foreground">{t('Waiting for data...')}</p>
              ) : (
                nodeTimingEntries.map((item) => {
                  const pct = Math.max(2, Math.min(100, Math.round((item.duration_us / totalLatencyUs) * 100)))
                  const barClass = pct >= 55 ? 'bg-red' : pct >= 30 ? 'bg-orange' : 'bg-brand'
                  return (
                    <div key={item.node_id} className="space-y-1 text-xs">
                      <div className="flex justify-between gap-2 font-mono tabular-nums">
                        <span className="truncate text-ink-2">{item.node_id}</span>
                        <span className="shrink-0 text-ink">
                          {(item.duration_us / 1000).toFixed(2)} ms ({pct}%)
                        </span>
                      </div>
                      <div className="h-1.5 w-full overflow-hidden rounded-full bg-field">
                        <div className={`h-full rounded-full ${barClass}`} style={{ width: `${pct}%` }} />
                      </div>
                    </div>
                  )
                })
              )}
            </CardContent>
          </Card>

          <Card>
            <CardHeader className="pb-2">
              <CardTitle className="text-sm">{t('Live Metrics')}</CardTitle>
              <CardDescription className="font-mono text-xs">
                {t('Frame #{id}', { id: frame?.frameId ?? 0 })}
              </CardDescription>
            </CardHeader>
            <CardContent className="divide-y divide-line/70 py-1 text-xs tabular-nums">
              <div className="flex items-center justify-between py-2">
                <span className="text-muted-foreground">{t('Processing FPS')}</span>
                <span className="font-semibold text-ink">{frame ? frame.fps.toFixed(1) : '0.0'} FPS</span>
              </div>
              <div className="flex items-center justify-between py-2">
                <span className="text-muted-foreground">{t('Dropped Frames')}</span>
                <span className="font-mono text-ink">{frame?.droppedFrames ?? 0}</span>
              </div>
              <div className="flex items-center justify-between py-2">
                <span className="text-muted-foreground">{t('Detected Objects')}</span>
                <span className="font-mono text-ink">{frame?.annotations?.detections?.length ?? 0}</span>
              </div>
              <div className="flex items-center justify-between py-2">
                <span className="text-muted-foreground">{t('Quality Verdict')}</span>
                {isOk !== null ? (
                  <Badge variant={isOk ? 'success' : 'destructive'}>{isOk ? 'OK' : 'NG'}</Badge>
                ) : (
                  <span className="text-xs text-ink-3">—</span>
                )}
              </div>
            </CardContent>
          </Card>

          {selectedDep && (
            <Card>
              <CardHeader className="pb-2">
                <CardTitle className="flex items-center justify-between gap-2 text-sm">
                  <span className="flex items-center gap-1.5">
                    <ShieldCheck className="h-4 w-4" />
                    {t('Activation Policy Control')}
                  </span>
                  {activationBadgeEl}
                </CardTitle>
                <CardDescription className="truncate font-mono text-[11px]" title={activationReason ? t(activationReason) : undefined}>
                  {activationReason ? t(activationReason) : t('Always on by default')}
                </CardDescription>
              </CardHeader>
              <CardContent className="space-y-2.5 text-xs">
                <div className="space-y-1 text-[11px]">
                  <div className="flex justify-between gap-2">
                    <span className="text-muted-foreground">{t('Bound Stream')}</span>
                    <span className="truncate font-mono">{selectedDep.streamId || t('Built-in source')}</span>
                  </div>
                  <div className="flex justify-between gap-2">
                    <span className="text-muted-foreground">{t('Bound Policy')}</span>
                    <span className="truncate font-mono">{selectedDep.policyId || t('None')}</span>
                  </div>
                  <div className="flex justify-between gap-2">
                    <span className="text-muted-foreground">{t('Alert Channel')}</span>
                    <span className="font-mono">{alertEnabled ? t('ENABLED') : t('MUTED')}</span>
                  </div>
                </div>
                <div className="flex flex-wrap gap-1.5 pt-1">
                  <Button variant="outline" size="sm" className="h-7 flex-1 px-2 text-[11px]" onClick={() => void handleOverride('force_on')}>
                    <Zap className="mr-1 h-3 w-3 shrink-0" />
                    {t('Force On')}
                  </Button>
                  <Button variant="outline" size="sm" className="h-7 flex-1 px-2 text-[11px]" onClick={() => void handleOverride('suppress')}>
                    <Ban className="mr-1 h-3 w-3 shrink-0" />
                    {t('Mute for Maintenance')}
                  </Button>
                  <Button variant="ghost" size="sm" className="h-7 px-2 text-[11px]" onClick={() => void handleOverride('clear')}>
                    {t('Clear Override')}
                  </Button>
                </div>
                <Button variant="secondary" size="sm" className="h-7 w-full text-xs" onClick={() => void handleTestTrigger()}>
                  <Send className="mr-1 h-3 w-3" />
                  {t('Send Test Trigger (plc_trigger)')}
                </Button>
              </CardContent>
            </Card>
          )}

          {boundStream?.ptzSupported && boundStream?.deviceId && (
            <Card>
              <CardHeader className="pb-2">
                <div className="flex items-center justify-between gap-2">
                  <CardTitle className="flex items-center gap-1.5 text-sm">
                    <Move className="h-4 w-4" />
                    {t('PTZ Quick Controls')}
                  </CardTitle>
                  <Button variant="ghost" size="sm" className="h-6 px-2 text-[11px]" onClick={() => setPtzOpen((v) => !v)}>
                    {ptzOpen ? t('Collapse') : t('Expand')}
                  </Button>
                </div>
                <CardDescription className="truncate font-mono text-[11px]">
                  {boundStream.deviceName || boundStream.deviceId}
                </CardDescription>
              </CardHeader>
              {ptzOpen && (
                <CardContent className="space-y-2.5">
                  <div className="mx-auto grid w-32 grid-cols-3 gap-1.5">
                    <div />
                    <Button variant="outline" size="icon" className="h-8 w-8" disabled={ptzBusy} onClick={() => void handlePtz('up')} title={t('Up')}>
                      <ArrowUp className="h-3.5 w-3.5" />
                    </Button>
                    <div />
                    <Button variant="outline" size="icon" className="h-8 w-8" disabled={ptzBusy} onClick={() => void handlePtz('left')} title={t('Left')}>
                      <ArrowLeft className="h-3.5 w-3.5" />
                    </Button>
                    <Button variant="secondary" size="icon" className="h-8 w-8" disabled={ptzBusy} onClick={() => void handlePtz('stop')} title={t('Stop')}>
                      <Square className="h-3 w-3" />
                    </Button>
                    <Button variant="outline" size="icon" className="h-8 w-8" disabled={ptzBusy} onClick={() => void handlePtz('right')} title={t('Right')}>
                      <ArrowRight className="h-3.5 w-3.5" />
                    </Button>
                    <div />
                    <Button variant="outline" size="icon" className="h-8 w-8" disabled={ptzBusy} onClick={() => void handlePtz('down')} title={t('Down')}>
                      <ArrowDown className="h-3.5 w-3.5" />
                    </Button>
                    <div />
                  </div>
                  <div className="flex gap-1.5">
                    <Button variant="outline" size="sm" className="h-7 flex-1 text-[11px]" disabled={ptzBusy} onClick={() => void handlePtz('zoom_in')}>
                      <ZoomIn className="mr-1 h-3 w-3" />
                      {t('Zoom In')}
                    </Button>
                    <Button variant="outline" size="sm" className="h-7 flex-1 text-[11px]" disabled={ptzBusy} onClick={() => void handlePtz('zoom_out')}>
                      <ZoomOut className="mr-1 h-3 w-3" />
                      {t('Zoom Out')}
                    </Button>
                  </div>
                </CardContent>
              )}
            </Card>
          )}
        </div>
      </div>

      {/* Capture Live Frame -> Dataset Dialog */}
      <Dialog open={captureOpen} onOpenChange={setCaptureOpen}>
        <DialogContent className="max-w-md">
          <DialogHeader>
            <DialogTitle>{t('Capture Frame to Dataset')}</DialogTitle>
            <DialogDescription>
              {t('Save the current frame and its live predictions into a draft dataset version.')}
            </DialogDescription>
          </DialogHeader>
          <div className="space-y-3">
            {captureDatasets.length === 0 ? (
              <p className="text-xs text-ink-3">
                {t('No datasets found. Create a dataset in Model Training first.')}
              </p>
            ) : (
              <div className="space-y-1.5">
                <Label>{t('Target Dataset')}</Label>
                <Select value={captureDatasetId} onValueChange={setCaptureDatasetId}>
                  <SelectTrigger className="h-8 text-xs">
                    <SelectValue placeholder={t('Select a dataset')} />
                  </SelectTrigger>
                  <SelectContent>
                    {captureDatasets.map((ds) => (
                      <SelectItem key={ds.id} value={ds.id}>
                        {ds.name} ({ds.task || 'classification'})
                      </SelectItem>
                    ))}
                  </SelectContent>
                </Select>
              </div>
            )}
          </div>
          <DialogFooter>
            <Button variant="outline" size="sm" onClick={() => setCaptureOpen(false)}>
              {t('Cancel')}
            </Button>
            <Button
              size="sm"
              disabled={captureBusy || !captureDatasetId}
              onClick={() => void handleCaptureToDataset()}
            >
              {captureBusy ? t('Saving...') : t('Save to Dataset')}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  )
}
