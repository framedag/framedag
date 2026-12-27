// Copyright (C) <2026> FrameDAG Platform
//
// SPDX-License-Identifier: Apache-2.0

export type AppTab =
  | 'overview'
  | 'studio'
  | 'monitor'
  | 'sources'
  | 'media'
  | 'events'
  | 'training'
  | 'registry'
  | 'reconstruction'
  | 'settings'

export type SourcesSubTab = 'devices' | 'streams'
export type RegistrySubTab = 'models' | 'packs'
export type SettingsSubTab = 'workers' | 'policies' | 'keys' | 'audit' | 'metrics' | 'framedag'

export interface AppRoute {
  tab: AppTab
  subTab?: string
  pipelineId?: string
  deploymentId?: string
  deviceId?: string
  eventId?: string
  packId?: string
  recipeId?: string
  modelId?: string
  mediaSearch?: string
  mediaSeekMs?: number
}

const VALID_SETTINGS_TABS = new Set<string>([
  'workers',
  'policies',
  'keys',
  'audit',
  'metrics',
  'framedag',
])

export function parseRouteFromLocation(pathname: string, search: string): AppRoute {
  const cleanPath = pathname.replace(/\/+$/, '') || '/'
  const params = new URLSearchParams(search)

  if (cleanPath === '/' || cleanPath === '/overview') {
    return { tab: 'overview' }
  }

  if (cleanPath === '/studio') {
    return {
      tab: 'studio',
      modelId: params.get('modelId') || undefined,
    }
  }
  if (cleanPath.startsWith('/studio/')) {
    const pipelineId = decodeURIComponent(cleanPath.slice('/studio/'.length))
    return {
      tab: 'studio',
      pipelineId: pipelineId || undefined,
      modelId: params.get('modelId') || undefined,
    }
  }

  if (cleanPath === '/monitor') {
    return { tab: 'monitor' }
  }
  if (cleanPath.startsWith('/monitor/')) {
    const deploymentId = decodeURIComponent(cleanPath.slice('/monitor/'.length))
    return {
      tab: 'monitor',
      deploymentId: deploymentId || undefined,
    }
  }

  if (cleanPath === '/sources' || cleanPath === '/sources/devices' || cleanPath === '/devices') {
    return { tab: 'sources', subTab: 'devices' }
  }
  if (cleanPath === '/sources/streams' || cleanPath === '/streams') {
    return {
      tab: 'sources',
      subTab: 'streams',
      deviceId: params.get('deviceId') || undefined,
    }
  }

  if (cleanPath === '/media') {
    const seekRaw = params.get('t')
    const seekMs = seekRaw && !Number.isNaN(Number(seekRaw)) ? Number(seekRaw) : undefined
    return {
      tab: 'media',
      mediaSearch: params.get('q') || undefined,
      mediaSeekMs: seekMs,
    }
  }

  if (cleanPath === '/events') {
    return { tab: 'events' }
  }

  if (cleanPath === '/training') {
    return {
      tab: 'training',
      packId: params.get('packId') || undefined,
      recipeId: params.get('recipeId') || undefined,
    }
  }

  if (cleanPath === '/models' || cleanPath === '/ai/models' || cleanPath === '/registry') {
    return { tab: 'registry', subTab: 'models' }
  }
  if (cleanPath === '/packs' || cleanPath === '/ai/packs') {
    return { tab: 'registry', subTab: 'packs' }
  }

  if (cleanPath === '/3d' || cleanPath === '/reconstruction') {
    return {
      tab: 'reconstruction',
      eventId: params.get('eventId') || undefined,
    }
  }

  if (cleanPath === '/policies') {
    return { tab: 'settings', subTab: 'policies' }
  }

  if (cleanPath === '/settings') {
    const rawTab = params.get('tab') || 'workers'
    return {
      tab: 'settings',
      subTab: VALID_SETTINGS_TABS.has(rawTab) ? rawTab : 'workers',
    }
  }

  return { tab: 'overview' }
}

