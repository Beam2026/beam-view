# How Beam drives this program

Beam (`Beam`, GPL-3 — github.com/Beam2026/BEAM, normally checked out beside this repo) runs
`beam-view` as a child process. This file is the
contract between them. **It is defined in two places with nothing enforcing agreement** — here, and
`desktop/src-tauri/src/viewer.rs` in the Beam repo. Change one, change the other.

## The shape of a session

Beam does not stream. It builds an encrypted peer-to-peer tunnel between two machines, so each side
talks to `127.0.0.1` and neither engine knows the internet was crossed:

```text
beam-view → 127.0.0.1:ports → client-agent ══P2P══ host-agent → 127.0.0.1:ports → Sunshine
```

Every address this program is given is therefore **always `127.0.0.1`**, on both machines, in every
session.

That has a consequence worth internalising: **`127.0.0.1` is a different physical machine every
time.** Any state cached against that address — pairing certificates most of all — describes
whoever was on the other end of the tunnel last session, not this one. This is not theoretical; it
is the bug that made Moonlight refuse to stream with "Computer Hadi has not been paired", because
the cached record for `127.0.0.1` had been issued by a different Sunshine.

Beam therefore pairs on **every** session and never trusts a cached answer. `pair` must stay cheap,
repeatable, and safe to run against an already-paired host.

## What Beam invokes

```powershell
beam-view.exe identity
beam-view.exe pair   127.0.0.1:48989 --pin 1234 --beam-session <session id>
beam-view.exe stream 127.0.0.1:48989 "Desktop" --display-mode borderless --resolution 1920x1080 --capture-system-keys always --audio-on-host --quit-after --absolute-mouse --fps 60 [--bitrate 50000] [--server-cert <base64 PEM>]
```

**Those three are the only commands this program takes (P18).** `list` and `quit` -- upstream's,
and never run by Beam -- answer `beam: error 1` and exit, and the bare program refuses to start
(P15). It also makes no request of its own to the internet: the compatibility data, controller
mappings and STUN that upstream fetches from moonlight-stream.org are compiled out
(`BEAM_OFFLINE`), so the only connections it opens are to the host on `127.0.0.1`.

**Which of these take a value, and which do not, is not cosmetic.** `--display-mode`,
`--resolution`, `--capture-system-keys`, `--fps` and `--bitrate` are value or choice options. `--absolute-mouse`,
`--audio-on-host` and `--quit-after` are *toggles*: the parser registers each as a bare `--name`
alongside a `--no-name` and reads them by presence. Beam used to write `--absolute-mouse enable`,
and `enable` was not a value but a stray **positional** -- landing after `stream`, the host and the
app name, where `StreamCommandLineParser` reads indices 0-2 and silently discards the rest. It
worked only because it was thrown away. Corrected 2026-09-19.

**Mouse mode, frame rate and bitrate are the user's settings** (Beam increment 2.1, slice 1).
Mouse mode is `--absolute-mouse` (Desktop) or `--no-absolute-mouse` (Game), and is always passed
in one form or the other. `--fps` is always passed. `--bitrate` (in Kbps) is passed only when the
user picked one; Auto omits it, and this program computes a bitrate from `--resolution` and
`--fps`. **Every flag Beam cares about is passed explicitly.** Since P21 a flag left out is
upstream's default, not the registry's value -- a stream reads no preference from the registry --
but explicit is still how two Beam builds stay comparable when a default moves upstream.

**`--connection-warnings` / `--no-connection-warnings` (P21)** shows or hides the three warning
icons over the stream (network, decode, encode -- P19); the controller icon shows either way. Beam
passes its Client setting "Connection warnings". **mDNS and the renderer have no flag on purpose:**
mDNS is always off and the renderer always Auto (D3D11 on Windows, Vulkan when D3D11 cannot decode), fixed in `app/beam/preferences.cpp`.

`--display-mode borderless` is full-screen-desktop: the stream owns the screen for the session, and
Beam hides its own window rather than hosting the picture inside it. `--resolution` and `--fps`
are what the guest asked for — its own screen by default, or an exact size and rate it chose —
**fitted to what the host can give** (Beam increment 2.1, `resolution.rs`). The host's ceiling is
its current screen, or its monitor's best mode if it lets guests change its display; only in the
second case does the host's Sunshine switch its display mode to match. This program scales the
result to fill the borderless window. `--capture-system-keys always` is required, not optional:
without it the Windows key opens the *client's* Start menu and takes the keyboard with it, and
`fullscreen` mode will not do, because it is gated on `SDL_WINDOW_FULLSCREEN`.

