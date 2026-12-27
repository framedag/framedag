// Copyright (C) <2026> FrameDAG Platform
//
// SPDX-License-Identifier: Apache-2.0

import { Keyboard } from 'lucide-react'
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogHeader,
  DialogTitle,
} from '@/components/ui/dialog'
import { useI18n } from '@/i18n/I18nContext'

interface ShortcutHelpDialogProps {
  open: boolean
  onOpenChange: (open: boolean) => void
}

const GROUPS = [
  {
    title: 'Global',
    items: [
      { keys: '⌘K / Ctrl+K', label: 'Open Command Palette' },
      { keys: '[', label: 'Toggle sidebar' },
      { keys: '?', label: 'Open Keyboard Shortcuts' },
      { keys: 'Esc', label: 'Close dialog / exit draw mode' },
    ],
  },
  {
    title: 'Pipeline Studio',
    items: [
      { keys: 'Space', label: 'Quick-add operator node' },
      { keys: '⌘S / Ctrl+S', label: 'Save pipeline' },
      { keys: '⌘Enter / Ctrl+Enter', label: 'Step Debug Single Frame' },
      { keys: '⌘Z / Ctrl+Z', label: 'Undo' },
      { keys: '⌘⇧Z / Ctrl+⇧Z', label: 'Redo' },
      { keys: '⌘C / ⌘V / ⌘D', label: 'Copy / Paste / Duplicate node' },
      { keys: 'Delete / Backspace', label: 'Delete selected nodes / edges' },
    ],
  },
  {
    title: 'Events Triage',
    items: [
      { keys: 'J / K (↑ / ↓)', label: 'Navigate event rows' },
      { keys: 'A', label: 'Confirm event (positive)' },
      { keys: 'R', label: 'Mark as false positive' },
      { keys: 'H', label: 'Mark as hard example' },
    ],
  },
] as const

export function ShortcutHelpDialog({ open, onOpenChange }: ShortcutHelpDialogProps) {
  const { t } = useI18n()

  return (
    <Dialog open={open} onOpenChange={onOpenChange}>
      <DialogContent className="max-w-lg">
        <DialogHeader>
          <DialogTitle className="flex items-center gap-2">
            <Keyboard className="size-4 text-brand-ink" />
            {t('Keyboard Shortcuts')}
          </DialogTitle>
          <DialogDescription>
            {t('Navigate FrameDAG Studio and edit DAG pipelines faster with keyboard shortcuts')}
          </DialogDescription>
        </DialogHeader>
        <div className="space-y-4 pt-1">
          {GROUPS.map((group) => (
            <div key={group.title} className="space-y-1.5">
              <div className="text-[11px] font-semibold tracking-[0.08em] text-ink-3 uppercase">
                {t(group.title)}
              </div>
              <div className="divide-y divide-line rounded-control border border-line bg-surface">
                {group.items.map((item) => (
                  <div key={item.keys} className="flex items-center justify-between gap-4 px-3 py-2 text-xs">
                    <span className="text-ink-2">{t(item.label)}</span>
                    <kbd className="shrink-0 rounded border border-line bg-field px-1.5 py-0.5 font-mono text-[10.5px] text-ink">
                      {item.keys}
                    </kbd>
                  </div>
                ))}
              </div>
            </div>
          ))}
        </div>
      </DialogContent>
    </Dialog>
  )
}
