// Copyright (C) <2026> FrameDAG Platform
// SPDX-License-Identifier: Apache-2.0

import { useEffect, useMemo, useRef, useState } from 'react'
import {
  Background,
  Controls,
  MiniMap,
  ReactFlow,
  useReactFlow,
  type Connection,
  type Edge,
  type EdgeChange,
  type Node,
  type NodeChange,
  type OnConnectStartParams,
  type OnSelectionChangeParams,
} from '@xyflow/react'
import {
  Copy,
  Download,
  FileCode2,
  LayoutGrid,
  Maximize2,
  Minimize2,
  Plus,
  Redo2,
  Search,
  Trash2,
  Undo2,
  Workflow,
} from 'lucide-react'
import {
  StudioDebugContext,
  type StudioDebugContextValue,
  StudioModelsContext,
  studioEdgeTypes,
  studioNodeTypes,
} from '@/components/studio/StudioFlowElements'
import {
  type FlowNodeData,
  portsForDescriptor,
  typeCompatible,
} from '@/components/studio/studioGraph'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Card } from '@/components/ui/card'
import { Textarea } from '@/components/ui/textarea'
import { useI18n } from '@/i18n/I18nContext'
import type { ModelInfo, OperatorDescriptor } from '@/lib/types'

interface PendingConnectSource {
  nodeId: string
  handleId: string | null
  portType: string
}

interface StudioCanvasCardProps {
  viewMode: 'canvas' | 'yaml'
  onSwitchViewMode: (mode: 'canvas' | 'yaml') => void
  nodes: Node<FlowNodeData>[]
  edges: Edge[]
  allOperators: OperatorDescriptor[]
  selectedCount: number
  deleteActionLabel: string
  onDeleteSelection: () => void
  yamlDraft: string
  onYamlDraftChange: (val: string) => void
  yamlError: string
  onCopyYaml: () => void
  onDownloadYaml: () => void
  onApplyYaml: () => void
  modelsMap: Map<string, ModelInfo>
  debugContextValue: StudioDebugContextValue
  onNodesChange: (changes: NodeChange<Node<FlowNodeData>>[]) => void
  onEdgesChange: (changes: EdgeChange[]) => void
  onConnect: (connection: Connection) => void
  isValidConnection: (edgeOrConn: Edge | Connection) => boolean
  onSelectionChange: (params: OnSelectionChangeParams) => void
  onNodeClick: (nodeId: string) => void
  onEdgeClick: (edgeId: string) => void
  onPaneClick: () => void
  onAddOperatorAt: (
    op: OperatorDescriptor,
    position: { x: number; y: number },
    autoConnectFrom?: PendingConnectSource,
  ) => void
  canUndo: boolean
  canRedo: boolean
  onUndo: () => void
  onRedo: () => void
  onAutoLayout: () => void
  zenMode: boolean
  onToggleZenMode: () => void
  quickAddSignal: number
}

