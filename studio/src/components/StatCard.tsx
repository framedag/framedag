// Copyright (C) <2026> FrameDAG Platform
//
// SPDX-License-Identifier: Apache-2.0

import type { ReactNode } from 'react'
import { ArrowUpRight } from 'lucide-react'

import { cn } from '@/lib/utils'

interface StatCardProps {
  label: string
  value: ReactNode
  hint?: ReactNode
  icon?: ReactNode
  className?: string
  tone?: 'default' | 'brand' | 'green' | 'orange'
  onClick?: () => void
}

const iconTone: Record<NonNullable<StatCardProps['tone']>, string> = {
  default: 'bg-field text-ink-2',
  brand: 'bg-brand-tint text-brand-ink',
  green: 'bg-green-tint text-green',
  orange: 'bg-orange-tint text-orange',
}

export function StatCard({
  label,
  value,
  hint,
  icon,
  className,
  tone = 'default',
  onClick,
}: StatCardProps) {
  const interactive = Boolean(onClick)
  const content = (
    <>
      <div className="flex w-full items-start justify-between gap-2">
        <span className="text-[11.5px] leading-snug font-medium text-ink-2">{label}</span>
        <div className="flex shrink-0 items-center gap-1">
          {interactive && (
            <ArrowUpRight className="size-3.5 text-ink-3 opacity-0 transition-opacity group-hover:opacity-100" />
          )}
          {icon && (
            <span
              className={cn(
                'flex size-7 shrink-0 items-center justify-center rounded-control shadow-hairline [&_svg]:size-3.5',
                iconTone[tone],
              )}
            >
              {icon}
            </span>
          )}
        </div>
      </div>
      <div className="text-[25px] leading-none font-semibold tracking-[-0.03em] text-ink tabular-nums">
        {value}
      </div>
      {hint && <p className="text-[11.5px] leading-snug text-ink-3 text-pretty">{hint}</p>}
    </>
  )

  if (interactive) {
    return (
      <button
        type="button"
        onClick={onClick}
        className={cn(
          'group flex min-w-0 cursor-pointer flex-col items-start gap-2 rounded-card border border-transparent bg-card px-4 py-3.5 text-left shadow-card transition-[border-color,box-shadow,transform] duration-200 hover:border-brand/40 hover:shadow-raised focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-brand/40 active:scale-[0.995]',
          className,
        )}
      >
        {content}
      </button>
    )
  }

  return (
    <div
      className={cn(
        'group flex min-w-0 flex-col gap-2 rounded-card bg-card px-4 py-3.5 shadow-card transition-shadow duration-200 hover:shadow-raised',
        className,
      )}
    >
      {content}
    </div>
  )
}
