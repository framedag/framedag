// Copyright (C) <2026> FrameDAG Platform
//
// SPDX-License-Identifier: Apache-2.0

import { useEffect, useMemo, useRef, useState } from 'react'
import {
  Box,
  CalendarClock,
  Cuboid,
  Film,
  GitBranch,
  GraduationCap,
  HardDrive,
  Keyboard,
  Languages,
  LayoutDashboard,
  Moon,
  Package,
  PanelLeft,
  Radio,
  Search,
  Settings,
  Sun,
  TriangleAlert,
  Video,
} from 'lucide-react'
import { Dialog, DialogContent, DialogHeader, DialogTitle } from '@/components/ui/dialog'
import { useI18n } from '@/i18n/I18nContext'
import { fetchDeployments, fetchPipelines } from '@/lib/api'
import type { AppRoute } from '@/lib/router'
import type { DeploymentInfo, PipelineInfo } from '@/lib/types'

interface CommandItem {
  id: string
  group: string
  label: string
  hint?: string
  icon: React.ComponentType<{ className?: string }>
  keywords?: string
  action: () => void
}

interface CommandPaletteProps {
  open: boolean
  onOpenChange: (open: boolean) => void
  dark: boolean
  onNavigate: (route: AppRoute) => void
  onToggleTheme: () => void
  onToggleSidebar: () => void
  onOpenShortcuts: () => void
}

