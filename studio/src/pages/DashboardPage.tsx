// Copyright (C) <2026> FrameDAG Platform
//
// SPDX-License-Identifier: Apache-2.0

import { useCallback, useEffect, useState } from 'react'
import {
  Activity,
  ArrowRight,
  Cpu,
  GitBranch,
  GraduationCap,
  Play,
  Radio,
  RefreshCw,
  Rocket,
  Sparkles,
  Square,
  TriangleAlert,
  Video,
  X,
} from 'lucide-react'
import { toast } from 'sonner'
import { EmptyState } from '@/components/EmptyState'
import { PageHeader } from '@/components/PageHeader'
import { StatCard } from '@/components/StatCard'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from '@/components/ui/card'
import {
  Table,
  TableBody,
  TableCell,
  TableHead,
  TableHeader,
  TableRow,
} from '@/components/ui/table'
import {
  createDeployment,
  fetchDeployments,
  fetchOverview,
  fetchPipelines,
  fetchWorkers,
  startDeployment,
  stopDeployment,
} from '@/lib/api'
import { useI18n } from '@/i18n/I18nContext'
import type { DeploymentInfo, OverviewStats, WorkerInfo } from '@/lib/types'

interface Props {
  onOpenMonitor: (deploymentId: string) => void
  onNavigate: (tab: string) => void
}

const ONBOARDING_STORAGE_KEY = 'framedag_onboarding_dismissed'

