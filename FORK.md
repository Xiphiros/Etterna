# Fork notes

This repository is a fork of Etterna. `master` is an Etterna release plus the changes recorded
below. The changes are not offered to the upstream project.

## Base

- `master` is based on the upstream tag `v0.75.1`.
- Upstream is `https://github.com/etternagame/etterna`; its `master` is the latest release and its
  `develop` is unreleased work.

## [0.3.0] - 2026-11-30 (based on Etterna 0.75.1)

### Added

- Local SQLite profile history database with one-time automatic import from existing profile saves, keeping original XML profiles and input replays intact.
- Fast profile history queries for themes, including daily activity calendars with streaks, recent personal bests by ruleset and keymode, recent and favorite song recommendations, and cached per-song and per-pack completion summaries.
- Automatic corruption quarantine for malformed profile databases that preserves a timestamped backup and rebuilds cleanly from existing profile data without touching healthy files on busy locks.
- Live in-place keymode switching (`4K`, `6K`, `7K`, `8K`) with full music-wheel carousel isolation so songs and difficulties stay confined to the active keymode without returning to the title screen.

### Changed

- Background profile writes now coalesce onto a dedicated writer queue with clean checkpointing on save, profile switch, and exit so gameplay and menus stay hitch-free.

### Fixed

- Added keymode filtering to music-wheel chart filters so 4K, 6K, and 8K song searches stay confined to the selected keymode instead of mixing charts across key counts.

## [0.2.0] - 2026-11-30 (based on Etterna 0.75.1)

### Added

- Nested hardware scissor clipping on actor frames, allowing scrollable panels and overlays to clip cleanly inside both the main viewport and offscreen render targets.
- Non-overlapping sound clip replay and playback state queries (`IsPlaying`, `GetLengthSeconds`, `GetPositionSeconds`, `Stop`, `Pause`, and callback cleanup) for theme sound and voice previews without cutting background music.

### Changed

- Enabled LuaJIT trace compilation by removing the permanent instruction-count hook from Lua script calls.
- Paused Lua garbage collection during active unpaused gameplay and automatically resumed it on pause, screen focus loss, song transitions, and screen exit to eliminate mid-song frame hitches.
- Removed synchronous pipeline flushes during dynamic texture uploads to keep frame pacing smooth.

## [0.1.1] - 2026-11-30 (based on Etterna 0.75.1)

### Changed

- Isolated multi-key score SSR ratings into separate profile fields so stock MinaCalc ratings remain intact and compatible across builds.
- Exposed Stream and Chordjack skill axes for 6K and 8K charts and enabled Dan estimation for 10K charts.
- Added a text-input active guard that suppresses music-select keyboard shortcuts while typing into search or text fields.

### Fixed

- Fixed long-note hold breaks and live combo tracking under osu!mania Classic, osu!mania Lazer, and Quaver rulesets so early hold releases immediately break combo and dim the held note.
- Prevented non-corruption database errors from resetting the song cache, quarantined malformed cache and profile files with timestamped backups instead of deleting them, and blocked saving over a profile that failed to load.
- Preserved uncompressed profiles when profile compression is enabled and enabled safe atomic disk flushing when saving profile data.
- Fixed stale cache cleanup for removed or modified songs, concurrent song-cache writes, infinite search-filter recursion on the music wheel, mid-broadcast message handler crashes, delayed screen callback mutation crashes, and note-search window mismatches during gameplay and replay.
- Cached unsupported or short charts as negative entries so multi-key ratings and Dan estimates are not recomputed repeatedly on startup or menu frames.

## [0.1.0] - 2026-11-29 (based on Etterna 0.75.1)

### Added

- Live and post-play timing ruleset engine supporting Wife3 (J4-J9), osu!mania Classic ScoreV1 and Lazer (OD 0-10 with timed long-note releases), SC (J4-J8), and Quaver scoring, while preserving stock Wife3 profile saves and input data.
- Offline multi-key difficulty ratings for 6K, 7K, and 8K charts, 4K/6K/7K Dan estimation, and smooth non-4K score SSR scaling without altering stock 4K MinaCalc ratings or cache schema compatibility.
- In-game osu!lazer library sync with native folder selection and automatic pruning of removed songs.
- Fork version reporting (`0.1.0`, based on Etterna `0.75.1`) in startup logs and Lua queries.
- Linux single-instance lock guard to prevent concurrent launches from corrupting the song cache database.
- Optional multisampled offscreen render targets, dormant UI subtree hibernation, and a `--bench` frame-timing mode.

