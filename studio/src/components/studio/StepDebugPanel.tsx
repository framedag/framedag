// Copyright (C) <2026> FrameDAG Platform
// SPDX-License-Identifier: Apache-2.0

import { useState } from 'react'
import {
  ChevronDown,
  ChevronUp,
  Maximize2,
  Minimize2,
  ArrowRight,
} from 'lucide-react'
import { toast } from 'sonner'
import { DebugOverlayPreview } from '@/components/studio/DebugOverlayPreview'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { sendDebugFrameToDataset } from '@/lib/api'
import { useI18n } from '@/i18n/I18nContext'
import type {
  DatasetInfo,
  DebugFrameResponse,
  NodeDebugOutput,
  NodeDebugPortOutput,
} from '@/lib/types'

interface StepDebugPanelProps {
  debugRes: DebugFrameResponse | null
  activeDebugNode: NodeDebugOutput | null
  onSelectDebugNode: (node: NodeDebugOutput | null) => void
  onFocusCanvasNode?: (nodeId: string) => void
  activeDebugPort: string | null
  onSelectDebugPort: (port: string | null) => void
  activeDebugPortData: NodeDebugPortOutput | null
  customImageB64?: string
  evalDatasets: DatasetInfo[]
  selectedPipeId: string
  feedbackDatasetId: string
  onFeedbackDatasetChange: (id: string) => void
  sendingFeedback: boolean
  onSendingFeedbackChange: (busy: boolean) => void
  open: boolean
  onToggleOpen: () => void
}