export function CommandPalette({
  open,
  onOpenChange,
  dark,
  onNavigate,
  onToggleTheme,
  onToggleSidebar,
  onOpenShortcuts,
}: CommandPaletteProps) {
  const { t, locale, setLocale } = useI18n()
  const [query, setQuery] = useState('')
  const [selectedIndex, setSelectedIndex] = useState(0)
  const [pipelines, setPipelines] = useState<PipelineInfo[]>([])
  const [deployments, setDeployments] = useState<DeploymentInfo[]>([])
  const inputRef = useRef<HTMLInputElement | null>(null)

  useEffect(() => {
    if (!open) return
    setQuery('')
    setSelectedIndex(0)
    const timer = window.setTimeout(() => inputRef.current?.focus(), 20)
    void Promise.all([
      fetchPipelines().catch(() => [] as PipelineInfo[]),
      fetchDeployments().catch(() => [] as DeploymentInfo[]),
    ]).then(([pipes, deps]) => {
      setPipelines(pipes)
      setDeployments(deps)
    })
    return () => window.clearTimeout(timer)
  }, [open])

  const items = useMemo<CommandItem[]>(() => {
    const closeAnd = (fn: () => void) => () => {
      onOpenChange(false)
      fn()
    }

    const base: CommandItem[] = [
      {
        id: 'nav-overview',
        group: t('Navigation'),
        label: t('Overview'),
        hint: '/overview',
        icon: LayoutDashboard,
        keywords: 'dashboard home overview',
        action: closeAnd(() => onNavigate({ tab: 'overview' })),
      },
      {
        id: 'nav-studio',
        group: t('Navigation'),
        label: t('Inference Orchestration'),
        hint: '/studio',
        icon: GitBranch,
        keywords: 'pipeline dag studio canvas',
        action: closeAnd(() => onNavigate({ tab: 'studio' })),
      },
      {
        id: 'nav-monitor',
        group: t('Navigation'),
        label: t('Live Monitor'),
        hint: '/monitor',
        icon: Video,
        keywords: 'live monitor overlay roi websocket',
        action: closeAnd(() => onNavigate({ tab: 'monitor' })),
      },
      {
        id: 'nav-devices',
        group: t('Navigation'),
        label: t('Devices'),
        hint: '/sources/devices',
        icon: HardDrive,
        keywords: 'camera nvr onvif sadp gb28181 devices',
        action: closeAnd(() => onNavigate({ tab: 'sources', subTab: 'devices' })),
      },
      {
        id: 'nav-streams',
        group: t('Navigation'),
        label: t('Streams'),
        hint: '/sources/streams',
        icon: Radio,
        keywords: 'rtsp whep rtmp streams video source',
        action: closeAnd(() => onNavigate({ tab: 'sources', subTab: 'streams' })),
      },
      {
        id: 'nav-media',
        group: t('Navigation'),
        label: t('Media Library'),
        hint: '/media',
        icon: Film,
        keywords: 'recordings media video assets',
        action: closeAnd(() => onNavigate({ tab: 'media' })),
      },
      {
        id: 'nav-events',
        group: t('Navigation'),
        label: t('Events & Hard Examples'),
        hint: '/events',
        icon: TriangleAlert,
        keywords: 'alerts events hard examples feedback',
        action: closeAnd(() => onNavigate({ tab: 'events' })),
      },
      {
        id: 'nav-training',
        group: t('Navigation'),
        label: t('Model Training'),
        hint: '/training',
        icon: GraduationCap,
        keywords: 'dataset training recipes',
        action: closeAnd(() => onNavigate({ tab: 'training' })),
      },
      {
        id: 'nav-models',
        group: t('Navigation'),
        label: t('Model Library'),
        hint: '/ai/models',
        icon: Box,
        keywords: 'models onnx tensorrt openvino benchmark',
        action: closeAnd(() => onNavigate({ tab: 'registry', subTab: 'models' })),
      },
      {
        id: 'nav-packs',
        group: t('Navigation'),
        label: t('Algorithm Packs'),
        hint: '/ai/packs',
        icon: Package,
        keywords: 'packs plugins operators yolo',
        action: closeAnd(() => onNavigate({ tab: 'registry', subTab: 'packs' })),
      },
      {
        id: 'nav-3d',
        group: t('Navigation'),
        label: t('3D Reconstruction'),
        hint: '/3d',
        icon: Cuboid,
        keywords: '3d point cloud ply glb vggt reconstruction',
        action: closeAnd(() => onNavigate({ tab: 'reconstruction' })),
      },
      {
        id: 'nav-policies',
        group: t('Navigation'),
        label: t('Activation Policies'),
        hint: '/settings?tab=policies',
        icon: CalendarClock,
        keywords: 'schedule policies rules triggers',
        action: closeAnd(() => onNavigate({ tab: 'settings', subTab: 'policies' })),
      },
      {
        id: 'nav-settings',
        group: t('Navigation'),
        label: t('Settings'),
        hint: '/settings',
        icon: Settings,
        keywords: 'workers api keys audit metrics settings',
        action: closeAnd(() => onNavigate({ tab: 'settings', subTab: 'workers' })),
      },
    ]

    const pipeItems: CommandItem[] = pipelines.slice(0, 12).map((p) => ({
      id: `pipe-${p.id}`,
      group: t('Pipelines'),
      label: p.name,
      hint: `v${p.version}`,
      icon: GitBranch,
      keywords: `${p.id} ${p.name} pipeline`,
      action: closeAnd(() => onNavigate({ tab: 'studio', pipelineId: p.id })),
    }))

    const depItems: CommandItem[] = deployments.slice(0, 12).map((d) => ({
      id: `dep-${d.id}`,
      group: t('Deployments'),
      label: d.name,
      hint: d.status === 'running' ? t('Running') : t('Stopped'),
      icon: Video,
      keywords: `${d.id} ${d.name} ${d.status} deployment`,
      action: closeAnd(() => onNavigate({ tab: 'monitor', deploymentId: d.id })),
    }))

    const actions: CommandItem[] = [
      {
        id: 'act-theme',
        group: t('Quick Actions'),
        label: dark ? t('Switch to light mode') : t('Switch to dark mode'),
        icon: dark ? Sun : Moon,
        keywords: 'theme dark light mode',
        action: closeAnd(onToggleTheme),
      },
      {
        id: 'act-lang',
        group: t('Quick Actions'),
        label: locale === 'zh' ? 'Switch Language to English' : '切换界面语言为中文',
        hint: locale === 'zh' ? 'EN' : '中文',
        icon: Languages,
        keywords: 'language locale english chinese 中文',
        action: closeAnd(() => setLocale(locale === 'zh' ? 'en' : 'zh')),
      },
      {
        id: 'act-sidebar',
        group: t('Quick Actions'),
        label: t('Toggle sidebar'),
        hint: '[',
        icon: PanelLeft,
        keywords: 'sidebar collapse expand rail',
        action: closeAnd(onToggleSidebar),
      },
      {
        id: 'act-shortcuts',
        group: t('Quick Actions'),
        label: t('Keyboard Shortcuts'),
        hint: '?',
        icon: Keyboard,
        keywords: 'keyboard shortcuts help cheatsheet',
        action: closeAnd(onOpenShortcuts),
      },
    ]

    return [...base, ...pipeItems, ...depItems, ...actions]
  }, [dark, deployments, locale, onNavigate, onOpenChange, onOpenShortcuts, onToggleSidebar, onToggleTheme, pipelines, setLocale, t])

  const filtered = useMemo(() => {
    const q = query.trim().toLowerCase()
    if (!q) return items
    return items.filter(
      (item) =>
        item.label.toLowerCase().includes(q) ||
        item.group.toLowerCase().includes(q) ||
        (item.hint ?? '').toLowerCase().includes(q) ||
        (item.keywords ?? '').toLowerCase().includes(q),
    )
  }, [items, query])

  useEffect(() => {
    setSelectedIndex(0)
  }, [query])

  const handleKeyDown = (e: React.KeyboardEvent<HTMLInputElement>) => {
    if (e.key === 'ArrowDown') {
      e.preventDefault()
      setSelectedIndex((prev) => (filtered.length ? (prev + 1) % filtered.length : 0))
    } else if (e.key === 'ArrowUp') {
      e.preventDefault()
      setSelectedIndex((prev) => (filtered.length ? (prev - 1 + filtered.length) % filtered.length : 0))
    } else if (e.key === 'Enter' && filtered[selectedIndex]) {
      e.preventDefault()
      filtered[selectedIndex].action()
    }
  }

  let lastGroup = ''

  return (
    <Dialog open={open} onOpenChange={onOpenChange}>
      <DialogContent className="max-w-xl gap-0 overflow-hidden p-0">
        <DialogHeader className="sr-only">
          <DialogTitle>{t('Command Palette')}</DialogTitle>
        </DialogHeader>
        <div className="flex items-center gap-2.5 border-b border-line px-3.5 py-2.5">
          <Search className="size-4 shrink-0 text-ink-3" />
          <input
            ref={inputRef}
            type="text"
            value={query}
            onChange={(e) => setQuery(e.target.value)}
            onKeyDown={handleKeyDown}
            placeholder={t('Jump to page, pipeline, deployment, or action...')}
            className="flex-1 bg-transparent text-sm text-ink placeholder:text-ink-3 outline-none"
          />
          <kbd className="rounded border border-line bg-field px-1.5 py-0.5 font-mono text-[10px] text-ink-3">
            Esc
          </kbd>
        </div>
        <div className="max-h-[380px] overflow-y-auto p-2">
          {filtered.length === 0 ? (
            <div className="py-10 text-center text-xs text-ink-3">{t('No matching commands')}</div>
          ) : (
            filtered.map((item, idx) => {
              const showGroup = item.group !== lastGroup
              lastGroup = item.group
              const Icon = item.icon
              const active = idx === selectedIndex
              return (
                <div key={item.id}>
                  {showGroup && (
                    <div className="px-2.5 pt-2 pb-1 text-[10px] font-semibold tracking-[0.08em] text-ink-3 uppercase">
                      {item.group}
                    </div>
                  )}
                  <button
                    type="button"
                    onMouseEnter={() => setSelectedIndex(idx)}
                    onClick={item.action}
                    className={`flex w-full items-center gap-2.5 rounded-control px-2.5 py-2 text-left text-[13px] transition-colors ${
                      active ? 'bg-brand-tint text-ink font-medium' : 'text-ink-2 hover:bg-hover'
                    }`}
                  >
                    <Icon className={`size-4 shrink-0 ${active ? 'text-brand-ink' : 'text-ink-3'}`} />
                    <span className="min-w-0 flex-1 truncate">{item.label}</span>
                    {item.hint && (
                      <span className="shrink-0 font-mono text-[10.5px] text-ink-3">
                        {item.hint}
                      </span>
                    )}
                  </button>
                </div>
              )
            })
          )}
        </div>
      </DialogContent>
    </Dialog>
  )
}
