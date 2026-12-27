// Copyright (C) <2026> FrameDAG Platform
//
// SPDX-License-Identifier: Apache-2.0

import { Box, Package } from 'lucide-react'
import { useI18n } from '@/i18n/I18nContext'
import type { RegistrySubTab } from '@/lib/router'
import { ModelsPage } from '@/pages/ModelsPage'
import { PacksPage } from '@/pages/PacksPage'

interface RegistryHubPageProps {
  subTab: RegistrySubTab
  onSubTabChange: (sub: RegistrySubTab) => void
  onUseInInference: (modelId: string) => void
  onTrainWithRecipe: (packId: string, recipeId: string) => void
}

export function RegistryHubPage({
  subTab,
  onSubTabChange,
  onUseInInference,
  onTrainWithRecipe,
}: RegistryHubPageProps) {
  const { t } = useI18n()

  return (
    <div className="space-y-4">
      <div className="flex flex-wrap items-center gap-2 border-b border-line pb-3">
        <div
          role="tablist"
          aria-label={t('Models & Packs')}
          className="inline-flex items-center gap-1 rounded-control bg-field p-1 shadow-hairline"
        >
          <button
            type="button"
            role="tab"
            aria-selected={subTab === 'models'}
            onClick={() => onSubTabChange('models')}
            className={`inline-flex items-center gap-1.5 rounded-chip px-3 py-1.5 text-xs font-medium transition-[background-color,color,box-shadow] ${
              subTab === 'models'
                ? 'bg-surface text-ink shadow-btn'
                : 'text-ink-2 hover:text-ink'
            }`}
          >
            <Box className={`size-3.5 ${subTab === 'models' ? 'text-brand-ink' : ''}`} />
            {t('Model Library')}
          </button>
          <button
            type="button"
            role="tab"
            aria-selected={subTab === 'packs'}
            onClick={() => onSubTabChange('packs')}
            className={`inline-flex items-center gap-1.5 rounded-chip px-3 py-1.5 text-xs font-medium transition-[background-color,color,box-shadow] ${
              subTab === 'packs'
                ? 'bg-surface text-ink shadow-btn'
                : 'text-ink-2 hover:text-ink'
            }`}
          >
            <Package className={`size-3.5 ${subTab === 'packs' ? 'text-brand-ink' : ''}`} />
            {t('Algorithm Packs')}
          </button>
        </div>
      </div>

      {subTab === 'packs' ? (
        <PacksPage onTrainWithRecipe={onTrainWithRecipe} />
      ) : (
        <ModelsPage onUseInInference={onUseInInference} />
      )}
    </div>
  )
}
