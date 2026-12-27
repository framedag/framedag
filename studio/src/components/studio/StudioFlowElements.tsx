// Copyright (C) <2026> FrameDAG Platform
// SPDX-License-Identifier: Apache-2.0

import { createContext, useContext, useEffect, useMemo, useState } from 'react'
import {
  BaseEdge,
  EdgeLabelRenderer,
  Handle,
  Position,
  getBezierPath,
  useNodeConnections,
  useReactFlow,
  type EdgeProps,
  type Node,
  type NodeProps,
} from '@xyflow/react'
import { Box, Copy, Package, Trash2, X } from 'lucide-react'
import { toast } from 'sonner'
import {
  CATEGORY_COLORS,
  FALLBACK_IN,
  FALLBACK_OUT,
  type FlowNodeData,
  isDataPort,
  portStyle,
} from '@/components/studio/studioGraph'
import { Badge } from '@/components/ui/badge'
import { useI18n } from '@/i18n/I18nContext'
import type { ModelInfo, OperatorPort } from '@/lib/types'

export const StudioModelsContext = createContext<Map<string, ModelInfo>>(new Map())

export interface StudioDebugContextValue {
  totalDebugUs: number
  onDuplicateNode?: (nodeId: string) => void
  onDeleteNode?: (nodeId: string) => void
}

export const StudioDebugContext = createContext<StudioDebugContextValue>({
  totalDebugUs: 0,
})

function JsonLiteralControl({
  value,
  onChange,
  disabled,
  compact,
}: {
  value: unknown
  onChange: (value: unknown) => void
  disabled?: boolean
  compact?: boolean
}) {
  const serialized = JSON.stringify(value ?? {}, null, 2)
  const [text, setText] = useState(() => serialized)
  useEffect(() => {
    setText((prev) => (prev === serialized ? prev : serialized))
  }, [serialized])
  return (
    <textarea
      className={`nodrag nowheel w-full rounded-chip border border-line-strong/70 bg-surface font-mono text-ink shadow-inset-field transition-[border-color,box-shadow] outline-none focus:border-brand focus:ring-2 focus:ring-brand/20 ${
        compact ? 'min-h-[48px] p-1.5 text-[10px]' : 'min-h-[84px] p-2 text-xs'
      }`}
      value={text}
      disabled={disabled}
      onChange={(e) => {
        const next = e.target.value
        setText(next)
        try {
          onChange(JSON.parse(next))
        } catch {
          // Keep editing until valid JSON is entered.
        }
      }}
    />
  )
}

export function LiteralControl({
  port,
  value,
  onChange,
  disabled,
  compact,
}: {
  port: OperatorPort
  value: unknown
  onChange: (value: unknown) => void
  disabled?: boolean
  compact?: boolean
}) {
  const inputClass = compact
    ? 'nodrag nowheel h-6 w-full min-w-0 rounded-chip border border-line-strong/70 bg-surface px-1.5 text-[10px] text-ink shadow-inset-field outline-none transition-[border-color,box-shadow] focus:border-brand focus:ring-1 focus:ring-brand/20 disabled:opacity-60'
    : 'nodrag nowheel h-8 w-full min-w-0 rounded-control border border-line-strong/70 bg-surface px-2.5 text-xs text-ink shadow-btn outline-none transition-[border-color,box-shadow] focus:border-brand focus:ring-2 focus:ring-brand/20 disabled:opacity-60'
  if (port.type === 'Bool') {
    return (
      <input
        type="checkbox"
        className="nodrag nowheel h-3.5 w-3.5 accent-primary"
        checked={Boolean(value)}
        disabled={disabled}
        onChange={(e) => onChange(e.target.checked)}
      />
    )
  }
  if (port.type === 'Enum' || (port.ui?.widget === 'select' && port.valueSchema?.enum)) {
    const options = port.valueSchema?.enum ?? []
    return (
      <select
        className={`${inputClass} border-line-strong/70`}
        value={String(value ?? '')}
        disabled={disabled}
        onChange={(e) => onChange(e.target.value)}
      >
        {options.map((opt) => (
          <option key={opt} value={opt}>
            {opt}
          </option>
        ))}
      </select>
    )
  }
  if (port.type === 'Int' || port.type === 'Float') {
    return (
      <input
        type="number"
        className={`${inputClass} tabular-nums`}
        step={port.ui?.step ?? (port.type === 'Int' ? 1 : 'any')}
        min={port.valueSchema?.minimum}
        max={port.valueSchema?.maximum}
        value={value === undefined || value === null ? '' : String(value)}
        disabled={disabled}
        onChange={(e) => {
          if (e.target.value === '') return
          const n = Number(e.target.value)
          if (!Number.isNaN(n)) onChange(port.type === 'Int' ? Math.trunc(n) : n)
        }}
      />
    )
  }
  if (port.type === 'Json') {
    return (
      <JsonLiteralControl value={value} onChange={onChange} disabled={disabled} compact={compact} />
    )
  }
  if (port.ui?.widget === 'textarea') {
    return (
      <textarea
        className={`${inputClass} min-h-[46px] font-mono`}
        value={String(value ?? '')}
        disabled={disabled}
        onChange={(e) => onChange(e.target.value)}
      />
    )
  }
  return (
    <input
      type="text"
      className={`${inputClass} ${port.type === 'Color' ? 'font-mono' : ''}`}
      value={String(value ?? '')}
      disabled={disabled}
      onChange={(e) => onChange(e.target.value)}
    />
  )
}