export function DashboardPage({ onOpenMonitor, onNavigate }: Props) {
  const { t } = useI18n()
  const [stats, setStats] = useState<OverviewStats | null>(null)
  const [deployments, setDeployments] = useState<DeploymentInfo[]>([])
  const [workers, setWorkers] = useState<WorkerInfo[]>([])
  const [loading, setLoading] = useState(true)
  const [demoBusy, setDemoBusy] = useState(false)
  const [onboardingDismissed, setOnboardingDismissed] = useState(() => {
    try {
      return localStorage.getItem(ONBOARDING_STORAGE_KEY) === '1'
    } catch {
      return false
    }
  })

  const setDismissed = (dismissed: boolean) => {
    setOnboardingDismissed(dismissed)
    try {
      localStorage.setItem(ONBOARDING_STORAGE_KEY, dismissed ? '1' : '0')
    } catch {
      // ignore storage errors
    }
  }

  const load = useCallback(async () => {
    try {
      const [ov, deps, ws] = await Promise.all([
        fetchOverview(),
        fetchDeployments(),
        fetchWorkers().catch(() => [] as WorkerInfo[]),
      ])
      setStats(ov.stats)
      setDeployments(deps)
      setWorkers(ws)
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to load overview'))
    } finally {
      setLoading(false)
    }
  }, [t])

  useEffect(() => {
    void load()
    const id = window.setInterval(() => void load(), 5000)
    return () => window.clearInterval(id)
  }, [load])

  const handleToggle = async (dep: DeploymentInfo) => {
    try {
      if (dep.status === 'running') {
        await stopDeployment(dep.id)
        toast.success(t('Stopped {name}', { name: dep.name }))
      } else {
        await startDeployment(dep.id)
        toast.success(t('Started {name}', { name: dep.name }))
      }
      await load()
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Operation failed'))
    }
  }

  const handleLaunchDemo = async () => {
    setDemoBusy(true)
    try {
      const existingRunning = deployments.find((d) => d.status === 'running')
      if (existingRunning) {
        onOpenMonitor(existingRunning.id)
        return
      }
      const pipes = await fetchPipelines()
      if (pipes.length === 0) {
        toast.message(t('Create a pipeline first in Inference Orchestration'))
        onNavigate('studio')
        return
      }
      const dep = await createDeployment({
        pipelineId: pipes[0].id,
        name: `${pipes[0].name} (Demo)`,
        autoStart: true,
      })
      toast.success(t('Deployed and started: {name}', { name: dep.name }))
      onOpenMonitor(dep.id)
    } catch (err) {
      toast.error(err instanceof Error ? err.message : t('Failed to launch demo deployment'))
    } finally {
      setDemoBusy(false)
    }
  }

  const runningDeployments = deployments.filter((d) => d.status === 'running').length
  const onlineWorkers = workers.filter((w) => w.status === 'online').length
  const totalFps = workers.reduce((sum, w) => sum + (w.totalFps || 0), 0)

  const kpis = [
    {
      label: t('Online Sources'),
      value: stats ? `${stats.onlineStreams ?? 0} / ${stats.streams ?? 0}` : '—',
      icon: Radio,
      tone: 'green' as const,
      hint: t('{online}/{total} devices · {channels} channels', {
        online: stats?.onlineDevices ?? 0,
        total: stats?.devices ?? 0,
        channels: stats?.deviceChannels ?? 0,
      }),
      onClick: () => onNavigate('sources'),
    },
    {
      label: t('Running Tasks'),
      value: stats ? `${stats.activeDeployments} / ${stats.deployments}` : '—',
      icon: Activity,
      tone: 'brand' as const,
      hint: t('{fps} FPS across {workers} online workers', {
        fps: totalFps.toFixed(1),
        workers: onlineWorkers,
      }),
      onClick: () => onNavigate('monitor'),
    },
    {
      label: t('Pipelines & Models'),
      value: stats ? `${stats.pipelines} / ${stats.models}` : '—',
      icon: GitBranch,
      tone: 'default' as const,
      hint: t('Registered DAG pipelines & model assets'),
      onClick: () => onNavigate('studio'),
    },
    {
      label: t('Alerts / Hard Examples'),
      value: stats ? `${stats.events} / ${stats.hardExamples}` : '—',
      icon: TriangleAlert,
      tone: 'orange' as const,
      hint: t('Samples awaiting triage & feedback'),
      onClick: () => onNavigate('events'),
    },
  ]

  const loopStages = [
    {
      step: '1',
      label: t('Video Sources'),
      meta: stats ? `${stats.onlineStreams ?? 0}/${stats.streams ?? 0} ${t('online')}` : '—',
      tab: 'sources',
      icon: Radio,
    },
    {
      step: '2',
      label: t('DAG Studio'),
      meta: stats ? `${stats.pipelines} ${t('pipelines')}` : '—',
      tab: 'studio',
      icon: GitBranch,
    },
    {
      step: '3',
      label: t('Live Monitor'),
      meta: `${runningDeployments} ${t('running')}`,
      tab: 'monitor',
      icon: Video,
    },
    {
      step: '4',
      label: t('Events & Hard Examples'),
      meta: stats ? `${stats.hardExamples} ${t('pending')}` : '—',
      tab: 'events',
      icon: TriangleAlert,
    },
    {
      step: '5',
      label: t('Training & Models'),
      meta: stats ? `${stats.models} ${t('models')}` : '—',
      tab: 'training',
      icon: GraduationCap,
    },
  ]

  return (
    <div className="space-y-5">
      <PageHeader
        title={t('Platform Overview')}
        description={t('C++20 engine nodes, live inference tasks and hard-example data loop status')}
        actions={
          <>
            {onboardingDismissed && (
              <Button variant="ghost" size="sm" onClick={() => setDismissed(false)}>
                <Sparkles className="size-3.5 text-brand-ink" />
                {t('Quickstart Guide')}
              </Button>
            )}
            <Button variant="outline" size="sm" onClick={() => void load()} disabled={loading}>
              <RefreshCw className={`size-3.5 ${loading ? 'animate-spin' : ''}`} />
              {t('Refresh')}
            </Button>
            <Button
              size="sm"
              className="bg-brand text-white hover:bg-brand-ink dark:text-zinc-950"
              onClick={() => void handleLaunchDemo()}
              disabled={demoBusy}
            >
              <Rocket className="size-3.5" />
              {demoBusy ? t('Launching...') : t('Launch Demo')}
            </Button>
          </>
        }
      />

      {/* Dismissible 3-Step First-Run Onboarding Guide */}
      {!onboardingDismissed && (
        <Card className="border-brand/30 bg-gradient-to-br from-brand-tint/50 via-surface to-surface">
          <CardHeader className="flex flex-row items-start justify-between gap-2 pb-2">
            <div className="space-y-1">
              <div className="flex items-center gap-2">
                <Badge variant="success" className="gap-1">
                  <Sparkles className="size-3" />
                  {t('Quickstart Guide')}
                </Badge>
                <CardTitle className="text-sm">
                  {t('Run your first FrameDAG vision loop in 3 steps')}
                </CardTitle>
              </div>
              <CardDescription>
                {t('Start with the built-in test stream or jump directly into visual DAG orchestration')}
              </CardDescription>
            </div>
            <Button
              variant="ghost"
              size="icon-sm"
              className="size-7 text-ink-3"
              onClick={() => setDismissed(true)}
              title={t('Dismiss guide')}
            >
              <X className="size-3.5" />
            </Button>
          </CardHeader>
          <CardContent className="grid grid-cols-1 gap-3 md:grid-cols-3">
            <div className="flex flex-col justify-between gap-3 rounded-control border border-line bg-surface p-3.5 shadow-hairline">
              <div className="space-y-1">
                <div className="text-[10.5px] font-semibold tracking-wider text-brand-ink uppercase">
                  {t('Step 1')}
                </div>
                <div className="text-[13px] font-semibold text-ink">
                  {t('1-Click Built-in Demo')}
                </div>
                <p className="text-[11.5px] leading-relaxed text-ink-2">
                  {t('Deploy the default pipeline on a built-in stream and view live overlays immediately.')}
                </p>
              </div>
              <Button
                size="sm"
                className="w-full bg-brand text-white hover:bg-brand-ink dark:text-zinc-950"
                disabled={demoBusy}
                onClick={() => void handleLaunchDemo()}
              >
                <Play className="size-3.5" />
                {runningDeployments > 0 ? t('Open Running Monitor') : t('Launch Demo')}
              </Button>
            </div>

            <div className="flex flex-col justify-between gap-3 rounded-control border border-line bg-surface p-3.5 shadow-hairline">
              <div className="space-y-1">
                <div className="text-[10.5px] font-semibold tracking-wider text-brand-ink uppercase">
                  {t('Step 2')}
                </div>
                <div className="text-[13px] font-semibold text-ink">
                  {t('Compose & Step Debug')}
                </div>
                <p className="text-[11.5px] leading-relaxed text-ink-2">
                  {t('Drag operators onto the canvas, press Space to quick-add, and inspect latency in the docked drawer.')}
                </p>
              </div>
              <Button variant="outline" size="sm" className="w-full" onClick={() => onNavigate('studio')}>
                <GitBranch className="size-3.5" />
                {t('Open Inference Orchestration')}
              </Button>
            </div>

            <div className="flex flex-col justify-between gap-3 rounded-control border border-line bg-surface p-3.5 shadow-hairline">
              <div className="space-y-1">
                <div className="text-[10.5px] font-semibold tracking-wider text-brand-ink uppercase">
                  {t('Step 3')}
                </div>
                <div className="text-[13px] font-semibold text-ink">
                  {t('Connect Cameras or Packs')}
                </div>
                <p className="text-[11.5px] leading-relaxed text-ink-2">
                  {t('Scan LAN cameras via ONVIF/SADP/GB28181 or install operator packs for custom models.')}
                </p>
              </div>
              <div className="flex gap-2">
                <Button variant="outline" size="sm" className="flex-1" onClick={() => onNavigate('sources')}>
                  {t('Devices & Streams')}
                </Button>
                <Button variant="outline" size="sm" className="flex-1" onClick={() => onNavigate('packs')}>
                  {t('Packs')}
                </Button>
              </div>
            </div>
          </CardContent>
        </Card>
      )}

      {/* 4 Balanced Clickable Primary KPIs */}
      <div className="grid grid-cols-1 gap-3 sm:grid-cols-2 lg:grid-cols-4">
        {kpis.map((k) => {
          const Icon = k.icon
          return (
            <StatCard
              key={k.label}
              label={k.label}
              value={k.value}
              hint={k.hint}
              tone={k.tone}
              icon={<Icon />}
              onClick={k.onClick}
            />
          )
        })}
      </div>

      {/* Visual Algorithm Development Loop Bar */}
      <Card>
        <CardContent className="p-3.5">
          <div className="mb-2.5 flex items-center justify-between text-xs">
            <span className="font-semibold text-ink">{t('Algorithm Development Loop')}</span>
            <span className="text-[11px] text-ink-3">{t('Click any stage to jump directly')}</span>
          </div>
          <div className="grid grid-cols-1 gap-2 sm:grid-cols-2 lg:grid-cols-5">
            {loopStages.map((stage, idx) => {
              const Icon = stage.icon
              return (
                <button
                  key={stage.tab}
                  type="button"
                  onClick={() => onNavigate(stage.tab)}
                  className="group relative flex items-center gap-2.5 rounded-control border border-line bg-inset px-3 py-2.5 text-left transition-colors hover:border-brand/40 hover:bg-surface"
                >
                  <span className="flex size-7 shrink-0 items-center justify-center rounded-chip bg-surface text-ink-2 shadow-hairline group-hover:text-brand-ink">
                    <Icon className="size-3.5" />
                  </span>
                  <div className="min-w-0 flex-1">
                    <div className="truncate text-xs font-medium text-ink">{stage.label}</div>
                    <div className="truncate font-mono text-[10.5px] text-ink-3">{stage.meta}</div>
                  </div>
                  {idx < loopStages.length - 1 && (
                    <ArrowRight className="hidden size-3 shrink-0 text-ink-3 lg:block" />
                  )}
                </button>
              )
            })}
          </div>
        </CardContent>
      </Card>

      <div className="grid grid-cols-1 items-start gap-4 lg:grid-cols-3">
        <Card className="lg:col-span-2">
          <CardHeader className="flex flex-row flex-wrap items-start justify-between gap-2 pb-2">
            <div className="space-y-1">
              <CardTitle className="flex items-center gap-2">
                {t('Deployments')}
                <Badge variant="secondary" className="font-mono">
                  {runningDeployments} {t('running')}
                </Badge>
              </CardTitle>
              <CardDescription>
                {t('Open Live Monitor to view Canvas overlays, policy gating and hot-updated ROIs')}
              </CardDescription>
            </div>
          </CardHeader>
          <CardContent className="p-0">
            <Table>
              <TableHeader>
                <TableRow>
                  <TableHead className="pl-5">{t('Name')}</TableHead>
                  <TableHead>{t('Bound Stream')}</TableHead>
                  <TableHead>{t('Worker')}</TableHead>
                  <TableHead>{t('Status / Policy')}</TableHead>
                  <TableHead className="pr-5 text-right">{t('Actions')}</TableHead>
                </TableRow>
              </TableHeader>
              <TableBody>
                {deployments.length === 0 ? (
                  <TableRow>
                    <TableCell colSpan={5} className="py-4">
                      <EmptyState
                        compact
                        title={t('No deployments yet. Deploy one from Inference Orchestration.')}
                        action={
                          <div className="flex flex-wrap items-center gap-2">
                            <Button
                              size="sm"
                              className="bg-brand text-white hover:bg-brand-ink dark:text-zinc-950"
                              onClick={() => void handleLaunchDemo()}
                              disabled={demoBusy}
                            >
                              <Rocket className="size-3.5" />
                              {t('Launch Demo')}
                            </Button>
                            <Button size="sm" variant="outline" onClick={() => onNavigate('studio')}>
                              <GitBranch className="size-3.5" />
                              {t('Open Inference Orchestration')}
                            </Button>
                          </div>
                        }
                      />
                    </TableCell>
                  </TableRow>
                ) : (
                  deployments.map((d) => (
                    <TableRow key={d.id}>
                      <TableCell className="pl-5">
                        <div className="text-[13px] font-medium text-ink">{d.name}</div>
                        <div className="mt-0.5 font-mono text-[10.5px] text-ink-3">
                          {d.pipelineId}
                        </div>
                      </TableCell>
                      <TableCell className="font-mono text-[11.5px] text-ink-2">
                        {d.streamId || t('Built-in source')}
                      </TableCell>
                      <TableCell className="font-mono text-[11.5px] text-ink-2">
                        {d.workerId}
                      </TableCell>
                      <TableCell>
                        <div className="flex flex-wrap items-center gap-1.5">
                          <Badge
                            variant={
                              d.status === 'running'
                                ? 'success'
                                : d.status === 'error'
                                  ? 'destructive'
                                  : 'secondary'
                            }
                          >
                            {d.status === 'running'
                              ? t('Running')
                              : d.status === 'error'
                                ? t('Error')
                                : t('Stopped')}
                          </Badge>
                          {d.activationState && d.status === 'running' && (
                            <Badge variant="outline" className="font-mono text-[10px]">
                              {d.activationState}
                            </Badge>
                          )}
                        </div>
                      </TableCell>
                      <TableCell className="pr-5 text-right">
                        <div className="inline-flex items-center gap-1.5">
                          <Button
                            variant="outline"
                            size="sm"
                            className="h-7 px-2 text-[11px]"
                            onClick={() => void handleToggle(d)}
                          >
                            {d.status === 'running' ? (
                              <>
                                <Square className="size-3" />
                                {t('Stop')}
                              </>
                            ) : (
                              <>
                                <Play className="size-3" />
                                {t('Start')}
                              </>
                            )}
                          </Button>
                          <Button
                            size="sm"
                            variant="secondary"
                            className="h-7 px-2 text-[11px]"
                            onClick={() => onOpenMonitor(d.id)}
                          >
                            <Video className="size-3" />
                            {t('Monitor')}
                          </Button>
                        </div>
                      </TableCell>
                    </TableRow>
                  ))
                )}
              </TableBody>
            </Table>
          </CardContent>
        </Card>

        <Card>
          <CardHeader className="pb-2">
            <CardTitle className="flex items-center justify-between gap-2">
              <span className="flex items-center gap-2">
                <Cpu className="size-4 text-ink-3" />
                {t('Compute Nodes (Workers)')}
              </span>
              <Badge variant={onlineWorkers > 0 ? 'success' : 'secondary'}>
                {onlineWorkers} / {workers.length} {t('online')}
              </Badge>
            </CardTitle>
            <CardDescription>{t('C++20 engine + plugin SDK workers + Python sandbox')}</CardDescription>
          </CardHeader>
          <CardContent className="space-y-2.5">
            {workers.length === 0 ? (
              <EmptyState
                compact
                icon={<Cpu />}
                title={t('No online Worker nodes')}
                description={t('Start a Worker with plugin directories to expose operators and backends.')}
              />
            ) : (
              workers.map((w) => (
                <div
                  key={w.id}
                  className="space-y-2.5 rounded-control bg-inset p-3 shadow-hairline"
                >
                  <div className="flex items-center justify-between gap-2">
                    <div className="flex min-w-0 items-center gap-2 text-[13px] font-medium text-ink">
                      <Cpu className="size-3.5 shrink-0 text-ink-3" />
                      <span className="truncate font-mono text-xs">{w.id}</span>
                    </div>
                    <Badge variant={w.status === 'online' ? 'success' : 'secondary'}>
                      {w.status === 'online' ? t('Online') : t('Offline')}
                    </Badge>
                  </div>
                  <div className="grid grid-cols-3 gap-2 text-[11px] text-ink-2 tabular-nums">
                    <div className="rounded-chip bg-surface px-2 py-1.5 shadow-hairline">
                      <div className="text-[9.5px] tracking-wide text-ink-3 uppercase">
                        {t('Operators')}
                      </div>
                      <div className="mt-0.5 text-[13px] font-semibold text-ink">{w.operatorCount}</div>
                    </div>
                    <div className="rounded-chip bg-surface px-2 py-1.5 shadow-hairline">
                      <div className="text-[9.5px] tracking-wide text-ink-3 uppercase">
                        {t('Tasks')}
                      </div>
                      <div className="mt-0.5 text-[13px] font-semibold text-ink">
                        {w.activeDeployments}
                      </div>
                    </div>
                    <div className="rounded-chip bg-surface px-2 py-1.5 shadow-hairline">
                      <div className="text-[9.5px] tracking-wide text-ink-3 uppercase">FPS</div>
                      <div className="mt-0.5 text-[13px] font-semibold text-ink">
                        {w.totalFps.toFixed(1)}
                      </div>
                    </div>
                  </div>
                  <div className="flex flex-wrap gap-1">
                    {w.backends.map((b) => (
                      <Badge key={b} variant="outline" className="bg-surface font-mono text-[10px]">
                        {b}
                      </Badge>
                    ))}
                  </div>
                </div>
              ))
            )}
          </CardContent>
        </Card>
      </div>
    </div>
  )
}
