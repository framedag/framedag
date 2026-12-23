import { useEffect, useState } from 'react'
import { CheckCircle2, Loader2, PlugZap, XCircle } from 'lucide-react'
import { toast } from 'sonner'

import { Button } from '@/components/ui/button'
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from '@/components/ui/dialog'
import { Input } from '@/components/ui/input'
import { Label } from '@/components/ui/label'
import { Separator } from '@/components/ui/separator'
import { Switch } from '@/components/ui/switch'
import { useConsole } from '@/context/ConsoleContext'
import { FrameDAGManagementClient } from '@/lib/api'
import type { EndpointConfig } from '@/lib/types'

export function ConnectionDialog() {
  const { config, updateConfig, connectionDialogOpen, setConnectionDialogOpen } = useConsole()
  const [draft, setDraft] = useState<EndpointConfig>(config)
  const [testing, setTesting] = useState(false)
  const [testResult, setTestResult] = useState<{ ok: boolean; msg: string } | null>(null)

  useEffect(() => {
    if (connectionDialogOpen) {
      setDraft(config)
      setTestResult(null)
    }
  }, [connectionDialogOpen, config])

  const handleTest = async () => {
    if (draft.demoMode) {
      setTestResult({ ok: true, msg: '演示模式已启用（无需连接真实后端）' })
      return
    }
    setTesting(true)
    setTestResult(null)
    try {
      const probe = new FrameDAGManagementClient(draft, { getBearerToken: () => null })
      const health = await probe.checkHealth()
      if (!health.ok) {
        setTestResult({ ok: false, msg: `健康检查失败：${health.error ?? '无法连接'}` })
        return
      }
      const authCfg = await probe.getAuthConfig()
      setTestResult({
        ok: true,
        msg: `连接成功 (${health.latencyMs}ms)，issuer=${authCfg.issuer}，OIDC=${authCfg.oidc?.enabled ? '已启用' : '未启用'}`,
      })
    } catch (err) {
      setTestResult({
        ok: false,
        msg: err instanceof Error ? `探测失败：${err.message}` : '探测失败',
      })
    } finally {
      setTesting(false)
    }
  }

  const handleSave = () => {
    updateConfig(draft)
    setConnectionDialogOpen(false)
    toast.success(draft.demoMode ? '已切换到演示模式' : '端点配置已保存')
  }

  return (
    <Dialog open={connectionDialogOpen} onOpenChange={setConnectionDialogOpen}>
      <DialogContent className="sm:max-w-[480px]">
        <DialogHeader>
          <DialogTitle className="flex items-center gap-2">
            <PlugZap className="size-4" />
            端点连接设置
          </DialogTitle>
          <DialogDescription>
            配置 C++20 framedag_management_api 与 Portal 地址；此配置不含任何密钥，不会将凭据写入 localStorage。
          </DialogDescription>
        </DialogHeader>

        <div className="space-y-4 py-1">
          <div className="flex items-center justify-between rounded-lg border bg-muted/40 px-4 py-3">
            <div className="space-y-0.5">
              <Label htmlFor="conn-demo-mode" className="text-sm font-medium">
                演示模式（本地 Mock 数据）
              </Label>
              <p className="text-xs text-muted-foreground">
                未启动服务端时可预览全部页面与 JWT/API Key 流程
              </p>
            </div>
            <Switch
              id="conn-demo-mode"
              checked={draft.demoMode}
              onCheckedChange={(checked) => setDraft((d) => ({ ...d, demoMode: checked }))}
            />
          </div>

          <Separator />

          <div className="grid gap-3.5">
            <div className="grid gap-1.5">
              <Label htmlFor="conn-api-url">Management API 地址</Label>
              <Input
                id="conn-api-url"
                value={draft.apiBaseUrl}
                onChange={(e) => setDraft((d) => ({ ...d, apiBaseUrl: e.target.value }))}
                placeholder="/framedag-api 或 http://127.0.0.1:3000"
                className="font-mono text-xs"
                disabled={draft.demoMode}
              />
            </div>

            <div className="grid gap-1.5">
              <Label htmlFor="conn-portal-url">Portal 地址（用于 WHIP/WHEP 与指标采集）</Label>
              <Input
                id="conn-portal-url"
                value={draft.portalBaseUrl}
                onChange={(e) => setDraft((d) => ({ ...d, portalBaseUrl: e.target.value }))}
                placeholder="http://127.0.0.1:8080"
                className="font-mono text-xs"
                disabled={draft.demoMode}
              />
            </div>
          </div>

          {testResult && (
            <div
              className={`flex items-start gap-2 rounded-md border px-3 py-2 text-xs ${
                testResult.ok
                  ? 'border-emerald-500/30 bg-emerald-500/10 text-emerald-700 dark:text-emerald-400'
                  : 'border-destructive/30 bg-destructive/10 text-destructive'
              }`}
            >
              {testResult.ok ? (
                <CheckCircle2 className="mt-0.5 size-3.5 shrink-0" />
              ) : (
                <XCircle className="mt-0.5 size-3.5 shrink-0" />
              )}
              <span>{testResult.msg}</span>
            </div>
          )}
        </div>

        <DialogFooter className="gap-2 sm:justify-between">
          <Button
            type="button"
            variant="outline"
            onClick={handleTest}
            disabled={testing}
            id="btn-test-connection"
          >
            {testing && <Loader2 className="size-3.5 animate-spin" />}
            测试端点连通性
          </Button>
          <div className="flex gap-2 justify-end">
            <Button type="button" variant="ghost" onClick={() => setConnectionDialogOpen(false)}>
              取消
            </Button>
            <Button type="button" onClick={handleSave} id="btn-save-connection">
              保存并应用
            </Button>
          </div>
        </DialogFooter>
      </DialogContent>
    </Dialog>
  )
}
