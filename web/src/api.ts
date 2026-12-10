const apiBase = (import.meta.env.VITE_API_BASE_URL ?? '').replace(/\/$/, '')

export interface SessionUser {
  id: string
  name: string
  role: 'student' | 'lecturer' | 'admin'
}

export interface AttendanceCourse {
  id: string
  code: string
  title: string
}

export interface AttendanceSession {
  session_id: string
  course_id: string
  opened_at: string
}

export interface QrToken {
  token: string
  expires_in: number
}

export interface ApiErrorBody {
  error?: string
  message?: string
}

export class ApiError extends Error {
  readonly status: number
  readonly code: string | undefined

  constructor(
    message: string,
    status: number,
    code?: string,
  ) {
    super(message)
    this.name = 'ApiError'
    this.status = status
    this.code = code
  }
}

interface ApiOptions extends Omit<RequestInit, 'body'> {
  token?: string
  body?: unknown
}

export async function apiRequest<T>(path: string, options: ApiOptions = {}): Promise<T> {
  const headers = new Headers(options.headers)
  if (options.body !== undefined) headers.set('Content-Type', 'application/json')
  if (options.token) headers.set('Authorization', `Bearer ${options.token}`)

  const response = await fetch(`${apiBase}${path}`, {
    ...options,
    headers,
    body: options.body === undefined ? undefined : JSON.stringify(options.body),
  })
  const rawBody = await response.text()
  let payload: unknown = null

  if (rawBody) {
    try {
      payload = JSON.parse(rawBody) as unknown
    } catch {
      throw new Error('The server returned a response that was not valid JSON.')
    }
  }

  if (!response.ok) {
    const error = (payload ?? {}) as ApiErrorBody
    throw new ApiError(
      error.message ?? error.error ?? `Request failed (${response.status}).`,
      response.status,
      error.error,
    )
  }

  return payload as T
}

export function errorMessage(error: unknown): string {
  if (error instanceof Error) return error.message
  return 'Something went wrong. Please try again.'
}
