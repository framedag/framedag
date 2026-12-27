// Copyright (C) <2026> FrameDAG Platform
//
// SPDX-License-Identifier: Apache-2.0

import { useCallback, useEffect, useState } from 'react'
import {
  Boxes,
  Cuboid,
  Film,
  GitBranch,
  GraduationCap,
  Keyboard,
  LayoutDashboard,
  LogOut,
  Menu,
  Moon,
  PanelLeftClose,
  PanelLeftOpen,
  Radio,
  Search,
  Settings,
  Sun,
  TriangleAlert,
  Video,
  X,
} from 'lucide-react'
import { BrandMark } from '@/components/BrandMark'
import { CommandPalette } from '@/components/CommandPalette'
import { LanguageSwitcher } from '@/components/LanguageSwitcher'
import { LoadingState } from '@/components/LoadingState'
import { ShortcutHelpDialog } from '@/components/ShortcutHelpDialog'
import { Button } from '@/components/ui/button'
import { Toaster } from '@/components/ui/sonner'
import { useI18n } from '@/i18n/I18nContext'
import { fetchOverview } from '@/lib/api'
import { useAuth } from '@/lib/auth-context'
import {
  type AppRoute,
  type AppTab,
  type RegistrySubTab,
  type SourcesSubTab,
  parseRouteFromLocation,
  pushRoute,
  resolveLegacyTab,
} from '@/lib/router'
import type { OverviewStats } from '@/lib/types'
import { DashboardPage } from '@/pages/DashboardPage'
import { EventsAndDataPage } from '@/pages/EventsAndDataPage'
import { LiveMonitorPage } from '@/pages/LiveMonitorPage'
import { LoginPage } from '@/pages/LoginPage'
import { MediaAssetsPage } from '@/pages/MediaAssetsPage'
import { PipelineStudioPage } from '@/pages/PipelineStudioPage'
import { ReconstructionPage } from '@/pages/ReconstructionPage'
import { RegistryHubPage } from '@/pages/RegistryHubPage'
import { SettingsPage } from '@/pages/SettingsPage'
import { SourcesHubPage } from '@/pages/SourcesHubPage'
import { TrainingPage } from '@/pages/TrainingPage'

interface NavItemDef {
  id: AppTab
  label: string
  icon: React.ComponentType<{ className?: string }>
}

const NAV_GROUPS: Array<{ label: string; items: NavItemDef[] }> = [
  {
    label: 'Core Workflow',
    items: [
      { id: 'overview', label: 'Overview', icon: LayoutDashboard },
      { id: 'studio', label: 'Inference Orchestration', icon: GitBranch },
      { id: 'monitor', label: 'Live Monitor', icon: Video },
    ],
  },
  {
    label: 'Sources & Media',
    items: [
      { id: 'sources', label: 'Devices & Streams', icon: Radio },
      { id: 'media', label: 'Media Library', icon: Film },
    ],
  },
  {
    label: 'Algorithm & Data Loop',
    items: [
      { id: 'events', label: 'Events & Hard Examples', icon: TriangleAlert },
      { id: 'training', label: 'Model Training', icon: GraduationCap },
      { id: 'registry', label: 'Models & Packs', icon: Boxes },
      { id: 'reconstruction', label: '3D Reconstruction', icon: Cuboid },
    ],
  },
]

const ALL_NAV_ITEMS: NavItemDef[] = [
  ...NAV_GROUPS.flatMap((g) => g.items),
  { id: 'settings', label: 'Settings', icon: Settings },
]