function InputPortRow({
  nodeId,
  port,
}: {
  nodeId: string
  port: OperatorPort
}) {
  const { t } = useI18n()
  const connections = useNodeConnections({
    id: nodeId,
    handleType: 'target',
    handleId: port.name,
  })
  const connected = connections.length > 0
  const style = portStyle(port.type)
  return (
    <div className="relative flex min-h-[22px] items-center gap-1.5 pl-2.5 pr-2">
      <Handle
        type="target"
        position={Position.Left}
        id={port.name}
        className={`!h-2.5 !w-2.5 !border-0 ${style.shape}`}
        style={{ background: style.color, left: -5 }}
      />
      <div className="flex min-w-0 flex-1 items-center gap-1">
        <span className="truncate text-[10.5px] text-ink-2" title={port.name}>
          {t(port.label ?? port.name)}
        </span>
        {port.required && !connected && !port.literal ? (
          <span className="text-[9px] text-destructive">*</span>
        ) : null}
      </div>
      <span className="shrink-0 font-mono text-[9px] text-muted-foreground/70">{style.label}</span>
    </div>
  )
}

function OutputPortRow({ port }: { port: OperatorPort }) {
  const { t } = useI18n()
  const style = portStyle(port.type)
  return (
    <div className="relative flex min-h-[20px] items-center justify-end gap-1.5 pl-2 pr-2.5">
      <span className="truncate text-right text-[10.5px] text-ink-2" title={port.name}>
        {t(port.label ?? port.name)}
      </span>
      <span className="shrink-0 font-mono text-[9px] text-muted-foreground/70">{style.label}</span>
      <Handle
        type="source"
        position={Position.Right}
        id={port.name}
        className={`!h-2.5 !w-2.5 !border-0 ${style.shape}`}
        style={{ background: style.color, right: -5 }}
      />
    </div>
  )
}