export function buildUrlFromRoute(route: AppRoute): string {
  const params = new URLSearchParams()

  switch (route.tab) {
    case 'overview':
      return '/overview'
    case 'studio': {
      if (route.modelId) params.set('modelId', route.modelId)
      const q = params.toString()
      const base = route.pipelineId ? `/studio/${encodeURIComponent(route.pipelineId)}` : '/studio'
      return q ? `${base}?${q}` : base
    }
    case 'monitor':
      return route.deploymentId ? `/monitor/${encodeURIComponent(route.deploymentId)}` : '/monitor'
    case 'sources': {
      const sub = route.subTab === 'streams' ? 'streams' : 'devices'
      if (sub === 'streams' && route.deviceId) params.set('deviceId', route.deviceId)
      const q = params.toString()
      return q ? `/sources/${sub}?${q}` : `/sources/${sub}`
    }
    case 'media': {
      if (route.mediaSearch) params.set('q', route.mediaSearch)
      if (route.mediaSeekMs !== undefined && route.mediaSeekMs > 0) {
        params.set('t', String(Math.round(route.mediaSeekMs)))
      }
      const q = params.toString()
      return q ? `/media?${q}` : '/media'
    }
    case 'events':
      return '/events'
    case 'training': {
      if (route.packId) params.set('packId', route.packId)
      if (route.recipeId) params.set('recipeId', route.recipeId)
      const q = params.toString()
      return q ? `/training?${q}` : '/training'
    }
    case 'registry':
      return route.subTab === 'packs' ? '/ai/packs' : '/ai/models'
    case 'reconstruction': {
      if (route.eventId) params.set('eventId', route.eventId)
      const q = params.toString()
      return q ? `/3d?${q}` : '/3d'
    }
    case 'settings': {
      const sub = route.subTab && VALID_SETTINGS_TABS.has(route.subTab) ? route.subTab : 'workers'
      return sub === 'workers' ? '/settings' : `/settings?tab=${encodeURIComponent(sub)}`
    }
    default:
      return '/overview'
  }
}

export function pushRoute(route: AppRoute): void {
  if (typeof window === 'undefined') return
  const next = buildUrlFromRoute(route)
  const current = window.location.pathname + window.location.search
  if (current !== next) {
    window.history.pushState(null, '', next)
  }
}

export function replaceRoute(route: AppRoute): void {
  if (typeof window === 'undefined') return
  const next = buildUrlFromRoute(route)
  const current = window.location.pathname + window.location.search
  if (current !== next) {
    window.history.replaceState(null, '', next)
  }
}

/** Map legacy flat tab IDs used by child pages onto canonical AppRoute objects. */
export function resolveLegacyTab(legacyTab: string): AppRoute {
  switch (legacyTab) {
    case 'overview':
      return { tab: 'overview' }
    case 'devices':
      return { tab: 'sources', subTab: 'devices' }
    case 'streams':
      return { tab: 'sources', subTab: 'streams' }
    case 'policies':
      return { tab: 'settings', subTab: 'policies' }
    case 'packs':
      return { tab: 'registry', subTab: 'packs' }
    case 'models':
      return { tab: 'registry', subTab: 'models' }
    case 'training':
      return { tab: 'training' }
    case 'studio':
      return { tab: 'studio' }
    case 'monitor':
      return { tab: 'monitor' }
    case 'events':
      return { tab: 'events' }
    case 'media':
      return { tab: 'media' }
    case 'reconstruction':
      return { tab: 'reconstruction' }
    case 'settings':
      return { tab: 'settings', subTab: 'workers' }
    case 'sources':
      return { tab: 'sources', subTab: 'devices' }
    case 'registry':
      return { tab: 'registry', subTab: 'models' }
    default:
      return { tab: 'overview' }
  }
}
