<h1 align="center">SampleCloud Player</h1>

<p align="center">
  <b>A free, open-source sampler that plays over a thousand instruments straight from the cloud.</b><br>
  CLAP and VST3 (and AU on macOS) for Windows, macOS and Linux, and a standalone app.
</p>

<p align="center">
  <a href="https://sample.cloud/player"><b>Download</b></a> ·
  <a href="https://sample.cloud/instruments">Instruments</a> ·
  <a href="https://sample.cloud/docs/">API docs</a> ·
  <a href="https://github.com/agorka2000-droid/samplecloud-player/releases">Releases</a>
</p>

<p align="center">
  <a href="https://github.com/agorka2000-droid/samplecloud-player/actions/workflows/build.yml"><img src="https://github.com/agorka2000-droid/samplecloud-player/actions/workflows/build.yml/badge.svg" alt="build"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="MIT license"></a>
  <img src="https://img.shields.io/badge/formats-CLAP%20%7C%20VST3%20%7C%20AU-informational.svg" alt="CLAP, VST3, AU">
</p>

<p align="center"><img src="docs/images/player.png" width="900" alt="SampleCloud Player playing the Glass instrument: the instrument display with its cover, credits and license, a velocity curve, an amp envelope, a filter, chorus, delay and reverb, and an on-screen keyboard"></p>

## The idea

Sampled instruments are the most widely used sound source in music, and also the most awkward one.
A good piano or drum kit is a folder of hundreds of WAV files and a mapping file. You find it on
some site, download and unpack it, put it somewhere, point a sampler at it, and only then hear
whether it fits your track. Then you do it again on your laptop, and again in a year when the
drive is gone. Most of the time goes into the steps between the sound and the music.

