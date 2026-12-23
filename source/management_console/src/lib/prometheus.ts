import type { PrometheusMetric } from './types'

export function parsePrometheusText(
  text: string,
  source: 'management_api' | 'portal',
): PrometheusMetric[] {
  const helps = new Map<string, string>()
  const types = new Map<string, PrometheusMetric['type']>()
  const metrics: PrometheusMetric[] = []

  const lines = text.split(/\r?\n/)
  for (const rawLine of lines) {
    const line = rawLine.trim()
    if (!line) continue

    if (line.startsWith('# HELP ')) {
      const rest = line.slice(7)
      const sp = rest.indexOf(' ')
      if (sp > 0) {
        helps.set(rest.slice(0, sp), rest.slice(sp + 1).trim())
      }
      continue
    }

    if (line.startsWith('# TYPE ')) {
      const rest = line.slice(7)
      const sp = rest.indexOf(' ')
      if (sp > 0) {
        const name = rest.slice(0, sp)
        const t = rest.slice(sp + 1).trim().toLowerCase()
        if (t === 'counter' || t === 'gauge' || t === 'histogram' || t === 'summary') {
          types.set(name, t)
        } else {
          types.set(name, 'untyped')
        }
      }
      continue
    }

    if (line.startsWith('#')) continue

    const match = /^([a-zA-Z_:][a-zA-Z0-9_:]*)(\{([^}]*)\})?\s+([-+]?[0-9]*\.?[0-9]+(?:[eE][-+]?[0-9]+)?)/.exec(
      line,
    )
    if (!match) continue

    const [, name, , labelStr, valueStr] = match
    const labels: Record<string, string> = {}
    if (labelStr) {
      const labelRe = /([a-zA-Z_][a-zA-Z0-9_]*)="((?:\\.|[^"\\])*)"/g
      let lm: RegExpExecArray | null
      while ((lm = labelRe.exec(labelStr)) !== null) {
        labels[lm[1]] = lm[2]
      }
    }

    metrics.push({
      name,
      rawName: labelStr ? `${name}{${labelStr}}` : name,
      type: types.get(name) ?? 'untyped',
      help: helps.get(name) ?? '',
      value: Number(valueStr),
      labels,
      source,
    })
  }

  return metrics
}
