# Roadmap

## Milestone 1 — local SFZ player (done)

sfizz fork as the engine, native CLAP plugin with VST3 through clap-wrapper, Dear ImGui editor on
Win32 + Direct3D 11 (open a local .sfz, show what is loaded, volume), state = SFZ path + volume,
`scp_test_host` renders notes through the built .clap. CI builds Windows, macOS and Linux.

## Milestone 2 — the sample.cloud catalog inside the plugin (Windows done)

The cloud access lives in a separate C++ library,
[samplecloud-cpp](https://github.com/agorka2000-droid/samplecloud-cpp) (sign-in, catalog,
library, acquisitions, verified downloads into the shared library folder), fetched by CMake, so
other hosts and tools can use it too. In the plugin, `CloudSession` runs it on worker threads (one
per kind of job, never the audio thread) and the editor reads a snapshot under a lock.

Done:

- **Sign-in** with the OAuth device flow: the editor shows the code and opens the browser; the
  plugin is the public client `SCP_OAUTH_CLIENT_ID`. Tokens are refreshed by the library and kept
  in the OS credential store (Windows Credential Manager, macOS Keychain, file fallback), shared
  by every instance and format; sign-out revokes them.
- **Catalog tab.** Search programs (popular first when the query is empty), paging, pack and
  license per row, description, credit line and zone count in the tooltip. Works without an
  account.
- **My library.** Packs and sounds the user has; packs download whole and offer a choice of their
  programs, other kinds than programs are shown but not playable.
- **Get and download.** Acquire (with the terms dialog on `403 terms_not_accepted`), manifest,
  parallel verified downloads into the library folder shared with the command-line client,
  progress with cancel, then the program loads.
- **Projects.** The saved state keeps the asset id next to the path; when the file is missing the
  Instrument tab offers to download it again.
- **Filters.** The instrument category tree with counts (`GET /v1/taxonomy` and `include=facets`,
  counted without the open category, like the web keyboard), character and genre.

Next:

1. **Previews.** Play `preview_mp3_url` through the plugin's output before downloading.
2. **More filters.** Mood, sort, the pack page.
3. **Cancel on close.** Network calls other than downloads cannot be cancelled yet, so closing the
   plugin while a search is in flight waits for it (bounded by the request timeout); pass a cancel
   flag through the library's calls.
4. **SF2 programs.** sfizz does not play SF2. sample.cloud serves an SFZ + FLAC version of SF2
   programs, and the plugin always asks for that.
5. **Editor tests.** Drive the cloud tab against a fake transport in `scp_test_host`.

## Milestone 3 — playing and shaping (Windows editor done)

Every control is a CLAP parameter (automatable, saved by key in the state, so older projects load
with the defaults):

- **Keyboard** from `Sfizz::getRegionSummaries()` (fork addition): keys that sound, keys with a
  sample of their own (`pitch_keycenter`, or mapped alone like a drum kit) versus a neighbour's
  sample retuned, velocity layers as bars, round robins and sample names in the tooltip,
  keyswitches, keys held from the host or the mouse.
- **Amp envelope:** the instrument's own, or one ADSR for every region
  (`Sfizz::setAmpEnvelopeOverride()`, fork addition, applied before each note-on).
- **After the synth** (`FxChain`): 2-pole TPT filter (low, high, band pass), chorus, delay with
  darker repeats, Freeverb reverb, balance pan, volume with a per-block ramp, peak meter. An effect
  is off (and its tail cleared) while its mix is 0; every effect starts dry.

Next: tempo-synced delay, a limiter, velocity curve, the active keyswitch on the keyboard.

## Later

- macOS editor (NSView + Metal): written, built in CI, to try in DAWs (Retina, input methods,
  file drop); signed, notarized builds.
- Linux editor (X11 child + OpenGL/GLX): written, tested in CI under Xvfb; to try in DAWs (Bitwig,
  Reaper, Ardour; VST3 through the host's run loop), HiDPI without a host scale, input methods,
  file drop from file managers, an xdg-desktop-portal file dialog.
- Standalone app via clap-wrapper; its URL-scheme support could open sample.cloud links.
- Installers that carry the third-party license texts.
- Polyphony, oversampling and sample-quality settings, Dear ImGui 1.92+.
