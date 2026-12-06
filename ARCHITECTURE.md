# Architecture

**Audience.** A developer who knows upstream linux-wallpaperengine (or C++ graphics
code generally) and wants to understand this fork: what it does differently, why those
choices were made, how the pieces fit, and where the code is. Read top to bottom once;
after that, use `docs/FORK-MAP.md` (the companion document) as the per-capability reference
with `file::token` anchors.

**Conventions.** Paths are relative to the repository root. Anchors (`File.ext::token`) refer to this
tree as published. "Upstream" is Almamu/linux-wallpaperengine at `b016d7d`, the base
this fork sits on. Everything stated here was verified against the code; anything that
rests on measurement rather than code says so.

---

## 1. The system at 10,000 feet

Upstream is a single process: it loads wallpapers and renders them, driven by the
compositor's frame callbacks, configured entirely at launch time.

This fork turns that into a small system of cooperating processes:

```
┌────────────────────┐  ┌─────────────────────────────────────────┐
│  lwe  (shell)      │  │  a client (not in this repository):     │
│  the engine binary │  │  picks what to show and when, owns any  │
│  by name: status,  │  │  playlist, runs the engine              │
│  off, on, version  │  └───────────────┬─────────────────────────┘
└─────────┬──────────┘                  │ JSON lines over Unix socket
          │                             │ ($XDG_RUNTIME_DIR/lwe/engine.sock)
          ▼                             ▼
┌──────────────────────────────────────────────────────────────────────────┐
│  linux-wallpaperengine  (the engine; one process, one thread owns the    │
│  loop, a worker pool simulates particles inside the frame)               │
│                                                                          │
│  - daemon mode: boots with surfaces up, restores its own persisted       │
│    state (wallpaper, settings), or waits idle for work                   │
│  - command API: 24 verbs, strictly validated, id-correlated replies      │
│  - renders scenes/video into offscreen FBOs, presents to layer surfaces  │
│  - owns all GL, all wallpaper state, the fullscreen policy, the          │
│    running-apps rule, and the VRAM residency machinery                   │
└───────────────┬──────────────────────────────────────────────────────────┘
                │ spawns on first web wallpaper (posix_spawn, hardened)
                ▼
┌──────────────────────────────────┐      ┌──────────────────────────────┐
│  lwe-web-service                 │      │  lwe-web-helper              │
│  owns CEF (browser process)      │─────▶│  tiny binary that hosts      │
│  exists only while a web         │ CEF  │  CEF's child processes       │
│  wallpaper does                  │spawn │  (renderer/zygote)           │
└───────────────┬──────────────────┘      └──────────────────────────────┘
                │ frames: shared-memory ring (zero socket traffic steady-state)
                │ control: length-prefixed binary over a second Unix socket
                ▼
        back to the engine, which uploads frames as textures
```

The design drivers, in the order they shaped the system:

1. **A wallpaper engine must answer when nothing is happening.** Upstream's Wayland
   loop blocks in `wl_display_dispatch` until the compositor sends events (upstream
   carries a TODO about exactly this). With monitors asleep (DPMS) there are no events,
   so a control command placed in the loop body would never run. Everything about the
   daemon's event loop follows from this.
2. **Chromium must not be able to kill the desktop.** Upstream links CEF into the
   engine; a renderer crash or CEF bug takes the wallpaper down with it. CEF is also a
   few hundred MB of process that web wallpapers need and nothing else does. So CEF
   lives in a separate, supervised, disposable service.
3. **It must be cheap enough to leave running all day.** Upstream holds every texture
   and FBO at full size forever. The fork caps texture residency to what the display
   can show, pools composite buffers, compresses textures at ingest, and - when a
   fullscreen or listed app needs the machine - releases its outputs entirely (VRAM
   freed, socket still answering) where the driver can (the Wayland desktop; elsewhere
   it pauses) and takes them back on its own the moment the claim clears. A release
   also evicts the process's clean library pages, so a
   released engine reads ~60 MB in a process monitor (measured), not hundreds. Both policies
   live in the engine itself; no outside watcher is involved.
4. **Parity with the Windows renderer is the point.** Scene lighting, 3D models,
   skeletal puppets, particle child systems, perspective cameras, fog -
   the things upstream stubs or drops are implemented, measured wallpaper by wallpaper.

