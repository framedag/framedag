import { useState } from 'react'
import {
  Activity,
  ChevronRight,
  KeyRound,
  LayoutDashboard,
  LogOut,
  Menu,
  Moon,
  RefreshCw,
  Settings2,
  Sun,
  Video,
  X,
} from 'lucide-react'

import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Separator } from '@/components/ui/separator'
import { useConsole } from '@/context/ConsoleContext'
import { cn } from '@/lib/utils'

export type NavPage = 'overview' | 'rooms' | 'apikeys' | 'metrics'

interface AppShellProps {
  activePage: NavPage
  onNavigate: (page: NavPage) => void
  breadcrumb?: string
  pageTitle: string
  children: React.ReactNode
}

const NAV_ITEMS: Array<{ id: NavPage; label: string; icon: React.ComponentType<{ className?: string }> }> = [
  { id: 'overview', label: '集群总览', icon: LayoutDashboard },
  { id: 'rooms', label: '房间管理', icon: Video },
  { id: 'apikeys', label: 'API Keys', icon: KeyRound },
  { id: 'metrics', label: '监控指标', icon: Activity },
]

export function AppShell({ activePage, onNavigate, breadcrumb, pageTitle, children }: AppShellProps) {
  const {
    config,
    user,
    status,
    latencyMs,
    theme,
    toggleTheme,
    setConnectionDialogOpen,
    triggerRefresh,
    logout,
  } = useConsole()
  const [mobileOpen, setMobileOpen] = useState(false)

  const statusBadge = (() => {
    switch (status) {
      case 'connected':
        return (
          <Badge variant="success" className="gap-1.5 cursor-pointer">
            <span className="size-1.5 rounded-full bg-emerald-500" />
            已连接{latencyMs !== null ? ` · ${latencyMs}ms` : ''}
          </Badge>
        )
      case 'demo':
        return (
          <Badge variant="info" className="gap-1.5 cursor-pointer">
            <span className="size-1.5 rounded-full bg-sky-500" />
            演示模式
          </Badge>
        )
      case 'checking':
        return (
          <Badge variant="secondary" className="gap-1.5 cursor-pointer">
            <span className="size-1.5 rounded-full bg-muted-foreground animate-pulse" />
            连接检测中
          </Badge>
        )
      default:
        return (
          <Badge variant="destructive" className="gap-1.5 cursor-pointer">
            <span className="size-1.5 rounded-full bg-destructive" />
            未连接
          </Badge>
        )
    }
  })()

  const sidebarContent = (
    <div className="flex h-full flex-col bg-sidebar text-sidebar-foreground">
      {/* Brand */}
      <div className="flex h-14 items-center gap-2.5 px-4 border-b border-sidebar-border shrink-0">
        <div className="flex size-7 items-center justify-center rounded-md bg-primary text-primary-foreground text-xs font-bold tracking-tight">
          O
        </div>
        <div className="flex flex-col leading-none">
          <span className="text-sm font-semibold tracking-tight text-foreground">OWT Console</span>
          <span className="text-[11px] text-muted-foreground mt-0.5">C++20 · WebRTC M161</span>
        </div>
        <button
          type="button"
          className="ml-auto lg:hidden text-muted-foreground hover:text-foreground cursor-pointer"
          onClick={() => setMobileOpen(false)}
          aria-label="关闭菜单"
        >
          <X className="size-4" />
        </button>
      </div>

      {/* Navigation */}
      <nav className="flex-1 space-y-1 p-3" aria-label="主导航">
        <div className="px-2.5 pb-1.5 pt-1 text-[11px] font-medium uppercase tracking-wider text-muted-foreground">
          控制面管理
        </div>
        {NAV_ITEMS.map((item) => {
          const Icon = item.icon
          const active = activePage === item.id
          return (
            <button
              key={item.id}
              type="button"
              id={`nav-${item.id}`}
              onClick={() => {
                onNavigate(item.id)
                setMobileOpen(false)
              }}
              className={cn(
                'flex w-full items-center gap-2.5 rounded-md px-2.5 py-2 text-sm font-medium transition-colors cursor-pointer',
                active
                  ? 'bg-sidebar-accent text-sidebar-accent-foreground'
                  : 'text-sidebar-foreground hover:bg-sidebar-accent/60 hover:text-foreground',
              )}
            >
              <Icon className="size-4 shrink-0 opacity-85" />
              <span>{item.label}</span>
            </button>
          )
        })}
      </nav>

      {/* Active identity & endpoint footer */}
      <div className="p-3 border-t border-sidebar-border shrink-0 space-y-2">
        <div className="rounded-lg border border-sidebar-border bg-muted/40 p-2.5 text-xs space-y-1">
          <div className="flex items-center justify-between gap-2">
            <span className="font-medium text-foreground truncate">{user?.name ?? '—'}</span>
            <Badge variant="outline" className="font-mono text-[10px] shrink-0">
              {user?.kind === 'oidc_user'
                ? 'OIDC'
                : user?.kind === 'api_key'
                  ? 'API Key'
                  : 'Admin'}
            </Badge>
          </div>
          <div className="font-mono text-[11px] text-muted-foreground truncate" title={config.apiBaseUrl}>
            {config.demoMode ? 'local://mock-cluster' : config.apiBaseUrl}
          </div>
        </div>
        <div className="flex gap-1.5">
          <Button
            type="button"
            variant="outline"
            size="sm"
            className="flex-1 justify-start"
            id="btn-open-connection"
            onClick={() => {
              setConnectionDialogOpen(true)
              setMobileOpen(false)
            }}
          >
            <Settings2 className="size-3.5" />
            端点
          </Button>
          <Button
            type="button"
            variant="ghost"
            size="sm"
            id="btn-logout"
            onClick={() => void logout()}
            title="退出登录"
          >
            <LogOut className="size-3.5" />
            退出
          </Button>
        </div>
      </div>
    </div>
  )

  return (
    <div className="flex min-h-screen w-full bg-background text-foreground">
      <aside className="hidden lg:fixed lg:inset-y-0 lg:left-0 lg:flex lg:w-60 lg:flex-col border-r border-sidebar-border z-20">
        {sidebarContent}
      </aside>

      {mobileOpen && (
        <div className="fixed inset-0 z-40 lg:hidden flex">
          <div
            className="fixed inset-0 bg-black/50 backdrop-blur-[1px]"
            onClick={() => setMobileOpen(false)}
          />
          <aside className="relative z-50 w-64 max-w-[80vw] border-r border-sidebar-border shadow-xl">
            {sidebarContent}
          </aside>
        </div>
      )}

      <div className="flex flex-1 flex-col lg:pl-60 min-w-0">
        <header className="sticky top-0 z-10 flex h-14 items-center gap-3 border-b bg-background/95 backdrop-blur supports-[backdrop-filter]:bg-background/80 px-4 lg:px-6 shrink-0">
          <Button
            type="button"
            variant="ghost"
            size="icon-sm"
            className="lg:hidden"
            onClick={() => setMobileOpen(true)}
            aria-label="打开菜单"
          >
            <Menu className="size-4" />
          </Button>

          <div className="flex items-center gap-1.5 min-w-0 text-sm">
            {breadcrumb && (
              <>
                <span className="text-muted-foreground hidden sm:inline truncate">{breadcrumb}</span>
                <ChevronRight className="size-3.5 text-muted-foreground hidden sm:inline shrink-0" />
              </>
            )}
            <span className="font-medium text-foreground truncate">{pageTitle}</span>
          </div>

          <div className="ml-auto flex items-center gap-2">
            <button
              type="button"
              onClick={() => setConnectionDialogOpen(true)}
              id="btn-status-pill"
              className="outline-none"
            >
              {statusBadge}
            </button>
            <Separator orientation="vertical" className="h-5 mx-0.5 hidden sm:block" />
            <Button
              type="button"
              variant="ghost"
              size="icon-sm"
              onClick={triggerRefresh}
              title="刷新数据"
              id="btn-global-refresh"
            >
              <RefreshCw className="size-4" />
            </Button>
            <Button
              type="button"
              variant="ghost"
              size="icon-sm"
              onClick={toggleTheme}
              title={theme === 'dark' ? '切换为浅色模式' : '切换为深色模式'}
              id="btn-theme-toggle"
            >
              {theme === 'dark' ? <Sun className="size-4" /> : <Moon className="size-4" />}
            </Button>
          </div>
        </header>

        <main className="flex-1 px-4 py-6 lg:px-6 max-w-[1400px] w-full mx-auto">{children}</main>
      </div>
    </div>
  )
}
