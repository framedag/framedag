export interface DecodedJwtResult {
  header: Record<string, unknown>
  payload: Record<string, unknown>
  expiresAt: Date | null
  isExpired: boolean
}

function base64UrlToUtf8(input: string): string {
  let b64 = input.replace(/-/g, '+').replace(/_/g, '/')
  while (b64.length % 4 !== 0) b64 += '='
  const bin = atob(b64)
  const bytes = new Uint8Array(bin.length)
  for (let i = 0; i < bin.length; i++) {
    bytes[i] = bin.charCodeAt(i)
  }
  return new TextDecoder().decode(bytes)
}

export function decodeJwt(token: string): DecodedJwtResult | null {
  try {
    const parts = token.trim().split('.')
    if (parts.length !== 3) return null
    const header = JSON.parse(base64UrlToUtf8(parts[0])) as Record<string, unknown>
    const payload = JSON.parse(base64UrlToUtf8(parts[1])) as Record<string, unknown>
    const exp = typeof payload.exp === 'number' ? payload.exp : null
    const expiresAt = exp !== null ? new Date(exp * 1000) : null
    const isExpired = expiresAt !== null ? expiresAt.getTime() <= Date.now() : false
    return { header, payload, expiresAt, isExpired }
  } catch {
    return null
  }
}

export function randomBase64Url(byteLength = 32): string {
  const arr = new Uint8Array(byteLength)
  crypto.getRandomValues(arr)
  let s = ''
  for (const b of arr) s += String.fromCharCode(b)
  return btoa(s).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '')
}

export async function sha256Base64Url(input: string): Promise<string> {
  const data = new TextEncoder().encode(input)
  const digest = await crypto.subtle.digest('SHA-256', data)
  const bytes = new Uint8Array(digest)
  let s = ''
  for (const b of bytes) s += String.fromCharCode(b)
  return btoa(s).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '')
}