---

## 2. The engine process

### 2.1 The main loop, and why it looks like this

Upstream's Wayland loop is `wl_display_dispatch(display)`, which blocks until Wayland
traffic arrives, with rendering driven by frame callbacks. The fork replaces it with
the textbook non-blocking Wayland integration in
`src/WallpaperEngine/Render/Drivers/WaylandOpenGLDriver.cpp` (`dispatchEventQueue`,
WaylandOpenGLDriver.cpp::dispatchEventQueue):

```
prepare_read → flush → poll(fds, timeout) → read_events/cancel_read → dispatch_pending
```

Three properties matter:

- **The poll set is the Wayland fd plus every command-API fd**
  (`getApiWakeFds`, WaylandOpenGLDriver.cpp::dispatchEventQueue). A socket command wakes the loop even when the compositor
  is completely silent.
- **The timeout is always bounded**: 100 ms with the API up, 2000 ms without (WaylandOpenGLDriver.cpp::dispatchEventQueue).
  Nothing ever sleeps forever.
- **`POLLERR|POLLHUP|POLLNVAL` on the display fd requests exit** (WaylandOpenGLDriver.cpp::dispatchEventQueue) instead of
  spinning on a dead compositor.

Frame callbacks no longer render inline from the listener. The callback only sets
`framePending` (`Render/Drivers/Output/WaylandOutputViewport.cpp::framePending`); the loop then renders each
signaled viewport once per pass (WaylandOpenGLDriver.cpp::framePending). Two further protections keep the loop
alive in adversarial conditions: if no frame has rendered for 2 seconds, every viewport
is re-kicked (keepalive, WaylandOpenGLDriver.cpp::secondsSinceLastRender with the app-side stamp at
`WallpaperApplication.cpp::m_lastRender`) - this restarts the callback chain after
DPMS-on or hotplug - and `eglSwapInterval(0)` is forced per surface
(`Render/Drivers/Output/WaylandOutputViewport.cpp::makeCurrent`) so a DPMS-off output can never wedge the swap.

The frame cap paces scene renders, not loop passes. Before updating a viewport the loop
asks whether that update will run the scene (`WallpaperApplication.cpp::willRenderScene`);
the first such update in a pass waits out the remainder of `1/cap` since the previous
pass's first scene render (WaylandOpenGLDriver.cpp::paceRender), and viewports that only
present a shared mirror frame never sleep. Two counters follow: the pass counter advances
every pass and keys the once-per-pass scene render (`VideoDriver.h::getPassCounter`); the
frame counter advances only when a scene rendered and is what `status` reports as
`frames` (WaylandOpenGLDriver.cpp::getFrameCounter).

At the top of every loop pass, before rendering, the app services its control surface
(`WallpaperApplication::show()` at WallpaperApplication.cpp::show): the property-reload check, pending socket commands, the deadman tick, the fullscreen-gate tick, the running-apps poll, and the
crash-guard's survived mark. **Commands are answered even while paused, released, or
parked** - that is the whole point of the architecture. The paused pass is the one
that does not poll: it sleeps for a quarter second
(`WallpaperApplication.cpp::FULLSCREEN_CHECK_WAIT_TIME`) and skips the event dispatch,
so a command is answered within 250 ms instead of at frame cadence, and Wayland
events, hotplug included, wait for resume.

The same discipline applies to replies: `CommandServer::respond()` waits for a wedged
client in bounded slices (500 ms total) and then drops it
(`Api/CommandServer.cpp::respond`). A slow reader loses its connection, never the
engine.

### 2.2 The command API

New directory `src/WallpaperEngine/Api/`, two classes:

- **`CommandServer`** - transport. Non-blocking AF_UNIX socket, line-framed. Security
  is hard-coded in three layers: the runtime directory is created 0700 (only when the
  server created it), the socket is 0600, and every accepted peer must pass a
  `SO_PEERCRED` same-uid check (CommandServer.cpp::authenticatePeer). A client that never terminates a line is
  dropped at 64 KiB buffered; at most 8 clients. The listen path doubles as a
  single-instance guard with probe-before-unlink semantics (CommandServer.cpp::someoneIsListening).
