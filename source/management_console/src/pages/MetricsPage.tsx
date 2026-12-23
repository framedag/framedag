import { useCallback, useEffect, useMemo, useState } from 'react'
import { Activity, Code2, RefreshCw, Search, Table as TableIcon } from 'lucide-react'

import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from '@/components/ui/card'
import { Input } from '@/components/ui/input'
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select'
import { Skeleton } from '@/components/ui/skeleton'
import {
  Table,
  TableBody,
  TableCell,
  TableHead,
  TableHeader,
  TableRow,
} from '@/components/ui/table'
import { useConsole } from '@/context/ConsoleContext'
import { parsePrometheusText } from '@/lib/prometheus'
import type { PrometheusMetric } from '@/lib/types'
import { formatNumber } from '@/lib/utils'

export function MetricsPage() {
  const { client, config, refreshKey } = useConsole()
  const [loading, setLoading] = useState(true)
  const [rawApi, setRawApi] = useState('')
  const [rawPortal, setRawPortal] = useState('')
  const [portalError, setPortalError] = useState<string | null>(null)
  const [apiError, setApiError] = useState<string | null>(null)

  const [search, setSearch] = useState('')
  const [sourceFilter, setSourceFilter] = useState<'all' | 'management_api' | 'portal'>('all')
  const [typeFilter, setTypeFilter] = useState<string>('all')
  const [autoInterval, setAutoInterval] = useState<'off' | '5' | '15'>('off')
  const [viewMode, setViewMode] = useState<'table' | 'raw'>('table')
  const [lastUpdated, setLastUpdated] = useState<string | null>(null)

  const fetchMetrics = useCallback(async () => {
    setLoading(true)
    try {
      const [apiRes, portalRes] = await Promise.allSettled([
        client.getMetrics(),
        client.getPortalMetrics(),
      ])

      if (apiRes.status === 'fulfilled') {
        setRawApi(apiRes.value)
        setApiError(null)
      } else {
        setRawApi('')
        setApiError(apiRes.reason instanceof Error ? apiRes.reason.message : '抓取失败')
      }

      if (portalRes.status === 'fulfilled') {
        setRawPortal(portalRes.value)
        setPortalError(null)
      } else {
        setRawPortal('')
        setPortalError(portalRes.reason instanceof Error ? portalRes.reason.message : 'Portal 不可达')
      }

      setLastUpdated(new Date().toLocaleTimeString('zh-CN'))
    } finally {
      setLoading(false)
    }
  }, [client])

  useEffect(() => {
    void fetchMetrics()
  }, [fetchMetrics, refreshKey])

  useEffect(() => {
    if (autoInterval === 'off') return
    const ms = Number(autoInterval) * 1000
    const timer = window.setInterval(() => {
      void fetchMetrics()
    }, ms)
    return () => window.clearInterval(timer)
  }, [autoInterval, fetchMetrics])

  const allMetrics = useMemo<PrometheusMetric[]>(() => {
    const out: PrometheusMetric[] = []
    if (rawApi) out.push(...parsePrometheusText(rawApi, 'management_api'))
    if (rawPortal) out.push(...parsePrometheusText(rawPortal, 'portal'))
    return out
  }, [rawApi, rawPortal])

  const filtered = useMemo(() => {
    const q = search.trim().toLowerCase()
    return allMetrics.filter((m) => {
      if (sourceFilter !== 'all' && m.source !== sourceFilter) return false
      if (typeFilter !== 'all' && m.type !== typeFilter) return false
      if (q && !m.rawName.toLowerCase().includes(q) && !m.help.toLowerCase().includes(q)) {
        return false
      }
      return true
    })
  }, [allMetrics, search, sourceFilter, typeFilter])

  const combinedRaw = useMemo(() => {
    const chunks: string[] = []
    if (sourceFilter === 'all' || sourceFilter === 'management_api') {
      if (rawApi) chunks.push(`# === Source: management_api (${config.apiBaseUrl}/metrics) ===\n${rawApi.trim()}`)
    }
    if (sourceFilter === 'all' || sourceFilter === 'portal') {
      if (rawPortal) chunks.push(`# === Source: portal (${config.portalBaseUrl}/metrics) ===\n${rawPortal.trim()}`)
    }
    return chunks.join('\n\n')
  }, [rawApi, rawPortal, sourceFilter, config.apiBaseUrl, config.portalBaseUrl])

  return (
    <div className="space-y-6">
      {/* Header */}
      <div className="flex flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
        <div>
          <h1 className="text-2xl font-semibold tracking-tight">监控指标</h1>
          <p className="text-sm text-muted-foreground mt-1">
            实时抓取并解析 Management API 与 Portal 暴露的 Prometheus 指标。
          </p>
        </div>
        <div className="flex flex-wrap items-center gap-2">
          <Select value={autoInterval} onValueChange={(v) => setAutoInterval(v as 'off' | '5' | '15')}>
            <SelectTrigger className="w-[164px]">
              <SelectValue placeholder="自动刷新" />
            </SelectTrigger>
            <SelectContent>
              <SelectItem value="off">自动刷新：关闭</SelectItem>
              <SelectItem value="5">每 5 秒刷新</SelectItem>
              <SelectItem value="15">每 15 秒刷新</SelectItem>
            </SelectContent>
          </Select>
          <Button variant="outline" onClick={() => void fetchMetrics()}>
            <RefreshCw className="size-4" />
            立即抓取
          </Button>
        </div>
      </div>

      {/* Source Status Cards */}
      <div className="grid grid-cols-1 gap-4 md:grid-cols-2">
        <Card>
          <CardHeader className="pb-2">
            <div className="flex items-center justify-between">
              <CardTitle className="text-sm font-medium">Management API /metrics</CardTitle>
              <Badge variant={apiError ? 'destructive' : 'success'}>
                {apiError ? '不可用' : '正常'}
              </Badge>
            </div>
            <CardDescription className="font-mono text-xs truncate">
              {config.demoMode ? 'local://mock-api/metrics' : `${config.apiBaseUrl}/metrics`}
            </CardDescription>
          </CardHeader>
          <CardContent className="text-xs text-muted-foreground tabular-nums">
            {apiError ? apiError : `解析出 ${parsePrometheusText(rawApi, 'management_api').length} 条时间序列`}
          </CardContent>
        </Card>

        <Card>
          <CardHeader className="pb-2">
            <div className="flex items-center justify-between">
              <CardTitle className="text-sm font-medium">Portal /metrics</CardTitle>
              <Badge variant={portalError ? 'warning' : 'success'}>
                {portalError ? '未启动/不可达' : '正常'}
              </Badge>
            </div>
            <CardDescription className="font-mono text-xs truncate">
              {config.demoMode ? 'local://mock-portal/metrics' : `${config.portalBaseUrl}/metrics`}
            </CardDescription>
          </CardHeader>
          <CardContent className="text-xs text-muted-foreground tabular-nums">
            {portalError ? portalError : `解析出 ${parsePrometheusText(rawPortal, 'portal').length} 条时间序列`}
          </CardContent>
        </Card>
      </div>

      {/* Filter Toolbar */}
      <div className="flex flex-col gap-3 lg:flex-row lg:items-center lg:justify-between">
        <div className="flex flex-wrap items-center gap-2 flex-1">
          <div className="relative w-full sm:w-64">
            <Search className="size-4 text-muted-foreground absolute left-3 top-1/2 -translate-y-1/2" />
            <Input
              placeholder="搜索指标名或说明..."
              value={search}
              onChange={(e) => setSearch(e.target.value)}
              className="pl-9"
            />
          </div>
          <Select value={sourceFilter} onValueChange={(v) => setSourceFilter(v as typeof sourceFilter)}>
            <SelectTrigger className="w-[155px]">
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              <SelectItem value="all">全部数据源</SelectItem>
              <SelectItem value="management_api">Management API</SelectItem>
              <SelectItem value="portal">Portal</SelectItem>
            </SelectContent>
          </Select>
          <Select value={typeFilter} onValueChange={setTypeFilter}>
            <SelectTrigger className="w-[130px]">
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              <SelectItem value="all">全部类型</SelectItem>
              <SelectItem value="counter">counter</SelectItem>
              <SelectItem value="gauge">gauge</SelectItem>
              <SelectItem value="histogram">histogram</SelectItem>
              <SelectItem value="summary">summary</SelectItem>
            </SelectContent>
          </Select>
        </div>

        <div className="flex items-center gap-2">
          {lastUpdated && (
            <span className="text-xs text-muted-foreground tabular-nums hidden sm:inline">
              更新于 {lastUpdated}
            </span>
          )}
          <div className="inline-flex rounded-md border p-0.5 bg-muted/40">
            <button
              type="button"
              onClick={() => setViewMode('table')}
              className={`inline-flex items-center gap-1 rounded px-2.5 py-1 text-xs font-medium cursor-pointer transition-colors ${
                viewMode === 'table' ? 'bg-background text-foreground shadow-xs' : 'text-muted-foreground'
              }`}
            >
              <TableIcon className="size-3.5" /> 表格
            </button>
            <button
              type="button"
              onClick={() => setViewMode('raw')}
              className={`inline-flex items-center gap-1 rounded px-2.5 py-1 text-xs font-medium cursor-pointer transition-colors ${
                viewMode === 'raw' ? 'bg-background text-foreground shadow-xs' : 'text-muted-foreground'
              }`}
            >
              <Code2 className="size-3.5" /> Raw 文本
            </button>
          </div>
        </div>
      </div>

      {/* Content */}
      <Card>
        <CardContent className="p-0">
          {loading && allMetrics.length === 0 ? (
            <div className="space-y-3 p-6">
              <Skeleton className="h-9 w-full" />
              <Skeleton className="h-9 w-full" />
              <Skeleton className="h-9 w-full" />
            </div>
          ) : viewMode === 'raw' ? (
            <pre className="overflow-x-auto p-4 font-mono text-xs leading-relaxed text-foreground bg-muted/20 rounded-xl max-h-[560px]">
              {combinedRaw || '# 暂无指标数据'}
            </pre>
          ) : filtered.length === 0 ? (
            <div className="flex flex-col items-center justify-center py-12 text-center px-6">
              <Activity className="size-8 text-muted-foreground/50 mb-2" />
              <p className="text-sm font-medium">没有匹配的监控指标</p>
            </div>
          ) : (
            <Table>
              <TableHeader>
                <TableRow>
                  <TableHead>指标名称与标签</TableHead>
                  <TableHead>来源</TableHead>
                  <TableHead>类型</TableHead>
                  <TableHead className="text-right">当前值</TableHead>
                  <TableHead className="hidden md:table-cell">说明</TableHead>
                </TableRow>
              </TableHeader>
              <TableBody>
                {filtered.map((m, idx) => (
                  <TableRow key={`${m.source}-${m.rawName}-${idx}`}>
                    <TableCell className="font-mono text-xs break-all max-w-[360px]">
                      {m.rawName}
                    </TableCell>
                    <TableCell>
                      <Badge variant="outline" className="font-mono text-[10px]">
                        {m.source}
                      </Badge>
                    </TableCell>
                    <TableCell>
                      <Badge variant="secondary" className="font-mono text-[10px]">
                        {m.type}
                      </Badge>
                    </TableCell>
                    <TableCell className="text-right font-mono tabular-nums font-medium">
                      {formatNumber(m.value)}
                    </TableCell>
                    <TableCell className="hidden md:table-cell text-xs text-muted-foreground max-w-[300px] truncate">
                      {m.help || '—'}
                    </TableCell>
                  </TableRow>
                ))}
              </TableBody>
            </Table>
          )}
        </CardContent>
      </Card>
    </div>
  )
}
