# Roadmap

## Milestone 1 — local SFZ player (done)

sfizz fork as the engine, native CLAP plugin with VST3 through clap-wrapper, Dear ImGui editor on
Win32 + Direct3D 11 (open a local .sfz, show what is loaded, volume), state = SFZ path + volume,
`scp_test_host` renders notes through the built .clap. CI builds Windows, macOS and Linux.

## Milestone 2 — the sample.cloud catalog inside the plugin

The cloud access lives in a separate C++ library,
[samplecloud-cpp](https://github.com/agorka2000-droid/samplecloud-cpp) (0.1 done: sign-in, catalog,
library, acquisitions, verified downloads into the shared library folder), so other hosts and tools
can use it too. The plugin will use it through CMake FetchContent; what is left here is the UI.

1. **HTTP layer.** One interface (GET/POST JSON, streaming download to a file with progress and
   cancel, timeouts) with WinHTTP on Windows, NSURLSession on macOS, libcurl on Linux. Requests
   run on a worker thread of the plugin instance, never on the audio thread; the UI polls
   results. JSON: nlohmann/json.
2. **Sign-in: OAuth device flow (RFC 8628).** `POST /oauth/device_authorization` → show the
   `user_code` and a button that opens `verification_uri_complete` in the browser; poll
   `POST /oauth/token` with `interval`, handling `authorization_pending`, `slow_down` and
   `expired_token`. Refresh the access token a minute before expiry or after a `401`; sign-out
   revokes the refresh token (`POST /oauth/revoke`). The plugin is a public client (no secret),
   `SCP_OAUTH_CLIENT_ID`.
   Tokens are shared by all instances and formats: Windows Credential Manager, macOS Keychain,
   Linux libsecret, with a file fallback in the per-user settings folder.
3. **Browser UI.** Search box and filters → `GET /v1/assets?kind=program&…` with paging; list with
   name, pack, license badge (CC0, CC BY, …) and size; a Library tab from `GET /v1/me/library`.
   Previews (`GET /v1/assets/{id}/previews`) play through the plugin's output.
4. **Get and download.** `POST /v1/acquisitions` with an `Idempotency-Key`; on
   `403 terms_not_accepted` show the terms and an "I accept" button that repeats the request with
   acceptance. Then `POST /v1/downloads` → manifest (relative paths, sizes, sha256, links valid for
   15 minutes): up to 4 parallel downloads into the local library via `.part` files and rename,
   sha256 check, no paths outside the pack folder, skip files already present with the right hash,
   ask for a fresh manifest when links expire. Library root: `%LOCALAPPDATA%\sample.cloud\Library`,
   `~/Library/Application Support/sample.cloud/Library`, `$XDG_DATA_HOME/sample.cloud/Library`; same
   folder layout as the sample.cloud command-line client, so both can share one library.
5. **Load.** When the download completes, load the program's `.sfz`. The saved state gains the
   asset id and version next to the path, so a project opened on another machine offers to
   download the same program instead of failing on a missing local file.
6. **SF2 programs.** sfizz does not play SF2. sample.cloud serves an SFZ + FLAC version of SF2
   programs, and the plugin always asks for that.
7. **Tests.** Unit tests for manifest parsing, path safety, hash checks and token refresh against
   recorded responses; `scp_test_host --sfz` on a downloaded program.

## Later

- macOS editor (NSView + Metal) and signed, notarized builds; Linux editor (X11 + OpenGL).
- Standalone app via clap-wrapper; its URL-scheme support could open sample.cloud links.
- Installers that carry the third-party license texts.
- On-screen keyboard, polyphony, oversampling and sample-quality settings, Dear ImGui 1.92+.
