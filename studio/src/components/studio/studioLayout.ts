// Copyright (C) <2026> FrameDAG Platform
//
// SPDX-License-Identifier: Apache-2.0

import type { Edge, Node } from '@xyflow/react'

/**
 * Compute a deterministic left-to-right topological layout for a DAG using
 * Kahn longest-path layering. Cycles and disconnected nodes fall back gracefully.
 */
export function autoLayoutFlow<T extends Record<string, unknown>>(
  nodes: Node<T>[],
  edges: Edge[],
): Node<T>[] {
  if (nodes.length === 0) return nodes

  const nodeIds = new Set(nodes.map((n) => n.id))
  const inDegree = new Map<string, number>()
  const outgoing = new Map<string, string[]>()
  const layer = new Map<string, number>()

  for (const n of nodes) {
    inDegree.set(n.id, 0)
    outgoing.set(n.id, [])
    layer.set(n.id, 0)
  }

  for (const e of edges) {
    if (!nodeIds.has(e.source) || !nodeIds.has(e.target) || e.source === e.target) continue
    outgoing.get(e.source)!.push(e.target)
    inDegree.set(e.target, (inDegree.get(e.target) ?? 0) + 1)
  }

  const queue: string[] = []
  for (const n of nodes) {
    if ((inDegree.get(n.id) ?? 0) === 0) queue.push(n.id)
  }

  const visited = new Set<string>()
  let head = 0
  while (head < queue.length) {
    const id = queue[head++]
    visited.add(id)
    const baseLayer = layer.get(id) ?? 0
    for (const next of outgoing.get(id) ?? []) {
      if ((layer.get(next) ?? 0) < baseLayer + 1) {
        layer.set(next, baseLayer + 1)
      }
      const rem = (inDegree.get(next) ?? 1) - 1
      inDegree.set(next, rem)
      if (rem === 0) queue.push(next)
    }
  }

  // Place any nodes caught in a cycle after the deepest acyclic layer.
  let maxLayer = 0
  for (const [id, l] of layer.entries()) {
    if (visited.has(id) && l > maxLayer) maxLayer = l
  }
  for (const n of nodes) {
    if (!visited.has(n.id)) layer.set(n.id, maxLayer + 1)
  }

  const buckets = new Map<number, Node<T>[]>()
  for (const n of nodes) {
    const l = layer.get(n.id) ?? 0
    const list = buckets.get(l) ?? []
    list.push(n)
    buckets.set(l, list)
  }

  const colGap = 310
  const rowGap = 185
  const startX = 48
  const startY = 48
  const posMap = new Map<string, { x: number; y: number }>()

  const sortedLayers = Array.from(buckets.keys()).sort((a, b) => a - b)
  for (const l of sortedLayers) {
    const col = buckets.get(l) ?? []
    col.sort((a, b) => a.position.y - b.position.y || a.id.localeCompare(b.id))
    col.forEach((n, rowIdx) => {
      posMap.set(n.id, {
        x: startX + l * colGap,
        y: startY + rowIdx * rowGap,
      })
    })
  }

  return nodes.map((n) => ({
    ...n,
    position: posMap.get(n.id) ?? n.position,
  }))
}
