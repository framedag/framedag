// Copyright (C) <2026> FrameDAG Platform
// SPDX-License-Identifier: Apache-2.0

import { useRef } from 'react'
import {
  Bug,
  Copy,
  Gauge,
  History,
  MoreHorizontal,
  PanelLeft,
  PanelRight,
  Play,
  Plus,
  Save,
  Trash2,
  Upload,
} from 'lucide-react'
import { EXECUTION_PROFILES } from '@/components/studio/studioGraph'
import { Button } from '@/components/ui/button'
import {
  DropdownMenu,
  DropdownMenuContent,
  DropdownMenuItem,
  DropdownMenuSeparator,
  DropdownMenuTrigger,
} from '@/components/ui/dropdown-menu'
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select'
import { useI18n } from '@/i18n/I18nContext'
import type { PipelineInfo } from '@/lib/types'

interface StudioToolbarActionsProps {
  pipelines: PipelineInfo[]
  selectedPipeId: string
  onSelectPipeline: (id: string) => void
  onNewPipeline: () => void
  onClonePipeline: () => void
  onDeletePipeline: () => void
  isDirty: boolean
  executionProfile: string
  onExecutionProfileChange: (profile: string) => void
  customImageB64?: string
  onUploadImage: (file: File | null) => void
  onOpenCustomDialog: () => void
  selectedNodeCount: number
  onOpenGroupDialog: () => void
  onOpenVersionsDialog: () => void
  onOpenEvalDialog: () => void
  paletteOpen: boolean
  onTogglePalette: () => void
  inspectorOpen: boolean
  onToggleInspector: () => void
  busy: boolean
  onDebugFrame: () => void
  onSave: () => void
  onOpenDeployDialog: () => void
}