export function StudioCanvasCard({
  viewMode,
  onSwitchViewMode,
  nodes,
  edges,
  allOperators,
  selectedCount,
  deleteActionLabel,
  onDeleteSelection,
  yamlDraft,
  onYamlDraftChange,
  yamlError,
  onCopyYaml,
  onDownloadYaml,
  onApplyYaml,
  modelsMap,
  debugContextValue,
  onNodesChange,
  onEdgesChange,
  onConnect,
  isValidConnection,
  onSelectionChange,
  onNodeClick,
  onEdgeClick,
  onPaneClick,
  onAddOperatorAt,
  canUndo,
  canRedo,
  onUndo,
  onRedo,
  onAutoLayout,
  zenMode,
  onToggleZenMode,
  quickAddSignal,
}: StudioCanvasCardProps) {
  const { t } = useI18n()
  const rf = useReactFlow()
  const wrapRef = useRef<HTMLDivElement | null>(null)
  const connectStartRef = useRef<OnConnectStartParams | null>(null)
  const quickInputRef = useRef<HTMLInputElement | null>(null)

  const [quickOpen, setQuickOpen] = useState(false)
  const [quickQuery, setQuickQuery] = useState('')
  const [quickPos, setQuickPos] = useState({ screenX: 180, screenY: 120, flowX: 220, flowY: 140 })
  const [quickIndex, setQuickIndex] = useState(0)
  const [pendingConnect, setPendingConnect] = useState<PendingConnectSource | null>(null)

  const openQuickAddAtClient = (
    clientX: number,
    clientY: number,
    connectFrom: PendingConnectSource | null = null,
  ) => {
    const rect = wrapRef.current?.getBoundingClientRect()
    const flowPos = rf.screenToFlowPosition({ x: clientX, y: clientY })
    const relX = rect ? clientX - rect.left : 180
    const relY = rect ? clientY - rect.top : 120
    const maxX = rect ? Math.max(24, rect.width - 280) : 400
    const maxY = rect ? Math.max(48, rect.height - 290) : 320
    setQuickPos({
      screenX: Math.min(Math.max(16, relX), maxX),
      screenY: Math.min(Math.max(44, relY), maxY),
      flowX: flowPos.x,
      flowY: flowPos.y,
    })
    setPendingConnect(connectFrom)
    setQuickQuery('')
    setQuickIndex(0)
    setQuickOpen(true)
  }

  useEffect(() => {
    if (quickAddSignal === 0) return
    const rect = wrapRef.current?.getBoundingClientRect()
    if (rect) {
      openQuickAddAtClient(rect.left + rect.width * 0.45, rect.top + rect.height * 0.35, null)
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [quickAddSignal])

  useEffect(() => {
    if (quickOpen) {
      const id = window.setTimeout(() => quickInputRef.current?.focus(), 10)
      return () => window.clearTimeout(id)
    }
  }, [quickOpen])

  const candidates = useMemo(() => {
    const q = quickQuery.trim().toLowerCase()
    return allOperators
      .filter((op) => {
        if (pendingConnect) {
          const { inputPorts } = portsForDescriptor(op)
          const compatible = inputPorts.some((p) => typeCompatible(pendingConnect.portType, p.type))
          if (!compatible) return false
        }
        if (!q) return true
        return (
          t(op.displayName).toLowerCase().includes(q) ||
          op.typeId.toLowerCase().includes(q) ||
          (op.packName ?? '').toLowerCase().includes(q)
        )
      })
      .slice(0, 18)
  }, [allOperators, pendingConnect, quickQuery, t])

  const pickCandidate = (op: OperatorDescriptor) => {
    onAddOperatorAt(op, { x: quickPos.flowX, y: quickPos.flowY }, pendingConnect ?? undefined)
    setQuickOpen(false)
    setPendingConnect(null)
  }

  return (
    <Card className="flex min-h-0 min-w-0 flex-1 flex-col gap-0 overflow-hidden py-0">
      <div className="flex h-10 shrink-0 items-center justify-between border-b border-line/80 bg-surface/90 px-3">
        <div className="flex items-center gap-1 rounded-control border border-line/80 bg-page p-0.5">
          <Button
            variant={viewMode === 'canvas' ? 'default' : 'ghost'}
            size="sm"
            className="h-6 px-2 text-[11px]"
            onClick={() => onSwitchViewMode('canvas')}
          >
            <Workflow className="mr-1 size-3" />
            {t('Canvas')}
          </Button>
          <Button
            variant={viewMode === 'yaml' ? 'default' : 'ghost'}
            size="sm"
            className="h-6 px-2 text-[11px]"
            onClick={() => onSwitchViewMode('yaml')}
          >
            <FileCode2 className="mr-1 size-3" />
            YAML
          </Button>
        </div>
        <div className="flex items-center gap-1.5">
          <span className="hidden rounded-full bg-page px-2 py-0.5 text-[10.5px] font-medium text-ink-3 sm:inline">
            {t('{nodes} nodes · {edges} edges', { nodes: nodes.length, edges: edges.length })}
          </span>
          {viewMode === 'yaml' && (
            <>
              <Button
                variant="outline"
                size="sm"
                className="h-7 px-2 text-[11px]"
                onClick={onCopyYaml}
                title={t('Copy YAML')}
              >
                <Copy className="mr-1 size-3" />
                {t('Copy')}
              </Button>
              <Button
                variant="outline"
                size="sm"
                className="h-7 px-2 text-[11px]"
                onClick={onDownloadYaml}
                title={t('Download .pipeline.yaml')}
              >
                <Download className="mr-1 size-3" />
                {t('Export')}
              </Button>
              <Button size="sm" className="h-7 px-2.5 text-[11px]" onClick={onApplyYaml}>
                {t('Apply to Canvas')}
              </Button>
            </>
          )}
          {viewMode === 'canvas' && selectedCount > 0 && (
            <Button
              variant="outline"
              size="sm"
              className="h-7 rounded-full border-red/30 bg-red-tint px-2.5 text-[11px] text-red shadow-none hover:bg-red-tint/70 hover:text-red"
              onClick={onDeleteSelection}
              title={t('Delete selected nodes / edges (Delete)')}
            >
              <Trash2 className="size-3" />
              {deleteActionLabel}
            </Button>
          )}
        </div>
      </div>

      {viewMode === 'yaml' ? (
        <div className="flex min-h-0 flex-1 flex-col gap-2 bg-page/40 p-3">
          {yamlError && (
            <div className="rounded-control border border-red/30 bg-red-tint px-3 py-1.5 text-xs text-red">
              {yamlError}
            </div>
          )}
          <Textarea
            value={yamlDraft}
            onChange={(e) => onYamlDraftChange(e.target.value)}
            spellCheck={false}
            className="min-h-0 flex-1 resize-none font-mono text-[11.5px] leading-relaxed"
          />
        </div>
      ) : (
        <div
          ref={wrapRef}
          className="surface-grid relative min-h-0 w-full flex-1"
          onDragOver={(e) => {
            if (e.dataTransfer.types.includes('application/framedag-operator')) {
              e.preventDefault()
              e.dataTransfer.dropEffect = 'move'
            }
          }}
          onDrop={(e) => {
            const typeId = e.dataTransfer.getData('application/framedag-operator')
            if (!typeId) return
            e.preventDefault()
            const op = allOperators.find((o) => o.typeId === typeId)
            if (!op) return
            const position = rf.screenToFlowPosition({ x: e.clientX, y: e.clientY })
            onAddOperatorAt(op, { x: position.x - 105, y: position.y - 36 })
          }}
          onDoubleClick={(e) => {
            const target = e.target as HTMLElement | null
            if (target?.closest('.react-flow__node, .react-flow__controls, .react-flow__minimap, button, input')) {
              return
            }
            openQuickAddAtClient(e.clientX, e.clientY, null)
          }}
        >
          <StudioModelsContext.Provider value={modelsMap}>
            <StudioDebugContext.Provider value={debugContextValue}>
              <ReactFlow
                nodes={nodes}
                edges={edges}
                nodeTypes={studioNodeTypes}
                edgeTypes={studioEdgeTypes}
                deleteKeyCode={null}
                zoomOnDoubleClick={false}
                defaultEdgeOptions={{ type: 'deletable' }}
                onNodesChange={onNodesChange}
                onEdgesChange={onEdgesChange}
                onConnect={onConnect}
                onConnectStart={(_, params) => {
                  connectStartRef.current = params
                }}
                onConnectEnd={(event) => {
                  const start = connectStartRef.current
                  connectStartRef.current = null
                  if (!start || start.handleType !== 'source' || !start.nodeId) return
                  const target = event.target as HTMLElement | null
                  if (!target?.classList.contains('react-flow__pane')) return
                  const srcNode = nodes.find((n) => n.id === start.nodeId)
                  const srcPort = srcNode?.data.outputPorts.find(
                    (p) => p.name === (start.handleId ?? 'frame'),
                  ) ?? srcNode?.data.outputPorts[0]
                  if (!srcPort) return
                  const mouse =
                    'changedTouches' in event ? event.changedTouches[0] : event
                  openQuickAddAtClient(mouse.clientX, mouse.clientY, {
                    nodeId: start.nodeId,
                    handleId: start.handleId ?? srcPort.name,
                    portType: srcPort.type,
                  })
                }}
                isValidConnection={isValidConnection}
                onSelectionChange={onSelectionChange}
                onNodeClick={(_, n) => onNodeClick(n.id)}
                onEdgeClick={(_, edge) => onEdgeClick(edge.id)}
                onPaneClick={() => {
                  setQuickOpen(false)
                  setPendingConnect(null)
                  onPaneClick()
                }}
                fitView
                minZoom={0.2}
                fitViewOptions={{ padding: 0.16 }}
              >
                <Background gap={18} size={1} color="var(--line-strong)" />
                <Controls position="top-left" showInteractive={false} />
                <MiniMap
                  pannable
                  zoomable
                  position="bottom-right"
                  className="!m-3 !rounded-control !border !border-line !bg-surface/90 !shadow-btn"
                  nodeColor={(node) =>
                    node.selected ? 'var(--brand)' : 'var(--line-strong)'
                  }
                />
              </ReactFlow>
            </StudioDebugContext.Provider>
          </StudioModelsContext.Provider>

          {/* Floating Canvas Action Bar */}
          <div className="absolute bottom-3 left-3 z-20 inline-flex items-center gap-1 rounded-control border border-line bg-surface/95 px-1.5 py-1 shadow-raised backdrop-blur-sm">
            <Button
              variant="ghost"
              size="icon-sm"
              className="size-7"
              disabled={!canUndo}
              onClick={onUndo}
              title={t('Undo') + ' (⌘Z)'}
            >
              <Undo2 className="size-3.5" />
            </Button>
            <Button
              variant="ghost"
              size="icon-sm"
              className="size-7"
              disabled={!canRedo}
              onClick={onRedo}
              title={t('Redo') + ' (⌘⇧Z)'}
            >
              <Redo2 className="size-3.5" />
            </Button>
            <div className="mx-0.5 h-4 w-px bg-line" />
            <Button
              variant="ghost"
              size="sm"
              className="h-7 gap-1 px-2 text-xs"
              onClick={onAutoLayout}
              title={t('Auto-arrange DAG nodes left to right')}
            >
              <LayoutGrid className="size-3.5" />
              <span className="hidden sm:inline">{t('Tidy')}</span>
            </Button>
            <Button
              variant="secondary"
              size="sm"
              className="h-7 gap-1 bg-brand-tint px-2 text-xs text-brand-ink hover:bg-brand-tint/80"
              onClick={() => {
                const rect = wrapRef.current?.getBoundingClientRect()
                if (rect) {
                  openQuickAddAtClient(rect.left + rect.width * 0.45, rect.top + rect.height * 0.35)
                }
              }}
              title={t('Quick-add node') + ' (Space)'}
            >
              <Plus className="size-3.5" />
              <span className="hidden sm:inline">{t('Add')}</span>
            </Button>
            <Button
              variant="ghost"
              size="sm"
              className="h-7 gap-1 px-2 text-xs"
              onClick={onToggleZenMode}
              title={zenMode ? t('Exit Focus Mode') : t('Focus Canvas Mode')}
            >
              {zenMode ? <Minimize2 className="size-3.5" /> : <Maximize2 className="size-3.5" />}
              <span className="hidden md:inline">{zenMode ? t('Exit Focus') : t('Focus')}</span>
            </Button>
          </div>

          {/* Quick-Add Operator Popover (Double-click / Space / Connection Drop) */}
          {quickOpen && (
            <div
              className="absolute z-30 w-68 overflow-hidden rounded-card border border-line bg-surface shadow-overlay"
              style={{ left: quickPos.screenX, top: quickPos.screenY }}
            >
              <div className="flex items-center gap-2 border-b border-line px-2.5 py-2">
                <Search className="size-3.5 shrink-0 text-ink-3" />
                <input
                  ref={quickInputRef}
                  type="text"
                  value={quickQuery}
                  onChange={(e) => {
                    setQuickQuery(e.target.value)
                    setQuickIndex(0)
                  }}
                  onKeyDown={(e) => {
                    if (e.key === 'Escape') {
                      e.preventDefault()
                      setQuickOpen(false)
                      setPendingConnect(null)
                    } else if (e.key === 'ArrowDown') {
                      e.preventDefault()
                      setQuickIndex((prev) => (candidates.length ? (prev + 1) % candidates.length : 0))
                    } else if (e.key === 'ArrowUp') {
                      e.preventDefault()
                      setQuickIndex((prev) =>
                        candidates.length ? (prev - 1 + candidates.length) % candidates.length : 0,
                      )
                    } else if (e.key === 'Enter' && candidates[quickIndex]) {
                      e.preventDefault()
                      pickCandidate(candidates[quickIndex])
                    }
                  }}
                  placeholder={
                    pendingConnect
                      ? t('Compatible with {type}...', { type: pendingConnect.portType })
                      : t('Quick-add operator...')
                  }
                  className="flex-1 bg-transparent text-xs text-ink placeholder:text-ink-3 outline-none"
                />
              </div>
              {pendingConnect && (
                <div className="border-b border-line bg-brand-tint/60 px-2.5 py-1 text-[10.5px] text-brand-ink">
                  {t('Auto-connect from output port')}: <code className="font-mono">{pendingConnect.portType}</code>
                </div>
              )}
              <div className="max-h-56 overflow-y-auto p-1.5">
                {candidates.length === 0 ? (
                  <div className="py-5 text-center text-xs text-ink-3">
                    {t('No matching operators')}
                  </div>
                ) : (
                  candidates.map((op, idx) => (
                    <button
                      key={op.typeId}
                      type="button"
                      onMouseEnter={() => setQuickIndex(idx)}
                      onClick={() => pickCandidate(op)}
                      className={`flex w-full items-center justify-between gap-2 rounded-chip px-2 py-1.5 text-left text-xs ${
                        idx === quickIndex ? 'bg-brand-tint font-medium text-ink' : 'hover:bg-hover'
                      }`}
                    >
                      <span className="min-w-0 flex-1 truncate">{t(op.displayName)}</span>
                      <Badge
                        variant={op.packId ? 'success' : op.runtime === 'python' ? 'info' : 'secondary'}
                        className="shrink-0 px-1 py-0 text-[9px]"
                      >
                        {op.packId ? 'Pack' : op.runtime === 'python' ? 'Py' : 'C++'}
                      </Badge>
                    </button>
                  ))
                )}
              </div>
            </div>
          )}
        </div>
      )}
    </Card>
  )
}
