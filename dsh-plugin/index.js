/**
 * Host half of the KuroCat notify bundle.
 *
 * DeepSeek Harness has three moments where the human is the blocker:
 * a turn just ended, the agent asked a question, or a tool needs approval.
 * This plugin forwards each of them to the running KuroCat desktop pet over
 * 127.0.0.1:47311, and the pet draws a bubble above its head. See
 * docs/dsh-notify-design.md in the KuroCat repository.
 *
 * Loopback TCP is used instead of a named pipe because endpoint-security
 * policies on some Windows machines refuse pipe clients even within one user.
 * The connection is fire-and-forget: if the pet is not running, the connect
 * fails and the notice is dropped. Nothing is queued or written to disk, and
 * a failure here must never disturb the agent loop, so every path swallows
 * its own errors.
 */
import net from 'node:net'

const HOST = '127.0.0.1'
const PORT = 47311
const MAX_DETAIL = 60
const CONNECT_TIMEOUT_MS = 400

/** Newline-terminated JSON, one connection per notice. */
function send(payload) {
  let socket
  try {
    socket = net.createConnection({ host: HOST, port: PORT })
  } catch {
    return
  }
  const done = () => {
    try { socket.destroy() } catch { /* already gone */ }
  }
  socket.on('error', done)
  socket.setTimeout(CONNECT_TIMEOUT_MS, done)
  socket.on('connect', () => {
    try {
      socket.end(JSON.stringify(payload) + '\n')
    } catch {
      done()
    }
  })
}

/** Collapses whitespace and trims a snippet the pet can render on one line. */
function clip(text) {
  if (typeof text !== 'string') return ''
  const flat = text.replace(/\s+/g, ' ').trim()
  if (!flat) return ''
  return flat.length > MAX_DETAIL ? flat.slice(0, MAX_DETAIL) + '…' : flat
}

/**
 * Pulls the first human-readable string out of a message-ish object without
 * depending on one exact assistant/message shape across Harness versions.
 */
function firstText(value, depth = 0) {
  if (value == null || depth > 6) return ''
  if (typeof value === 'string') return value
  if (Array.isArray(value)) {
    for (const item of value) {
      const found = firstText(item, depth + 1)
      if (found) return found
    }
    return ''
  }
  if (typeof value !== 'object') return ''
  if (typeof value.text === 'string' && value.text.trim()) return value.text
  for (const key of ['content', 'message', 'parts', 'blocks']) {
    const found = firstText(value[key], depth + 1)
    if (found) return found
  }
  return ''
}

/** Last assistant reply of the session, used as the turn-end detail. */
function lastAssistantSnippet(session) {
  const events = session?.events
  if (!Array.isArray(events)) return ''
  for (let i = events.length - 1; i >= 0; i -= 1) {
    const event = events[i]
    if (event?.type !== 'assistant/message') continue
    const text = firstText(event)
    if (text) return clip(text)
  }
  return ''
}

/** The text of the first question in a user-questions request. */
function questionSnippet(request) {
  const questions = request?.questions
  if (!Array.isArray(questions) || questions.length === 0) return ''
  const first = questions[0]
  if (!first || typeof first !== 'object') return ''
  return clip(first.question || first.header || first.detail || '')
}

/** Approval detail: the tool being asked about, plus its stated reason. */
function approvalSnippet(event) {
  const tool = typeof event?.toolName === 'string' ? event.toolName : ''
  const reason = typeof event?.reason === 'string' ? event.reason : ''
  if (tool && reason) return clip(`${tool}: ${reason}`)
  return clip(tool || reason)
}

export function apply(ctx) {
  // Durable session events: one bubble per finished turn, one per approval ask.
  // Both are log-only observers, so they never influence the turn itself.
  ctx.on('session/event', (session, event) => {
    try {
      if (event?.type === 'turn/end') {
        send({ v: 1, kind: 'turn-end', detail: lastAssistantSnippet(session) })
      } else if (event?.type === 'approval/asked') {
        send({ v: 1, kind: 'approval', detail: approvalSnippet(event) })
      } else if (event?.type === 'approval/decided') {
        // Decided in DSH: drop the blocking pill instead of leaving it up.
        send({ v: 1, kind: 'clear' })
      }
    } catch {
      /* a notice must never break the turn */
    }
  })

  // User questions are a waterfall: this listener only watches. It must hand
  // the request straight back with next(), or the question would never be
  // shown to the human.
  ctx.on('user-questions/request', (request, next) => {
    try {
      send({ v: 1, kind: 'question', detail: questionSnippet(request) })
    } catch {
      /* ignore */
    }
    // Once the human answers — or the ask is cancelled — the pill has done its
    // job, so ask the pet to drop it instead of leaving it on screen.
    const settled = next()
    Promise.resolve(settled).then(
      () => send({ v: 1, kind: 'clear' }),
      () => send({ v: 1, kind: 'clear' }),
    )
    return settled
  })
}