export function StudioToolbarActions({
  pipelines,
  selectedPipeId,
  onSelectPipeline,
  onNewPipeline,
  onClonePipeline,
  onDeletePipeline,
  isDirty,
  executionProfile,
  onExecutionProfileChange,
  customImageB64,
  onUploadImage,
  onOpenCustomDialog,
  selectedNodeCount,
  onOpenGroupDialog,
  onOpenVersionsDialog,
  onOpenEvalDialog,
  paletteOpen,
  onTogglePalette,
  inspectorOpen,
  onToggleInspector,
  busy,
  onDebugFrame,
  onSave,
  onOpenDeployDialog,
}: StudioToolbarActionsProps) {
  const { t } = useI18n()
  const fileInputRef = useRef<HTMLInputElement | null>(null)

  return (
    <div className="flex flex-wrap items-center justify-between gap-2 rounded-card border border-line bg-surface px-2.5 py-1.5 shadow-hairline">
      {/* Left: Panel Toggle + Pipeline Selector + New + Dirty State */}
      <div className="flex min-w-0 flex-wrap items-center gap-1.5">
        <Button
          variant={paletteOpen ? 'secondary' : 'ghost'}
          size="icon-sm"
          className="h-8 w-8 shrink-0"
          onClick={onTogglePalette}
          title={paletteOpen ? t('Hide Node Library') : t('Show Node Library')}
        >
          <PanelLeft className="size-4" />
        </Button>

        <Select value={selectedPipeId} onValueChange={onSelectPipeline}>
          <SelectTrigger className="h-8 w-[min(250px,48vw)] text-xs font-medium">
            <SelectValue placeholder={t('Select a pipeline')} />
          </SelectTrigger>
          <SelectContent>
            {pipelines.map((p) => (
              <SelectItem key={p.id} value={p.id}>
                {p.name} (v{p.version})
              </SelectItem>
            ))}
          </SelectContent>
        </Select>

        <Button
          variant="outline"
          size="sm"
          className="h-8 px-2 text-xs"
          onClick={onNewPipeline}
          title={t('New Pipeline')}
        >
          <Plus className="size-3.5" />
          <span className="hidden xl:inline">{t('New')}</span>
        </Button>

        {isDirty ? (
          <span className="inline-flex items-center gap-1 rounded-full bg-orange-tint px-2 py-0.5 text-[11px] font-medium text-orange">
            <span className="size-1.5 rounded-full bg-orange" />
            {t('Unsaved')}
          </span>
        ) : (
          <span className="hidden items-center gap-1 rounded-full px-2 py-0.5 text-[11px] text-ink-3 sm:inline-flex">
            {t('Saved')}
          </span>
        )}
      </div>

      {/* Right: Profile + 3 Primary CTAs + Overflow More + Inspector Toggle */}
      <div className="flex flex-wrap items-center gap-1.5">
        <Select value={executionProfile} onValueChange={onExecutionProfileChange}>
          <SelectTrigger className="hidden h-8 w-[136px] text-xs md:flex" title={t('Execution Profile')}>
            <SelectValue placeholder={t('Execution Profile')} />
          </SelectTrigger>
          <SelectContent>
            {EXECUTION_PROFILES.map((ep) => (
              <SelectItem key={ep.id} value={ep.id}>
                {t(ep.label)}
              </SelectItem>
            ))}
          </SelectContent>
        </Select>

        <Button
          variant="outline"
          size="sm"
          className="h-8 text-xs"
          onClick={onDebugFrame}
          disabled={busy || !selectedPipeId}
          title={t('Step Debug Single Frame') + ' (⌘Enter)'}
        >
          <Bug className="size-3.5" />
          <span className="hidden sm:inline">{t('Debug')}</span>
        </Button>

        <Button
          variant={isDirty ? 'default' : 'outline'}
          size="sm"
          className="h-8 text-xs"
          onClick={onSave}
          disabled={busy || !selectedPipeId}
          title={t('Save') + ' (⌘S)'}
        >
          <Save className="size-3.5" />
          {t('Save')}
        </Button>

        <Button
          size="sm"
          className="h-8 bg-brand text-white hover:bg-brand-ink dark:text-zinc-950 text-xs"
          onClick={onOpenDeployDialog}
          disabled={busy || !selectedPipeId}
        >
          <Play className="size-3.5" />
          {t('Deploy')}
        </Button>

        <input
          ref={fileInputRef}
          type="file"
          accept="image/*"
          className="hidden"
          onChange={(e) => onUploadImage(e.target.files?.[0] ?? null)}
        />

        <DropdownMenu>
          <DropdownMenuTrigger asChild>
            <Button
              variant="outline"
              size="icon-sm"
              className="h-8 w-8 shrink-0"
              title={t('More tools')}
            >
              <MoreHorizontal className="size-4" />
            </Button>
          </DropdownMenuTrigger>
          <DropdownMenuContent align="end" className="w-56">
            <DropdownMenuItem onClick={() => fileInputRef.current?.click()}>
              <Upload className="size-3.5" />
              {customImageB64 ? t('Test Image Selected') : t('Load Test Image')}
            </DropdownMenuItem>
            <DropdownMenuItem onClick={onOpenCustomDialog}>
              <Plus className="size-3.5" />
              {t('Custom Operators')}
            </DropdownMenuItem>
            <DropdownMenuItem onClick={onOpenGroupDialog} disabled={selectedNodeCount === 0}>
              <Plus className="size-3.5" />
              {t('Create Node Group')}
            </DropdownMenuItem>
            <DropdownMenuSeparator />
            <DropdownMenuItem onClick={onOpenVersionsDialog} disabled={!selectedPipeId}>
              <History className="size-3.5" />
              {t('Versions')}
            </DropdownMenuItem>
            <DropdownMenuItem onClick={onOpenEvalDialog} disabled={!selectedPipeId}>
              <Gauge className="size-3.5" />
              {t('Dataset Evaluation')}
            </DropdownMenuItem>
            <DropdownMenuSeparator />
            <DropdownMenuItem onClick={onClonePipeline} disabled={!selectedPipeId}>
              <Copy className="size-3.5" />
              {t('Clone Pipeline')}
            </DropdownMenuItem>
            <DropdownMenuItem
              onClick={onDeletePipeline}
              disabled={!selectedPipeId || pipelines.length <= 1}
              className="text-red focus:text-red"
            >
              <Trash2 className="size-3.5" />
              {t('Delete Pipeline')}
            </DropdownMenuItem>
          </DropdownMenuContent>
        </DropdownMenu>

        <Button
          variant={inspectorOpen ? 'secondary' : 'ghost'}
          size="icon-sm"
          className="h-8 w-8 shrink-0"
          onClick={onToggleInspector}
          title={inspectorOpen ? t('Hide Inspector') : t('Show Inspector')}
        >
          <PanelRight className="size-4" />
        </Button>
      </div>
    </div>
  )
}