[sample.cloud](https://sample.cloud) takes those steps away, for two kinds of people:

- **Musicians** get a large library of free and Creative Commons instruments that plays at once:
  search, click Load, play. No archives, no folders, no installers. The same library works in the
  browser ([keyboard](https://sample.cloud/keyboard), [pads](https://sample.cloud/pads)), in this
  plugin in any DAW, and on every computer you sign in on. Every sound carries its author and
  license, so you always know what you may do with it.
- **Developers of audio software** get the library as a service: a public
  [API](https://sample.cloud/docs/) for search, metadata and downloads, the
  [samplecloud-cpp](https://github.com/agorka2000-droid/samplecloud-cpp) client library for
  desktop apps and plugins, and this player as a complete, MIT-licensed example of a sampler built
  on top of them. Any sampler, groovebox or DAW can offer thousands of instruments without
  shipping or hosting a single sample.

SampleCloud Player is the first client: a real instrument you can use today, and the reference
for everyone who wants to connect their own.

## Features

- **The catalog inside the plugin.** Browse by category, character and genre, or search; Load
  fetches the instrument with hash checks, keeps it in a local library shared with the
  [command-line client](https://sample.cloud/docs/), and plays it. Your sample.cloud library follows
  you to every machine; a project opened where the files are missing offers to download them.
- **Generate sounds** from a description with the open models of
  [sample.cloud/generate](https://sample.cloud/generate) (sound effects, one-shots and more, within
  the account's free daily limit). Load plays the result across the keyboard; the WAV and a small
  .sfz stay in the Generated folder.
- **Any SFZ from disk** too: open a file, drop it on the window, or step through a folder with the
  arrows.
- **Credits on screen.** The display shows the cover, author, pack and license with links, and
  what was loaded: regions, samples, key range, velocity layers, round robins.
- **Playing:** poly or mono (letting go of a key brings back the one still held), and a velocity
  curve with a live view of each note you play: soft lifts gentle playing on pads and light
  keyboards, hard asks for a firmer touch.
- **Sound shaping** after the sampler: amp envelope (the instrument's own, or your ADSR), low, high
  or band pass filter, chorus, delay and reverb. Every control is an automatable host parameter.
- **MIDI learn:** right-click any knob, fader or switch, choose MIDI learn and move a control on
  your MIDI keyboard; the mapping is saved with the project. The same menu resets to the default.
- **A keyboard that explains the instrument:** a line over the keys each sample plays on, with a
  dot on the key it was recorded on; keyswitches; per-key tooltips.
- **A Mapping page** (turn it on in the settings): every zone by key and velocity, one round robin,
  random slice or keyswitch at a time, and the opcodes of a zone with the header and line each
  comes from. A Structure view shows the global > master > group > zone tree and which block sets
  the amp envelope, the filter and the rest; the Sound tab has them as sliders, says where each
  value comes from, and writes a change into the block you pick (with undo), leaving the rest of
  the file as it was. Drag a zone on the map to change its keys and velocities (its edges), move
  it (its body) or set its root key (the mark at its bottom). It opens the .sfz in your text editor
  and loads it again when you save. Under the map, the selected zone's sample: its waveform, where
  it starts and ends, its loop (from the .sfz or the file) and crossfade, and a line for each note
  playing it. With Follow playing on, a note you play selects its zone; when one note sounds
  several zones (layers), they are listed to pick from, and the zones sounding light up on the map.
- **Sample edits, zone by zone:** on the Mapping page, change the selected zone's sample for that
  zone alone, in three steps: its length (time stretch), resampling (the pitch and the formants
  move together, as when sfizz plays a zone on other keys) and a pitch shift that keeps the
  formants, with a formant shift of its own (Signalsmith Stretch). The zone stays in tune (its root
  moves with the shift) unless you turn that off to retune a sample; Match sets a zone that plays
  far from where it was recorded to its keys, moving the formants 40% of the way. Duplicate a zone
  or split it into one zone per key to give the same sample a different edit on each. Edits render
  in the background into a cache folder (at most 4 GB) and are heard at once; bypass one zone or
  all of them to compare. The .sfz and its folder stay as they are until Apply all changes writes
  each edited sample as a WAV file next to its source and points its zone at it; then the samples
  in the instrument's folder that nothing plays any more are listed, to move to the Recycle Bin /
  Trash if you want (never deleted outright). Zones in an `#include` can't be edited. The edits are
  saved with the project.
- **New instruments from samples:** drop WAV, AIFF, FLAC or OGG files (or a folder of them) on the
  window, or use New from samples. No samples of your own? Pick some of sample.cloud's free
  one-shots (or sounds you generated) instead. Notes come from the names (C4, F#2, Bb3; C3 = 60 can
  be chosen; "Piano Eb" too), the file's own root note or the pitch sample.cloud heard in the
  sound; velocity layers from pp/mf/ff or v1, v2, round robins from rr1, rr2; with no notes at all
  they become a drum kit, one key each from C2. You can change any sample's note before Create
  writes the .sfz (and copies the samples, with their authors credited) into My Instruments.
- **Ten looks**, from a clean dark theme to 70s, 80s and 90s hardware-inspired panels and
  skeuomorphic ones with wood cheeks and glass screens.
- **A standalone app** for playing without a DAW: the same instrument in its own window, with
  the sound card, buffer size and MIDI keyboards chosen on the settings page. Its keyboard stays at
  the bottom of every page, and the computer keyboard plays too (the lower letter row from Z, the
  upper from Q an octave higher, the letters shown on the keys; arrows for octave and velocity). In
  a DAW the plugin leaves both to the host. It opens with the
  instrument and settings it was closed with, or with the one named on its command line: a file
  (`"SampleCloud Player" piano.sfz`) or a name found in the downloads folder and the folders with
  instruments (`"SampleCloud Player" "Grand Piano"`; a part of the name will do).
- Built on [sfizz](https://github.com/sfztools/sfizz) (maintained here as a
  [fork](https://github.com/agorka2000-droid/sfizz/tree/samplecloud) since upstream was archived),
  native CLAP wrapped to VST3 and AU with [clap-wrapper](https://github.com/free-audio/clap-wrapper),
  UI in [Dear ImGui](https://github.com/ocornut/imgui).

<p align="center"><img src="docs/images/browse.png" width="900" alt="The Browse page: categories with counts, character and genre filters, and the catalog with pack, license and download size of every program"></p>

<p align="center"><img src="docs/images/themes.png" width="900" alt="Six of the ten themes: Daylight, Walnut, Ivory Poly, Membrane, Silver Rack and Phosphor"></p>

## Download and install

Get the newest build for your system at **[sample.cloud/player](https://sample.cloud/player)** or
from [GitHub Releases](https://github.com/agorka2000-droid/samplecloud-player/releases).

On Windows that is an installer (`...-windows-x64-setup.exe`): it puts the CLAP and VST3 plugins
where DAWs look for them, the standalone app into Program Files with a Start menu entry, and can
add a desktop shortcut and open .sfz files with the app. Install for everyone (needs admin rights)
or only for you; Apps > Installed apps removes it again. The Windows zip is still there for
copying by hand.

Each zip holds the plugins, the standalone app and an `INSTALL.txt`:

| | Plugins | Copy to | Standalone app |
|---|---|---|---|
| Windows 10/11, 64-bit | CLAP, VST3 | `C:\Program Files\Common Files\CLAP` and `...\VST3` | `SampleCloud Player.exe` (WASAPI, MIDI keyboards) |
| macOS 10.15+, Apple Silicon and Intel | CLAP, VST3, AU | `~/Library/Audio/Plug-Ins/CLAP`, `.../VST3`, `.../Components` | `SampleCloud Player.app` (Core Audio, Core MIDI) |
| Linux x86_64 (beta) | CLAP, VST3 | `~/.clap` and `~/.vst3` | `SampleCloud Player` (PipeWire or JACK, ALSA MIDI) |

The builds are not code-signed yet. On macOS clear the quarantine flag once after copying
(`xattr -dr com.apple.quarantine <plugin>`, the exact command is in `INSTALL.txt`). Searching the
catalog needs no account; downloading needs a free sample.cloud account (sign in once with a code
confirmed in the browser), which also gives you My library on every machine.

## Status

Version 0.1. Windows is the main development platform and is tried in hosts as it changes. The macOS build (CLAP, VST3, AUv2 with editor) and the
Linux build (X11 + OpenGL editor) pass CI, including an editor test under Xvfb on Linux, but have
had little time in real DAWs yet: reports are welcome in
[issues](https://github.com/agorka2000-droid/samplecloud-player/issues). Previews in the catalog
are next, see [docs/ROADMAP.md](docs/ROADMAP.md).

## Build

Needs CMake 3.21+ and a C++17 compiler (Visual Studio 2022 on Windows, Xcode command line tools on
macOS, GCC or Clang on Linux). The first configure downloads clap-wrapper, the CLAP SDK, the VST3 SDK,
Dear ImGui and samplecloud-cpp into the build folder.

```sh
git clone --recurse-submodules https://github.com/agorka2000-droid/samplecloud-player.git
cd samplecloud-player
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release
```

Already cloned without submodules: `git submodule update --init --recursive`.

Linux also needs the libcurl, X11 and OpenGL development packages; Debian/Ubuntu:

```sh
sudo apt install build-essential cmake git libcurl4-openssl-dev libx11-dev libgl-dev
```

(Fedora: `libcurl-devel libX11-devel mesa-libGL-devel`; Arch: `curl libx11 libglvnd`.) Without the
X11 / OpenGL files the plugin still builds, without an editor. The standalone app also wants the
PipeWire, JACK and ALSA headers (`libpipewire-0.3-dev libjack-jackd2-dev libasound2-dev`; the
libraries are loaded at run time, whichever is there); `-DSCP_BUILD_STANDALONE=OFF` leaves it out. At run time the editor uses the
host's CLAP timer and fd support (VST3: the host's run loop, through clap-wrapper), `xdg-open` for
links and folders, and `zenity` or `kdialog` for the file dialogs.

The plugins land in `build/plugins/`: on Windows `CLAP/Release/SampleCloud Player.clap` and the
bundle `VST3/SampleCloud Player.vst3`, and the app in
`Standalone-SampleCloudPlayer_standalone/Release/` (macOS and Linux: `build/plugins/` itself). Copy the plugins to `%COMMONPROGRAMFILES%\CLAP` and
`%COMMONPROGRAMFILES%\VST3` (macOS: `~/Library/Audio/Plug-Ins/CLAP` and `.../VST3`; Linux:
`~/.clap` and `~/.vst3`).

## Testing without a DAW

`scp_test_host` loads the built `.clap` the way a host does:

```sh
scp_test_host "build/plugins/CLAP/Release/SampleCloud Player.clap" --out render.wav [--sfz file.sfz] [--gui 5 --screenshot gui.bmp]
```

Without `--sfz` it writes a small test instrument. It loads the instrument through the plugin's
saved state, renders a few notes offline into `render.wav`, and checks that they are audible,
that the Volume parameter mutes, and that the state (path, volume, sample.cloud asset id)
round-trips. `SCP_EDITOR_TAB=cloud` opens the editor on the sample.cloud tab (`settings`, `mapping`
and others open other pages), `SCP_EDITOR_AUDIO=1` opens the standalone app's audio and MIDI
settings with the editor, and `SCP_EDITOR_PLAY=60,64` holds those keys down once the instrument
has loaded (the Mapping page's sample panel with notes playing). `ctest` runs it as `scp_render`.
`SCP_RENDER_CACHE=<folder>` puts rendered sample edits there instead of the user's cache (the
tests do), `SCP_EDITOR_EDIT=zone,length,resample,pitch,formants` sets an edit once the instrument
has loaded, and `SCP_EDITOR_APPLY_EDITS=1` presses Apply all changes once the edits play.
`scp_edit_test` (`ctest`: `scp_edit`) renders edits of a test tone and checks their pitch and
length, the zones' roots, offsets and loops in the text with them put in, and copies of a zone.
`--gui` opens a window on Windows and on Linux (X11: an X display is needed, e.g.
`xvfb-run -a scp_test_host ... --gui 4 --screenshot gui.bmp`, which also checks that the editor
drew something); on macOS the test checks that the editor (cocoa) is built in.
The VST3 build passes Steinberg's validator (build it from the VST3 SDK in
`build/cpm/vst3sdk` with `SMTG_ENABLE_VST3_HOSTING_EXAMPLES=ON`).

## Layout

```
src/                 plugin (CLAP API), sfizz engine wrapper, state, ImGui editor,
                     cloud_session (sample.cloud sign-in, search, downloads on worker threads)
src/win32/           Windows editor window (child HWND + Direct3D 11) and OS services
src/mac/             macOS editor view (child NSView + Metal) and OS services
src/linux/           Linux editor window (X11 child + OpenGL/GLX) and OS services (xdg-open, zenity/kdialog)
tools/scp_test_host  command-line host used by the tests
external/sfizz       sfizz fork (submodule, branch samplecloud)
cmake/               dependencies
docs/ROADMAP.md      plan
```

## License

MIT, see [LICENSE](LICENSE). Third-party code keeps its own licenses, listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md); all of them are permissive. The names
"sample.cloud" and "SampleCloud" and their logos are not covered by the license, see
[TRADEMARKS.md](TRADEMARKS.md).
