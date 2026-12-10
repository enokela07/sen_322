import { useCallback, useEffect, useMemo, useState, type FormEvent } from 'react'
import { QRCodeSVG } from 'qrcode.react'
import {
  apiRequest,
  errorMessage,
  type AttendanceCourse,
  type AttendanceSession,
  type QrToken,
  type SessionUser,
} from './api'

interface AuthSession {
  token: string
  user: SessionUser
}

interface LoginResponse extends AuthSession {}

interface ChallengeResponse {
  challenge_token: string
  expires_in: number
}

interface ScanResponse {
  status: 'recorded'
  scanned_at: string
}

function readSavedSession(): AuthSession | null {
  const value = sessionStorage.getItem('attendance-auth')
  if (!value) return null
  try {
    const parsed: unknown = JSON.parse(value)
    if (
      typeof parsed === 'object' &&
      parsed !== null &&
      'token' in parsed &&
      typeof parsed.token === 'string' &&
      'user' in parsed &&
      typeof parsed.user === 'object' &&
      parsed.user !== null
    ) {
      return parsed as AuthSession
    }
    sessionStorage.removeItem('attendance-auth')
  } catch {
    sessionStorage.removeItem('attendance-auth')
  }
  return null
}

export default function App() {
  return window.location.pathname.replace(/\/+$/, '') === '/check-in' ? (
    <StudentCheckIn />
  ) : (
    <LecturerPortal />
  )
}

function Brand() {
  return (
    <a className="brand" href="/" aria-label="Lumis home">
      <span className="brand-mark" aria-hidden="true">L</span>
      <span>Lumis</span>
    </a>
  )
}

function LoginPage({ onLogin }: { onLogin: (session: AuthSession) => void }) {
  const [email, setEmail] = useState('')
  const [password, setPassword] = useState('')
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState('')

  async function submit(event: FormEvent<HTMLFormElement>) {
    event.preventDefault()
    setBusy(true)
    setError('')
    try {
      const session = await apiRequest<LoginResponse>('/api/v1/auth/login', {
        method: 'POST',
        body: { email: email.trim(), password },
      })
      if (session.user.role !== 'lecturer') {
        throw new Error('This portal is for lecturers. Sign in with a lecturer account.')
      }
      onLogin(session)
    } catch (reason) {
      setError(errorMessage(reason))
    } finally {
      setBusy(false)
    }
  }

  return (
    <main className="login-layout">
      <section className="login-aside">
        <Brand />
        <div className="aside-copy">
          <span className="eyebrow eyebrow-light">SEN 322 · CLASSROOM TOOLS</span>
          <h1>Make every<br />class count.</h1>
          <p>Fast, simple attendance for the moments that matter.</p>
        </div>
        <span className="aside-footer">A little more present.</span>
      </section>
      <section className="login-main">
        <div className="login-card">
          <div className="login-icon" aria-hidden="true">↗</div>
          <span className="eyebrow">LECTURER ACCESS</span>
          <h2>Welcome back</h2>
          <p className="muted">Sign in to start an attendance session.</p>
          <form onSubmit={submit} className="form-stack">
            <label>
              School email
              <input
                type="email"
                autoComplete="username"
                value={email}
                onChange={(event) => setEmail(event.target.value)}
                placeholder="you@school.edu"
                required
              />
            </label>
            <label>
              Password
              <input
                type="password"
                autoComplete="current-password"
                value={password}
                onChange={(event) => setPassword(event.target.value)}
                placeholder="Your password"
                required
              />
            </label>
            {error && <p className="notice notice-error" role="alert">{error}</p>}
            <button className="button button-primary button-wide" disabled={busy}>
              {busy ? 'Signing in…' : 'Sign in'}
              <span aria-hidden="true">→</span>
            </button>
          </form>
          <p className="login-footnote">Accounts are provisioned by your school administrator.</p>
        </div>
      </section>
    </main>
  )
}

function LecturerPortal() {
  const [auth, setAuth] = useState<AuthSession | null>(() => readSavedSession())

  function signIn(session: AuthSession) {
    sessionStorage.setItem('attendance-auth', JSON.stringify(session))
    setAuth(session)
  }

  function signOut() {
    sessionStorage.removeItem('attendance-auth')
    setAuth(null)
  }

  if (!auth) return <LoginPage onLogin={signIn} />
  return <LecturerDashboard auth={auth} onSignOut={signOut} />
}