**`--audio-on-host` is a server hint, despite the name, and Beam needs it on.** It is read in one
place -- `nvhttp.cpp`, where it sets `localAudioPlayMode=1` on the launch request -- and no code
path alters what this side receives or plays. It does *not* move audio to the host instead of the
client: both get it. What it changes is Sunshine, which on `localAudioPlayMode=0` switches the
host's default playback device to a virtual sink in order to capture, silencing the person sharing
their screen for the whole session. Without it a host on a call cannot hear the conversation about
what is on their own screen.

**`--embed-hwnd` is deliberately not used.** It still works; Beam abandoned it after four separate
bugs traced back to being a `WS_CHILD`. The retrospective in [`patches.md`](patches.md) is required
reading before anyone reaches for it again.

Pairing is automatic and invisible: Beam generates the PIN, sends it to the host over its own
signalling channel, and the host's copy of Beam approves it against Sunshine. Nobody types a PIN.
Each `pair` is **one attempt**. Beam retries up to three times itself, with a fresh PIN each time,
because the host only answers a PIN it has been sent. With `--beam-session`, the next attempt's
request replaces the failed one in the host's Sunshine (beam-share), so nothing needs clearing.

**Usually there is no `pair` at all** (P12). `identity` prints this install's certificate as
`beam: identity <base64 of PEM>`; Beam sends it to the host, whose Sunshine trusts it for the
session and returns its own, which Beam passes back as `stream --server-cert`. `pair` is the
fallback, when the host never sends its certificate -- an older Beam or beam-share on that side.

`--beam-session` (P10) puts `beamid=<id>` on every pairing request, so a host running beam-share
answers it with the PIN approved for that session and no other. It takes 1-64 letters, digits, `-`
or `_`, because it goes into the URL unescaped.

Ports carried by the tunnel — TCP 48984 (HTTPS/pairing), 48989 (HTTP), 49010 (RTSP); UDP 48998
(video), 48999 (control), 49000 (audio). Beam's Sunshine runs on its own port base, 48989, rather
than GameStream's 47989, so the address Beam passes is `127.0.0.1:48989`.

## The contract as implemented

All of this exists on the `beam` branch. Full breakdown in [`patches.md`](patches.md).

**`--embed-hwnd <handle>`** (Windows only, decimal `u64`) — *supported, but no longer used by Beam;
see the retrospective in [`patches.md`](patches.md)*. The stream window is created hidden,
restyled to `WS_CHILD`, reparented into the given HWND and sized to fill its client area before it
is ever shown — it never exists as a top-level window. Invalid or zero handles are rejected at parse
time (exit 1).

> **The embedding side must never touch this window.** Not `MoveWindow`, not `SetWindowPos`, not
> `SetWindowLong` — nothing. A cross-process window call is a **synchronous message send**, and the
> cross-process `SetParent` has already joined the two input queues, so both message loops can end
> up waiting on each other forever. That is not theoretical: it is what the first two-machine embed
> test produced, as Beam hanging with a grey stage.
>
> **Beam moves only the host window it owns.** This program watches its parent's client area from
> its own event loop (throttled to one check per 200 ms) and repositions itself with a local
> `SetWindowPos`, pinned at (0,0). Resizing Beam's stage is therefore the entire protocol — the
> child follows on its own, with a lag of up to 200 ms.
>
> **Status: verified end to end, 2026-09-03.** A picture appeared inside Beam's window across two
> machines on separate networks, and the child tracked about fifty sizes through a live window drag.
> The deadlock fix and the geometry pinning both held.

**Two things the embedding side must do, and neither is this program's job.**

**Size the host before starting this program, not when the first frame arrives.** The decoder and
the D3D11 swapchain are built against whatever the embed window measures at start-up, and
`beam: first-frame` is emitted from the *present* path — so a host sized on first-frame was sized
after the stream had already been built for it. Beam parks the host at full size just off its client
area before launching, and the reveal is then a pure move at the same size, which this program can
ignore. A host that is still 1×1 when this program starts will have its stream built for one pixel.

**Raise the host, on every placement.** A native child composites above the WebView2 surface **only
if its z-order says so**. This program deliberately passes `SWP_NOZORDER` on both its embed and its
resize, because it must not fight its parent for stacking — so the embedder owns that entirely. Beam
uses `SetWindowPos` with `HWND_TOP` and `SWP_NOACTIVATE` every time it places the host; once is not
enough, since WebView2's own child window raises itself on focus or repaint.