- **`CommandDispatcher`** - validation. One JSON object per line,
  `{"id": int, "cmd": verb, "args": {...}}`. Every verb and argument is validated
  before any handler runs (`Api/CommandDispatcher.cpp::parse`); nesting depth is pre-capped
  to stop parser stack exhaustion (Api/CommandDispatcher.cpp::parse); wallpaper ids must match
  `[A-Za-z0-9_-]{1,64}`, so no wire input can be path-shaped (Api/CommandDispatcher.cpp::validBackgroundId). The 24 verbs
  and their argument contracts are tabulated in docs/FORK-MAP.md chapters 1 and 8.

Replies follow an **accepted-then-done** pattern: a long command (`show`) acks immediately and send `done`/`failure` with the same id when the
multi-second work finishes, so a client can tell "never heard you" from "working on
it" (schema comment, `CommandDispatcher.h::Command::Api`).

The handlers live in `WallpaperApplication.cpp` (`handleApiCommand`, WallpaperApplication.cpp::handleApiCommand) and
are deliberately the thick part: the Api/ classes stay pure transport+validation, the
app owns all state changes. This is the fork's single largest body of new code and the
main porting cost (see the cherry-pick guide in docs/FORK-MAP.md).

### 2.3 Daemon mode and the boot sequence

`--daemon` (`ApplicationContext.cpp::loadSettingsFromArgv`) implies the API socket, defaults the
fullscreen policy to Stop (the engine handles it itself; persisted state and client
verbs both override), and exempts the launch from the "at least one background"
requirement. A daemon boot registers every screen's layer surface with an **empty
path** (`--screen-root` with no wallpaper), so outputs exist and the loop runs.

The daemon then restores its own state. Every mutating verb persists the durable
state (the current show with its args, pause, fps, volume, toggles, policies) to
`$XDG_STATE_HOME/lwe/engine/engine-state.json` via temp+rename, and an idle daemon boot
replays it through the same core paths a client `show` takes
(`persistRuntimeState` WallpaperApplication.cpp::persistRuntimeState, `restoreRuntimeState` WallpaperApplication.cpp::restoreRuntimeState). A crash or restart
therefore comes back on the wallpaper that was actually on screen. A restart is invisible
without any client connected. A crash-loop guard tracks boot survival in
`boot-history.json`: when the last two boots died within 60 seconds of starting,
restore is refused and the engine boots idle, naming the re-arm path in its log. It then
holds the `--playlist` timer and any `show` marked `"automatic": true`, and reports
`restore_refused` in status, until a `show` without that mark succeeds
(`Application/BootGuard.cpp::release`); the playlist timer then runs a full delay from it. A state file
written by an older build that still carries lane, playlist or schedule fields loads; those
fields are ignored and dropped at the next write.
systemd starts the engine at graphical-session; no client needs to exist.

`--api-socket` alone gives you the socket with a normal (wallpapered) boot.

### 2.4 `show`: the hot swap

`show` is the heart of the system. Every caller resolves the id and preflights the
project first, then invokes `applyShowCore`
(`WallpaperApplication.cpp::applyShowCore`):

1. Resolve the id against the lwe library roots, then the Steam workshop - never a raw
   path (`resolveLibraryBackground`, WallpaperApplication.cpp::resolveLibraryBackground). Preflight-parse the project.
2. Apply per-show args (color correction, speed, properties, volume, scaling, clamp,
   skip sets, fullscreen policy) - scaling/clamp are written **before** the rebuild
   because they key the mirror groups (WallpaperApplication.cpp::applyShowCore).
3. Rebuild everything: tear down scenes, evict sole-owner cache textures, reload,
   rebuild (`rebuildForCurrentBackgrounds`, WallpaperApplication.cpp::rebuildForCurrentBackgrounds).
4. On any exception, restore the 14 snapshotted previous settings and rebuild the old
   set (WallpaperApplication.cpp::applyShowCore). A failed show never leaves a half-applied state.
5. On success, record the show as the current one (`m_current`: id, args, and the
   client's opaque `ui_id`, which `status` echoes back so a client can match the
   wallpaper on screen to its own item).

### 2.5 What to show next is the client's call

The engine has no lane system: no socket playlists, rotation verbs, schedule or
history. It shows one wallpaper at a time, the last `show` it was given, and a client
that wants a playlist sends the next `show` itself. `set-fit` changes the zoom and pan
of the wallpaper on screen and is saved with its show args.