### Changed

- Disabled online score uploads, EtternaOnline HTTP login, and multiplayer connections for self-built clients while keeping local profiles and pack downloads enabled.
- Moved frame pacing post-swap, capped OpenGL and Direct3D 9 frames in flight, shadow-cached graphics state, batched 2D quads, uploaded native non-power-of-two textures, and moved X11 and Windows RawInput sampling onto dedicated threads.
- Managed Linux fullscreen through EWMH and Xwayland without override-redirect keyboard grabs, honoring swap interval in windowed mode.
- Switched MSD wheel sorting modes to a flat ungrouped list and precomputed song sort keys and cached group ordering for faster screen loads.
- Configured the SQLite song cache with WAL journaling, busy timeouts, memory temp storage, and additional step lookup indexes.

### Fixed

- Hardened `.osu` mania chart parsing, per-chart timing cache round-trips, and `.smzip` archive extraction against path traversal and symlinks.
- Enabled TLS certificate verification and omitted empty authorization headers on HTTP requests.
- Fixed compressed profile reads and writes and reduced deep Lua actor load times and dormant subtree update overhead.
- Added automatic cache database reset when startup encounters a malformed cache and switched song cache deletions to parameterized queries.

## Build on Linux

Packages: `cmake`, `ninja`, `gcc`, `nasm`, `rust`/`cargo`, the libraries listed in `Docs/Building.md`, and OpenSSL 3.
The example uses the paths of Arch Linux's `openssl-3` package; adjust the three OpenSSL paths for
another system.

```sh
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTS=FALSE -DBUILD_EXAMPLES=FALSE \
  -DCMAKE_CXX_FLAGS="-D_DEBUG" \
  -DWITH_CRASHPAD=OFF -DWITH_VULKAN=OFF \
  -DOPENSSL_INCLUDE_DIR=/usr/include/openssl-3 \
  -DOPENSSL_SSL_LIBRARY=/usr/lib/openssl-3/libssl.so \
  -DOPENSSL_CRYPTO_LIBRARY=/usr/lib/openssl-3/libcrypto.so \
  -DCURL_DISABLE_LDAP=ON -DCURL_DISABLE_LDAPS=ON -DUSE_NGHTTP2=OFF -DUSE_LIBIDN2=OFF \
  -DCMAKE_DISABLE_FIND_PACKAGE_JACK=TRUE \
  -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON
ninja -C build
```

Why each group of options is there:

- `rust` and `cargo` are required to compile the static multi-key difficulty and Dan estimator library linked into the engine.
- `RelWithDebInfo` and `-D_DEBUG` are what the upstream release workflow uses
  (`.github/workflows/ci-workflow.yml`).
- Crashpad needs Google's depot tools and Vulkan needs the Vulkan SDK; both are left out. The
  OpenGL renderer is unaffected.
- The four curl options and the JACK switch keep the binary from linking system libraries the
  release binary does not use. LDAP in particular pulls a second OpenSSL version into the process.
- `CMAKE_BUILD_WITH_INSTALL_RPATH` gives the binary the install run path set in
  `CMake/Helpers/CPackSetup.cmake` (`$ORIGIN`, `$ORIGIN/../lib`, `$ORIGIN/ffmpeg`, plus the folder
  OpenSSL is linked from, here `/usr/lib/openssl-3`), so it finds the Discord and ffmpeg libraries
  of the game folder it is copied into and does not depend on this source tree.

The binary is written to the repository root as `Etterna-RelWithDebInfo`. Copy it into an installed
game folder under a name of its own, beside the release binary, and start it from there: the game
uses the folder of the executable as its data folder.

## Input timestamp calibration note

Dedicated X11 and Windows RawInput threads timestamp key events immediately when input wakes the
thread (with X11 preserving intra-batch event spacing clamped to `[-50, 0]` ms from the X server
timestamp) instead of waiting for the next render frame. Players migrating from upstream `0.75.1`
may observe an earlier effective input offset and should re-check their global offset calibration.

## Moving to a new release

1. Fetch the new release tag from upstream.
2. Rebase the changes listed above onto the new tag and resolve conflicts.
3. Build, then compare load times and a play session against the release binary before relying
   on the result.
