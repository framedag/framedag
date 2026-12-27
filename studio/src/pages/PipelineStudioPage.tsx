// Copyright (C) <2026> FrameDAG Platform
//
// SPDX-License-Identifier: Apache-2.0

import { useCallback, useEffect, useMemo, useRef, useState } from 'react'
import {
  ReactFlowProvider,
  addEdge,
  useEdgesState,
  useNodesState,
  useReactFlow,
  type Connection,
  type Edge,
  type Node,
} from '@xyflow/react'
import '@xyflow/react/dist/style.css'
import { toast } from 'sonner'
import { ConfirmDialog } from '@/components/ConfirmDialog'
import { NodeInspectorPanel } from '@/components/studio/NodeInspectorPanel'
import { OperatorPalettePanel } from '@/components/studio/OperatorPalettePanel'
import { PipelineEvalAndVersionsDialogs } from '@/components/studio/PipelineEvalAndVersionsDialogs'
import { StepDebugPanel } from '@/components/studio/StepDebugPanel'
import { StudioCanvasCard } from '@/components/studio/StudioCanvasCard'
import { StudioToolbarActions } from '@/components/studio/StudioToolbarActions'
import { StudioToolDialogs } from '@/components/studio/StudioToolDialogs'
import {
  CATEGORY_ORDER,
  LOW_LEVEL_CATEGORIES,
  type FlowNodeData,
  type PortDirection,
  dagOpsMap,
  dagToFlow,
  defaultLiteralValue,
  groupToDescriptor,
  isDataPort,
  isEditableLiteral,
  makeFlowNode,
  portStyle,
  portsForDescriptor,
  typeCompatible,
} from '@/components/studio/studioGraph'
import {
  computeCreateNodeGroup,
  computeUngroupNode,
} from '@/components/studio/studioGroupOps'
import { autoLayoutFlow } from '@/components/studio/studioLayout'
import { Button } from '@/components/ui/button'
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
import { dagSpecToYaml, yamlToDagSpec } from '@/lib/pipelineYaml'
import {
  createDatasetVersion,
  createDeployment,
  createEvaluation,
  createPipeline,
  debugPipelineFrame,
  deleteCustomOperator,
  deletePipeline,
  fetchCustomOperators,
  fetchDatasetVersions,
  fetchDatasets,
  fetchEvaluation,
  fetchModels,
  fetchOperators,
  fetchPipelineVersions,
  fetchPipelines,
  fetchPolicies,
  fetchStreams,
  importEventsToDatasetVersion,
  saveCustomOperator,
  updatePipeline,
} from '@/lib/api'
import { useI18n } from '@/i18n/I18nContext'
import type {
  ActivationPolicyInfo,
  CustomOperatorInfo,
  DagSpec,
  DatasetInfo,
  DatasetVersionInfo,
  DebugFrameResponse,
  EvaluationInfo,
  ModelInfo,
  NodeDebugOutput,
  NodeGroupDef,
  OperatorDescriptor,
  PipelineInfo,
  StreamInfo,
} from '@/lib/types'
import type { PipelineVersionInfo } from '@/lib/api'

export { groupToDescriptor }

interface Props {
  onDeployed: (deploymentId: string) => void
  initialPipelineId?: string
  onSelectPipelineUrl?: (pipelineId: string) => void
  initialModelId?: string
  onConsumedInitialModel?: () => void
}

interface GraphSnapshot {
  nodes: Node<FlowNodeData>[]
  edges: Edge[]
}

export function PipelineStudioPage(props: Props) {
  return (
    <ReactFlowProvider>
      <PipelineStudioInner {...props} />
    </ReactFlowProvider>
  )
}

