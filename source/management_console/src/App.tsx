import { useState } from 'react'

import { AppShell, type NavPage } from '@/components/AppShell'
import { ConnectionDialog } from '@/components/ConnectionDialog'
import { Toaster } from '@/components/ui/sonner'
import { TooltipProvider } from '@/components/ui/tooltip'
import { ConsoleProvider, useConsole } from '@/context/ConsoleContext'
import { I18nProvider, useI18n } from '@/i18n/I18nContext'
import { ApiKeysPage } from '@/pages/ApiKeysPage'
import { LoginPage } from '@/pages/LoginPage'
import { MetricsPage } from '@/pages/MetricsPage'
import { OverviewPage } from '@/pages/OverviewPage'
import { RoomDetailPage } from '@/pages/RoomDetailPage'
import { RoomsPage } from '@/pages/RoomsPage'

const PAGE_META: Record<NavPage, { breadcrumb: string; title: string }> = {
  overview: { breadcrumb: 'Control Plane', title: 'Cluster Overview' },
  rooms: { breadcrumb: 'Control Plane', title: 'Room Management' },
  apikeys: { breadcrumb: 'Security', title: 'API Keys & Audit' },
  metrics: { breadcrumb: 'Observability', title: 'Metrics' },
}

function ConsoleApp() {
  const { theme, initializing, isAuthenticated } = useConsole()
  const { t } = useI18n()
  const [navPage, setNavPage] = useState<NavPage>('overview')
  const [selectedRoomId, setSelectedRoomId] = useState<string | null>(null)

  const handleNavigate = (page: NavPage) => {
    setSelectedRoomId(null)
    setNavPage(page)
  }

  const handleOpenRoom = (roomId: string) => {
    setNavPage('rooms')
    setSelectedRoomId(roomId)
  }

  const meta = selectedRoomId
    ? { breadcrumb: t('Room Management'), title: selectedRoomId }
    : PAGE_META[navPage]

  if (initializing) {
    return (
      <div className="min-h-screen w-full bg-background text-muted-foreground flex items-center justify-center text-sm">
        {t('Verifying session...')}
      </div>
    )
  }

  if (!isAuthenticated) {
    return (
      <>
        <LoginPage />
        <ConnectionDialog />
        <Toaster theme={theme} />
      </>
    )
  }

  return (
    <>
      <AppShell
        activePage={navPage}
        onNavigate={handleNavigate}
        breadcrumb={t(meta.breadcrumb)}
        pageTitle={t(meta.title)}
      >
        {selectedRoomId ? (
          <RoomDetailPage
            roomId={selectedRoomId}
            onBack={() => setSelectedRoomId(null)}
          />
        ) : navPage === 'overview' ? (
          <OverviewPage
            onOpenRoom={handleOpenRoom}
            onNavigateRooms={() => handleNavigate('rooms')}
            onNavigateApiKeys={() => handleNavigate('apikeys')}
            onNavigateMetrics={() => handleNavigate('metrics')}
          />
        ) : navPage === 'rooms' ? (
          <RoomsPage onOpenRoom={handleOpenRoom} />
        ) : navPage === 'apikeys' ? (
          <ApiKeysPage />
        ) : (
          <MetricsPage />
        )}
      </AppShell>
      <ConnectionDialog />
      <Toaster theme={theme} />
    </>
  )
}

export default function App() {
  return (
    <I18nProvider>
      <TooltipProvider delayDuration={200}>
        <ConsoleProvider>
          <ConsoleApp />
        </ConsoleProvider>
      </TooltipProvider>
    </I18nProvider>
  )
}