export function App() {
  const { t } = useI18n()
  const { user, loading, logout } = useAuth()
  const [route, setRoute] = useState<AppRoute>(() =>
    parseRouteFromLocation(window.location.pathname, window.location.search),
  )
  const [overviewStats, setOverviewStats] = useState<OverviewStats | null>(null)
  const [sidebarCollapsed, setSidebarCollapsed] = useState(() => {
    try {
      return localStorage.getItem('framedag_sidebar_collapsed') === '1'
    } catch {
      return false
    }
  })
  const [mobileMenuOpen, setMobileMenuOpen] = useState(false)
  const [commandOpen, setCommandOpen] = useState(false)
  const [shortcutsOpen, setShortcutsOpen] = useState(false)
  const [dark, setDark] = useState(() => document.documentElement.classList.contains('dark'))

  useEffect(() => {
    document.documentElement.classList.toggle('dark', dark)
    try {
      localStorage.setItem('framedag_theme', dark ? 'dark' : 'light')
    } catch {
      // ignore storage errors
    }
  }, [dark])

  const toggleSidebar = useCallback(() => {
    setSidebarCollapsed((prev) => {
      const next = !prev
      try {
        localStorage.setItem('framedag_sidebar_collapsed', next ? '1' : '0')
      } catch {
        // ignore storage errors
      }
      return next
    })
  }, [])

  const navigate = useCallback((next: AppRoute) => {
    setRoute(next)
    pushRoute(next)
    setMobileMenuOpen(false)
  }, [])

  const navigateLegacy = useCallback(
    (legacyTab: string) => {
      navigate(resolveLegacyTab(legacyTab))
    },
    [navigate],
  )

  useEffect(() => {
    const onPopState = () => {
      setRoute(parseRouteFromLocation(window.location.pathname, window.location.search))
    }
    window.addEventListener('popstate', onPopState)
    return () => window.removeEventListener('popstate', onPopState)
  }, [])

  // Lightweight background poll for sidebar status badges
  useEffect(() => {
    if (!user) return
    let active = true
    const refresh = () => {
      void fetchOverview()
        .then((res) => {
          if (active) setOverviewStats(res.stats)
        })
        .catch(() => {
          // ignore transient polling errors
        })
    }
    refresh()
    const timer = window.setInterval(refresh, 15000)
    return () => {
      active = false
      window.clearInterval(timer)
    }
  }, [user])

  // Global keyboard shortcuts: Cmd/Ctrl+K, [, ?
  useEffect(() => {
    if (!user) return
    const onKeyDown = (event: KeyboardEvent) => {
      const target = event.target as HTMLElement | null
      const inEditable = Boolean(
        target?.closest('input, textarea, select, [contenteditable="true"]'),
      )

      if ((event.metaKey || event.ctrlKey) && event.key.toLowerCase() === 'k') {
        event.preventDefault()
        setCommandOpen((open) => !open)
        return
      }
      if (inEditable) return

      if (event.key === '[') {
        event.preventDefault()
        toggleSidebar()
        return
      }
      if (event.key === '?' && !event.metaKey && !event.ctrlKey && !event.altKey) {
        event.preventDefault()
        setShortcutsOpen((open) => !open)
      }
    }
    window.addEventListener('keydown', onKeyDown)
    return () => window.removeEventListener('keydown', onKeyDown)
  }, [toggleSidebar, user])

  if (loading) {
    return (
      <div className="flex min-h-screen flex-col items-center justify-center gap-5 bg-page text-foreground">
        <BrandMark className="h-11 w-11 shadow-card rounded-[10px]" />
        <LoadingState label={t('Initializing FrameDAG Studio...')} />
      </div>
    )
  }

  if (!user) {
    return (
      <>
        <LoginPage />
        <Toaster />
      </>
    )
  }

  const openMonitor = (depId: string) => navigate({ tab: 'monitor', deploymentId: depId })
  const openStudioPipeline = (pipelineId: string) => navigate({ tab: 'studio', pipelineId })
  const openStreamsForDevice = (deviceId: string) =>
    navigate({ tab: 'sources', subTab: 'streams', deviceId })
  const openReconstruction = (eventId: string) => navigate({ tab: 'reconstruction', eventId })
  const openMediaForEvent = (streamId: string, timestampMs: number) =>
    navigate({ tab: 'media', mediaSearch: streamId, mediaSeekMs: timestampMs })
  const openTrainingWithRecipe = (packId: string, recipeId: string) =>
    navigate({ tab: 'training', packId, recipeId })
  const openStudioWithModel = (modelId: string) => navigate({ tab: 'studio', modelId })

  const activeNavLabel =
    ALL_NAV_ITEMS.find((item) => item.id === route.tab)?.label ?? 'Overview'

  const renderBadge = (tabId: AppTab) => {
    if (!overviewStats) return null
    if (tabId === 'monitor' && overviewStats.activeDeployments > 0) {
      return (
        <span className="ml-auto shrink-0 rounded-full bg-brand-tint px-1.5 py-0.5 font-mono text-[10px] font-medium text-brand-ink tabular-nums">
          {overviewStats.activeDeployments}
        </span>
      )
    }
    if (tabId === 'events' && overviewStats.hardExamples > 0) {
      return (
        <span className="ml-auto shrink-0 rounded-full bg-orange-tint px-1.5 py-0.5 font-mono text-[10px] font-medium text-orange tabular-nums">
          {overviewStats.hardExamples}
        </span>
      )
    }
    if (tabId === 'sources' && (overviewStats.streams ?? 0) > 0) {
      return (
        <span className="ml-auto shrink-0 font-mono text-[10px] text-ink-3 tabular-nums">
          {overviewStats.onlineStreams ?? 0}/{overviewStats.streams ?? 0}
        </span>
      )
    }
    return null
  }

  const renderSidebar = (collapsed: boolean) => (
    <div className="flex h-full flex-col bg-page">
      <div
        className={`flex h-15 shrink-0 items-center border-b border-line ${
          collapsed ? 'justify-center px-2' : 'gap-2.5 px-4'
        }`}
      >
        <BrandMark className="h-8 w-8 shrink-0 rounded-[9px] shadow-btn" />
        {!collapsed && (
          <div className="min-w-0 leading-tight">
            <div className="truncate text-[14px] font-semibold tracking-[-0.015em] text-ink">
              FrameDAG
            </div>
            <div className="truncate text-[10.5px] font-medium tracking-[0.01em] text-ink-3">
              {t('Visual DAG Studio')}
            </div>
          </div>
        )}
        <button
          type="button"
          className="ml-auto text-ink-3 hover:text-ink lg:hidden"
          onClick={() => setMobileMenuOpen(false)}
          aria-label={t('Close menu')}
        >
          <X className="size-4" />
        </button>
      </div>

      {/* Cmd+K Search Trigger */}
      <div className={`shrink-0 pt-2.5 pb-1 ${collapsed ? 'px-2' : 'px-3'}`}>
        <button
          type="button"
          onClick={() => setCommandOpen(true)}
          title={t('Command Palette') + ' (⌘K)'}
          className={`flex w-full items-center rounded-control border border-line bg-surface text-xs text-ink-3 shadow-hairline transition-colors hover:border-line-strong hover:text-ink ${
            collapsed ? 'justify-center p-2' : 'gap-2 px-2.5 py-1.5'
          }`}
        >
          <Search className="size-3.5 shrink-0" />
          {!collapsed && (
            <>
              <span className="min-w-0 flex-1 truncate text-left">{t('Search...')}</span>
              <kbd className="rounded border border-line bg-field px-1 font-mono text-[10px] text-ink-3">
                ⌘K
              </kbd>
            </>
          )}
        </button>
      </div>

      <nav className={`flex-1 space-y-4 overflow-y-auto py-2 ${collapsed ? 'px-2' : 'px-3'}`}>
        {NAV_GROUPS.map((group) => (
          <div key={group.label}>
            {!collapsed && (
              <div className="mb-1 px-2.5 text-[10px] font-semibold tracking-[0.12em] text-ink-3 uppercase">
                {t(group.label)}
              </div>
            )}
            <div className="space-y-0.5">
              {group.items.map((item) => {
                const Icon = item.icon
                const active = route.tab === item.id
                return (
                  <button
                    key={item.id}
                    type="button"
                    title={collapsed ? t(item.label) : undefined}
                    onClick={() => {
                      if (item.id === 'sources') {
                        navigate({ tab: 'sources', subTab: route.subTab === 'streams' ? 'streams' : 'devices' })
                      } else if (item.id === 'registry') {
                        navigate({ tab: 'registry', subTab: route.subTab === 'packs' ? 'packs' : 'models' })
                      } else {
                        navigate({ tab: item.id })
                      }
                    }}
                    aria-current={active ? 'page' : undefined}
                    className={`group flex w-full items-center rounded-control text-left text-[13px] whitespace-nowrap transition-[background-color,color,box-shadow,transform] duration-150 ease-[cubic-bezier(0.23,1,0.32,1)] active:scale-[0.985] ${
                      collapsed ? 'justify-center px-2 py-2.5' : 'gap-2.5 px-2.5 py-2'
                    } ${
                      active
                        ? 'bg-surface font-medium text-ink shadow-btn'
                        : 'text-ink-2 hover:bg-hover hover:text-ink'
                    }`}
                  >
                    <Icon
                      className={`size-4 shrink-0 transition-colors ${
                        active ? 'text-brand-ink' : 'text-ink-3 group-hover:text-ink-2'
                      }`}
                    />
                    {!collapsed && (
                      <>
                        <span className="truncate">{t(item.label)}</span>
                        {renderBadge(item.id)}
                      </>
                    )}
                  </button>
                )
              })}
            </div>
          </div>
        ))}
      </nav>

      {/* Bottom System, Theme & Collapse Controls */}
      <div className={`shrink-0 space-y-2 border-t border-line ${collapsed ? 'p-2' : 'p-3'}`}>
        <button
          type="button"
          title={collapsed ? t('Settings') : undefined}
          onClick={() => navigate({ tab: 'settings', subTab: 'workers' })}
          aria-current={route.tab === 'settings' ? 'page' : undefined}
          className={`group flex w-full items-center rounded-control text-left text-[13px] transition-[background-color,color,box-shadow] ${
            collapsed ? 'justify-center px-2 py-2' : 'gap-2.5 px-2.5 py-2'
          } ${
            route.tab === 'settings'
              ? 'bg-surface font-medium text-ink shadow-btn'
              : 'text-ink-2 hover:bg-hover hover:text-ink'
          }`}
        >
          <Settings
            className={`size-4 shrink-0 ${
              route.tab === 'settings' ? 'text-brand-ink' : 'text-ink-3 group-hover:text-ink-2'
            }`}
          />
          {!collapsed && <span className="truncate">{t('Settings')}</span>}
        </button>

        {!collapsed && <LanguageSwitcher className="w-full" />}

        <div
          className={`flex items-center rounded-control bg-surface shadow-hairline ${
            collapsed ? 'flex-col gap-1 p-1.5' : 'gap-2 px-2.5 py-2'
          }`}
        >
          <span className="flex size-7 shrink-0 items-center justify-center rounded-full bg-field text-[11px] font-semibold text-ink-2 uppercase">
            {user.username.slice(0, 1)}
          </span>
          {!collapsed && (
            <div className="min-w-0 flex-1 leading-tight">
              <div className="truncate text-[12px] font-medium text-ink">{user.username}</div>
              <div className="truncate text-[10.5px] text-ink-3">{user.role}</div>
            </div>
          )}
          <Button
            variant="ghost"
            size="icon-sm"
            className="size-7 shrink-0 text-ink-2"
            title={dark ? t('Switch to light mode') : t('Switch to dark mode')}
            onClick={() => setDark((d) => !d)}
          >
            {dark ? <Sun className="size-3.5" /> : <Moon className="size-3.5" />}
          </Button>
          {!collapsed && (
            <Button
              variant="ghost"
              size="icon-sm"
              className="size-7 shrink-0 text-ink-2"
              title={t('Keyboard Shortcuts') + ' (?)'}
              onClick={() => setShortcutsOpen(true)}
            >
              <Keyboard className="size-3.5" />
            </Button>
          )}
        </div>

        <div className={`flex gap-1.5 ${collapsed ? 'flex-col' : ''}`}>
          <Button
            variant="outline"
            size="sm"
            className={collapsed ? 'w-full justify-center px-0' : 'flex-1 justify-center'}
            title={t('Sign out')}
            onClick={() => void logout()}
          >
            <LogOut className="size-3.5" />
            {!collapsed && t('Sign out')}
          </Button>
          <Button
            variant="ghost"
            size="icon-sm"
            className={`hidden h-8 shrink-0 text-ink-2 lg:inline-flex ${collapsed ? 'w-full' : 'w-8'}`}
            title={collapsed ? t('Expand sidebar') + ' ([)' : t('Collapse sidebar') + ' ([)'}
            onClick={toggleSidebar}
          >
            {collapsed ? (
              <PanelLeftOpen className="size-4" />
            ) : (
              <PanelLeftClose className="size-4" />
            )}
          </Button>
        </div>
      </div>
    </div>
  )

  return (
    <div className="flex min-h-screen bg-page text-foreground">
      {/* Desktop Collapsible Sidebar */}
      <aside
        className={`sticky top-0 hidden h-screen shrink-0 flex-col border-r border-line bg-page transition-[width] duration-200 lg:flex ${
          sidebarCollapsed ? 'w-[64px]' : 'w-[244px]'
        }`}
      >
        {renderSidebar(sidebarCollapsed)}
      </aside>

      {/* Mobile Slide-Over Drawer */}
      {mobileMenuOpen && (
        <div className="fixed inset-0 z-50 flex lg:hidden">
          <div
            className="fixed inset-0 bg-black/50 backdrop-blur-[1px]"
            onClick={() => setMobileMenuOpen(false)}
          />
          <aside className="relative z-50 h-full w-[264px] max-w-[82vw] border-r border-line shadow-overlay">
            {renderSidebar(false)}
          </aside>
        </div>
      )}

      <div className="flex min-w-0 flex-1 flex-col">
        {/* Mobile Top Bar */}
        <header className="sticky top-0 z-30 flex h-13 shrink-0 items-center justify-between gap-2 border-b border-line bg-page/95 px-3 backdrop-blur lg:hidden">
          <div className="flex min-w-0 items-center gap-2">
            <Button
              variant="ghost"
              size="icon-sm"
              onClick={() => setMobileMenuOpen(true)}
              aria-label={t('Open menu')}
            >
              <Menu className="size-4" />
            </Button>
            <BrandMark className="h-6 w-6 shrink-0 rounded-[6px]" />
            <span className="truncate text-sm font-semibold text-ink">{t(activeNavLabel)}</span>
          </div>
          <Button
            variant="outline"
            size="sm"
            className="h-8 gap-1.5 px-2.5 text-xs text-ink-2"
            onClick={() => setCommandOpen(true)}
          >
            <Search className="size-3.5" />
            <span className="hidden sm:inline">{t('Search')}</span>
          </Button>
        </header>

        <main className="app-main min-w-0 flex-1 overflow-auto">
          <div
            className={`mx-auto w-full ${
              route.tab === 'studio'
                ? 'max-w-none p-2.5 sm:p-3.5'
                : 'max-w-[1600px] p-4 sm:p-6 xl:p-7'
            }`}
          >
            {route.tab === 'overview' && (
              <DashboardPage onOpenMonitor={openMonitor} onNavigate={navigateLegacy} />
            )}
            {route.tab === 'sources' && (
              <SourcesHubPage
                subTab={(route.subTab === 'streams' ? 'streams' : 'devices') as SourcesSubTab}
                onSubTabChange={(sub) => navigate({ tab: 'sources', subTab: sub })}
                initialDeviceId={route.deviceId}
                onOpenStreamsForDevice={openStreamsForDevice}
                onNavigate={navigateLegacy}
                onOpenMonitor={openMonitor}
              />
            )}
            {route.tab === 'studio' && (
              <PipelineStudioPage
                initialPipelineId={route.pipelineId}
                onSelectPipelineUrl={(id) => navigate({ tab: 'studio', pipelineId: id })}
                onDeployed={openMonitor}
                initialModelId={route.modelId}
                onConsumedInitialModel={() =>
                  navigate({ tab: 'studio', pipelineId: route.pipelineId })
                }
              />
            )}
            {route.tab === 'registry' && (
              <RegistryHubPage
                subTab={(route.subTab === 'packs' ? 'packs' : 'models') as RegistrySubTab}
                onSubTabChange={(sub) => navigate({ tab: 'registry', subTab: sub })}
                onUseInInference={openStudioWithModel}
                onTrainWithRecipe={openTrainingWithRecipe}
              />
            )}
            {route.tab === 'training' && (
              <TrainingPage
                initialPackId={route.packId}
                initialRecipeId={route.recipeId}
                onNavigate={navigateLegacy}
                onUseInInference={openStudioWithModel}
              />
            )}
            {route.tab === 'monitor' && (
              <LiveMonitorPage
                initialDeploymentId={route.deploymentId}
                onEditPipeline={openStudioPipeline}
                onSelectDeploymentUrl={(depId) => navigate({ tab: 'monitor', deploymentId: depId })}
              />
            )}
            {route.tab === 'media' && (
              <MediaAssetsPage initialSearch={route.mediaSearch} initialSeekMs={route.mediaSeekMs} />
            )}
            {route.tab === 'reconstruction' && (
              <ReconstructionPage initialEventId={route.eventId} />
            )}
            {route.tab === 'events' && (
              <EventsAndDataPage
                onOpen3D={openReconstruction}
                onOpenMedia={openMediaForEvent}
              />
            )}
            {route.tab === 'settings' && (
              <SettingsPage
                initialTab={route.subTab || 'workers'}
                onTabChange={(sub) => navigate({ tab: 'settings', subTab: sub })}
              />
            )}
          </div>
        </main>
      </div>

      <CommandPalette
        open={commandOpen}
        onOpenChange={setCommandOpen}
        dark={dark}
        onNavigate={navigate}
        onToggleTheme={() => setDark((d) => !d)}
        onToggleSidebar={toggleSidebar}
        onOpenShortcuts={() => setShortcutsOpen(true)}
      />
      <ShortcutHelpDialog open={shortcutsOpen} onOpenChange={setShortcutsOpen} />
      <Toaster />
    </div>
  )
}

export default App
