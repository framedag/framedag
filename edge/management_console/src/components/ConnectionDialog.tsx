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
import { useI18n } from '@/i18n/I18nContext'
import { FrameDAGManagementClient } from '@/lib/api'
import type { EndpointConfig } from '@/lib/types'

export function ConnectionDialog() {
  const { t } = useI18n()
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
      setTestResult({ ok: true, msg: t('Demo mode is enabled (no real backend connection required)') })
      return
    }
    setTesting(true)
    setTestResult(null)
    try {
      const probe = new FrameDAGManagementClient(draft, { getBearerToken: () => null })
      const health = await probe.checkHealth()
      if (!health.ok) {
        setTestResult({ ok: false, msg: t('Health check failed: {error}', { error: health.error ?? t('Unable to connect') }) })
        return
      }
      const authCfg = await probe.getAuthConfig()
      setTestResult({
        ok: true,
        msg: t('Connected ({latency}ms), issuer={issuer}, OIDC={oidc}', {
          latency: health.latencyMs,
          issuer: authCfg.issuer,
          oidc: authCfg.oidc?.enabled ? t('enabled') : t('disabled'),
        }),
      })
    } catch (err) {
      setTestResult({
        ok: false,
        msg: err instanceof Error ? t('Probe failed: {error}', { error: err.message }) : t('Probe failed'),
      })
    } finally {
      setTesting(false)
    }
  }

  const handleSave = () => {
    updateConfig(draft)
    setConnectionDialogOpen(false)
    toast.success(draft.demoMode ? t('Switched to Demo Mode') : t('Endpoint configuration saved'))
  }

  return (
    <Dialog open={connectionDialogOpen} onOpenChange={setConnectionDialogOpen}>
      <DialogContent className="sm:max-w-[480px]">
        <DialogHeader>
          <DialogTitle className="flex items-center gap-2">
            <PlugZap className="size-4" />
            {t('Endpoint Connection Settings')}
          </DialogTitle>
          <DialogDescription>
            {t('Configure the C++20 framedag_management_api and Portal URLs. No secrets are stored in localStorage.')}
          </DialogDescription>
        </DialogHeader>

        <div className="space-y-4 py-1">
          <div className="flex items-center justify-between rounded-lg border bg-muted/40 px-4 py-3">
            <div className="space-y-0.5">
              <Label htmlFor="conn-demo-mode" className="text-sm font-medium">
                {t('Demo Mode (local mock data)')}
              </Label>
              <p className="text-xs text-muted-foreground">
                {t('Preview all pages and JWT/API Key flows without a running backend')}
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
              <Label htmlFor="conn-api-url">{t('Management API URL')}</Label>
              <Input
                id="conn-api-url"
                value={draft.apiBaseUrl}
                onChange={(e) => setDraft((d) => ({ ...d, apiBaseUrl: e.target.value }))}
                placeholder={t('/framedag-api or http://127.0.0.1:3000')}
                className="font-mono text-xs"
                disabled={draft.demoMode}
              />
            </div>

            <div className="grid gap-1.5">
              <Label htmlFor="conn-portal-url">{t('Portal URL (for WHIP/WHEP and metrics scraping)')}</Label>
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
            {t('Test Connection')}
          </Button>
          <div className="flex gap-2 justify-end">
            <Button type="button" variant="ghost" onClick={() => setConnectionDialogOpen(false)}>
              {t('Cancel')}
            </Button>
            <Button type="button" onClick={handleSave} id="btn-save-connection">
              {t('Save and Apply')}
            </Button>
          </div>
        </DialogFooter>
      </DialogContent>
    </Dialog>
  )
}