Getting this wrong is quiet and expensive: the stream decodes, `beam: first-frame` fires, the
geometry logs look perfect, and the user sees the embedder's own page. It cost a week. Whatever the
embedder paints in the stage rectangle should therefore not be black, so that "covered" and "never
arrived" can be told apart by looking.

With the z-order set, the video is above the page, so the embedder can frame the picture but not
overlay it — in-session controls have to live outside the stage rectangle.

**And one thing the embedder must *not* do: fight this program for keyboard focus.** On embedding,
this program calls `SetFocus` on its own window. It has to: mouse messages go to the window under
the cursor, but keyboard messages go to the focused window, and SDL only raises key events for a
window holding input focus. Without it the stream takes the mouse and not one keystroke — and the
on-screen keyboard fails too, since it synthesises into the focused window.

That is deliberately *this* program's job, not the embedder's. A cross-process `SetFocus` would be a
synchronous message send into our thread, and the cross-process `SetParent` has already joined the
two input queues — the pairing that produced the original deadlock. We focus a window we own, which
is safe, and the joined queues are what make it possible at all.

The consequence the embedder should plan for: while a stream is live the keyboard belongs to the
remote machine, so the embedder's own UI cannot have it. An in-app key handler will never fire —
use a system-wide hotkey (`RegisterHotKey`) for anything that must work during a session.
`Ctrl+Alt+Shift+Q` (quit) and `Ctrl+Alt+Shift+M` (toggle mouse mode) keep working throughout,
because they are ours.

**No UI of its own.** `stream`, `pair` and `quit` create no Qt window, overlay, or dialog. `pair`
and `quit` do their work silently and exit 0, or report an error and exit 1. `pair` is idempotent:
it pairs fresh every time, even when a cached record claims the host is already paired — so the
"already paired" stderr special-case in `engines.rs` becomes dead code (pairing an already-trusted
client succeeds and exits 0).

**Status lines on stdout.** Line-oriented, prefixed, flushed per line:

```text
beam: connecting             <- emitted when the stream command starts work
beam: first-frame            <- first video frame on screen in this window; hide Beam now
beam: ending                 <- the user asked to end the stream; end the session now, do not wait for exit
beam: warning <text>         <- a setting this session could not honour, and what it does instead (P11)
beam: state <what> <value>   <- what the stream is doing now, after a call or a key combination (P16)
beam: notice <kind> <value>  <- a status icon over the stream appearing or going, and why (P19)
beam: identity <base64>      <- `identity` only: this install's certificate, PEM, base64 (P12)
beam: error <code> <text>    <- Beam renders this in its own words
beam: ended <reason>         <- reason is "clean" or "error"; process exits after
```

Started with no command, this program prints `beam: error 1 …` and exits 1 without opening any
window (P15): there is no front end to reach. A command-line error -- an unknown command, a bad
flag -- is also a `beam: error 1` line, followed by the help text on stderr.

**Calls on stdin while a stream runs (P16).** `stream`'s stdin is a pipe Beam writes to, one call
per line, and every change -- a call, or `Ctrl+Alt+Shift+S` / `Ctrl+Alt+Shift+X` -- is answered
with a `beam: state` line. The two locks are independent -- both, either or neither -- and every
other key reaches the stream either way. A stream starts with the keyboard locked
(`--capture-system-keys always`) and the mouse as upstream sets it for the window mode; once a
call or `Ctrl+Alt+Shift+L` sets the mouse lock, changing the window mode leaves it alone:

```text
stats on|off            -> beam: state stats on|off         the performance overlay
window full|windowed    -> beam: state window full|windowed upstream's toggle; the picture blinks once
sound on|off            -> beam: state sound on|off         this PC playing the stream's audio
mouse lock|free         -> beam: state mouse lock|free      the cursor kept inside the stream window, or free to leave
keyboard lock|free      -> beam: state keyboard lock|free   Windows, Alt+Tab, Alt+F4 sent to the host, or kept here
disconnect              -> beam: ending                     the quit key combination's own path
hud demo on|off         -> beam: state hud-demo on|off      every status icon at once, to see them (P19)
```

With the keyboard free, Alt+F4 is this PC's again -- and the stream is the window in front, so it
closes the stream and the session ends (`beam: ending`), as closing any window would.

Upstream's own toggles, which no call makes, are reported too, so the log has every change:

```text
beam: state capture on|off            input sent to the host or not: Ctrl+Alt+Shift+Z, a click back
                                      into the stream, focus going elsewhere -- once per real change
beam: state mouse-mode game|desktop   Ctrl+Alt+Shift+M
beam: state cursor show|hide          Ctrl+Alt+Shift+C, in desktop mouse mode
beam: state window minimized          Ctrl+Alt+Shift+D
beam: state mouse lock|free           Ctrl+Alt+Shift+L, as well as the call
beam: state stats / window …          Ctrl+Alt+Shift+S and Ctrl+Alt+Shift+X, as well as the calls
```

Anything else is answered with `beam: warning unknown call: …` and changes nothing; a closed stdin
changes nothing. Beam's `viewer_call` writes only these lines -- `VIEWER_CALLS` in `viewer.rs`,
which a test there checks against `app/beam/control.cpp` when this repo sits beside Beam's.

`<code>` is stable: 1 launch failed (host/app not found, validation), 2 connection stage failed,
3 session error or abnormal termination, 4 pairing failed, 5 quit failed. `<text>` is
human-readable and free to change. Exit code is 0 for a clean session, 1 otherwise.

**Logging.** All logs go to stderr, never stdout. When stderr is a pipe, only Error-level and above
is emitted so an undrained pipe cannot fill and block this process — but Beam should still drain
both pipes with reader threads (the `agent.rs` pattern) when it starts parsing status lines.

### What this replaced on the Beam side — all landed

Kept as a record of what the contract removed, not as work outstanding. Every item is done.

- The `SetWinEventHook` + `EnumWindows` sweep + reparent — `embed.rs` was deleted from Beam and
  the stream is a top-level window. **This bullet used to say "pass `--embed-hwnd` instead",
  which contradicts the rule above and is exactly the advice that cost a week of black screen.**
  Read the `--embed-hwnd` entry before reaching for it.
- The `local connection on 48010` + 1.5 s reveal guess — Beam reveals on `beam: first-frame`.
- The `already paired` stderr check in `engines.rs` — `pair` exits 0 in that case.
- The expected exe name is `beam-view.exe` throughout Beam: `engines.rs`, `fetch-engines.mjs`
  and the `finds_both_engines_in_the_fetched_tree` test all agree.

## Rules that bind this side

**Stay a separate process — for engineering reasons now, not licensing ones.** Beam is GPL-3
itself, as the first line of this document says, so nothing about linking threatens its licence.
What it would cost is a fork somebody has to rebase forever, plus the crash isolation and the
independent engine updates that separate processes buy. See the Licence section of `CLAUDE.md`,
which used to give the proprietary-source reason and no longer does.

**Do not share settings with an installed Moonlight.** Done: `app/main.cpp` sets the organisation
to `Beam` and the application to `beam-view`, so settings live in `HKCU\Software\Beam\beam-view`
and Beam clears its `hosts` key there before pairing. They used to land in
`HKCU\Software\Moonlight Game Streaming Project\Moonlight` — the same key any Moonlight the user
installed writes to — where Beam accumulated four stale host records, all claiming `127.0.0.1`,
and pairing broke. Keep the fork owning its own settings location.

**Errors belong to Beam.** When something fails, report it on stdout and exit. Do not put a dialog
on screen: the user is looking at Beam, and a message box from a program they have never heard of
is both confusing and the one thing this whole exercise is meant to prevent.

## Testing against Beam

1. Build a full deployable tree — `scripts\build-arch.bat Release x64`.
2. Copy `build\deploy-x64-release\` over Beam's bundled engine at
   `desktop\src-tauri\resources\engines\beam-view\`, or point `engines.rs` at your build.

   **That path, and not the one Beam actually runs from.** `tauri.conf.json` declares
   `"resources": ["resources/engines/**/*"]`, so every build copies that tree over
   `src-tauri/target/debug/resources/engines/`. Deploying into the target directory appears to
   work and is undone by the next rebuild -- which is worse than not working, because the session
   after that silently runs the old engine and the results look like the change did nothing.
3. Run Beam on two machines and connect. Loopback on one machine will not work: the client agent
   binds the same ports Sunshine listens on.

Once this repo publishes releases, `desktop/scripts/fetch-engines.mjs` in the Beam repo switches
from upstream's portable zip to ours — it already pins versions and verifies layout, so that is
close to a URL change. It also generates `THIRD-PARTY-NOTICE.txt`, which must then describe
`beam-view` as a *modified* Moonlight and link to this repo's source.