function LecturerDashboard({
  auth,
  onSignOut,
}: {
  auth: AuthSession
  onSignOut: () => void
}) {
  const [courses, setCourses] = useState<AttendanceCourse[]>([])
  const [courseId, setCourseId] = useState('')
  const [session, setSession] = useState<AttendanceSession | null>(null)
  const [qr, setQr] = useState<QrToken | null>(null)
  const [qrError, setQrError] = useState('')
  const [notice, setNotice] = useState('')
  const [busy, setBusy] = useState(false)
  const [remaining, setRemaining] = useState(0)

  useEffect(() => {
    let active = true
    apiRequest<AttendanceCourse[]>('/api/v1/attendance/courses', { token: auth.token })
      .then((loaded) => {
        if (!active) return
        setCourses(loaded)
        setCourseId(loaded[0]?.id ?? '')
      })
      .catch((reason: unknown) => {
        if (!active) return
        setNotice(errorMessage(reason))
      })
    return () => { active = false }
  }, [auth.token])

  const refreshQr = useCallback(async () => {
    if (!session) return
    try {
      const current = await apiRequest<QrToken>(
        `/api/v1/attendance/sessions/${session.session_id}/qr`,
        { token: auth.token },
      )
      setQr(current)
      setRemaining(current.expires_in)
      setQrError('')
    } catch (reason) {
      setQrError(errorMessage(reason))
    }
  }, [auth.token, session])

  useEffect(() => {
    if (!session) return
    void refreshQr()
    const refreshTimer = window.setInterval(() => { void refreshQr() }, 15_000)
    const countdownTimer = window.setInterval(() => {
      setRemaining((value) => Math.max(0, value - 1))
    }, 1_000)
    return () => {
      window.clearInterval(refreshTimer)
      window.clearInterval(countdownTimer)
    }
  }, [refreshQr, session])

  const activeCourse = courses.find((course) => course.id === session?.course_id)
  const checkInUrl = useMemo(() => {
    if (!session || !qr) return ''
    const url = new URL('/check-in', window.location.origin)
    url.searchParams.set('session_id', session.session_id)
    url.searchParams.set('qr_token', qr.token)
    return url.toString()
  }, [qr, session])

  async function startSession(event: FormEvent<HTMLFormElement>) {
    event.preventDefault()
    if (!courseId) return
    setBusy(true)
    setNotice('')
    try {
      const opened = await apiRequest<AttendanceSession>('/api/v1/attendance/sessions', {
        method: 'POST',
        token: auth.token,
        body: { course_id: courseId },
      })
      setQr(null)
      setSession(opened)
    } catch (reason) {
      setNotice(errorMessage(reason))
    } finally {
      setBusy(false)
    }
  }

  async function closeSession() {
    if (!session) return
    setBusy(true)
    setNotice('')
    try {
      await apiRequest<{ session_id: string; closed_at: string }>(
        `/api/v1/attendance/sessions/${session.session_id}/close`,
        { method: 'POST', token: auth.token },
      )
      setSession(null)
      setQr(null)
      setNotice('Attendance session closed.')
    } catch (reason) {
      setNotice(errorMessage(reason))
    } finally {
      setBusy(false)
    }
  }

  return (
    <div className="dashboard-shell">
      <header className="topbar">
        <Brand />
        <div className="account-menu">
          <div className="avatar" aria-hidden="true">{auth.user.name.charAt(0).toUpperCase()}</div>
          <span className="account-name">{auth.user.name}</span>
          <button className="button button-quiet" onClick={onSignOut}>Sign out</button>
        </div>
      </header>
      <main className="dashboard-main">
        <div className="page-heading">
          <div>
            <span className="eyebrow">LECTURER WORKSPACE</span>
            <h1>Attendance</h1>
            <p className="muted">Start a session and let students check in with a quick scan.</p>
          </div>
          <div className="live-label"><span className="live-dot" /> LIVE QR · 20 SEC REFRESH</div>
        </div>

        {notice && <p className="notice notice-info" role="status">{notice}</p>}

        {!session ? (
          <section className="panel session-setup">
            <div className="panel-heading">
              <div className="step-number">01</div>
              <div>
                <h2>Open a class session</h2>
                <p className="muted">Choose one of your assigned courses to get started.</p>
              </div>
            </div>
            <form className="session-form" onSubmit={startSession}>
              <label>
                Course
                <select
                  value={courseId}
                  onChange={(event) => setCourseId(event.target.value)}
                  disabled={!courses.length}
                  required
                >
                  {courses.length === 0 && <option value="">No assigned courses found</option>}
                  {courses.map((course) => (
                    <option key={course.id} value={course.id}>{course.code} — {course.title}</option>
                  ))}
                </select>
              </label>
              <button className="button button-primary" disabled={busy || !courseId}>
                {busy ? 'Opening…' : 'Start attendance'}
                <span aria-hidden="true">→</span>
              </button>
            </form>
            {!courses.length && (
              <p className="helper-text">
                Ask an administrator to assign your lecturer account to a course.
              </p>
            )}
          </section>
        ) : (
          <section className="session-grid">
            <div className="panel qr-panel">
              <div className="session-status"><span className="live-dot" /> SESSION IN PROGRESS</div>
              <h2>{activeCourse?.code ?? 'Class'} <span className="course-title">{activeCourse?.title}</span></h2>
              <p className="muted">Have students scan this code with their phone camera.</p>
              <div className="qr-frame" aria-live="polite">
                {checkInUrl ? (
                  <QRCodeSVG value={checkInUrl} size={256} level="M" marginSize={2} />
                ) : (
                  <div className="qr-placeholder">Preparing secure QR…</div>
                )}
              </div>
              {qrError && (
                <div className="notice notice-error qr-error" role="alert">
                  {qrError}
                  <button className="text-button" onClick={() => void refreshQr()}>Try again</button>
                </div>
              )}
              <div className="qr-refresh">
                <span className="refresh-ring" aria-hidden="true">↻</span>
                New code in <strong>{remaining}s</strong>
                <span className="muted">· Changes automatically</span>
              </div>
              {window.location.hostname === 'localhost' && (
                <p className="helper-text">
                  To test with a phone, open this page on your computer’s LAN address—not localhost.
                </p>
              )}
            </div>
            <aside className="panel session-guide">
              <div className="step-number">02</div>
              <span className="eyebrow">HOW IT WORKS</span>
              <h2>Here’s the flow</h2>
              <ol className="flow-list">
                <li><span>1</span><div><strong>Scan the code</strong><p>Students use their phone camera.</p></div></li>
                <li><span>2</span><div><strong>Enter their details</strong><p>Student ID and full name must match school records.</p></div></li>
                <li><span>3</span><div><strong>They’re checked in</strong><p>Each student can check in once per session.</p></div></li>
              </ol>
              <div className="expiry-note">
                <span aria-hidden="true">◷</span>
                The QR changes every 20 seconds. A scanned form stays valid for 5 minutes.
              </div>
              <button className="button button-danger button-wide" onClick={() => void closeSession()} disabled={busy}>
                {busy ? 'Closing…' : 'End attendance session'}
              </button>
            </aside>
          </section>
        )}

        <footer className="page-footer">
          <span>Attendance is linked to verified student records.</span>
          <span>SEN 322 <span aria-hidden="true">·</span> Lumis</span>
        </footer>
      </main>
    </div>
  )
}