export function StepDebugPanel({
  debugRes,
  activeDebugNode,
  onSelectDebugNode,
  onFocusCanvasNode,
  activeDebugPort,
  onSelectDebugPort,
  activeDebugPortData,
  customImageB64,
  evalDatasets,
  selectedPipeId,
  feedbackDatasetId,
  onFeedbackDatasetChange,
  sendingFeedback,
  onSendingFeedbackChange,
  open,
  onToggleOpen,
}: StepDebugPanelProps) {
  const { t } = useI18n()
  const [maximized, setMaximized] = useState(false)

  if (!debugRes) return null

  const totalUs = Math.max(1, debugRes.totalDurationUs || debugRes.nodes.reduce((s, n) => s + n.durationUs, 0))
  const sortedNodes = [...debugRes.nodes].sort((a, b) => b.durationUs - a.durationUs)
  const bottleneck = sortedNodes[0]

  return (
    <div className="shrink-0 overflow-hidden rounded-card border border-line bg-surface shadow-card">
      {/* Docked Drawer Header */}
      <div
        role="button"
        tabIndex={0}
        onClick={onToggleOpen}
        onKeyDown={(e) => {
          if (e.key === 'Enter' || e.key === ' ') {
            e.preventDefault()
            onToggleOpen()
          }
        }}
        className="flex h-9 cursor-pointer items-center justify-between gap-2 px-3 hover:bg-hover/60"
      >
        <div className="flex min-w-0 items-center gap-2 text-xs">
          {open ? (
            <ChevronDown className="size-3.5 shrink-0 text-ink-3" />
          ) : (
            <ChevronUp className="size-3.5 shrink-0 text-ink-3" />
          )}
          <span className="truncate font-semibold text-ink">
            {t('Step Debug Drawer')}
          </span>
          <Badge variant="success" className="shrink-0 font-mono text-[10px] tabular-nums">
            {(debugRes.totalDurationUs / 1000).toFixed(2)} ms
          </Badge>
          <span className="hidden font-mono text-[10.5px] text-ink-3 sm:inline">
            {debugRes.imageWidth}×{debugRes.imageHeight}
          </span>
          {(debugRes.cacheHits ?? 0) > 0 && (
            <Badge variant="outline" className="hidden text-[10px] sm:inline-flex">
              {t('Cache hits: {count}', { count: debugRes.cacheHits ?? 0 })}
            </Badge>
          )}
          {debugRes.executionProfile && (
            <Badge variant="outline" className="hidden font-mono text-[10px] md:inline-flex">
              {debugRes.executionProfile}
            </Badge>
          )}
        </div>
        <div className="flex shrink-0 items-center gap-1" onClick={(e) => e.stopPropagation()}>
          {open && (
            <Button
              variant="ghost"
              size="icon-sm"
              className="size-6 text-ink-2"
              title={maximized ? t('Restore drawer height') : t('Maximize drawer height')}
              onClick={() => setMaximized((v) => !v)}
            >
              {maximized ? <Minimize2 className="size-3" /> : <Maximize2 className="size-3" />}
            </Button>
          )}
          <span className="hidden pr-1 text-[10.5px] text-ink-3 sm:inline">
            {open ? t('Collapse') : t('Expand')}
          </span>
        </div>
      </div>

      {open && (
        <div
          className={`grid grid-cols-1 gap-3 overflow-y-auto border-t border-line bg-page/60 p-3 lg:grid-cols-12 ${
            maximized ? 'max-h-[54vh]' : 'max-h-[280px]'
          }`}
        >
          {/* Left: Annotated Preview */}
          <div className="space-y-2.5 lg:col-span-7">
            {activeDebugNode ? (
              <>
                {(() => {
                  const route = debugRes.resolvedRoutes?.find((r) => r.nodeId === activeDebugNode.nodeId)
                  if (!route) return null
                  return (
                    <div className="flex flex-wrap items-center gap-2 rounded-control border border-line/80 bg-surface px-2.5 py-1.5 text-[11px]">
                      <span className="font-medium text-ink-2">{t('Backend Route')}:</span>
                      <code className="font-mono text-ink">{route.logicalType}</code>
                      <ArrowRight className="size-3 text-ink-3" />
                      <code className="font-mono text-ink">{route.resolvedType}</code>
                      <Badge variant="info" className="font-mono text-[10px]">
                        {route.backend}
                      </Badge>
                    </div>
                  )
                })()}
                {activeDebugNode.ports && activeDebugNode.ports.length > 0 && (
                  <div className="flex flex-wrap gap-1.5">
                    {activeDebugNode.ports.map((p) => (
                      <Button
                        key={p.port}
                        size="sm"
                        variant={activeDebugPort === p.port ? 'secondary' : 'outline'}
                        className="h-6 font-mono text-[11px]"
                        onClick={() => onSelectDebugPort(activeDebugPort === p.port ? null : p.port)}
                      >
                        {p.port}:{p.type}
                      </Button>
                    ))}
                  </div>
                )}
                <DebugOverlayPreview
                  node={activeDebugNode}
                  portData={activeDebugPortData}
                  fallbackImageBase64={customImageB64}
                  imageWidth={debugRes.imageWidth}
                  imageHeight={debugRes.imageHeight}
                />
                {evalDatasets.length > 0 && (
                  <div className="flex flex-wrap items-center justify-between gap-2 rounded-control border border-line bg-surface px-2.5 py-1.5">
                    <span className="text-[11px] text-ink-2">
                      {t('Send debug frame to draft dataset')}
                    </span>
                    <div className="flex items-center gap-2">
                      <select
                        className="h-7 rounded border border-line-strong bg-surface px-2 text-[11px] text-ink"
                        value={feedbackDatasetId || evalDatasets[0]?.id || ''}
                        onChange={(e) => onFeedbackDatasetChange(e.target.value)}
                      >
                        {evalDatasets.map((ds) => (
                          <option key={ds.id} value={ds.id}>
                            {ds.name} ({ds.task || 'classification'})
                          </option>
                        ))}
                      </select>
                      <Button
                        size="sm"
                        variant="outline"
                        className="h-7 text-[11px]"
                        disabled={sendingFeedback}
                        onClick={async () => {
                          const targetDsId = feedbackDatasetId || evalDatasets[0]?.id
                          const imgB64 = activeDebugNode?.previewJpegBase64 || customImageB64
                          if (!targetDsId || !imgB64) {
                            toast.error(t('No debug image or target dataset available'))
                            return
                          }
                          onSendingFeedbackChange(true)
                          try {
                            const anns = Array.isArray(activeDebugNode?.annotations?.detections)
                              ? (activeDebugNode.annotations.detections as unknown as Record<string, unknown>[])
                              : []
                            const res = await sendDebugFrameToDataset({
                              datasetId: targetDsId,
                              imageBase64: imgB64,
                              annotations: anns,
                              pipelineId: selectedPipeId || undefined,
                              width: debugRes.imageWidth,
                              height: debugRes.imageHeight,
                            })
                            toast.success(
                              t('Sent debug frame to dataset draft version ({versionId})', {
                                versionId: res.versionId,
                              }),
                            )
                          } catch (err) {
                            toast.error(
                              err instanceof Error ? err.message : t('Failed to send debug frame'),
                            )
                          } finally {
                            onSendingFeedbackChange(false)
                          }
                        }}
                      >
                        {sendingFeedback ? t('Sending...') : t('Send to Dataset')}
                      </Button>
                    </div>
                  </div>
                )}
              </>
            ) : (
              <div className="flex h-32 items-center justify-center rounded-control border border-dashed border-line text-xs text-ink-3">
                {t('Select a node on the right to inspect its output frame')}
              </div>
            )}
          </div>

          {/* Right: Interactive Node Latency Waterfall */}
          <div className="flex flex-col rounded-control border border-line bg-surface p-2.5 lg:col-span-5">
            <div className="mb-2 flex items-center justify-between gap-2 text-xs">
              <span className="font-semibold text-ink">{t('Node Latency Waterfall')}</span>
              {bottleneck && (
                <span className="truncate font-mono text-[10.5px] text-ink-3">
                  {t('Bottleneck')}: {bottleneck.nodeId} ({Math.round((bottleneck.durationUs / totalUs) * 100)}%)
                </span>
              )}
            </div>
            <div className="space-y-1.5 overflow-y-auto pr-1">
              {debugRes.nodes.map((n) => {
                const pct = Math.max(2, Math.min(100, Math.round((n.durationUs / totalUs) * 100)))
                const isActive = activeDebugNode?.nodeId === n.nodeId
                const barClass = n.error
                  ? 'bg-red'
                  : pct >= 55
                    ? 'bg-red'
                    : pct >= 30
                      ? 'bg-orange'
                      : 'bg-brand'
                return (
                  <button
                    key={n.nodeId}
                    type="button"
                    onClick={() => {
                      onSelectDebugNode(n)
                      onSelectDebugPort(null)
                      onFocusCanvasNode?.(n.nodeId)
                    }}
                    className={`w-full rounded-chip px-2 py-1.5 text-left transition-colors ${
                      isActive ? 'bg-brand-tint ring-1 ring-brand/40' : 'hover:bg-hover'
                    }`}
                  >
                    <div className="mb-1 flex items-center justify-between gap-2 text-[11px]">
                      <span className="flex min-w-0 items-center gap-1.5 truncate font-mono font-medium text-ink">
                        <span className="truncate">{n.nodeId}</span>
                        {n.cached && (
                          <Badge variant="success" className="px-1 py-0 text-[9px]">
                            {t('Cached')}
                          </Badge>
                        )}
                      </span>
                      <span className="shrink-0 font-mono tabular-nums text-ink-2">
                        {n.error ? 'ERR' : `${(n.durationUs / 1000).toFixed(2)} ms (${pct}%)`}
                      </span>
                    </div>
                    <div className="h-1.5 overflow-hidden rounded-full bg-field">
                      <div className={`h-full rounded-full ${barClass}`} style={{ width: `${pct}%` }} />
                    </div>
                  </button>
                )
              })}
            </div>
          </div>
        </div>
      )}
    </div>
  )
}
