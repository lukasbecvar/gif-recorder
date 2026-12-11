# gif-recorder

A small screen recorder for animated GIFs on Linux. It works primarily on
**Wayland** and also on **X11**. The workflow is the same as
[Peek](https://github.com/phw/peek): a window frame sits on top of your desktop,
you move or resize it over the part of the screen you want, press
**Record as GIF**, and everything inside the frame is recorded.

- Written in C++20 with few dependencies. There is no GUI toolkit: the UI is
  drawn by its own software renderer, with text rendered by an embedded font.
- Has its own GIF encoder with a separate palette for each frame (exact
  colours when a frame has ≤ 255 of them, median cut otherwise). Frames only
  store the pixels that changed, and identical frames are merged.
- Can also save **APNG**, **WebM** and **MP4** when `ffmpeg` is installed.
- Built in Docker, so you only need Docker to compile it.

## How it works

| | Wayland | X11 |
|---|---|---|
| Recording frame | Transparent `wlr-layer-shell` overlay. The input region only covers the frame, so clicks inside the area reach your windows | Override-redirect window cut to the frame with `XShape` |
| Screen capture | `xdg-desktop-portal` ScreenCast + PipeWire | `XShmGetImage` + XFixes cursor |
| Mouse cursor | Drawn into the frames by the compositor (portal `cursor_mode`) | Composited from XFixes |

A normal Wayland window can't find out where it is on the screen. That's why
Peek doesn't work on most Wayland desktops. gif-recorder avoids the problem
with a full-output layer-shell surface: the frame is drawn inside the surface,
so its position on screen is always known. The portal then streams the whole
monitor, and gif-recorder crops it to the frame. HiDPI and fractional scaling
are handled with `wp_fractional_scale_v1` + `wp_viewporter`.

The first time you record, the desktop asks which screen to share. That choice
is saved as a portal *restore token* (in `config.ini`), so later recordings
start right away.

### Compatibility

| Desktop | Status |
|---|---|
| KDE Plasma 6 (Wayland) | ✅ tested |
| Sway, Hyprland, other wlroots compositors | should work (needs `xdg-desktop-portal-wlr` or `-hyprland`) |
| GNOME (Wayland) | partial: GNOME has no layer-shell, so a fullscreen-window fallback is used |
| X11 (any WM) | ✅ works with or without a compositor |

## Building

### With Docker (recommended)

The four scripts in the project root cover everything:

```bash
./start.sh                  # build if needed, then run the app
./build.sh                  # incremental release build  ->  dist/gif-recorder
./build.sh --clean          # clean build from scratch
./build.sh --debug          # debug build
./build.sh --deb            # also build a Debian package  ->  dist/*.deb
./build.sh --rpm            # also build an RPM (Fedora)   ->  dist/*.rpm
./build.sh --arch           # also build an Arch package   ->  dist/*.pkg.tar.zst
./build.sh --packages       # all three packages
./test.sh                   # build + run the unit tests
./clean.sh                  # remove dist/ and build/
./clean.sh --all            # ... and the Docker image + compiler cache
```

Each script has `--help`. `build.sh` also accepts `--version VER`,
`--no-wayland`, `--no-x11` and `--native` (build on the host without Docker).
`start.sh` rebuilds automatically when a source file is newer than the binary,
and passes everything after `--` on to the app, e.g. `./start.sh -- --verbose`.

The build runs on Ubuntu 24.04. Because that glibc is older, the binary also
runs on newer distributions. You get:

```
dist/gif-recorder                  the program
dist/gif-recorder_<ver>_amd64.deb  Debian/Ubuntu package (with --deb)
dist/gif-recorder-<ver>-1.fcNN.x86_64.rpm
                                   Fedora package (with --rpm)
dist/gif-recorder-<ver>-1-x86_64.pkg.tar.zst
                                   Arch Linux package (with --arch)
dist/root/usr/...                  install tree (binary, .desktop file, icon, docs)
dist/docker-build.log              full compiler output
```

The `.deb` package works on Ubuntu 24.04+ and Debian 13+. Its library
dependencies are detected automatically:

```bash
sudo apt install ./dist/gif-recorder_*_amd64.deb
```

The `.rpm` and the Arch package are not repackaged from the Ubuntu binary.
Each is compiled in its own container on that distribution (`fedora:latest`
and `archlinux:base-devel`), from `packaging/rpm/gif-recorder.spec` and
`packaging/arch/PKGBUILD`. The `.rpm` therefore targets the current Fedora
release, and the Arch package targets current Arch (and Arch-based distros
like Manjaro or EndeavourOS, as long as they are up to date):

```bash
sudo dnf install ./dist/gif-recorder-*.rpm
sudo pacman -U ./dist/gif-recorder-*.pkg.tar.zst
```

Package versions can't contain `-`, so a version like `1.2.0-rc1` becomes
`1.2.0~rc1` in the RPM and `1.2.0_rc1` in the Arch package.

### Continuous integration

GitHub Actions workflows live in `.github/workflows/`:

| Workflow | Trigger | What it does |
|---|---|---|
| `ci.yml` | every push and pull request | `./test.sh` + `./build.sh`; the binary is uploaded as an artifact |
| `release.yml` | a GitHub release is published | runs the tests, builds the `.deb`, `.rpm` and Arch package with the version from the tag (`v1.2.0` → `1.2.0`) in parallel and attaches them to the release |

`release.yml` can also be started by hand (*Actions → Release → Run workflow*)
with a version number. The packages are then only uploaded as artifacts.

### Native build

Install the development packages and build with CMake:

```bash
# Debian / Ubuntu
sudo apt install build-essential cmake ninja-build pkg-config \
    libwayland-dev libwayland-bin wayland-protocols libpipewire-0.3-dev \
    libdbus-1-dev libx11-dev libxext-dev libxfixes-dev
# Fedora
sudo dnf install gcc-c++ cmake ninja-build wayland-devel wayland-protocols-devel \
    pipewire-devel dbus-devel libX11-devel libXext-devel libXfixes-devel
# Arch
sudo pacman -S base-devel cmake ninja wayland wayland-protocols libpipewire \
    dbus libx11 libxext libxfixes

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
sudo cmake --install build
```

| CMake option | Default | |
|---|---|---|
| `GIFREC_WAYLAND` | `ON` | Wayland backend (needs wayland-client, wayland-protocols ≥ 1.32, PipeWire) |
| `GIFREC_X11` | `ON` | X11 backend (needs Xlib, Xext, Xfixes) |
| `GIFREC_TESTS` | `OFF` | Unit tests (`ctest`) |

### Runtime requirements

- `libwayland-client`, `libwayland-cursor`, `libpipewire-0.3`, `libdbus-1`,
  and `libX11`, `libXext`, `libXfixes` for the X11 backend
- on Wayland: `xdg-desktop-portal` plus the backend for your desktop
  (`-kde`, `-gnome`, `-wlr`, `-hyprland`)
- optional: `ffmpeg`, needed only for APNG / WebM / MP4

## Usage

```bash
./start.sh            # or ./dist/gif-recorder, or gif-recorder once installed
```

- **Move** the frame by dragging its header. **Resize** it by dragging any
  edge or corner.
- **● Record as GIF** starts recording. The **▾** next to it changes the
  output format.
- During the countdown or the recording, the same button becomes **Cancel** /
  **■ Stop**.
- When the file is saved, a notification shows the file name and a **Show**
  button that opens it in your file manager.
- **☰** opens Preferences, the output folder, and About.

If the frame is close to the top of the screen, the header moves below the
recording area, so you can still record a top panel.

### Keyboard

The frame gets keyboard focus after you click it.

| Key | Action |
|---|---|
| `R` | start / stop recording |
| `Enter` | start recording |
| `Esc` | close a menu / cancel the countdown / stop recording |
| `Ctrl+Q` | quit |

### Command line and global shortcut

Only one instance runs at a time. When you start a second one, it sends a
command to the first one instead:

```
gif-recorder [options]
  -s, --start          start recording right away (or tell a running instance to)
  -t, --toggle         start/stop recording in the running instance
      --stop           stop recording in the running instance
  -q, --quit           quit the running instance
  -b, --backend NAME   force a backend: wayland | x11
  -v, --verbose        debug output
```

On Wayland, apps can't grab global shortcuts themselves. Instead, bind
`gif-recorder --toggle` to a key in your desktop settings, for example in KDE:
*System Settings → Keyboard → Shortcuts → Add New → Command or Script*.

### Preferences

You change these in the UI. They are stored in
`~/.config/gif-recorder/config.ini`:

| Key | Default | Meaning |
|---|---|---|
| `format` | `gif` | `gif`, `apng`, `webm`, `mp4` |
| `framerate` | `10` | frames per second |
| `delay` | `3` | countdown before recording starts, in seconds (`0` = off) |
| `scale` | `100` | output size in percent (downsampling) |
| `capture_cursor` | `true` | include the mouse pointer |
| `save_dir` | XDG videos folder | where recordings are saved |
| `open_folder` | `false` | open the file manager after saving |
| `region` | | last frame position and size (restored at start) |
| `restore_token` | | screen choice remembered by the portal |

Recordings are named `gif-recorder_YYYY-MM-DD_HH-MM-SS.<ext>`.

## Project layout

```
src/
  main.cpp               CLI, backend selection
  app.*                  state machine and the whole UI (layout, painting, input)
  recorder.*             capture -> frame timing -> encoder glue
  config.*  control.*    settings file, single-instance control socket
  ui/                    software rasteriser (SDF anti-aliasing), fonts, theme
  platform/              Wayland (layer-shell) and X11 overlay windows
  capture/               portal + PipeWire capture, X11 capture
  encode/                GIF encoder, ffmpeg encoder, background encode worker
  dbus/                  tiny libdbus wrapper, portal helpers
tests/                   GIF round-trip test with an independent decoder
build.sh test.sh         build and test scripts (Docker)
clean.sh start.sh        cleanup, build-if-needed + run
scripts/lib/             shared helpers for the scripts
.github/workflows/       CI (tests on push) and release (.deb, .rpm, Arch) workflows
packaging/               RPM spec and Arch PKGBUILD, each with its build Dockerfile
protocols/               wlr-layer-shell protocol XML
third_party/stb/         stb_truetype
assets/fonts/            DejaVu Sans (embedded into the binary)
```

## Known limitations

- On Wayland the frame lives on one monitor: the one the compositor picks
  when the app starts, usually the active one. Start the app on the monitor
  you want to record.
- GNOME has no layer-shell. There, the fallback fullscreen window can end up
  behind other windows after you click them.
- PipeWire streams that only offer DMA-BUF buffers are not supported yet.
  KDE, GNOME and xdg-desktop-portal-wlr all offer shared-memory buffers.

## License

[MIT](LICENSE) © 2026 Lukáš Bečvář

Bundled third-party files:

- `third_party/stb/stb_truetype.h`: Sean Barrett, MIT / public domain
- `assets/fonts/DejaVuSans*.ttf`: DejaVu fonts, Bitstream Vera license
  (see `assets/fonts/LICENSE-DejaVu.txt`)
- `protocols/wlr-layer-shell-unstable-v1.xml`: © Drew DeVault, MIT-style
  license (the `namespace` argument was renamed to `name_space` so the
  generated header compiles as C++)
- `protocols/xdg-toplevel-icon-v1.xml`: © Matthias Klumpp, David Edmundson,
  MIT license