The one rotation the engine runs is upstream's `--playlist` (also `--steamplaylist`). At
launch it reads the named playlist from Wallpaper Engine's own config.json
(`ApplicationContext.cpp::getPlaylistFromConfig`) and then, from the per-frame update,
swaps the wallpaper of its screen, or of the window, every `delay` minutes (at least
one), in order or shuffled, skipping items that fail to load
(`WallpaperApplication.cpp::updatePlaylists`, `WallpaperApplication.cpp::advancePlaylist`).
Paused time does not count unless the playlist sets `updateonpause`. It is fixed at
launch: no verb changes it, the state file does not save it, and a `show` does not stop
it, so the next advance replaces the shown wallpaper. A `--playlist` after `--screen`
is a command-line wallpaper, so that boot never restores saved state.

### 2.6 Output lifecycle: release / acquire / deadman / fullscreen-stop / app rule

Outputs are a state machine with a single release reason (`ReleaseReason { Live, Verb, Deadman,
Fullscreen, AppCondition }`, `WallpaperApplication.h::ReleaseReason`):

- **`release-outputs` / `acquire-outputs` verbs** - explicit control. Release tears
  down GL first (while a context is still current) and then the layer surfaces;
  acquire rebuilds. Idempotent; a Verb hold cannot be downgraded by other sources
  (WallpaperApplication.cpp::apiReleaseOutputs). On a driver that cannot release its
  surfaces (anything but the Wayland desktop) release refuses before tearing anything
  down, with "driver does not support releasing outputs".
- **Deadman switch** - after the first `ping` is ever seen, if both pings and renders
  stop for `LWE_DEADMAN` seconds (default 300), outputs release themselves where the
  driver can release them (the Wayland desktop; elsewhere the engine logs that once per
  stall and does nothing more): the orphan
  reflex for "the client died, don't burn GPU forever" (`tickDeadman`, WallpaperApplication.cpp::tickDeadman).
  A ping under a Deadman hold re-acquires; under a Verb hold it does not.
- **Fullscreen stop** - when the live policy is `stop` and a relevant fullscreen app
  appears, outputs shed; they re-acquire the moment it clears (`tickFullscreenGate`,
  WallpaperApplication.cpp::tickFullscreenGate). Only a driver that can release its
  surfaces does this (the Wayland desktop); on any other, stop pauses as pause does
  (`Application/FullscreenPolicy.cpp::inEffect`).
- **Running-apps rule** - `set-app-conditions` gives the engine a list of process
  names and a behavior (off/pause/stop). A 3-second poll of `/proc/PID/comm` -
  process existence is the only honest signal for a windowless CLI process like a
  local LLM - drives it: pause is the master-pause fact (timescale 0, prior speed
  restored on release), stop releases the outputs with reason `app` and re-acquires
  when no listed process remains, or pauses the same way where the driver cannot release
  them (`tickAppCondition`, WallpaperApplication.cpp::tickAppCondition). Each mechanism
  only ever undoes what it engaged; holds owned by a bench, the deadman, or the
  fullscreen gate are never stolen.

The fullscreen policy itself is now tri-state - Off / Pause / Stop
(`FullscreenBehavior`, `ApplicationContext.h::FullscreenBehavior`) - live-settable via
`set-fullscreen`, with a live-editable app-id ignore list (`set-fullscreen-ignore`
triggers an immediate detector recount, `Render/Drivers/Detectors/WaylandFullScreenDetector.cpp::recomputeRelevance`).
Pause means freeze (rendering halts, allocations stay);
Stop means release the outputs entirely where the driver can (the Wayland desktop),
and pause elsewhere.

### 2.7 VRAM: the steady-state pipeline