function StudentCheckIn() {
  const query = useMemo(() => new URLSearchParams(window.location.search), [])
  const sessionId = query.get('session_id') ?? ''
  const qrToken = query.get('qr_token') ?? ''
  const [challenge, setChallenge] = useState('')
  const [name, setName] = useState('')
  const [studentId, setStudentId] = useState('')
  const [busy, setBusy] = useState(false)
  const [error, setError] = useState('')
  const [success, setSuccess] = useState<ScanResponse | null>(null)
  const [expiresAt, setExpiresAt] = useState(0)
  const [secondsLeft, setSecondsLeft] = useState(0)

  useEffect(() => {
    let active = true
    if (!sessionId || !qrToken) {
      setError('This check-in link is incomplete. Scan the current classroom QR code.')
      return () => { active = false }
    }
    apiRequest<ChallengeResponse>('/api/v1/attendance/challenges', {
      method: 'POST',
      body: { session_id: sessionId, qr_token: qrToken },
    })
      .then((result) => {
        if (!active) return
        setChallenge(result.challenge_token)
        const deadline = Date.now() + result.expires_in * 1_000
        setExpiresAt(deadline)
        setSecondsLeft(result.expires_in)
      })
      .catch((reason: unknown) => {
        if (active) setError(`${errorMessage(reason)} Scan the latest classroom QR code.`)
      })
    return () => { active = false }
  }, [qrToken, sessionId])

  useEffect(() => {
    if (!expiresAt || success) return
    const timer = window.setInterval(() => {
      setSecondsLeft(Math.max(0, Math.ceil((expiresAt - Date.now()) / 1_000)))
    }, 1_000)
    return () => window.clearInterval(timer)
  }, [expiresAt, success])

  async function submit(event: FormEvent<HTMLFormElement>) {
    event.preventDefault()
    if (!challenge || secondsLeft <= 0) return
    setBusy(true)
    setError('')
    try {
      const recorded = await apiRequest<ScanResponse>('/api/v1/attendance/scan', {
        method: 'POST',
        body: {
          challenge_token: challenge,
          id_number: studentId.trim(),
          full_name: name.trim(),
        },
      })
      setSuccess(recorded)
    } catch (reason) {
      setError(errorMessage(reason))
    } finally {
      setBusy(false)
    }
  }

  return (
    <main className="student-page">
      <header className="student-header"><Brand /><span className="eyebrow">STUDENT CHECK-IN</span></header>
      <section className="student-card">
        {success ? (
          <div className="success-state">
            <div className="success-mark" aria-hidden="true">✓</div>
            <span className="eyebrow">ATTENDANCE RECORDED</span>
            <h1>You’re checked in.</h1>
            <p className="muted">You can return to class. This check-in is saved to your student record.</p>
            <div className="recorded-time">
              <span>Recorded at</span>
              <strong>{new Date(success.scanned_at).toLocaleTimeString([], { hour: 'numeric', minute: '2-digit' })}</strong>
            </div>
          </div>
        ) : (
          <>
            <div className="student-icon" aria-hidden="true">✓</div>
            <span className="eyebrow">YOU’RE IN THE RIGHT PLACE</span>
            <h1>Check in to class</h1>
            <p className="muted">Enter your details exactly as they appear in your school records.</p>
            {error && <p className="notice notice-error" role="alert">{error}</p>}
            {challenge ? (
              <form className="form-stack student-form" onSubmit={submit}>
                <label>
                  Student ID number
                  <input
                    value={studentId}
                    onChange={(event) => setStudentId(event.target.value)}
                    autoComplete="off"
                    placeholder="e.g. 00012345"
                    maxLength={32}
                    required
                  />
                </label>
                <label>
                  Full name
                  <input
                    value={name}
                    onChange={(event) => setName(event.target.value)}
                    autoComplete="name"
                    placeholder="Your first and last name"
                    maxLength={120}
                    required
                  />
                </label>
                <p className={`challenge-expiry ${secondsLeft < 60 ? 'expiry-soon' : ''}`}>
                  <span aria-hidden="true">◷</span> Form expires in {Math.floor(secondsLeft / 60)}:{String(secondsLeft % 60).padStart(2, '0')}
                </p>
                <button className="button button-primary button-wide" disabled={busy || secondsLeft <= 0}>
                  {busy ? 'Checking you in…' : 'Confirm attendance'}
                  <span aria-hidden="true">→</span>
                </button>
              </form>
            ) : !error ? (
              <div className="loading-state"><span className="spinner" /> Validating your check-in…</div>
            ) : (
              <p className="helper-text">Return to the classroom and scan the newest QR code.</p>
            )}
            <p className="student-privacy">Your details are matched against the school roster and are not displayed to other students.</p>
          </>
        )}
      </section>
      <footer className="student-footer">SEN 322 · Lumis attendance</footer>
    </main>
  )
}