function OperatorNode({ id, data, selected }: NodeProps<Node<FlowNodeData>>) {
  const { t } = useI18n()
  const modelsMap = useContext(StudioModelsContext)
  const debugCtx = useContext(StudioDebugContext)
  const targetConns = useNodeConnections({ id, handleType: 'target' })
  const connectedSet = useMemo(
    () => new Set(targetConns.map((c) => c.targetHandle ?? 'frame')),
    [targetConns],
  )
  const exposedSet = useMemo(() => new Set(data.exposedPorts ?? []), [data.exposedPorts])

  const accent = CATEGORY_COLORS[data.category] ?? 'border-l-[3.5px] border-l-zinc-400'
  const inputs = data.inputPorts?.length ? data.inputPorts : FALLBACK_IN
  const outputs = data.outputPorts?.length ? data.outputPorts : FALLBACK_OUT
  const visibleInputs = inputs.filter(
    (p) => isDataPort(p) || exposedSet.has(p.name) || connectedSet.has(p.name),
  )

  const nodeInputs = data.inputs ?? {}
  const modelId =
    typeof nodeInputs.model_id === 'string' && nodeInputs.model_id
      ? nodeInputs.model_id
      : typeof nodeInputs.model === 'string' && nodeInputs.model
        ? nodeInputs.model
        : ''
  const boundModel = modelId ? modelsMap.get(modelId) : undefined

  const summaryPills = useMemo(() => {
    const pills: string[] = []
    for (const p of inputs) {
      if (isDataPort(p) || p.name === 'model_id' || p.name === 'model') continue
      if (p.ui?.group === 'advanced' || p.type === 'Json') continue
      const val = nodeInputs[p.name] ?? p.defaultValue
      if (val === undefined || val === null || val === '') continue
      const label = p.name.replace(/_/g, ' ')
      pills.push(`${label}: ${typeof val === 'number' ? Number(val.toFixed(3)) : String(val)}`)
      if (pills.length >= 3) break
    }
    return pills
  }, [inputs, nodeInputs])

  const debugPct =
    data.debugUs !== undefined && debugCtx.totalDebugUs > 0
      ? Math.max(2, Math.min(100, Math.round((data.debugUs / debugCtx.totalDebugUs) * 100)))
      : 0
  const debugBarColor = data.debugError
    ? 'bg-red'
    : debugPct >= 55
      ? 'bg-red'
      : debugPct >= 30
        ? 'bg-orange'
        : 'bg-brand'

  return (
    <div
      className={`relative min-w-[215px] max-w-[265px] rounded-control border border-line-strong bg-card pb-1.5 shadow-card transition-shadow ${accent} ${
        selected ? 'ring-2 ring-brand/50 ring-offset-2 ring-offset-canvas' : ''
      }`}
    >
      {selected && (debugCtx.onDuplicateNode || debugCtx.onDeleteNode) && (
        <div className="nodrag nopan absolute -top-8 right-0 z-10 flex items-center gap-0.5 rounded-chip border border-line bg-surface p-0.5 shadow-raised">
          {debugCtx.onDuplicateNode && (
            <button
              type="button"
              title={t('Duplicate node') + ' (⌘D)'}
              onClick={(e) => {
                e.stopPropagation()
                debugCtx.onDuplicateNode?.(id)
              }}
              className="flex size-6 items-center justify-center rounded-sm text-ink-2 hover:bg-hover hover:text-ink"
            >
              <Copy className="size-3" />
            </button>
          )}
          {debugCtx.onDeleteNode && (
            <button
              type="button"
              title={t('Delete node')}
              onClick={(e) => {
                e.stopPropagation()
                debugCtx.onDeleteNode?.(id)
              }}
              className="flex size-6 items-center justify-center rounded-sm text-red hover:bg-red-tint"
            >
              <Trash2 className="size-3" />
            </button>
          )}
        </div>
      )}

      <div className="flex items-center justify-between gap-2 border-b border-line px-2.5 py-1.5">
        <span className="truncate text-[11.5px] font-semibold text-ink" title={t(data.description ?? data.label)}>
          {t(data.label)}
        </span>
        <Badge
          variant={data.packId ? 'success' : data.runtime === 'python' ? 'info' : 'secondary'}
          className="shrink-0 px-1.5 py-0 text-[9px]"
        >
          {data.packId ? 'Pack' : data.runtime === 'python' ? 'Py' : data.category === 'group' ? 'G' : 'C++'}
        </Badge>
      </div>

      {data.packId && (
        <div className="flex items-center gap-1 px-2.5 pt-1 text-[9.5px] text-ink-3">
          <Package className="size-2.5 shrink-0" />
          <span className="truncate">{data.packName || data.packId}</span>
        </div>
      )}

      {(modelId || summaryPills.length > 0) && (
        <div className="space-y-1 px-2.5 pt-1.5">
          {modelId && (
            <div className="flex items-center gap-1 rounded bg-inset px-1.5 py-0.5 text-[9.5px] shadow-hairline">
              <Box className="size-2.5 shrink-0 text-emerald-600 dark:text-emerald-400" />
              <span className="min-w-0 flex-1 truncate font-medium text-ink">
                {boundModel
                  ? `${boundModel.name} v${boundModel.versionSeq ?? 1}`
                  : modelId}
              </span>
              {boundModel?.stage && (
                <span
                  className={`shrink-0 rounded px-1 font-mono text-[8px] uppercase ${
                    boundModel.stage === 'production'
                      ? 'bg-emerald-500/15 text-emerald-700 dark:text-emerald-300'
                      : 'bg-muted text-ink-3'
                  }`}
                >
                  {boundModel.stage === 'production' ? 'PROD' : boundModel.stage.slice(0, 4)}
                </span>
              )}
            </div>
          )}
          {summaryPills.length > 0 && (
            <div className="flex flex-wrap gap-1">
              {summaryPills.map((pill) => (
                <span
                  key={pill}
                  className="max-w-full truncate rounded bg-muted/70 px-1.5 py-0.5 font-mono text-[9px] text-ink-2"
                >
                  {pill}
                </span>
              ))}
            </div>
          )}
        </div>
      )}

      {visibleInputs.length > 0 && (
        <div className="pt-1.5">
          {visibleInputs.map((p) => (
            <InputPortRow key={p.name} nodeId={id} port={p} />
          ))}
        </div>
      )}
      <div className="mt-1 border-t border-dashed border-line pt-1">
        {outputs.map((p) => (
          <OutputPortRow key={p.name} port={p} />
        ))}
      </div>
      <div className="px-2.5 pt-1 font-mono text-[9px] text-ink-3">{data.typeId}</div>
      {data.debugUs !== undefined && (
        <div className="mt-1 space-y-1 px-2.5 text-[10px] tabular-nums">
          <div className="flex items-center justify-between gap-2">
            <span className={data.debugError ? 'font-medium text-red' : debugPct >= 55 ? 'font-medium text-red' : debugPct >= 30 ? 'font-medium text-orange' : 'font-medium text-brand-ink'}>
              {data.debugError ? 'ERROR' : `${(data.debugUs / 1000).toFixed(2)} ms`}
            </span>
            {!data.debugError && debugPct > 0 && (
              <span className="font-mono text-[9px] text-ink-3">{debugPct}%</span>
            )}
          </div>
          {debugPct > 0 && (
            <div className="h-1 w-full overflow-hidden rounded-full bg-field">
              <div className={`h-full rounded-full ${debugBarColor}`} style={{ width: `${debugPct}%` }} />
            </div>
          )}
        </div>
      )}
    </div>
  )
}

