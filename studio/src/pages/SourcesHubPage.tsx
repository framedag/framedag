// Copyright (C) <2026> FrameDAG Platform
//
// SPDX-License-Identifier: Apache-2.0

import { HardDrive, Radio } from 'lucide-react'
import { useI18n } from '@/i18n/I18nContext'
import type { SourcesSubTab } from '@/lib/router'
import { DevicesPage } from '@/pages/DevicesPage'
import { StreamsPage } from '@/pages/StreamsPage'

interface SourcesHubPageProps {
  subTab: SourcesSubTab
  onSubTabChange: (sub: SourcesSubTab) => void
  initialDeviceId?: string
  onOpenStreamsForDevice: (deviceId: string) => void
  onNavigate: (tab: string) => void
  onOpenMonitor: (depId: string) => void
}

export function SourcesHubPage({
  subTab,
  onSubTabChange,
  initialDeviceId,
  onOpenStreamsForDevice,
  onNavigate,
  onOpenMonitor,
}: SourcesHubPageProps) {
  const { t } = useI18n()

  return (
    <div className="space-y-4">
      <div className="flex flex-wrap items-center gap-2 border-b border-line pb-3">
        <div
          role="tablist"
          aria-label={t('Devices & Streams')}
          className="inline-flex items-center gap-1 rounded-control bg-field p-1 shadow-hairline"
        >
          <button
            type="button"
            role="tab"
            aria-selected={subTab === 'devices'}
            onClick={() => onSubTabChange('devices')}
            className={`inline-flex items-center gap-1.5 rounded-chip px-3 py-1.5 text-xs font-medium transition-[background-color,color,box-shadow] ${
              subTab === 'devices'
                ? 'bg-surface text-ink shadow-btn'
                : 'text-ink-2 hover:text-ink'
            }`}
          >
            <HardDrive className={`size-3.5 ${subTab === 'devices' ? 'text-brand-ink' : ''}`} />
            {t('Devices')}
          </button>
          <button
            type="button"
            role="tab"
            aria-selected={subTab === 'streams'}
            onClick={() => onSubTabChange('streams')}
            className={`inline-flex items-center gap-1.5 rounded-chip px-3 py-1.5 text-xs font-medium transition-[background-color,color,box-shadow] ${
              subTab === 'streams'
                ? 'bg-surface text-ink shadow-btn'
                : 'text-ink-2 hover:text-ink'
            }`}
          >
            <Radio className={`size-3.5 ${subTab === 'streams' ? 'text-brand-ink' : ''}`} />
            {t('Streams')}
          </button>
        </div>
      </div>

      {subTab === 'streams' ? (
        <StreamsPage
          initialDeviceId={initialDeviceId}
          onNavigate={onNavigate}
          onOpenMonitor={onOpenMonitor}
        />
      ) : (
        <DevicesPage onOpenStreamsForDevice={onOpenStreamsForDevice} />
      )}
    </div>
  )
}
