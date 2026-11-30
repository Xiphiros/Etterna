# Fork notes

This repository is a fork of Etterna. `master` is an Etterna release plus the changes recorded
below. The changes are not offered to the upstream project.

## Base

- `master` is based on the upstream tag `v0.75.1`.
- Upstream is `https://github.com/etternagame/etterna`; its `master` is the latest release and its
  `develop` is unreleased work.

## [Unreleased]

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
- Fixed compressed `Etterna.xml.gz` profile reads and writes and reduced deep Lua actor load times and dormant subtree update overhead.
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

## Moving to a new release

1. Fetch the new release tag from upstream.
2. Rebase the changes listed above onto the new tag and resolve conflicts.
3. Build, then compare load times and a play session against the release binary before relying
   on the result.
