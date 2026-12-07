# linux-wallpaperengine (WallpaperX fork)

The renderer [WallpaperX](https://github.com/jagrat7/linux-wallpaper-engine) runs to
draw Wallpaper Engine backgrounds on Linux. It builds on
[portghost-dev/linux-wallpaperengine](https://github.com/portghost-dev/linux-wallpaperengine),
a heavily extended fork of [Almamu/linux-wallpaperengine](https://github.com/Almamu/linux-wallpaperengine),
and adds what WallpaperX and its wallpaper maker need: rendering without a window,
streaming frames to the app, and closer parity with Wallpaper Engine's scene options,
effects and puppets. This project has used AI to assist in various aspects including
parity work, engine architecture changes and documentation.

WallpaperX downloads this renderer's latest release and runs it ahead of any other
`linux-wallpaperengine` on your PATH, so most people never install it by hand.

This fork's goal is a few things: make scene wallpapers render the way they do on
Windows with full parity, make the engine cheap enough on system resources to leave
running all day, and to provide the community with code and concept ideas that it can
take, modify, and use in open-source projects. The parity work here was built and
verified against the real Windows renderer, wallpaper by wallpaper, over several
months of side-by-side comparison. It's still nowhere near 100% complete, but most
scenes run remarkably close.

portghost-dev's work was built and tested on a system with a 5000 series NVIDIA GPU
and a 9000 series AMD CPU running CachyOS with Hyprland. Brief verification was done
on a VM running CachyOS with KDE Plasma. The engine was briefly checked for
portability using the AMD iGPU successfully.

[`ARCHITECTURE.md`](ARCHITECTURE.md) explains the machine: how the pieces fit, why
the design went this way, and where to start reading.
[`docs/FORK-MAP.md`](docs/FORK-MAP.md) is the per-capability reference behind it,
with `file::token` anchors for every claim, a complete switch and verb map, and a
guide to which pieces can be lifted on their own.

## What this fork adds

On top of portghost-dev's engine, described in the next section:

- **Rendering without a window.** `--headless` draws into an off-screen EGL
  surface of the `--window` size and never connects to a display server. With
  `--screenshot` it writes one PNG and exits on its own. `--frame-stream <file>`
  keeps rendering at `--fps` and writes each frame to `<file>` (a pipe or
  `/dev/fd/N` works): a 16-byte header (`LWEF`, then width, height and frame
  number as little-endian uint32) and the RGBA pixels, top row first. The engine
  waits while the reader is behind and exits when it goes away. WallpaperX's maker
  previews and thumbnails use these.
- **Scene options as Wallpaper Engine 2.8.52 draws them.** Camera shake
  (`camerashake`, `camerashakespeed`, `camerashakeamplitude`,
  `camerashakeroughness`), the `fov` and `perspectiveoverridefov` defaults and
  their clamping, and `zoom`.
- **Effects.** Effect render targets honour `width`, `height`, `fit`, `format` and
  `"uvs": "repeat"`; the effect matrices (`g_EffectModelMatrix`,
  `g_EffectTextureProjectionMatrix`) follow the layer's transform and rotation;
  effect conditions, functions and animated constants are evaluated; and the
  shader translation keeps names and formats Wallpaper Engine's HLSL relies on.
  Captions and particles are placed from the canvas size, not the zoomed view.
- **Puppets.** Bones are resolved by name, model files are parsed with bounds
  checks so every animation clip loads, and animation layers blend as authored:
  additive and override layers, with their weights.
- **No playlists in the engine.** The client decides what to show and when, so
  the lane system (rotation, schedules, timed advance) and the `lwe-ui` control
  panel are gone. Upstream's `--playlist` and `--steamplaylist` stay.
- **Releases.** Each `v<version>` tag publishes a ready-to-run x86_64 build,
  `linux-wallpaperengine-<version>-linux-x86_64.tar.gz`, with its libraries
  bundled and a `.sha256` beside it. See [Installing](#installing).

[`docs/FORK-MAP.md`](docs/FORK-MAP.md) lists each change with its anchors in the
source.

## What portghost-dev's fork changed from upstream

### Rendering
- Camera and projection work: orthographic and perspective cameras, parallax, zoom,
  and script-driven view changes now behave much closer to the Windows renderer.
- Particles: playback-rate dilation, start times, event-driven children
  (spawn/death/follow), animated-texture cycle behavior,
  instance overrides, and count-override semantics.
- Puppet skeletal animation for rigged scene objects.
- Scene lighting: light objects, a from-scratch reimplementation of the generated
  lighting shader module, corrected light-direction conventions, and mesh
  winding/chirality fixes. 3D model objects render.
- An HDR bloom ladder (RGBA16F), used when a scene's bloom calls for it.
- Script engine: the module subsystem works, scripts tick values renderers actually
  read, object angles use the documented units, and an audio-response API is
  available to scripts.
- Per-object sound volume applies as playback gain.
- Text objects: placement, point sizing, and width-limit truncation.

Parity is judged wallpaper by wallpaper against the Windows client; plenty of scenes
now look right, and the ones that do not are how the work continues.

### Performance and VRAM
- Roughly half the VRAM of upstream on typical scenes, and on some scenes
  considerably more than half saved. The pieces: ingest-time BC7/BC4/BC5 texture
  compression (visually gated before it was made the default), FBO pooling for layer
  composites, a mip-residency texture pipeline so VRAM tracks what is actually on
  screen, and per-scene fixes found by measuring against the Windows client's
  footprint.

### Architecture
- Two-service design: the wallpaper engine proper and a separate web-content
  service. Chromium (CEF) is spawned only when a web wallpaper is actually in use
  and torn down to zero when it is not.
- A daemon mode with a Unix-socket command API: switch wallpapers, query status,
  pause, and change settings live without restarting anything. Choosing what to
  show and when is the client's job; the engine has no lane system. Its one
  rotation is upstream's `--playlist` (also `--steamplaylist`), which plays a
  playlist saved in Wallpaper Engine's own config.json.
- The daemon owns its own state: the wallpaper on screen and the playback
  settings persist to disk and restore on boot, so a service restart is
  invisible and no client has to babysit the engine. A crash-loop guard boots
  it idle when the last two boots each died within 60 seconds of starting, and
  then holds the `--playlist` timer and every `show` a client marks
  `"automatic": true` until a plain `show` puts a wallpaper up. Until then the
  `status` reply (and `lwe status --json`) reports `"restore_refused": true`.
- Live property reload, a fullscreen-app policy handled by the engine itself
  (keep playing, pause, or free the outputs until the fullscreen window closes;
  stop frees the outputs only on the Wayland desktop and pauses elsewhere), and a
  running-apps rule: while a listed process is up, for example a local LLM that
  needs the VRAM, the engine pauses or, on the Wayland desktop, stands down on its
  own and comes back when the process exits. A stood-down engine is
  honest about it: VRAM is freed and resident memory drops to roughly 60 MB
  until the outputs come back.
- Console output from a misbehaving wallpaper is rate-limited so it cannot
  drown the engine's own logs.
- Hardened parsers for the binary formats a wallpaper package can carry, and hard
  caps on what a client of the command socket can do.
- Web wallpapers can read only their own folder and the Wallpaper Engine assets,
  never other files on your disk, and the engine service runs in a folder of its
  own under `$XDG_RUNTIME_DIR`.

## Installing

WallpaperX installs it for you: open Settings → Providers and press Install next to
Steam Wallpaper Engine, or apply a wallpaper and press Install in the dialog. It
downloads the latest release into its own folder, with no password and no package
manager.

To install a release by hand, download
`linux-wallpaperengine-<version>-linux-x86_64.tar.gz` from the
[latest release](https://github.com/jagrat7/wallpaperengine/releases/latest) and
unpack it anywhere. Everything it needs beyond the system's graphics, audio and
desktop libraries is inside, and it finds its own files from wherever it is linked:

```
mkdir -p ~/.local/lib/linux-wallpaperengine ~/.local/bin
tar -xzf linux-wallpaperengine-*-linux-x86_64.tar.gz -C ~/.local/lib/linux-wallpaperengine --strip-components=1
ln -s ~/.local/lib/linux-wallpaperengine/linux-wallpaperengine ~/.local/bin/linux-wallpaperengine
linux-wallpaperengine --help
```

The release is built on Ubuntu 24.04 and needs glibc 2.39 or newer: Arch, Fedora 40
or newer, Ubuntu 24.04 or newer, Debian 13. It is x86-64 only.

To build from source on an Arch-family system instead:

```
git clone https://github.com/jagrat7/wallpaperengine
cd wallpaperengine
bash install.sh
```

`install.sh` installs the dependencies through pacman, builds the engine, and
links it into `~/.local/bin`. It prints what it is doing at each step and lets
pacman ask before installing anything. Other distributions can follow
[Building the engine by hand](#building-the-engine-by-hand); the release workflow
in `.github/workflows/` shows the build on Ubuntu.

## Uninstalling

A release unpacked by hand goes with its folder and link:

```
rm -rf ~/.local/lib/linux-wallpaperengine ~/.local/bin/linux-wallpaperengine
```

WallpaperX keeps the build it downloaded under
`~/.config/Linux Wallpaper Engine/backends/linux-wallpaperengine/`, and removing the
app's data removes it.

For a build from `install.sh`: if you run the engine as the systemd user service `lwe-engine.service`, stop it
first:

```
systemctl --user disable --now lwe-engine.service
rm -f ~/.config/systemd/user/lwe-engine.service
```

Everything else lives under your home directory:

```
rm -f ~/.local/bin/linux-wallpaperengine ~/.local/bin/lwe ~/.local/bin/lwe-web-service
rm -f ~/.local/bin/lwe_bc7enc
rm -rf ~/.local/lib/lwe-engine
rm -rf ~/.config/lwe ~/.local/state/lwe ~/.local/share/lwe
```

An install from before the control panel was removed also left
`~/.local/bin/lwe-ui`, `~/.local/share/lwe-ui`,
`~/.local/share/applications/lwe-ui.desktop` and
`~/.config/autostart/lwe-ui.desktop`; delete them too.

The `rm -rf ~/.config/lwe ~/.local/state/lwe ~/.local/share/lwe` line removes
your settings, saved state, backups and the texture cache; skip it if you plan to
reinstall. The packages pacman installed are ordinary system
packages and stay; remove them with pacman if nothing else uses them.

## Building the engine by hand

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
make -C build -j$(nproc)
```

The configure step downloads the matching CEF binary distribution (large, one
time). Asset discovery is unchanged from upstream, and so is the dependency list
apart from ispc, which builds the BC7 texture-compression tool; see their
README if you are setting up from nothing.

Three notes for source builds:

- CEF's binary distribution ships a stripped `libvulkan.so.1` that can hijack the
  link when mpv pulls in a Vulkan-enabled libplacebo, surfacing as an undefined
  `vkCreateXlibSurfaceKHR`. The configure step deletes that copy, so a normal
  build resolves Vulkan against the system loader and needs no intervention.
- CEF ships only Release binaries. For a RelWithDebInfo build, symlink
  `RelWithDebInfo -> Release` inside the extracted CEF directory.
- The engine links ffmpeg by soname. When your distribution moves ffmpeg to a
  new major (8 to 9 changes `libavcodec.so.62` to `.63`, and so on) the built
  binary no longer starts, and a daemon that is already running hides that
  until it is restarted. Rebuild after such an update, and re-run the configure
  step first: CMake caches the full path of some libraries at configure time,
  SDL2 among them, so a bare `make` can fail to link against a file that no
  longer exists.

  ```
  cmake -B build
  make -C build -j$(nproc)
  ```

## Using LWE from the command line

`install.sh` links the engine into `~/.local/bin` a second time as `lwe`, and
under that name it answers four commands about a running daemon: `lwe status`,
`lwe off`, `lwe on` and `lwe --version`. Anything else is refused with exit
code 3.

`lwe status` prints what is on screen (labeled "last shown" while the screens
are off), whether the screens are on and, when they are off, why, the running
engine's version, and a line of settings. `lwe status --json` prints the
daemon's full `status` reply.

### A blurry wallpaper at your screen size

Two limits cap the size scenes are drawn at: `--resclamp` limits the whole
scene, and `--effectclamp` its glow and blur layers. Each value is a share of
your screen's resolution. 1.0, the default, is 100%, your screen's resolution,
and 2.0 is 200%. Values below 1 lower it toward 0 and trade away quality
quickly. 0 turns the limit off: nothing is capped, and the scene renders at its
own full size. Both accept values up to 4.

A scene made for a bigger canvas can look soft under the default limit. To turn
both limits off, start the engine with `--resclamp 0 --effectclamp 0`, or set
`LWE_SSFACTOR=0` and `LWE_CLAMPCOMPOSITES=0` in its environment. A `show`
command can also carry its own `ssfactor` and `clampcomposites` for one
wallpaper.

## Driving the engine from a shell

The daemon speaks one JSON object per line over
`$XDG_RUNTIME_DIR/lwe/engine.sock`, and anything that can write to a Unix socket
can drive it:

```
{ printf '{"id":1,"cmd":"status"}\n'; sleep 1; } | socat - "UNIX-CONNECT:$XDG_RUNTIME_DIR/lwe/engine.sock"
{ printf '{"id":2,"cmd":"show","args":{"id":"1311951951"}}\n'; sleep 5; } | socat - "UNIX-CONNECT:$XDG_RUNTIME_DIR/lwe/engine.sock"
```

Replies come back as JSON lines with the same `id`; long commands answer
`accepted` first and `done` when the swap finishes. Hold the connection open
until the reply arrives: the engine drops a client as soon as it closes its
write half, so a bare `printf | socat` runs the command but reads nothing back. Every state-changing command
is persisted by the engine itself, so the wallpaper and settings set from the
shell survive crashes and restarts with no client running. The full verb list with every
argument and bound is in [`docs/FORK-MAP.md`](docs/FORK-MAP.md) chapters 1 and
8; the wire schema is documented in `src/WallpaperEngine/Api/CommandDispatcher.h`.

`linux-wallpaperengine --version` prints the engine's version stamp alone on one line and exits, and the
`status` reply carries the same stamp in its `version` field.

## Settings

`linux-wallpaperengine --help` lists every flag with its values and default.
The engine takes thirteen settings. Give each one as a launch flag, or as the
environment variable beside it; when both are set, the flag wins. A flag's value
is checked when the engine starts, and a bad value stops it with a message that
names the flag. The `status` reply's `config` block shows each setting's value
and whether it came from a flag, the environment or the default.

| Flag | Variable | Takes | Default | What it does |
|---|---|---|---|---|
| `--resclamp` | `LWE_SSFACTOR` | a number up to 4; 0 or below is no cap | 1 | Caps the size a scene is drawn at, as a multiple of your largest screen. Lower saves video memory. It never enlarges anything, and turning it off can remove blur this cap caused. |
| `--effectclamp` | `LWE_CLAMPCOMPOSITES` | a number up to 4; 0 or below is no cap | 1 | The same cap for glow, blur and the other effect layers, set on its own. |
| `--texturecache` | `LWE_TEXCOMP` | on or off | on | Uses the compressed textures built at import; off loads the originals and deletes nothing. |
| `--texturedetail` | `LWE_TEXDETAIL` | auto or full | auto | auto loads smaller textures when your screen does not need the full size; full always loads everything. |
| `--videodecode` | `LWE_HWDEC` | software or auto | software | How video wallpapers are decoded; auto uses the graphics card when it can. |
| `--color` | `LWE_CC` | "brightness contrast saturation hue" | "1 1 1 0" | The color correction every wallpaper starts with. The flag takes the hue in degrees; the variable takes radians. |
| `--speed` | `LWE_TIMESCALE` | a number from 0 to 10 | 1 | How fast scene animation runs; 0 freezes it. |
| `--watchdog` | `LWE_DEADMAN` | whole seconds, or a whole number with s, m or h, up to 24h; 0 is off | 300 | Once a client has pinged the engine, if the engine then draws nothing and hears nothing for this long, it frees your screens (on the Wayland desktop; elsewhere it only logs). It restarts nothing. |
| `--lightdimming` | `LWE_CLASSICK` | 0.01 to 1000 | 16 | Overall brightness of the lights inside scenes; higher is dimmer. |
| `--lightfalloff` | `LWE_CLASSICEXP` | 0.5 to 6 | 2 | How quickly scene lights fade with distance. |
| `--audiogain` | `LWE_AUDIOGAIN` | 0.1 to 20 | 1 | How strongly wallpapers react to sound. |
| `--audiosmoothing` | `LWE_AUDIOSMOOTH` | 0 to 500 milliseconds, as 90 or 90ms | 90 | How smoothly the sound levels wallpapers react to change. |
| `--socket` | `LWE_SOCKET` | a path | `$XDG_RUNTIME_DIR/lwe/engine.sock`, else `/tmp/lwe-<uid>/engine.sock` | Where the engine listens for commands. |

Apart from `--watchdog`, number flags take plain decimal numbers: a sign, a
decimal point and an exponent such as 1e3 are fine, but not hex, inf or nan, and
-0 means 0.

Good to know:
- A client that starts the engine passes its own settings, so change them in
  that client. The flags are for an engine you start yourself: from a shell, a
  compositor config or your own unit.
- The variables keep their old forms: `LWE_CC` takes the hue in radians,
  `LWE_DEADMAN` plain seconds, `LWE_TIMESCALE` any speed up to 20, and
  `LWE_HWDEC` any of mpv's hardware decoding modes.
- With `--daemon`, a saved state brings back light dimming, light falloff and
  sound strength right after launch and shows the wallpaper that was on screen,
  with its own speed and color or else these flags' values. A wallpaper on the
  command line (`--wallpaper`, alone or after `--screen` or `--span`, or
  `--steamplaylist` after `--screen`) skips the saved state. The `config` block
  shows the flags' values. Two engines started with different `--socket` paths
  still share one saved state; give each its own `XDG_STATE_HOME`.
- A `show` command that carries its own caps or texture choices keeps them for
  that wallpaper, whatever the flags say.
- A value that starts with a dash can't be given unless it is a plain number
  such as -1; write a path that starts with a dash as `./-name`.

```
linux-wallpaperengine --screen DP-1 --wallpaper 2317494988 --resclamp 0 --texturedetail full --speed 0.5 --color "1.1 1 1.2 15" --watchdog 10m
```

### Plainer flag names

Every flag keeps its old spelling. Fifteen also have a plainer name. Both
spellings are the same flag, so giving both for a flag that can appear only once
is refused.

| Plainer name | Old name |
|---|---|
| `--screen` | `-r`, `--screen-root` |
| `--span` | `--screen-span` |
| `--wallpaper` | `-b`, `--bg` |
| `--steamplaylist` | `--playlist` |
| `--edge` | `--clamp` |
| `--mute` | `-s`, `--silent` |
| `--no-automute` | `--noautomute` |
| `--no-audioreactive` | `--no-audio-processing` |
| `--listen` | `--api-socket` |
| `--assetsfolder` | `--assets-dir` |
| `--no-particles` | `--disable-particles` |
| `--no-mouse` | `--disable-mouse` |
| `--no-parallax` | `--disable-parallax` |
| `--fullscreen-active-only` | `--fullscreen-pause-only-active` |
| `--fullscreen-ignore` | `--fullscreen-pause-ignore-appid` |

`--edge` takes extend, blank or tile, the same as the old words clamp, border
and repeat, which still work. The default is extend. It applies to the screen
named just before it; given before any screen, it sets the window and the
starting value for the screens named after it.

`--fullscreen keep`, `pause` or `stop` sets what happens while a game or app is
fullscreen: keep playing, pause, or stop and free the screens (stop frees the
screens only on the Wayland desktop and pauses elsewhere). Without it the engine
pauses, or stops with `--daemon`; `--fullscreen` wins over `--daemon` in either
order. `--no-fullscreen-pause` does the same as `keep`, unless a later
`--daemon` sets stop. `--fullscreen` and `--no-fullscreen-pause` can't be given
together. With `--daemon`, a restored state also brings back its saved
fullscreen choice. With automute on, as it is by default, an engine started with
`--listen` (or `--api-socket`) and `--fullscreen keep` (or
`--no-fullscreen-pause`) mutes the wallpaper's sound while an app is fullscreen,
as it does with `--daemon`; `--no-automute` turns this off.

### Debugging switches

The engine also has about eighty debugging switches for diagnosing problems.
They are unsupported and can change or disappear in any release.
`linux-wallpaperengine --help-debug` lists them, and `--debug switch=value` sets
one, for example `--debug audit=on`. Each name is an alias for an engine
variable, which still works.

## Troubleshooting

- On a machine with no usable GPU, CEF falls back to software rendering through
  `vulkan-swrast`. Web wallpapers still run, but slowly. This is a fallback, not
  a supported configuration.
- On KDE Plasma, the Peek at Desktop shortcut (Meta+D by default) hides the
  wallpaper along with the windows, because the wallpaper is a desktop-layer
  surface. Press it again to bring it back.
- A wallpaper folder with a project.json the engine cannot use (not a regular
  file, larger than 4 MiB, unreadable, or not valid JSON) is skipped when the
  engine starts, with one log line naming the folder and the reason, and the
  engine starts with the rest; `journalctl --user -u lwe-engine.service` shows
  it.
- A scene whose objects depend on each other in a loop still loads; the log
  names the objects in the loop ("Dependency cycle among scene objects ...").

## Credits

- [Almamu](https://github.com/Almamu) and the linux-wallpaperengine contributors.
  This fork stands entirely on their engine, and it is meant as a thank-you to
  that work, not a replacement for it.
- [portghost-dev](https://github.com/portghost-dev/linux-wallpaperengine), whose
  extended fork this one is built on: the parity, performance and architecture work
  described above.
- Fixes and ideas were adopted from the parallel forks by
  [ian-vinson](https://github.com/ian-vinson) and
  [Haberno](https://github.com/Haberno), including CEF bootstrap fixes, live
  property reload, audio device handling, config parsing, package lookup behavior,
  and parts of the shadow and tube-light work that extended this fork's existing
  lighting system. Their work is credited here rather than inline in the source.

## License

GPLv3, same as upstream. See LICENSE.