The shipped answer to VRAM cost is steady-state, not pause-time: composite FBOs are
leased from a per-scene ping-pong pool instead of dedicated per layer (`LWE_FBOPOOL=0`
disables), sized to on-screen coverage and clamped to output size x `LWE_CLAMPCOMPOSITES`, the
effect factor, while the scene target clamps to output size x `LWE_SSFACTOR` (each factor a
number at most 4, 0 or below off; canvas/view split, `CScene.cpp::largestOutputSize`, which is
the largest screen the wallpaper plays on, the largest monitor even for a bench window;
`LWE_CLAMPCOMPOSITES` at 0 or below leaves the composites uncapped, so effect chains keep their
texel size), and mip residency can cap uploads to the
largest live output dimension with per-frame demand expansion (on by default,
any `LWE_TEXDETAIL` other than auto opts out;
`MipResidency.cpp`). Offline BC7/BC4/BC5 compression is ingested from a disk cache
keyed by sha256 of the source's format, image type and every stored level, after the
container's LZ4 wrapping is reversed and before any image decode (`uploadFromTexcache`, `CTexture.cpp::uploadFromTexcache`;
the encoder shim is `tools/texcomp/lwe_bc7enc.cpp`, x86-64 only via ispc; the cache
is produced by the client at import; an entry the reader cannot
match to its source, or one without encoding revision 2 and key version 2, loads raw,
`Render/TexcacheMeta.cpp::acceptTexcacheMeta`). And the full-reclaim path is not pause at all:
it is `stop` - on the Wayland desktop the fullscreen/app-condition policies release the
outputs (section 2.6; elsewhere stop pauses),
and a client can stop the engine process outright.

---

## 3. The web stack: CEF out of the engine

Upstream created `WebBrowserContext` inside the engine and linked libcef into it. The
fork moves CEF out of the engine process entirely (the engine lib no longer compiles
or links any CEF code; the `WebBrowser/` classes build into the two web binaries)
and replaces it with two processes:

- **`lwe-web-service`** (`src/web-service-main.cpp`) owns `CefInitialize`, the scheme
  handlers, and the browser instances. It is spawned by the engine only when a web
  wallpaper is actually created (`CWeb`'s ctor -> `HelperClient::create` ->
  `ensureHelper` -> `spawnService`, `WebHelper/HelperClient.cpp::ensureHelper` and `WebHelper/HelperClient.cpp::spawnService`), and it **exits when
  the last web wallpaper goes away** (default 1 s grace, `LWE_WEB_IDLE_EXIT_MS`;
  `Service/HelperServer.cpp::LWE_WEB_IDLE_EXIT_MS`) or immediately when the engine disconnects.
- **`lwe-web-helper`** (`src/web-helper-main.cpp`) is an 11-line binary set as CEF's
  `browser_subprocess_path`, so CEF's renderer/zygote children exec something tiny
  instead of the service.

**Control channel** (`WebHelper/Protocol.*`, `MessageChannel.*`): length-prefixed
binary over a Unix socket - Create/Resize/MouseMove/MouseClick/InjectProperties/
SetProperty/AudioSpectrum/Destroy down, FrameReady/PageLoaded/PageFailed up. Caps:
1 MiB per message, 8 MiB queued output, 16384x16384 max dimensions. Same-uid
authenticated, 0600 socket, protocol-version handshake at spawn.

**Frame transport** (`WebHelper/FrameContract.*`): per-instance POSIX shm object
(`/dev/shm/lwe-web-<pid>-<id>-<gen>`), fixed header + two BGRA slots, seqlock
publishing. The engine maps it read-only after validating every header field; the
socket only carries a `FrameReady` once per generation. Steady-state video frames
cross zero socket bytes.

**Supervision** (`HelperClient`): spawn hardening captures the startup signal mask and
closes fds >= 3 in the child (`SpawnGate.cpp`); an unexpected death SIGKILLs the child,
unlinks orphaned shm, replays every instance and its properties into a respawned
helper, with doubling backoff and a crash-loop cooldown (`LWE_WEB_CRASHGUARD`). A
Catch2 test proves a non-web session never spawns anything
(`Testing/Cases/WebHelperStartupCost.cpp`), and a ~1700-line integration probe
(`tools/web-frame-probe.cpp`) measures frame transport, respawn fidelity, and orphan
hygiene.

The `wp<workshopId>` URL scheme universe is enumerated from the wallpaper library at
spawn and baked into the service's config, so a helper can only ever serve wallpapers
that were in the library when it started. Each wallpaper's scheme serves only its own
folder, its scene.pkg when that is a real package file inside the folder, and the assets
folder, never the process's working folder (`AssetLocator.cpp::setupWebAssetLocator`); the
generated service runs the engine and the web service in their own runtime folder,
`$XDG_RUNTIME_DIR/lwe-engine`.

---

