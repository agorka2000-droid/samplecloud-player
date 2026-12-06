# SampleCloud Player

An open-source sampler plugin (CLAP and VST3; AU planned) that plays SFZ instruments from disk or
straight from the [sample.cloud](https://sample.cloud) catalog of free and Creative Commons
instruments.

The engine is [sfizz](https://github.com/sfztools/sfizz) (BSD 2-Clause), maintained here as a
[fork](https://github.com/agorka2000-droid/sfizz/tree/samplecloud) since upstream was archived.
The plugin is native CLAP, wrapped to VST3 with
[clap-wrapper](https://github.com/free-audio/clap-wrapper); the UI is
[Dear ImGui](https://github.com/ocornut/imgui).

## Status

| | |
|---|---|
| Windows | CLAP + VST3 with editor |
| macOS | CLAP, VST3 and AUv2 with editor (built in CI; not yet tried in a DAW) |
| Linux | CLAP + VST3 with editor (X11 + OpenGL; tested in CI under Xvfb, not yet in a DAW) |

What works (milestone 1): open a local `.sfz` (button or drag and drop), see what was loaded and
which opcodes are not supported, automatable Volume, CLAP notes or raw MIDI (notes, CC, pitch
bend, aftertouch, program change), the instrument path saved with the project. Loading runs in
the background; offline bounces wait for it, so renders never start silent.

sample.cloud (milestone 2): the sample.cloud tab searches the catalog without an
account; signing in uses the device flow (a code confirmed in the browser), and the session is kept
in the OS credential store for every instance. Load gets the program into your sample.cloud
library, downloads it with hash checks into the local library folder shared with the sample.cloud
command-line client, and plays it; packs open with a choice of their programs. My library lists
what you have. The project remembers the asset id, so on a machine without the files the editor
offers to download them again. The catalog has the web keyboard's filters: the instrument
category tree with counts, character and genre. The cloud code is the separate
[samplecloud-cpp](https://github.com/agorka2000-droid/samplecloud-cpp) library. Previews are
next, see [docs/ROADMAP.md](docs/ROADMAP.md).

The instrument page is one panel. On top, a display names the loaded program and credits it:
author, pack and license, with links to them when sample.cloud has them (kept on disk for offline
use), and its numbers: regions, sample files with their size on disk and formats, key range,
velocity layers, round robins. Its arrows step through the .sfz files on disk, and a click on the
name lists them.

Sound (every control a host parameter): poly or mono (one note at a time; letting go of it brings
back the key still held) and a velocity curve, soft to lift gentle playing or hard to need a firmer
touch; an amp envelope (the instrument's own, or your ADSR for every key and layer); a low, high or
band pass filter; chorus, delay and reverb. Each of these sections has a lamp that turns it on and
off. Under the panel, an on-screen keyboard with a strip over it that
shows which keys sound, which have a sample of their own and which play a neighbour's sample
retuned, and keyswitches; it plays with the mouse, and its tooltips tell about each key (velocity
layers, round robins, samples). The header holds the output: pan, a volume fader and a stereo peak
meter. Like the [sample.cloud keyboard](https://sample.cloud/keyboard), the effects come after the
synth. The interface is set in IBM Plex Sans Condensed (SIL Open Font License), built in.

Browse: the sample.cloud catalog with its categories and filters (with the download size of each
program), your sample.cloud library, and the .sfz files on this computer. The gear opens the
settings page, shared by every instance and project: the theme (ten: seven flat ones, among them looks
after a 70s analog monosynth, an 80s polysynth, an 80s digital synth with an LCD and a 90s rack
module, and three skeuomorphic ones with wood or metal cheeks, 3D knobs, glass screens and
LED meters), the downloads folder, and the folders searched for instruments.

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
X11 / OpenGL files the plugin still builds, without an editor. At run time the editor uses the
host's CLAP timer and fd support (VST3: the host's run loop, through clap-wrapper), `xdg-open` for
links and folders, and `zenity` or `kdialog` for the file dialogs.

The plugins land in `build/plugins/`: on Windows `CLAP/Release/SampleCloud Player.clap` and the
bundle `VST3/SampleCloud Player.vst3`. Copy them to `%COMMONPROGRAMFILES%\CLAP` and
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
round-trips. `SCP_EDITOR_TAB=cloud` opens the editor on the sample.cloud tab. `ctest` runs it as `scp_render`.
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