function PipelineStudioInner({
  onDeployed,
  initialPipelineId,
  onSelectPipelineUrl,
  initialModelId,
  onConsumedInitialModel,
}: Props) {
  const { t } = useI18n()
  const rf = useReactFlow()
  const [operators, setOperators] = useState<OperatorDescriptor[]>([])
  const [models, setModels] = useState<ModelInfo[]>([])
  const [pipelines, setPipelines] = useState<PipelineInfo[]>([])
  const [streams, setStreams] = useState<StreamInfo[]>([])
  const [policies, setPolicies] = useState<ActivationPolicyInfo[]>([])
  const [selectedPipeId, setSelectedPipeId] = useState<string>('')
  const [selectedNodeId, setSelectedNodeId] = useState<string | null>(null)
  const [selectedNodeIds, setSelectedNodeIds] = useState<string[]>([])
  const [selectedEdgeIds, setSelectedEdgeIds] = useState<string[]>([])
  const [groups, setGroups] = useState<Record<string, NodeGroupDef>>({})
  const [nodes, setNodes, onNodesChange] = useNodesState<Node<FlowNodeData>>([])
  const [edges, setEdges, onEdgesChange] = useEdgesState<Edge>([])
  const [debugRes, setDebugRes] = useState<DebugFrameResponse | null>(null)
  const [activeDebugNode, setActiveDebugNode] = useState<NodeDebugOutput | null>(null)
  const [activeDebugPort, setActiveDebugPort] = useState<string | null>(null)
  const [busy, setBusy] = useState(false)
  const [jsonDraft, setJsonDraft] = useState('')
  const [showRawJson, setShowRawJson] = useState(false)
  const [showAdvancedParams, setShowAdvancedParams] = useState(false)
  const [showLowLevelPalette, setShowLowLevelPalette] = useState(false)
  const [dataLoaded, setDataLoaded] = useState(false)
  const [customImageB64, setCustomImageB64] = useState<string | undefined>(undefined)
  const [paletteSearch, setPaletteSearch] = useState('')
  const [customOperators, setCustomOperators] = useState<CustomOperatorInfo[]>([])
  const [customOpen, setCustomOpen] = useState(false)
  const [customId, setCustomId] = useState('')
  const [customName, setCustomName] = useState('')
  const [customDescription, setCustomDescription] = useState('')
  const [customSource, setCustomSource] = useState('')

  // Node Group Dialog state
  const [groupOpen, setGroupOpen] = useState(false)
  const [groupKey, setGroupKey] = useState('')
  const [groupName, setGroupName] = useState('')

  // Deploy Dialog state
  const [deployOpen, setDeployOpen] = useState(false)
  const [deployName, setDeployName] = useState('')
  const [deployStreamId, setDeployStreamId] = useState('__builtin__')
  const [deployPolicyId, setDeployPolicyId] = useState('__none__')

  // Version history state
  const [versionsOpen, setVersionsOpen] = useState(false)
  const [versions, setVersions] = useState<PipelineVersionInfo[]>([])
  const [versionsBusy, setVersionsBusy] = useState(false)
  const [versionNote, setVersionNote] = useState('')

  // Evaluation state
  const [evalOpen, setEvalOpen] = useState(false)
  const [evalDatasets, setEvalDatasets] = useState<DatasetInfo[]>([])
  const [evalDatasetId, setEvalDatasetId] = useState('')
  const [evalVersions, setEvalVersions] = useState<DatasetVersionInfo[]>([])
  const [evalVersionId, setEvalVersionId] = useState('')
  const [evalBusy, setEvalBusy] = useState(false)
  const [evalResult, setEvalResult] = useState<EvaluationInfo | null>(null)
  const [evalHistory, setEvalHistory] = useState<EvaluationInfo[]>([])
  const [feedbackDatasetId, setFeedbackDatasetId] = useState('')
  const [sendingFeedback, setSendingFeedback] = useState(false)

  // Execution Profile & bidirectional YAML editor state
  const [executionProfile, setExecutionProfile] = useState<string>('auto_best')
  const [viewMode, setViewMode] = useState<'canvas' | 'yaml'>('canvas')
  const [yamlDraft, setYamlDraft] = useState<string>('')
  const [yamlError, setYamlError] = useState<string>('')

  // Workspace layout, docked debug drawer, Quick-Add, Undo/Redo & dirty state
  const [paletteOpen, setPaletteOpen] = useState(true)
  const [inspectorOpen, setInspectorOpen] = useState(true)
  const [zenMode, setZenMode] = useState(false)
  const [debugOpen, setDebugOpen] = useState(false)
  const [quickAddSignal, setQuickAddSignal] = useState(0)
  const [past, setPast] = useState<GraphSnapshot[]>([])
  const [future, setFuture] = useState<GraphSnapshot[]>([])
  const [savedSnapshot, setSavedSnapshot] = useState<string>('')
  const clipboardNodeRef = useRef<Node<FlowNodeData> | null>(null)

  // New / Clone / Delete pipeline & unsaved guard dialogs
  const [newPipeOpen, setNewPipeOpen] = useState(false)
  const [newPipeName, setNewPipeName] = useState('')
  const [newPipeMode, setNewPipeMode] = useState<'new' | 'clone'>('new')
  const [deletePipeConfirmOpen, setDeletePipeConfirmOpen] = useState(false)
  const [pendingSwitchPipeId, setPendingSwitchPipeId] = useState<string | null>(null)

  const modelsMap = useMemo(() => new Map(models.map((m) => [m.id, m])), [models])

  const groupOperators = useMemo(
    () => Object.entries(groups).map(([key, def]) => groupToDescriptor(key, def)),
    [groups],
  )
  const allOperators = useMemo(() => [...operators, ...groupOperators], [operators, groupOperators])
  const opsMap = useMemo(() => dagOpsMap(operators, groups), [operators, groups])

  const serializeGraph = useCallback(
    (ns: Node<FlowNodeData>[], es: Edge[], profile: string) =>
      JSON.stringify({
        profile,
        nodes: ns.map((n) => ({
          id: n.id,
          typeId: n.data.typeId,
          x: Math.round(n.position.x),
          y: Math.round(n.position.y),
          inputs: n.data.inputs ?? {},
          exposedPorts: n.data.exposedPorts ?? [],
        })),
        edges: es.map((e) => ({
          s: e.source,
          sh: e.sourceHandle ?? '',
          t: e.target,
          th: e.targetHandle ?? '',
        })),
      }),
    [],
  )

  const loadPipelineIntoCanvas = useCallback(
    (pipe: PipelineInfo, baseOps: OperatorDescriptor[]) => {
      const pipeGroups = pipe.dag.groups ?? {}
      const profile = pipe.dag.executionProfile || 'auto_best'
      setGroups(pipeGroups)
      setExecutionProfile(profile)
      setYamlError('')
      const map = dagOpsMap(baseOps, pipeGroups)
      const f = dagToFlow(pipe.dag, map)
      const initialNodeId = f.nodes[0]?.id ?? null
      setNodes(
        initialNodeId
          ? f.nodes.map((node) => ({ ...node, selected: node.id === initialNodeId }))
          : f.nodes,
      )
      setEdges(f.edges)
      setPast([])
      setFuture([])
      setSavedSnapshot(serializeGraph(f.nodes, f.edges, profile))
      setSelectedNodeId(initialNodeId)
      setSelectedNodeIds((prev) => {
        const next = initialNodeId ? [initialNodeId] : []
        return prev.length === next.length && prev.every((id, i) => id === next[i]) ? prev : next
      })
      setSelectedEdgeIds((prev) => (prev.length === 0 ? prev : []))
      setDebugRes(null)
      setDebugOpen(false)
      setActiveDebugNode(null)
      setActiveDebugPort(null)
    },
    [serializeGraph, setEdges, setNodes],
  )

  const initialPipelineIdRef = useRef(initialPipelineId)
  const initialModelIdRef = useRef(initialModelId)

  useEffect(() => {
    void (async () => {
      try {
        const [ops, pipes, strms, pols, customOps, mdls] = await Promise.all([
          fetchOperators(),
          fetchPipelines(),
          fetchStreams().catch(() => [] as StreamInfo[]),
          fetchPolicies().catch(() => [] as ActivationPolicyInfo[]),
          fetchCustomOperators().catch(() => [] as CustomOperatorInfo[]),
          fetchModels().catch(() => [] as ModelInfo[]),
        ])
        setOperators(ops)
        setPipelines(pipes)
        setStreams(strms)
        setPolicies(pols)
        setCustomOperators(customOps)
        setModels(mdls)
        if (strms.length > 0) setDeployStreamId(strms[0].id)
        if (pols.length > 0) setDeployPolicyId(pols[0].id)
        if (pipes.length > 0 && !initialModelIdRef.current) {
          const wanted = initialPipelineIdRef.current
          const target = (wanted && pipes.find((p) => p.id === wanted)) || pipes[0]
          setSelectedPipeId(target.id)
          loadPipelineIntoCanvas(target, ops)
        } else if (pipes.length > 0) {
          setSelectedPipeId(pipes[0].id)
        }
        setDataLoaded(true)
      } catch (err) {
        toast.error(err instanceof Error ? err.message : t('Failed to load operators / pipelines'))
      }
    })()
  }, [loadPipelineIntoCanvas, t])

  // Sync external URL navigation (e.g. Command Palette / browser Back/Forward)
  useEffect(() => {
    if (!dataLoaded || !initialPipelineId || initialPipelineId === selectedPipeId) return
    const match = pipelines.find((p) => p.id === initialPipelineId)
    if (!match) return
    setSelectedPipeId(match.id)
    loadPipelineIntoCanvas(match, operators)
  }, [dataLoaded, initialPipelineId, loadPipelineIntoCanvas, operators, pipelines, selectedPipeId])

  // 1-Click Train / Model Library -> Inference Orchestration handoff.
  useEffect(() => {
    if (!dataLoaded || !initialModelId) return
    const mdl = models.find((m) => m.id === initialModelId)
    if (!mdl) {
      onConsumedInitialModel?.()
      return
    }
    const matchedOp =
      operators.find(
        (op) =>
          mdl.packId &&
          op.packId === mdl.packId &&
          (!mdl.task || !op.task || op.task === mdl.task),
      ) ??
      operators.find((op) => mdl.task && op.task === mdl.task) ??
      operators.find((op) =>
        op.inputPorts.some((p) => p.ui?.widget === 'model_select' || p.name === 'model_id'),
      )
    if (!matchedOp) {
      toast.error(t('No compatible inference operator found for model {name}', { name: mdl.name }))
      onConsumedInitialModel?.()
      return
    }
    const srcOp = operators.find((op) => op.typeId === 'source.test_pattern')
    const sinkOp = operators.find((op) => op.typeId === 'sink.event')
    const map = dagOpsMap(operators, {})
    const inferDefaults: Record<string, unknown> = { model_id: mdl.id }
    for (const p of matchedOp.inputPorts) {
      if (isEditableLiteral(p) && p.name !== 'model_id' && p.defaultValue !== undefined) {
        inferDefaults[p.name] = p.defaultValue
      }
    }
    const srcNode = makeFlowNode(
      'src',
      { id: 'src', type: srcOp?.typeId ?? 'source.test_pattern', inputs: { width: 640, height: 360, target_fps: 15 } },
      srcOp ?? map.get('source.test_pattern'),
      { x: 40, y: 120 },
    )
    const inferNode = makeFlowNode(
      'infer',
      { id: 'infer', type: matchedOp.typeId, inputs: inferDefaults },
      matchedOp,
      { x: 340, y: 120 },
    )
    const sinkNode = makeFlowNode(
      'sink',
      { id: 'sink', type: sinkOp?.typeId ?? 'sink.event', inputs: {} },
      sinkOp ?? map.get('sink.event'),
      { x: 660, y: 120 },
    )
    const newNodes = [srcNode, { ...inferNode, selected: true }, sinkNode]
    const newEdges: Edge[] = [
      {
        id: 'handoff-src-infer',
        source: 'src',
        target: 'infer',
        sourceHandle: srcNode.data.outputPorts[0]?.name ?? 'frame',
        targetHandle: inferNode.data.inputPorts.find((p) => isDataPort(p))?.name ?? 'frame',
        type: 'deletable',
        animated: true,
        style: { stroke: portStyle('Frame').color },
      },
      {
        id: 'handoff-infer-sink',
        source: 'infer',
        target: 'sink',
        sourceHandle: inferNode.data.outputPorts[0]?.name ?? 'frame',
        targetHandle: sinkNode.data.inputPorts.find((p) => isDataPort(p))?.name ?? 'frame',
        type: 'deletable',
        animated: true,
        style: { stroke: portStyle('Frame').color },
      },
    ]
    setGroups({})
    setNodes(newNodes)
    setEdges(newEdges)
    setSelectedNodeId('infer')
    setSelectedNodeIds(['infer'])
    setSelectedEdgeIds([])
    setDebugRes(null)
    setActiveDebugNode(null)
    setActiveDebugPort(null)
    toast.success(
      t('Loaded {model} with {op}. Click Step Debug Single Frame or Save to continue.', {
        model: mdl.name,
        op: matchedOp.displayName,
      }),
    )
    onConsumedInitialModel?.()
  }, [dataLoaded, initialModelId, models, onConsumedInitialModel, operators, setEdges, setNodes, t])

  const selectedNode = useMemo(
    () => nodes.find((n) => n.id === selectedNodeId) ?? null,
    [nodes, selectedNodeId],
  )
  const selectedEdge = useMemo(
    () => edges.find((e) => selectedEdgeIds.includes(e.id)) ?? null,
    [edges, selectedEdgeIds],
  )
  const effectiveSelectedNodeIds = useMemo(() => {
    if (selectedNodeIds.length > 0) return selectedNodeIds
    return selectedNodeId ? [selectedNodeId] : []
  }, [selectedNodeId, selectedNodeIds])
  const selectedCount = effectiveSelectedNodeIds.length + selectedEdgeIds.length
  const deleteActionLabel =
    selectedCount > 1
      ? t('Delete Selected ({count})', { count: selectedCount })
      : selectedEdge && !selectedNode
        ? t('Delete Connection')
        : t('Delete Node')

  // Keep selection state honest when nodes/edges are removed (for example via
  // the inline × button on a connection).
  useEffect(() => {
    setSelectedNodeIds((prev) => {
      const next = prev.filter((id) => nodes.some((n) => n.id === id))
      return next.length === prev.length ? prev : next
    })
    setSelectedNodeId((prev) => (prev && nodes.some((n) => n.id === prev) ? prev : null))
  }, [nodes])

  useEffect(() => {
    setSelectedEdgeIds((prev) => {
      const next = prev.filter((id) => edges.some((e) => e.id === id))
      return next.length === prev.length ? prev : next
    })
  }, [edges])

  // React Flow calls onSelectionChange on every render with a fresh array.
  // Compare IDs and keep the previous state reference when nothing changed,
  // otherwise React 19 throws "Maximum update depth exceeded".
  const handleSelectionChange = useCallback(
    ({
      nodes: selectedNodes,
      edges: selectedEdges,
    }: {
      nodes: Array<{ id: string }>
      edges?: Array<{ id: string }>
    }) => {
      const nextNodeIds = selectedNodes.map((n) => n.id)
      const nextEdgeIds = (selectedEdges ?? []).map((e) => e.id)
      setSelectedNodeIds((prev) => {
        if (
          prev.length === nextNodeIds.length &&
          prev.every((id, index) => id === nextNodeIds[index])
        ) {
          return prev
        }
        return nextNodeIds
      })
      setSelectedEdgeIds((prev) => {
        if (
          prev.length === nextEdgeIds.length &&
          prev.every((id, index) => id === nextEdgeIds[index])
        ) {
          return prev
        }
        return nextEdgeIds
      })
      setSelectedNodeId((prev) => {
        if (prev && nextNodeIds.includes(prev)) return prev
        if (nextNodeIds.length > 0) return nextNodeIds[nextNodeIds.length - 1]
        return prev
      })
    },
    [],
  )

  const isDirty = useMemo(() => {
    if (!savedSnapshot) return false
    return serializeGraph(nodes, edges, executionProfile) !== savedSnapshot
  }, [edges, executionProfile, nodes, savedSnapshot, serializeGraph])

  const pushHistory = useCallback(() => {
    setPast((prev) => [...prev.slice(-39), { nodes, edges }])
    setFuture([])
  }, [edges, nodes])

  const handleUndo = useCallback(() => {
    if (past.length === 0) return
    const previous = past[past.length - 1]
    setPast((prev) => prev.slice(0, -1))
    setFuture((prev) => [{ nodes, edges }, ...prev.slice(0, 39)])
    setNodes(previous.nodes)
    setEdges(previous.edges)
    toast.message(t('Undone'))
  }, [edges, nodes, past, setEdges, setNodes, t])

  const handleRedo = useCallback(() => {
    if (future.length === 0) return
    const next = future[0]
    setFuture((prev) => prev.slice(1))
    setPast((prev) => [...prev.slice(-39), { nodes, edges }])
    setNodes(next.nodes)
    setEdges(next.edges)
    toast.message(t('Redone'))
  }, [edges, future, nodes, setEdges, setNodes, t])

  const duplicateNodeById = useCallback(
    (nodeId: string) => {
      const source = nodes.find((n) => n.id === nodeId)
      if (!source) return
      pushHistory()
      const base = source.data.typeId.split('.').pop() ?? 'node'
      let n = 100 + nodes.length
      while (nodes.some((x) => x.id === `${base}_${n}`)) n += 1
      const id = `${base}_${n}`
      const copy: Node<FlowNodeData> = {
        ...source,
        id,
        position: { x: source.position.x + 44, y: source.position.y + 44 },
        selected: true,
        data: {
          ...source.data,
          inputs: { ...source.data.inputs },
          exposedPorts: source.data.exposedPorts ? [...source.data.exposedPorts] : [],
          debugUs: undefined,
          debugError: undefined,
        },
      }
      setNodes((ns) => [...ns.map((x) => ({ ...x, selected: false })), copy])
      setSelectedNodeId(id)
      setSelectedNodeIds([id])
      setSelectedEdgeIds([])
      setJsonDraft(JSON.stringify(copy.data.inputs ?? {}, null, 2))
      toast.success(t('Duplicated node {id}', { id }))
    },
    [nodes, pushHistory, setNodes, t],
  )

  const deleteNodeById = useCallback(
    (nodeId: string) => {
      pushHistory()
      setNodes((ns) => ns.filter((n) => n.id !== nodeId))
      setEdges((es) => es.filter((e) => e.source !== nodeId && e.target !== nodeId))
      if (selectedNodeId === nodeId) setSelectedNodeId(null)
      setSelectedNodeIds((ids) => ids.filter((x) => x !== nodeId))
      toast.success(t('Deleted {count} item(s)', { count: 1 }))
    },
    [pushHistory, selectedNodeId, setEdges, setNodes, t],
  )

  const handleAutoLayout = useCallback(() => {
    if (nodes.length === 0) return
    pushHistory()
    const arranged = autoLayoutFlow(nodes, edges)
    setNodes(arranged)
    window.setTimeout(() => void rf.fitView({ padding: 0.16, duration: 240 }), 20)
    toast.success(t('DAG auto-arranged'))
  }, [edges, nodes, pushHistory, rf, setNodes, t])

  const deleteSelection = useCallback(() => {
    const nodeIds = new Set(effectiveSelectedNodeIds)
    if (selectedNodeId) nodeIds.add(selectedNodeId)
    const edgeIds = new Set(selectedEdgeIds)
    if (nodeIds.size === 0 && edgeIds.size === 0) return
    pushHistory()
    setNodes((ns) => ns.filter((n) => !nodeIds.has(n.id)))
    setEdges((es) =>
      es.filter(
        (e) => !edgeIds.has(e.id) && !nodeIds.has(e.source) && !nodeIds.has(e.target),
      ),
    )
    setSelectedNodeId(null)
    setSelectedNodeIds([])
    setSelectedEdgeIds([])
    const count = nodeIds.size + edgeIds.size
    toast.success(t('Deleted {count} item(s)', { count }))
  }, [
    effectiveSelectedNodeIds,
    pushHistory,
    selectedEdgeIds,
    selectedNodeId,
    setEdges,
    setNodes,
    t,
  ])

  const saveHandlerRef = useRef<() => void>(() => {})
  const debugHandlerRef = useRef<() => void>(() => {})

  // Studio keyboard shortcuts: Delete, Undo/Redo, Save, Debug, Copy/Paste/Duplicate, Space quick-add
  useEffect(() => {
    const onKeyDown = (event: KeyboardEvent) => {
      if (customOpen || groupOpen || deployOpen || newPipeOpen || versionsOpen || evalOpen) return
      const target = event.target as HTMLElement | null
      const inEditable = Boolean(
        target?.closest('input, textarea, select, [contenteditable="true"]'),
      )
      const mod = event.metaKey || event.ctrlKey
      const key = event.key.toLowerCase()

      if (mod && key === 's') {
        event.preventDefault()
        saveHandlerRef.current()
        return
      }
      if (mod && event.key === 'Enter') {
        event.preventDefault()
        debugHandlerRef.current()
        return
      }
      if (inEditable) return

      if (mod && key === 'z') {
        event.preventDefault()
        if (event.shiftKey) handleRedo()
        else handleUndo()
        return
      }
      if (mod && key === 'd' && selectedNodeId) {
        event.preventDefault()
        duplicateNodeById(selectedNodeId)
        return
      }
      if (mod && key === 'c' && selectedNodeId) {
        const node = nodes.find((n) => n.id === selectedNodeId)
        if (node) {
          clipboardNodeRef.current = node
          toast.message(t('Copied node'))
        }
        return
      }
      if (mod && key === 'v' && clipboardNodeRef.current) {
        event.preventDefault()
        const src = clipboardNodeRef.current
        pushHistory()
        const base = src.data.typeId.split('.').pop() ?? 'node'
        let n = 100 + nodes.length
        while (nodes.some((x) => x.id === `${base}_${n}`)) n += 1
        const id = `${base}_${n}`
        const copy: Node<FlowNodeData> = {
          ...src,
          id,
          position: { x: src.position.x + 52, y: src.position.y + 52 },
          selected: true,
          data: {
            ...src.data,
            inputs: { ...src.data.inputs },
            exposedPorts: src.data.exposedPorts ? [...src.data.exposedPorts] : [],
            debugUs: undefined,
            debugError: undefined,
          },
        }
        setNodes((ns) => [...ns.map((x) => ({ ...x, selected: false })), copy])
        setSelectedNodeId(id)
        setSelectedNodeIds([id])
        setSelectedEdgeIds([])
        clipboardNodeRef.current = copy
        return
      }
      if (event.code === 'Space' && !mod && !event.altKey && viewMode === 'canvas') {
        event.preventDefault()
        setQuickAddSignal((s) => s + 1)
        return
      }
      if (event.key !== 'Delete' && event.key !== 'Backspace') return
      if (mod || event.altKey) return
      if (selectedCount === 0) return
      event.preventDefault()
      deleteSelection()
    }
    window.addEventListener('keydown', onKeyDown)
    return () => window.removeEventListener('keydown', onKeyDown)
  }, [
    customOpen,
    deleteSelection,
    deployOpen,
    duplicateNodeById,
    evalOpen,
    groupOpen,
    handleRedo,
    handleUndo,
    newPipeOpen,
    nodes,
    pushHistory,
    selectedCount,
    selectedNodeId,
    setNodes,
    t,
    versionsOpen,
    viewMode,
  ])

  useEffect(() => {
    if (selectedNode) {
      setJsonDraft(JSON.stringify(selectedNode.data.inputs ?? {}, null, 2))
    }
  }, [selectedNodeId]) // eslint-disable-line react-hooks/exhaustive-deps

  const currentPipe = useMemo(
    () => pipelines.find((p) => p.id === selectedPipeId) ?? null,
    [pipelines, selectedPipeId],
  )

  const buildDag = useCallback((): DagSpec => {
    const positions: Record<string, { x: number; y: number }> = {}
    const exposedPorts: Record<string, string[]> = {}
    for (const n of nodes) {
      positions[n.id] = { x: Math.round(n.position.x), y: Math.round(n.position.y) }
      if (n.data.exposedPorts && n.data.exposedPorts.length > 0) {
        exposedPorts[n.id] = [...n.data.exposedPorts]
      }
    }
    return {
      id: selectedPipeId,
      name: currentPipe?.name ?? selectedPipeId,
      execution_mode: currentPipe?.dag.execution_mode ?? 'realtime_stream',
      executionProfile,
      queue_capacity: currentPipe?.dag.queue_capacity ?? 4,
      nodes: nodes.map((n) => {
        const connected = new Set(
          edges
            .filter((e) => e.target === n.id)
            .map((e) => e.targetHandle ?? 'frame'),
        )
        const literals: Record<string, unknown> = {}
        for (const [k, v] of Object.entries(n.data.inputs ?? {})) {
          if (!connected.has(k)) literals[k] = v
        }
        return { id: n.id, type: n.data.typeId, inputs: literals }
      }),
      edges: edges.map((e) => ({
        from: e.sourceHandle ? `${e.source}:${e.sourceHandle}` : e.source,
        to: e.targetHandle ? `${e.target}:${e.targetHandle}` : e.target,
      })),
      ...(Object.keys(groups).length > 0 ? { groups } : {}),
      ui: {
        positions,
        ...(Object.keys(exposedPorts).length > 0 ? { exposedPorts } : {}),
      },
    }
  }, [currentPipe, edges, executionProfile, groups, nodes, selectedPipeId])

  const findPort = useCallback(
    (nodeId: string | null | undefined, handleId: string | null | undefined, dir: PortDirection) => {
      if (!nodeId) return undefined
      const node = nodes.find((n) => n.id === nodeId)
      if (!node) return undefined
      const ports = dir === 'output' ? node.data.outputPorts : node.data.inputPorts
      return ports.find((p) => p.name === (handleId ?? 'frame')) ?? ports[0]
    },
    [nodes],
  )

  const isValidConnection = useCallback(
    (conn: Connection | Edge) => {
      const sourcePort = findPort(conn.source, conn.sourceHandle, 'output')
      const targetPort = findPort(conn.target, conn.targetHandle, 'input')
      if (!sourcePort || !targetPort) return false
      if (sourcePort.variadic && !targetPort.variadic) return false
      return typeCompatible(sourcePort.type, targetPort.type)
    },
    [findPort],
  )

  const onConnect = useCallback(
    (conn: Connection) => {
      const sourcePort = findPort(conn.source, conn.sourceHandle, 'output')
      const targetPort = findPort(conn.target, conn.targetHandle, 'input')
      if (!sourcePort || !targetPort) return
      if (!typeCompatible(sourcePort.type, targetPort.type)) {
        toast.error(t('Incompatible types: {source} cannot connect to {target}', { source: sourcePort.type, target: targetPort.type }))
        return
      }
      if (sourcePort.variadic && !targetPort.variadic) {
        toast.error(t('Variadic frame output can only connect to a variadic Frame input'))
        return
      }
      const targetHandle = conn.targetHandle ?? 'frame'
      const duplicate =
        !targetPort.variadic &&
        edges.some(
          (e) => e.target === conn.target && (e.targetHandle ?? 'frame') === targetHandle,
        )
      if (duplicate) {
        toast.error(t('Target input port already has a connection'))
        return
      }
      pushHistory()
      setEdges((eds) =>
        addEdge(
          {
            ...conn,
            type: 'deletable',
            animated: true,
            style: { stroke: portStyle(sourcePort.type).color },
          },
          eds,
        ),
      )
    },
    [edges, findPort, pushHistory, setEdges, t],
  )

  const addOperatorNodeAt = (
    op: OperatorDescriptor,
    position?: { x: number; y: number },
    autoConnectFrom?: { nodeId: string; handleId: string | null; portType: string },
  ) => {
    pushHistory()
    const { inputPorts, outputPorts } = portsForDescriptor(op)
    const defaultInputs: Record<string, unknown> = {}
    for (const p of inputPorts) {
      if (isEditableLiteral(p)) defaultInputs[p.name] = defaultLiteralValue(p)
    }
    const base = op.typeId.split('.').pop() ?? 'node'
    let n = 100 + nodes.length
    while (nodes.some((x) => x.id === `${base}_${n}`)) n += 1
    const id = `${base}_${n}`
    const newNode: Node<FlowNodeData> = {
      id,
      type: 'operator',
      position: position ?? { x: 160 + (nodes.length % 5) * 40, y: 100 + (nodes.length % 6) * 36 },
      data: {
        label: op.displayName,
        typeId: op.typeId,
        runtime: op.runtime,
        category: op.category,
        description: op.description,
        spatialEffect: op.spatialEffect,
        packId: op.packId,
        packName: op.packName,
        packVersion: op.packVersion,
        task: op.task,
        exposedPorts: [],
        inputPorts,
        outputPorts,
        inputs: defaultInputs,
      },
    }
    setNodes((ns) => [
      ...ns.map((node) => (node.selected ? { ...node, selected: false } : node)),
      { ...newNode, selected: true },
    ])
    if (autoConnectFrom) {
      const targetPort = inputPorts.find((p) => typeCompatible(autoConnectFrom.portType, p.type))
      if (targetPort) {
        setEdges((eds) =>
          addEdge(
            {
              source: autoConnectFrom.nodeId,
              sourceHandle: autoConnectFrom.handleId ?? 'frame',
              target: id,
              targetHandle: targetPort.name,
              type: 'deletable',
              animated: true,
              style: { stroke: portStyle(autoConnectFrom.portType).color },
            },
            eds,
          ),
        )
      }
    }
    setSelectedNodeId(id)
    setSelectedNodeIds([id])
    setSelectedEdgeIds([])
    setJsonDraft(JSON.stringify(defaultInputs, null, 2))
  }

  const addOperatorNode = (op: OperatorDescriptor) => addOperatorNodeAt(op)

  const toggleExposedPort = (portName: string) => {
    if (!selectedNodeId) return
    setNodes((ns) =>
      ns.map((n) => {
        if (n.id !== selectedNodeId) return n
        const current = n.data.exposedPorts ?? []
        const next = current.includes(portName)
          ? current.filter((p) => p !== portName)
          : [...current, portName]
        return { ...n, data: { ...n.data, exposedPorts: next } }
      }),
    )
  }



  const updateSelectedInput = (key: string, val: unknown) => {
    if (!selectedNodeId) return
    setNodes((ns) =>
      ns.map((n) => {
        if (n.id !== selectedNodeId) return n
        const nextInputs = { ...n.data.inputs, [key]: val }
        setJsonDraft(JSON.stringify(nextInputs, null, 2))
        return { ...n, data: { ...n.data, inputs: nextInputs } }
      }),
    )
  }

  const applyJsonDraft = () => {
    if (!selectedNodeId) return
    try {
      const parsed = JSON.parse(jsonDraft) as Record<string, unknown>
      setNodes((ns) =>
        ns.map((n) =>
          n.id === selectedNodeId ? { ...n, data: { ...n.data, inputs: parsed } } : n,
        ),
      )
      toast.success(t('Node JSON configuration applied'))
    } catch {
      toast.error(t('Invalid JSON'))
    }
  }

  const openGroupDialog = () => {
    if (selectedNodeIds.length === 0) {
      toast.error(t('Select at least one node on the canvas (hold Shift for multi-select)'))
      return
    }
    let n = 1
    while (groups[`group_${n}`]) n += 1
    setGroupKey(`group_${n}`)
    setGroupName(t('Node Group {n}', { n }))
    setGroupOpen(true)
  }


  const createNodeGroup = () => {
    const key = groupKey.trim()
    if (!/^[A-Za-z0-9_.-]+$/.test(key)) {
      toast.error(t('Node group key may only contain letters, digits, underscores, dots and hyphens'))
      return
    }
    if (groups[key]) {
      toast.error(t('Node group key already exists: {key}', { key }))
      return
    }
    const selectedSet = new Set(selectedNodeIds)
    if (!nodes.some((n) => selectedSet.has(n.id))) {
      toast.error(t('No nodes selected'))
      return
    }
    const res = computeCreateNodeGroup({ key, groupName, nodes, edges, selectedNodeIds })
    setGroups((g) => ({ ...g, [res.key]: res.def }))
    setNodes(res.nextNodes)
    setEdges(res.nextEdges)
    setSelectedNodeId(res.groupNodeId)
    setSelectedNodeIds([res.groupNodeId])
    setGroupOpen(false)
    setJsonDraft(JSON.stringify(res.defaultInputs, null, 2))
    toast.success(
      t('Created node group {name} ({count} internal nodes)', {
        name: res.def.name ?? res.key,
        count: res.internalNodeCount,
      }),
    )
  }

  const ungroupSelected = () => {
    if (!selectedNodeId) return
    const groupNode = nodes.find((n) => n.id === selectedNodeId)
    if (!groupNode || !groupNode.data.typeId.startsWith('group.')) {
      toast.error(t('Select a node group node'))
      return
    }
    const key = groupNode.data.typeId.slice(6)
    const def = groups[key]
    if (!def) {
      toast.error(t('Node group definition not found: {key}', { key }))
      return
    }
    const res = computeUngroupNode({ groupNode, key, def, nodes, edges, groups, opsMap })
    setNodes(res.nextNodes)
    setEdges(res.nextEdges)
    setSelectedNodeId(res.firstNewNodeId)
    setSelectedNodeIds([])
    toast.success(t('Expanded node group {name}', { name: res.def.name ?? res.key }))
  }

  const customTemplate = (name: string) =>
    `"""FrameDAG custom Python operator."""\nfrom framedag_sdk import FrameView, operator, with_image\n\n@operator("${name || 'my_operator'}")\ndef ${name || 'my_operator'}(frame: FrameView, config):\n    img = frame.array\n    ann = dict(frame.annotations)\n    ann["custom"] = {"operator": "${name || 'my_operator'}"}\n    return with_image(ann, img, "BGR8")\n`

  const startNewCustomOperator = () => {
    let idx = customOperators.length + 1
    let id = `my_operator_${idx}`
    while (customOperators.some((o) => o.id === id)) idx += 1
    if (customOperators.some((o) => o.id === id)) id = `my_operator_${idx}`
    setCustomId(id)
    setCustomName(id)
    setCustomDescription('')
    setCustomSource(customTemplate(id))
  }

  const openCustomDialog = () => {
    if (customOperators.length > 0 && !customId) {
      const first = customOperators[0]
      setCustomId(first.id)
      setCustomName(first.name)
      setCustomDescription(first.description)
      setCustomSource(first.source)
    } else if (customOperators.length === 0 && !customId) {
      startNewCustomOperator()
    }
    setCustomOpen(true)
  }

  const selectCustomOperator = (op: CustomOperatorInfo) => {
    setCustomId(op.id)
    setCustomName(op.name)
    setCustomDescription(op.description)
    setCustomSource(op.source)
  }

  const handleSaveCustomOperator = async () => {
    const id = customId.trim()
    if (!/^[A-Za-z_][A-Za-z0-9_.-]{0,63}$/.test(id)) {
      toast.error(t('Operator name must start with a letter/underscore and contain only letters, digits, underscores, dots and hyphens'))
      return
    }
    if (!customSource.trim()) {
      toast.error(t('Please enter operator code'))
      return
    }
    try {
      const saved = await saveCustomOperator({
        id,
        name: customName.trim() || id,
        description: customDescription.trim(),
        source: customSource,
      })
      setCustomOperators((ops) => {
        const rest = ops.filter((o) => o.id !== saved.id)
        return [saved, ...rest].sort((a, b) => b.updatedAt - a.updatedAt)
      })
      toast.success(t('Saved custom operator {id}', { id: saved.id }))
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to save custom operator'))
    }
  }

  const handleDeleteCustomOperator = async () => {
    if (!customId) return
    if (!customOperators.some((o) => o.id === customId)) {
      toast.error(t('Save the custom operator first'))
      return
    }
    try {
      await deleteCustomOperator(customId)
      const rest = customOperators.filter((o) => o.id !== customId)
      setCustomOperators(rest)
      if (rest.length > 0) selectCustomOperator(rest[0])
      else startNewCustomOperator()
      toast.success(t('Deleted custom operator'))
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Delete failed'))
    }
  }

  const insertCustomOperatorNode = () => {
    const id = customId.trim()
    if (!customOperators.some((o) => o.id === id)) {
      toast.error(t('Save the custom operator before inserting a node'))
      return
    }
    const desc = opsMap.get('python.custom_op')
    if (!desc) {
      toast.error(t('Worker does not provide the python.custom_op node yet'))
      return
    }
    const { inputPorts, outputPorts } = portsForDescriptor(desc)
    const defaultInputs: Record<string, unknown> = {}
    for (const p of inputPorts) {
      if (isEditableLiteral(p)) defaultInputs[p.name] = defaultLiteralValue(p)
    }
    defaultInputs.operator = id
    defaultInputs.params = {}
    defaultInputs.timeout_ms = 1500
    let n = 1
    while (nodes.some((x) => x.id === `custom_${id}_${n}`)) n += 1
    const nodeId = `custom_${id}_${n}`
    const newNode: Node<FlowNodeData> = {
      id: nodeId,
      type: 'operator',
      position: { x: 200 + (nodes.length % 5) * 40, y: 120 + (nodes.length % 6) * 36 },
      data: {
        label: customName.trim() || id,
        typeId: 'python.custom_op',
        runtime: desc.runtime,
        category: desc.category,
        description: desc.description,
        spatialEffect: desc.spatialEffect,
        inputPorts,
        outputPorts,
        inputs: defaultInputs,
      },
    }
    setNodes((ns) => [...ns, newNode])
    setSelectedNodeId(nodeId)
    setSelectedNodeIds([nodeId])
    setJsonDraft(JSON.stringify(defaultInputs, null, 2))
    setCustomOpen(false)
    toast.success(t('Inserted custom node {id}', { id }))
  }

  const handleSave = async (note = 'Saved from Studio') => {
    if (!currentPipe) return
    setBusy(true)
    try {
      const updated = await updatePipeline(currentPipe.id, {
        name: currentPipe.name,
        description: currentPipe.description,
        dag: buildDag(),
        note,
      })
      setPipelines((ps) => ps.map((p) => (p.id === updated.id ? updated : p)))
      setSavedSnapshot(serializeGraph(nodes, edges, executionProfile))
      toast.success(t('Saved v{version}', { version: updated.version }))
      if (versionsOpen) {
        setVersions(await fetchPipelineVersions(updated.id))
      }
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Save failed'))
    } finally {
      setBusy(false)
    }
  }

  const doSwitchPipeline = (id: string) => {
    setSelectedPipeId(id)
    onSelectPipelineUrl?.(id)
    const p = pipelines.find((x) => x.id === id)
    if (p) loadPipelineIntoCanvas(p, operators)
  }

  const requestSwitchPipeline = (id: string) => {
    if (id === selectedPipeId) return
    if (isDirty) {
      setPendingSwitchPipeId(id)
      return
    }
    doSwitchPipeline(id)
  }

  const openNewPipelineDialog = (mode: 'new' | 'clone') => {
    setNewPipeMode(mode)
    setNewPipeName(
      mode === 'clone' && currentPipe
        ? `${currentPipe.name} (${t('Copy')})`
        : t('New Pipeline'),
    )
    setNewPipeOpen(true)
  }

  const handleCreateOrClonePipeline = async () => {
    const trimmed = newPipeName.trim()
    if (!trimmed) {
      toast.error(t('Enter a pipeline name'))
      return
    }
    setBusy(true)
    try {
      const slug = `pipe_${Date.now().toString(36)}`
      const baseDag: DagSpec =
        newPipeMode === 'clone' && currentPipe
          ? { ...buildDag(), id: slug, name: trimmed }
          : {
              id: slug,
              name: trimmed,
              execution_mode: 'realtime_stream',
              executionProfile,
              queue_capacity: 4,
              nodes: [],
              edges: [],
              ui: { positions: {} },
            }
      const created = await createPipeline({
        id: slug,
        name: trimmed,
        description: newPipeMode === 'clone' ? currentPipe?.description ?? '' : '',
        dag: baseDag,
      })
      setPipelines((prev) => [created, ...prev])
      setSelectedPipeId(created.id)
      loadPipelineIntoCanvas(created, operators)
      onSelectPipelineUrl?.(created.id)
      setNewPipeOpen(false)
      toast.success(
        newPipeMode === 'clone'
          ? t('Cloned pipeline {name}', { name: created.name })
          : t('Created pipeline {name}', { name: created.name }),
      )
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to create pipeline'))
    } finally {
      setBusy(false)
    }
  }

  const handleDeleteCurrentPipeline = async () => {
    if (!currentPipe || pipelines.length <= 1) return
    setBusy(true)
    try {
      await deletePipeline(currentPipe.id)
      const rest = pipelines.filter((p) => p.id !== currentPipe.id)
      setPipelines(rest)
      setDeletePipeConfirmOpen(false)
      if (rest[0]) {
        setSelectedPipeId(rest[0].id)
        loadPipelineIntoCanvas(rest[0], operators)
        onSelectPipelineUrl?.(rest[0].id)
      }
      toast.success(t('Deleted pipeline {name}', { name: currentPipe.name }))
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to delete pipeline'))
    } finally {
      setBusy(false)
    }
  }

  const openVersionsDialog = async () => {
    if (!currentPipe) return
    setVersionsOpen(true)
    setVersionsBusy(true)
    setVersionNote('')
    try {
      setVersions(await fetchPipelineVersions(currentPipe.id))
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to load pipeline versions'))
    } finally {
      setVersionsBusy(false)
    }
  }

  const handleRestoreVersion = (ver: PipelineVersionInfo) => {
    if (!currentPipe) return
    loadPipelineIntoCanvas(
      { ...currentPipe, version: ver.version, dag: ver.dag },
      operators,
    )
    setVersionsOpen(false)
    toast.success(t('Loaded version v{version}; save to publish a new version', { version: ver.version }))
  }

  const handleAddFailedSamples = async () => {
    if (!evalResult || !evalResult.datasetId) return
    const failed = (evalResult.samples ?? []).filter((s) => !s.correct)
    const sampleIds = failed.map((s) => String(s.sampleId ?? '')).filter(Boolean)
    if (sampleIds.length === 0) return
    setEvalBusy(true)
    try {
      const versions = await fetchDatasetVersions(evalResult.datasetId)
      const draft = versions.find((v) => v.status === 'draft')
      let versionId = draft?.id
      if (!versionId) {
        const latest = versions[0]
        const created = await createDatasetVersion(evalResult.datasetId, {
          copyFromVersionId: latest?.id,
          note: t('Evaluation failed samples'),
          source: 'evaluation',
        })
        versionId = created.id
      }
      const res = await importEventsToDatasetVersion(evalResult.datasetId, versionId, {
        evaluationId: evalResult.id,
        sampleIds,
      })
      toast.success(
        t('Added {count} failed samples to dataset draft v{version}', {
          count: res.imported,
          version: res.version.version,
        }),
      )
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to add failed samples'))
    } finally {
      setEvalBusy(false)
    }
  }

  const openEvalDialog = async () => {
    if (!currentPipe) return
    setEvalOpen(true)
    setEvalResult(null)
    setEvalHistory([])
    try {
      const ds = await fetchDatasets()
      setEvalDatasets(ds)
      const first = ds[0]
      setEvalDatasetId(first?.id ?? '')
      if (first) {
        const vs = await fetchDatasetVersions(first.id)
        setEvalVersions(vs)
        const frozen = vs.filter((v) => v.status === 'frozen')
        setEvalVersionId(frozen[0]?.id ?? '')
      } else {
        setEvalVersions([])
        setEvalVersionId('')
      }
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to load datasets'))
    }
  }

  const handleRunEvaluation = async () => {
    if (!currentPipe || !evalDatasetId || !evalVersionId) {
      toast.error(t('Select a dataset version first'))
      return
    }
    setEvalBusy(true)
    setEvalResult(null)
    setEvalHistory([])
    try {
      let ev = await createEvaluation({
        pipelineId: currentPipe.id,
        datasetId: evalDatasetId,
        datasetVersionId: evalVersionId,
      })
      setEvalResult(ev)
      const deadline = Date.now() + 120000
      while (ev.status === 'queued' || ev.status === 'running') {
        if (Date.now() > deadline) throw new Error(t('Evaluation timed out'))
        await new Promise((resolve) => setTimeout(resolve, 800))
        ev = await fetchEvaluation(ev.id)
        setEvalResult(ev)
      }
      setEvalHistory((prev) => [ev, ...prev].slice(0, 5))
      if (ev.status === 'succeeded') toast.success(t('Evaluation completed'))
      else if (ev.status === 'cancelled') toast.message(t('Evaluation cancelled'))
      else toast.error(ev.error || t('Evaluation failed'))
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Evaluation failed'))
    } finally {
      setEvalBusy(false)
    }
  }

  const handleSwitchViewMode = (mode: 'canvas' | 'yaml') => {
    if (mode === 'yaml') {
      setYamlDraft(dagSpecToYaml(buildDag(), { name: currentPipe?.name, executionProfile }))
      setYamlError('')
    }
    setViewMode(mode)
  }

  const handleApplyYaml = () => {
    const parsed = yamlToDagSpec(yamlDraft)
    if (parsed.error || !parsed.dag) {
      setYamlError(parsed.error || t('Invalid pipeline YAML'))
      return
    }
    const nextGroups = parsed.dag.groups ?? {}
    setGroups(nextGroups)
    if (parsed.executionProfile) {
      setExecutionProfile(parsed.executionProfile)
    }
    const map = dagOpsMap(operators, nextGroups)
    const f = dagToFlow(parsed.dag, map)
    setNodes(f.nodes)
    setEdges(f.edges)
    setSelectedNodeId(f.nodes[0]?.id ?? null)
    setYamlError('')
    setViewMode('canvas')
    toast.success(t('YAML applied to canvas'))
  }

  const handleCopyYaml = async () => {
    const content = viewMode === 'yaml' ? yamlDraft : dagSpecToYaml(buildDag(), { name: currentPipe?.name, executionProfile })
    try {
      await navigator.clipboard.writeText(content)
      toast.success(t('YAML copied'))
    } catch {
      toast.error(t('Failed to copy YAML'))
    }
  }

  const handleDownloadYaml = () => {
    const content = viewMode === 'yaml' ? yamlDraft : dagSpecToYaml(buildDag(), { name: currentPipe?.name, executionProfile })
    const blob = new Blob([content], { type: 'application/x-yaml;charset=utf-8' })
    const url = URL.createObjectURL(blob)
    const a = document.createElement('a')
    a.href = url
    a.download = `${selectedPipeId || 'pipeline'}.pipeline.yaml`
    a.click()
    URL.revokeObjectURL(url)
  }

  const handleDebugFrame = async () => {
    if (!selectedPipeId) return
    setBusy(true)
    try {
      const res = await debugPipelineFrame(
        selectedPipeId,
        buildDag(),
        customImageB64,
        executionProfile,
      )
      setDebugRes(res)
      setDebugOpen(true)
      setActiveDebugNode(res.nodes[res.nodes.length - 1] ?? null)
      setActiveDebugPort(null)
      const timingMap = new Map(res.nodes.map((n) => [n.nodeId, n]))
      setNodes((ns) =>
        ns.map((n) => {
          const d = timingMap.get(n.id)
          return {
            ...n,
            data: { ...n.data, debugUs: d?.durationUs, debugError: d?.error || undefined },
          }
        }),
      )
      toast.success(t('Single-frame debug complete ({ms} ms)', { ms: (res.totalDurationUs / 1000).toFixed(2) }))
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Debug failed'))
    } finally {
      setBusy(false)
    }
  }

  const openDeployDialog = () => {
    if (!currentPipe) return
    setDeployName(t('{name} Instance', { name: currentPipe.name }))
    setDeployOpen(true)
  }

  const handleDeploy = async () => {
    if (!currentPipe) return
    setBusy(true)
    try {
      const dep = await createDeployment({
        pipelineId: currentPipe.id,
        name: deployName.trim() || t('{name} Instance', { name: currentPipe.name }),
        streamId: deployStreamId === '__builtin__' ? undefined : deployStreamId,
        policyId: deployPolicyId === '__none__' ? undefined : deployPolicyId,
        executionProfile,
        autoStart: true,
      })
      toast.success(t('Deployed and started: {name}', { name: dep.name }))
      setDeployOpen(false)
      onDeployed(dep.id)
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Deployment failed'))
    } finally {
      setBusy(false)
    }
  }

  const handleUploadImage = (file: File | null) => {
    if (!file) return
    const reader = new FileReader()
    reader.onload = () => {
      const res = String(reader.result ?? '')
      const b64 = res.includes(',') ? res.split(',')[1] : res
      setCustomImageB64(b64)
      toast.success(t('Test frame loaded: {name}', { name: file.name }))
    }
    reader.readAsDataURL(file)
  }

  const selectedConnectedInputs = useMemo(() => {
    if (!selectedNodeId) return new Set<string>()
    return new Set(
      edges
        .filter((e) => e.target === selectedNodeId)
        .map((e) => e.targetHandle ?? 'frame'),
    )
  }, [edges, selectedNodeId])

  const { packOperatorGroups, coreOperatorGroups, lowLevelOperatorGroups } = useMemo(() => {
    const q = paletteSearch.trim().toLowerCase()
    const filtered = allOperators.filter((op) => {
      if (!q) return true
      return (
        t(op.displayName).toLowerCase().includes(q) ||
        op.typeId.toLowerCase().includes(q) ||
        t(op.description).toLowerCase().includes(q) ||
        (op.packName ?? '').toLowerCase().includes(q) ||
        (op.packId ?? '').toLowerCase().includes(q) ||
        (op.task ?? '').toLowerCase().includes(q)
      )
    })
    const packMap = new Map<string, { label: string; version: string; ops: OperatorDescriptor[] }>()
    const coreMap = new Map<string, OperatorDescriptor[]>()
    const lowMap = new Map<string, OperatorDescriptor[]>()
    for (const op of filtered) {
      if (op.packId) {
        const cur = packMap.get(op.packId) ?? {
          label: op.packName || op.packId,
          version: op.packVersion || '',
          ops: [],
        }
        cur.ops.push(op)
        packMap.set(op.packId, cur)
        continue
      }
      const cat = op.category || 'other'
      const target = LOW_LEVEL_CATEGORIES.has(cat) ? lowMap : coreMap
      const list = target.get(cat) ?? []
      list.push(op)
      target.set(cat, list)
    }
    const orderMap = (mp: Map<string, OperatorDescriptor[]>) => {
      const ordered: Array<[string, OperatorDescriptor[]]> = []
      for (const cat of CATEGORY_ORDER) {
        if (mp.has(cat)) ordered.push([cat, mp.get(cat)!])
      }
      for (const [cat, list] of mp) {
        if (!CATEGORY_ORDER.includes(cat)) ordered.push([cat, list])
      }
      return ordered
    }
    return {
      packOperatorGroups: Array.from(packMap.entries()),
      coreOperatorGroups: orderMap(coreMap),
      lowLevelOperatorGroups: orderMap(lowMap),
    }
  }, [allOperators, paletteSearch, t])

  const activeDebugPortData = useMemo(() => {
    if (!activeDebugNode || !activeDebugPort) return null
    return activeDebugNode.ports?.find((p) => p.port === activeDebugPort) ?? null
  }, [activeDebugNode, activeDebugPort])

  saveHandlerRef.current = () => {
    if (!busy && selectedPipeId) void handleSave()
  }
  debugHandlerRef.current = () => {
    if (!busy && selectedPipeId) void handleDebugFrame()
  }

  const debugContextValue = useMemo(
    () => ({
      totalDebugUs: debugRes?.totalDurationUs ?? 0,
      onDuplicateNode: duplicateNodeById,
      onDeleteNode: deleteNodeById,
    }),
    [debugRes?.totalDurationUs, deleteNodeById, duplicateNodeById],
  )

  const handleToggleZenMode = () => {
    setZenMode((prev) => {
      const next = !prev
      setPaletteOpen(!next)
      setInspectorOpen(!next)
      return next
    })
  }

  const handleFocusCanvasNode = (nodeId: string) => {
    const target = nodes.find((n) => n.id === nodeId)
    if (!target) return
    setNodes((ns) => ns.map((n) => ({ ...n, selected: n.id === nodeId })))
    setSelectedNodeId(nodeId)
    setSelectedNodeIds([nodeId])
    setSelectedEdgeIds([])
    void rf.setCenter(target.position.x + 120, target.position.y + 80, {
      zoom: Math.max(rf.getZoom(), 0.85),
      duration: 240,
    })
  }

  return (
    <div className="flex h-[calc(100vh-28px)] min-h-[620px] flex-col gap-2.5">
      <StudioToolbarActions
        pipelines={pipelines}
        selectedPipeId={selectedPipeId}
        onSelectPipeline={requestSwitchPipeline}
        onNewPipeline={() => openNewPipelineDialog('new')}
        onClonePipeline={() => openNewPipelineDialog('clone')}
        onDeletePipeline={() => setDeletePipeConfirmOpen(true)}
        isDirty={isDirty}
        executionProfile={executionProfile}
        onExecutionProfileChange={setExecutionProfile}
        customImageB64={customImageB64}
        onUploadImage={handleUploadImage}
        onOpenCustomDialog={openCustomDialog}
        selectedNodeCount={selectedNodeIds.length}
        onOpenGroupDialog={openGroupDialog}
        onOpenVersionsDialog={() => void openVersionsDialog()}
        onOpenEvalDialog={() => void openEvalDialog()}
        paletteOpen={paletteOpen}
        onTogglePalette={() => setPaletteOpen((v) => !v)}
        inspectorOpen={inspectorOpen}
        onToggleInspector={() => setInspectorOpen((v) => !v)}
        busy={busy}
        onDebugFrame={() => void handleDebugFrame()}
        onSave={() => void handleSave()}
        onOpenDeployDialog={openDeployDialog}
      />

      <div className="flex min-h-0 flex-1 flex-col gap-2.5 lg:flex-row">
        {paletteOpen && (
          <OperatorPalettePanel
            className="max-h-[260px] shrink-0 lg:max-h-none lg:w-[248px]"
            allOperatorsCount={allOperators.length}
            paletteSearch={paletteSearch}
            onPaletteSearchChange={setPaletteSearch}
            packOperatorGroups={packOperatorGroups}
            coreOperatorGroups={coreOperatorGroups}
            lowLevelOperatorGroups={lowLevelOperatorGroups}
            showLowLevelPalette={showLowLevelPalette}
            onToggleLowLevelPalette={() => setShowLowLevelPalette((v) => !v)}
            onAddOperator={addOperatorNode}
          />
        )}

        <StudioCanvasCard
          viewMode={viewMode}
          onSwitchViewMode={handleSwitchViewMode}
          nodes={nodes}
          edges={edges}
          allOperators={allOperators}
          selectedCount={selectedCount}
          deleteActionLabel={deleteActionLabel}
          onDeleteSelection={deleteSelection}
          yamlDraft={yamlDraft}
          onYamlDraftChange={setYamlDraft}
          yamlError={yamlError}
          onCopyYaml={() => void handleCopyYaml()}
          onDownloadYaml={handleDownloadYaml}
          onApplyYaml={handleApplyYaml}
          modelsMap={modelsMap}
          debugContextValue={debugContextValue}
          onNodesChange={onNodesChange}
          onEdgesChange={onEdgesChange}
          onConnect={onConnect}
          isValidConnection={isValidConnection}
          onSelectionChange={handleSelectionChange}
          onNodeClick={(nodeId) => {
            setSelectedNodeId(nodeId)
            setSelectedEdgeIds([])
          }}
          onEdgeClick={(edgeId) => {
            setSelectedNodeId(null)
            setSelectedNodeIds([])
            setSelectedEdgeIds([edgeId])
          }}
          onPaneClick={() => {
            setSelectedNodeId(null)
            setSelectedNodeIds([])
            setSelectedEdgeIds([])
          }}
          onAddOperatorAt={addOperatorNodeAt}
          canUndo={past.length > 0}
          canRedo={future.length > 0}
          onUndo={handleUndo}
          onRedo={handleRedo}
          onAutoLayout={handleAutoLayout}
          zenMode={zenMode}
          onToggleZenMode={handleToggleZenMode}
          quickAddSignal={quickAddSignal}
        />

        {inspectorOpen && (
          <NodeInspectorPanel
            className="max-h-[260px] shrink-0 lg:max-h-none lg:w-[280px]"
            nodes={nodes}
            selectedNode={selectedNode}
            selectedEdge={selectedEdge}
            selectedConnectedInputs={selectedConnectedInputs}
            models={models}
            jsonDraft={jsonDraft}
            onJsonDraftChange={setJsonDraft}
            onApplyJsonDraft={applyJsonDraft}
            showAdvancedParams={showAdvancedParams}
            onToggleAdvancedParams={() => setShowAdvancedParams((v) => !v)}
            showRawJson={showRawJson}
            onToggleRawJson={() => setShowRawJson((v) => !v)}
            deleteActionLabel={deleteActionLabel}
            onDeleteSelection={deleteSelection}
            onUngroupSelected={ungroupSelected}
            onUpdateInput={updateSelectedInput}
            onToggleExposedPort={toggleExposedPort}
          />
        )}
      </div>

      <StepDebugPanel
        debugRes={debugRes}
        activeDebugNode={activeDebugNode}
        onSelectDebugNode={setActiveDebugNode}
        onFocusCanvasNode={handleFocusCanvasNode}
        activeDebugPort={activeDebugPort}
        onSelectDebugPort={setActiveDebugPort}
        activeDebugPortData={activeDebugPortData ?? null}
        customImageB64={customImageB64}
        evalDatasets={evalDatasets}
        selectedPipeId={selectedPipeId}
        feedbackDatasetId={feedbackDatasetId}
        onFeedbackDatasetChange={setFeedbackDatasetId}
        sendingFeedback={sendingFeedback}
        onSendingFeedbackChange={setSendingFeedback}
        open={debugOpen}
        onToggleOpen={() => setDebugOpen((v) => !v)}
      />

      <PipelineEvalAndVersionsDialogs
        currentPipe={currentPipe}
        busy={busy}
        versionsOpen={versionsOpen}
        onVersionsOpenChange={setVersionsOpen}
        versionNote={versionNote}
        onVersionNoteChange={setVersionNote}
        versionsBusy={versionsBusy}
        versions={versions}
        onSaveVersion={handleSave}
        onRestoreVersion={handleRestoreVersion}
        evalOpen={evalOpen}
        onEvalOpenChange={setEvalOpen}
        evalDatasets={evalDatasets}
        evalDatasetId={evalDatasetId}
        onEvalDatasetIdChange={setEvalDatasetId}
        evalVersions={evalVersions}
        onEvalVersionsChange={setEvalVersions}
        evalVersionId={evalVersionId}
        onEvalVersionIdChange={setEvalVersionId}
        evalBusy={evalBusy}
        evalResult={evalResult}
        evalHistory={evalHistory}
        onRunEvaluation={handleRunEvaluation}
        onAddFailedSamples={handleAddFailedSamples}
      />

      <StudioToolDialogs
        currentPipe={currentPipe}
        busy={busy}
        customOpen={customOpen}
        onCustomOpenChange={setCustomOpen}
        customOperators={customOperators}
        customId={customId}
        onCustomIdChange={setCustomId}
        customName={customName}
        onCustomNameChange={setCustomName}
        customDescription={customDescription}
        onCustomDescriptionChange={setCustomDescription}
        customSource={customSource}
        onCustomSourceChange={setCustomSource}
        onStartNewCustomOperator={startNewCustomOperator}
        onSelectCustomOperator={selectCustomOperator}
        onDeleteCustomOperator={handleDeleteCustomOperator}
        onSaveCustomOperator={handleSaveCustomOperator}
        onInsertCustomOperatorNode={insertCustomOperatorNode}
        groupOpen={groupOpen}
        onGroupOpenChange={setGroupOpen}
        selectedNodeCount={selectedNodeIds.length}
        groupKey={groupKey}
        onGroupKeyChange={setGroupKey}
        groupName={groupName}
        onGroupNameChange={setGroupName}
        onCreateNodeGroup={createNodeGroup}
        deployOpen={deployOpen}
        onDeployOpenChange={setDeployOpen}
        deployName={deployName}
        onDeployNameChange={setDeployName}
        deployStreamId={deployStreamId}
        onDeployStreamIdChange={setDeployStreamId}
        deployPolicyId={deployPolicyId}
        onDeployPolicyIdChange={setDeployPolicyId}
        streams={streams}
        policies={policies}
        executionProfile={executionProfile}
        onExecutionProfileChange={setExecutionProfile}
        onDeploy={handleDeploy}
      />

      <Dialog open={newPipeOpen} onOpenChange={setNewPipeOpen}>
        <DialogContent className="max-w-md">
          <DialogHeader>
            <DialogTitle>
              {newPipeMode === 'clone' ? t('Clone Pipeline') : t('New Pipeline')}
            </DialogTitle>
            <DialogDescription>
              {newPipeMode === 'clone'
                ? t('Create a copy of the current pipeline DAG under a new name.')
                : t('Start a blank DAG pipeline ready for drag-and-drop editing.')}
            </DialogDescription>
          </DialogHeader>
          <form
            onSubmit={(e) => {
              e.preventDefault()
              void handleCreateOrClonePipeline()
            }}
            className="space-y-4"
          >
            <div className="space-y-1.5">
              <Label>{t('Pipeline Name')}</Label>
              <Input
                autoFocus
                value={newPipeName}
                onChange={(e) => setNewPipeName(e.target.value)}
                placeholder={t('e.g. Safety Helmet Detection')}
              />
            </div>
            <DialogFooter>
              <Button type="button" variant="outline" size="sm" onClick={() => setNewPipeOpen(false)}>
                {t('Cancel')}
              </Button>
              <Button type="submit" size="sm" disabled={busy}>
                {newPipeMode === 'clone' ? t('Clone Pipeline') : t('Create Pipeline')}
              </Button>
            </DialogFooter>
          </form>
        </DialogContent>
      </Dialog>

      <ConfirmDialog
        open={deletePipeConfirmOpen}
        onOpenChange={setDeletePipeConfirmOpen}
        title={t('Delete pipeline "{name}"?', { name: currentPipe?.name ?? '' })}
        description={t('This removes the pipeline definition. Existing deployments should be stopped first.')}
        confirmLabel={t('Delete')}
        destructive
        busy={busy}
        onConfirm={handleDeleteCurrentPipeline}
      />

      <ConfirmDialog
        open={Boolean(pendingSwitchPipeId)}
        onOpenChange={(open) => { if (!open) setPendingSwitchPipeId(null) }}
        title={t('Discard unsaved changes?')}
        description={t('The current pipeline has unsaved edits. Switching pipelines will discard them.')}
        confirmLabel={t('Discard & Switch')}
        destructive
        onConfirm={() => {
          const nextId = pendingSwitchPipeId
          setPendingSwitchPipeId(null)
          if (nextId) doSwitchPipeline(nextId)
        }}
      />
    </div>
  )
}