## 4. Clients

The engine ships no control panel. Everything a client does goes through the command
socket: it starts the engine (for example as a systemd user service or a child
process), sends `show` with fully resolved per-wallpaper args, pushes policy with
`set-fullscreen`, `set-fullscreen-ignore` and `set-app-conditions`, and polls
`ping`+`status`, which doubles as the deadman heartbeat. Playlists, the library and
per-wallpaper settings belong to the client. The engine binary run under the name
`lwe` is the only client in this repository: it answers `--version` itself and
`status`, `off` and `on` over the socket, and refuses anything else
(`Application/LweCommand.cpp`).

---

## 5. Three flows worth tracing in the code

**A client shows a wallpaper (daemon era).**
client sends `show` with resolved args -> socket ->
`WallpaperApplication.processApiRequests` (the per-pass drain point), which loops
`CommandServer.drain` -> `CommandDispatcher.parse` (validates) -> `handleApiCommand` ->
ack `accepted` -> `applyShowCore` (args, rebuild, rollback on failure, record as
current) -> `done` -> the client sees the new `current` in the next `status` poll. Anchors in section 2.2-2.4.

**A web wallpaper frame.**
CEF paints offscreen in the service -> `RenderHandler` copies into the shm back slot ->
seqlock release-store -> `FrameReady` once per generation -> engine `CWeb` maps/validates
the ring -> per frame, `FrameReader.consume()` latches the live slot (abandons after 4
torn reads, keeps old texture) -> `glTexSubImage2D`. Socket silent the whole time.
Anchors in section 3.

**A fullscreen game starts (policy = stop on the Wayland desktop, the shipped reclaim path).**
Wayland detector recount -> `tickFullscreenGate` sees a relevant fullscreen toplevel ->
`apiReleaseOutputs`: GL is torn down while a context is still current, then the layer
surfaces are destroyed - the desktop goes from full scene VRAM to nothing, and the
socket still answers while released. Game exits -> detector clears -> outputs
re-acquire and the wallpaper rebuilds. (With policy = `pause`, or `stop` on a driver
that cannot release its surfaces, the scene merely freezes and keeps its allocations.
The outermost option is the client stopping
the engine entirely.) Anchors in section 2.6.

---

## 6. Directory guide

| Path | What it is |
|---|---|
| `src/WallpaperEngine/Api/` | **new** - command socket transport + validation |
| `src/WallpaperEngine/WebHelper/` | **new** - protocol, shm frames, spawn gate, client/server |
| `src/WallpaperEngine/Application/` | app context (flags/settings), WallpaperApplication: all daemon handlers, lifecycle |
| `src/WallpaperEngine/Render/` | scenes, textures, FBOs, camera, drivers; **new**: MipResidency, OverlayLabel |
| `src/WallpaperEngine/Render/Objects/` | renderables; **new**: CModel, CLight, PuppetModel |
| `src/WallpaperEngine/Render/Shaders/` | GLSL assembly incl. the generated LightingV1 module |
| `src/WallpaperEngine/Data/` | parsers, models, BinaryReader/MemoryStream; **new**: AnimationTimeline, Sha256 |
| `src/WallpaperEngine/Scripting/` | QuickJS engine, modules, builtins.js; **new**: LocalStorageObject, VectorModule |
| `src/WallpaperEngine/Audio/`, `Input/`, `VideoPlayback/` | drivers; **new**: NullAudioDriver, PointerMoveGate |
| `src/WallpaperEngine/Logging/` | logging base (`Log.h`/`.cpp`); **new**: InstrumentRegistry (runtime-toggleable log gates) |
| `src/WallpaperEngine/Testing/Cases/` | Catch2 suite (run `build/output/tests`; ctest is not wired) |
| `src/web-service-main.cpp`, `src/web-helper-main.cpp` | **new** - binaries owning CEF |
| `tools/texcomp/`, `tools/web-frame-probe.cpp` | **new** - BC7 encoder shim; web-stack integration probe |

---

## 7. Invariants to respect when changing code

These are the rules the system depends on; breaking any of them is a bug even if it
compiles:

1. **One thread owns the loop.** Rendering, command execution, and all engine-state
   changes happen on the main thread. Two exceptions: the inherited SDL audio reader
   thread and callback, which cross into a stream under its own mutex and leave
   through a reader-done flag (`Audio/AudioStream.h::markReaderDone`); and the
   particle worker pool (`Render/Utils/WorkPool.cpp::WorkPool`), which the scene hands
   a batch of particle simulations after the script and animation ticks and joins
   before any object renders (`Render/Wallpapers/CScene.cpp::simulateParticles`).
   Workers touch only their own system's particles and never GL, so the loop still
   owns every frame.
   Nothing in the command path may block the loop: poll timeouts are bounded,
   replies are budgeted, respawns are one-attempt-per-pass. External services are
   polled, never awaited: PulseAudio, the media player over DBus, and the
   fullscreen check all answer on a later pass or not at all.
2. **Wire input is never trusted.** Ids are charset-validated before resolution; JSON
   depth and size are capped; every handler-side read is preceded by dispatcher
   validation of that exact key. Keep it that way when adding verbs. Content is not
   trusted either: the parsers charge every allocation against a budget
   (`Data/Parsers/TextureParser.cpp::chargeTextureBudget`), refuse counts and offsets
   that do not fit, and read workshop ids as 64-bit everywhere.
3. **GL ids are not stable across rebuilds.** Mip-residency expansion
   (`CTexture::expandResidency`) deletes and recreates texture objects, so holders
   must re-query `getTextureID` rather than cache a `GLuint`. The texture registry
   exists for this path - `expandCappedTexture` resolves a `TextureProvider*` back
   to its live `CTexture` - and the re-query rule stays as long as mip expansion
   exists. Video-backed textures are the exception: their GL object belongs to the
   player and expansion skips them.
4. **The `LWE_*` namespace is three things, not one.** Bisect kill switches (e.g.
   `LWE_FBOPOOL=0`, `LWE_NOBLOOM`) default to the shipped behavior and exist to
   isolate regressions. Plain configuration dials (socket paths, `LWE_DEADMAN`,
   mpv cache/thread caps, `LWE_SSFACTOR`) tune the system. Debug instruments
   (for example `LWE_*DUMP`, `LWE_*PROBE`, `LWE_*STATS`) are development logging; the three meant for runtime
   toggling go through `InstrumentRegistry`, which refuses launch-time-only gates.
   One caveat when adding one: a client that starts the engine may set several of
   these in its environment, so the value in force at runtime may have been decided
   by the client rather than at the getenv site.
5. **The engine shows, the client schedules.** The only timer that changes the
   wallpaper is upstream's `--playlist`, fixed at launch; every other change arrives
   as a `show`. Output holds stack by reason; a
   Verb hold cannot be downgraded.
6. **The client and engine agree through the socket, not through files** - except
   the texture cache described in section 2.7. If you add
   state, decide which side owns it and say so in the verb's contract.
7. **Whoever acquires, releases.** Pass uniforms and attributes are freed by the
   pass that allocated them (`Render/Objects/Effects/CPass.h::release`), script
   results by the adapter that created them, Wayland outputs through one teardown
   path whether the compositor removed them or the engine did, and audio streams by
   the driver that opened them, after the reader is done. A resource whose release
   lives somewhere else than its acquire is a leak waiting for a code path.

## 8. Where to start reading

1. `src/WallpaperEngine/Api/CommandDispatcher.h` - the wire contract, 55 lines.
2. `WaylandOpenGLDriver.cpp::dispatchEventQueue` - the loop.
3. `WallpaperApplication.cpp::show` - what happens every pass; then
   `handleApiCommand` (WallpaperApplication.cpp::handleApiCommand) and `applyShowCore` (WallpaperApplication.cpp::applyShowCore).
4. `WebHelper/Protocol.h` and `FrameContract.h` - the web stack's two contracts.
5. `CScene.cpp` ctor (CScene.cpp::LWE_NOBLOOM; the assembly body starts at CScene.cpp::CScene) - how a scene comes
   together (bloom ladder, lights, clamping); then `renderFrame`.
6. `Application/LweCommand.cpp` - the smallest client of the socket.

After that, docs/FORK-MAP.md gets you from any capability name to its code.

---

*Companion document: `docs/FORK-MAP.md` - the per-capability reference with full switch,
verb, and env-var tables and the cherry-pick guide. If this narrative and the code
ever disagree, the code is right; the anchors are where to check.*