export const studioNodeTypes = { operator: OperatorNode }

function DeletableEdge({
  id,
  sourceX,
  sourceY,
  targetX,
  targetY,
  sourcePosition,
  targetPosition,
  style,
  selected,
}: EdgeProps) {
  const { t } = useI18n()
  const rf = useReactFlow()
  const [hovered, setHovered] = useState(false)
  const [edgePath, labelX, labelY] = getBezierPath({
    sourceX,
    sourceY,
    sourcePosition,
    targetX,
    targetY,
    targetPosition,
  })
  const showControl = hovered || Boolean(selected)

  return (
    <g
      onMouseEnter={() => setHovered(true)}
      onMouseLeave={() => setHovered(false)}
    >
      <BaseEdge id={id} path={edgePath} style={style} interactionWidth={28} />
      <EdgeLabelRenderer>
        <div
          className="nodrag nopan"
          style={{
            position: 'absolute',
            transform: `translate(-50%, -50%) translate(${labelX}px, ${labelY}px)`,
            pointerEvents: showControl ? 'all' : 'none',
            opacity: showControl ? 1 : 0,
            transition: 'opacity 150ms ease',
          }}
        >
          <button
            type="button"
            aria-label={t('Delete Connection')}
            title={t('Delete Connection')}
            data-testid="edge-delete"
            onMouseEnter={() => setHovered(true)}
            onMouseLeave={() => setHovered(false)}
            onClick={(event) => {
              event.stopPropagation()
              event.preventDefault()
              rf.setEdges((current) => current.filter((edge) => edge.id !== id))
              toast.success(t('Connection deleted'))
            }}
            className={`flex size-4.5 items-center justify-center rounded-full bg-surface text-ink-3 shadow-btn ring-1 ring-line transition-[color,background-color] duration-150 hover:bg-red-tint hover:text-red ${
              selected ? 'text-ink ring-brand/50' : ''
            }`}
          >
            <X className="size-2.5" />
          </button>
        </div>
      </EdgeLabelRenderer>
    </g>
  )
}

export const studioEdgeTypes = { deletable: DeletableEdge }
