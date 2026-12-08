# Fork notes

This repository is a fork of Etterna. `master` is an Etterna release plus the changes recorded
below. The changes are not offered to the upstream project.

## Base

- `master` is based on the upstream tag `v0.75.1`.
- Upstream is `https://github.com/etternagame/etterna`; its `master` is the latest release and its
  `develop` is unreleased work.

## [0.8.2] - 2026-12-08 (based on Etterna 0.75.1)

### Fixed

- Sorting top scores by skillset without an explicit modifier flag no longer misreads standard queries as `Inverse` queries, so standard personal bests and ratings stay separated from `Inverse` plays.

## [0.8.1] - 2026-12-08 (based on Etterna 0.75.1)

### Added

- Six-key, seven-key, and eight-key charts compute per-play skill ratings on the Prism scale for both standard and `Inverse` plays, and expose non-blocking modifier-aware rating queries backed by a background worker thread and persistent song-cache tables.
- `Inverse` plays count as valid scores evaluated under `Wife3 LN` at judge 4, retroactively validate previously saved `Inverse` plays on load, keep separate personal bests and top-two badges from standard plays, and expose a separate `+Inv` player rating track.
- Repeated ruleset score evaluations use a bounded in-memory cache so browsing score lists avoids reopening saved input files on disk.
- `osu! Lazer` ruleset specifications accept a `windowScale` timing multiplier (supporting standard `1.0x`, `Hard Rock` `1/1.4x`, and `0.5x` windows while preserving the full miss window under tightened scales) with distinct labels and cache keys per scale.

### Changed

- Seven-key chart ratings move from the earlier star-scaled rating model to the unified Prism MSD-equivalent scale with eight distinct axes (`Overall`, `Chordstream`, `Bracket`, `Jack`, `Tech`, `Delay`, `LN`, and `Stream`).
- Song filtering, wheel search, and sorting reuse precomputed lowercase search keys, cached osu! overall-difficulty values, and wheel build signatures to avoid frame stalls while typing or toggling `Inverse`.
- Training switches from the six Wife judge tracks to three `osu! Lazer` OD 9 tracks (`osu_lazer:od9`, `osu_lazer:od9:hr`, and `osu_lazer:od9:x05`), evaluating every 1.0x saved replay simultaneously across all three tracks so existing replays populate progress across all timing scales.
- Thirty-six four-key and seven-key tap training families gain updated versions whose section order eliminates consecutive repeated loops while retaining earlier chart keys so previous plays continue counting.

### Removed

- Long note training families, long note routines, and long note trial pillars are removed from the training catalog pending a future redesign; existing Lua queries for long note pillars and routines return empty tables.

### Fixed

- Pressing a dropped or head-missed hold note again while its body crosses the receptor lights the hold note up without shrinking its broken head or granting extra hold score.
- Starting a training chart temporarily strips note-changing and disqualifying player modifiers (transforms, turns, invert, and practice mode) across all modifier levels while preserving scroll speed, reverse, receptor size, and visual settings, and restores them when returning to song select or if starting the chart is refused.

## [0.8.0] - 2026-12-08 (based on Etterna 0.75.1)

### Added

- The training catalog has 175 more chart families, 222 in all with 11,766 charts: two tap pillars in four keys, 19 tap pillars in seven keys, and 59 long note pillars across both key modes.
- A chart family can have versions: a changed design is added as the next version of its family, the earlier version keeps its charts and chart keys, so the plays saved under them keep counting for the same pillar and hand, and only the newest version is offered to play. The four-key Two-Hand Trills and Jumptrills have a second version with more sections.
- The four-key pillars `chordroll` and `chordjack` are rated and have routine steps, which makes 17 steps in the full four-key tap routine.
- Seven keys has tap routines: a full routine of 27 steps and one routine for each group of pillars (`trills`, `anchors`, `brackets`, `chordjacks`, `rolls`, `handstrade`). A step uses the chart and the progress that belong to the player's center-key setting.
- Training keeps six separate progression tracks, one for each Wife judge from judge 4 to judge 9 (`wife3:j4` to `wife3:j9`), saved per profile (`Profile:GetTrainingTrack`, `Profile:SetTrainingTrack`, `TRAININGMAN:GetTracks`, `TRAININGMAN:GetActiveTrack`, `TRAININGMAN:SetActiveTrack`); starting a training chart forces `Wife3` or `Wife3 LN` at the active track's judge.
- Long note pillars carry tempo ratings and feed a separate long note rating summary per key mode (`TRAININGMAN:GetRatingSummary(keyMode, "longnotes")`, `TRAININGMAN:GetLongNotePillars`) plus full and per-group long note routines (`46` steps in four keys, `63` in seven keys; `TRAININGMAN:GetRoutines(keyMode, set)` and `TRAININGMAN:GetRoutineSteps(id, keyMode, set)`); chart and family tables carry `version` and `current`, and attempt tables carry `trackId`.
- A note-changing player modifier, `Inverse` (`PlayerOptions:Inverse`), turns each column note before that column's final note into a hold ending a quarter beat (or half the gap when closer) before the column's next note, promotes plain `Wife3` scoring to `Wife3 LN` at the player's judge during play without altering stored preferences, and exposes in-memory modifier-aware chart ratings (`Steps:GetMSDForMods`, `Steps:GetDanEstimateForMods`) without altering the song cache.

### Changed

- The four-key tap rating reads 11 pillars and the seven-key tap rating 21 entries, while the separate long note ratings read 28 four-key pillars and 41 seven-key entries; unplayed pillars count at 60 BPM until played.
- A routine step of a family with two versions offers the newest one; a pass or a miss made that day on the earlier version stays on the step until the next day.
- Imported and finalized Wife scores in the profile database store their ruleset id from each score's judge scale (`wife3:j4` to `wife3:j9`) rather than labeling non-default judge scores as judge 4.

## [0.7.0] - 2026-12-07 (based on Etterna 0.75.1)

### Added

- The training catalog has ten pillars of charts with long notes, 27 families in four and seven keys; like the other training charts they are installed as private charts and left out of ratings and recommendations.
- A play of a chart with long notes is judged, shown and saved with Wife3 LN at judge 4, whatever scoring the player has selected, and the selection is neither changed nor written to disk.
- The plays of these pillars count in progress with no rating and no routine step: each pillar keeps a working tempo per hand, and a seven-key pillar one per hand that presses the center key.
- Plays scored with Wife3 LN are held to lower numbers than plays of taps: a clean pass needs 95 percent overall and in both halves, 96.5 percent moves a hand up at once, below 92 percent overall or 91.5 percent in a half moves it down, and below 86.5 percent overall moves it down by the larger step.
- A play of a chart with long notes that has no input data, or none with a release in it, is listed with no accuracy and changes nothing.
- `TRAININGMAN:GetUnratedPillars`, with the argument `"7k"` for the seven-key entries, lists the pillars that have progress and no rating, `TRAININGMAN:GetAttempts` answers for their ids, and `TRAININGMAN:GetPillars` and `TRAININGMAN:GetRatingSummary` never include them.
- The chart, family and attempt tables of `TRAININGMAN` carry `scoring`, the id of the ruleset family the plays are judged under, `TRAININGMAN:GetProgressionRules` takes an optional scoring id and answers with the pass and demotion numbers of that family, and `TRAININGMAN:GetActiveScoring` takes an optional chart key and answers with the scoring a start of that chart would use.

### Changed

- A training chart with long notes is identified by a key that also counts the length of every long note, which the engine gives the chart when it loads the chart's folder; a folder whose long notes have other lengths is generated again.
- A play of a chart with long notes that used No Holds or Hold Rolls is not counted, because those change the chart's notes.
- The song offset of a training chart cannot be changed: a change made during a training play is put back when the play ends, and a change of the global offset is still offered for saving.

## [0.6.0] - 2026-12-06 (based on Etterna 0.75.1)

### Added

- A sixth scoring family, `wife3_ln` ("Wife3 LN", judges 4 to 9): Wife3 with one more judgment for every hold note, whose release is timed and scored on the Wife curve with its timing error divided by 1.5; a missed release costs as much as a missed tap, and a roll keeps the Wife3 rule.
- Under Wife3 LN a release that comes too early to earn points can be saved by pressing the key again within 250 ms and before the hold's end; the hold then goes on and its release earns at most 0 points.
- Both Wife families share the judge of the timing window preference, and a play under Wife3 LN stores its result under the id `wife3_ln:j<n>` beside the play's own Wife3 score.

## [0.5.1] - 2026-12-06 (based on Etterna 0.75.1)

### Added

- Every training family has charts at 40, 45, 50 and 55 BPM besides 60 to 300, in every key mode; plays on them are never counted, and counted progress, its start tempo and the rating line keep 60 BPM as their lowest tempo.
- `TRAININGMAN:GetProgressionRules` reports `lowestBpm`, the lowest tempo a training chart exists at.

### Changed

- With the `ChartHitSounds` preference off, the storyboard sounds of a song loaded from osu! files are left out as well when the song has a music file; a song without a music file keeps them, and the preference is read for them as the song loads.

## [0.5.0] - 2026-12-05 (based on Etterna 0.75.1)

### Added

- The training catalog has two seven-key bracket families whose charts are written and installed as seven-key charts and, like the four-key training charts, are left out of ratings and recommendations: one played with one hand, in a chart for each hand with and without the center key, and one played with both hands.
- A profile keeps which hand presses the center key in seven-key play, read and set with the Lua methods `Profile:GetCenterKeyHand` and `Profile:SetCenterKeyHand` and saved with the profile; a profile that never chose reads as the left hand.
- Seven-key plays of training charts are measured and counted per note layout: a one-hand chart counts in the entry of the center-key hand it was built for, and the both-hands chart gives the center key's notes to the profile's hand and is measured again whenever that hand changes.
- A seven-key hand plays three or four keys, so the four-key checks that compare a hand's two fingers do not apply to its plays.
- Themes read the seven-key progress with `TRAININGMAN:GetPillars("7k")`, `TRAININGMAN:GetAttempts` given a layout entry id, and `TRAININGMAN:GetRatingSummary("7k")`, a rating of its own on the same tempo line as the four-key one, built from the layouts in use.
- `TRAININGMAN:GetKeyModes` lists the catalog's key modes with the keys each hand plays and the center key, the chart and family tables carry `keyMode` and `centerKeyHand`, and a chart table carries `progressId`, the progress entry its plays count in.
- The click track of a seven-key training chart clicks on the notes of all seven keys.

## [0.4.6] - 2026-12-05 (based on Etterna 0.75.1)

### Added

- The training Lua tables report the day's state of a hand and of a routine step: `closedToday` per hand in `TRAININGMAN:GetPillars`, the step state `missed` and `missedToday` in `TRAININGMAN:GetRoutineSteps`, `settledCount` in `TRAININGMAN:GetRoutines`, and `countedMissesPerDay` in `TRAININGMAN:GetProgressionRules`.

### Changed

- In the training progression, a hand's first hard failure or soft failure of a play day closes that hand for the day: its later plays that day change nothing and carry the verdict `closed_for_day`, while a play that only misses a clean pass leaves the hand open.
- Progress is rebuilt from the saved plays, so plays saved before this release are judged by the same rule.
- A routine step is settled by one counted play, passed or not: it is done, missed or played, a missed step stays on the chart of its miss, the next step is the first step that is not settled, and `firstOpenIndex` and `remainingSeconds` follow settled steps.

## [0.4.5] - 2026-12-04 (based on Etterna 0.75.1)

### Added

- Themes can read the scoring a play started with `TRAININGMAN:StartChart` is judged with, and whether it is in force, through the Lua method `TRAININGMAN:GetActiveScoring`.

### Changed

- A play started with `TRAININGMAN:StartChart` is judged, shown and saved with Wife at judge 4 whatever ruleset and judge are selected; the selection is not changed or written to disk, and it applies again when song select is built.
- While that scoring is in force, `GAMESTATE:SetActiveRuleset` and `SetTimingDifficulty` change nothing.

## [0.4.4] - 2026-12-04 (based on Etterna 0.75.1)

### Fixed

- A song loaded from osu! files whose chart places storyboard sounds plays its music again; since 0.4.2 such a song played only those sounds when its music was an ogg file or an mp3 without a variable-bitrate header.

## [0.4.3] - 2026-12-04 (based on Etterna 0.75.1)

### Added

- Themes can read how many entries a song's keysound list has, through the Lua method `Song:GetNumKeysounds`.

### Fixed

- A change of the master volume changes at once how loud the sounds on notes are against the music, instead of after a restart.

## [0.4.2] - 2026-12-04 (based on Etterna 0.75.1)

### Added

- Songs loaded from osu! files play the sound files their notes name and the sounds their storyboard places, and a song whose audio is "virtual" or missing plays from those sounds alone.
- A `ChartHitSounds` preference, on by default, plays the sounds that charts of any format attach to notes and mutes them when turned off; sounds that play on their own, such as storyboard sounds, always play.

### Changed

- The first start after updating reads every song loaded from osu! files again, keeping its date added, so it gets the osu! changes in this release; with thousands of such songs that start takes several minutes, and every song folder has to stay in place for it, because a song that start reads again counts as newly added if its folder is missing then and returns later.

### Fixed

- Under osu!, StepMania and Quaver rules a roll stays alive while it is tapped, as under Wife3, and its end scores the same as its start, instead of counting each tap as letting go and ending the roll in a miss.
- Each chart of a song loaded from osu! files plays its own audio file when the charts name different files, instead of every chart playing the first chart's audio.
- The charts of a song loaded from osu! files take their difficulty slots from easiest to hardest instead of in file-name order.
- Charts that the song cache had filed under another song, or under no song, are back under their own song: the first start after updating removes those entries and reads the affected songs again, keeping their date added.

## [0.4.1] - 2026-12-03 (based on Etterna 0.75.1)

### Fixed

- Accuracy under osu!, StepMania and Quaver rules for a play just finished, as on the results screen, now uses the player's global offset like gameplay and saved replays do, instead of judging every note shifted by it.

## [0.4.0] - 2026-12-02 (based on Etterna 0.75.1)

### Added

- Built-in benchmark practice charts: 735 4-key drills in nine families (trill, triples, double, paradiddle, bracket, handoff, anchor, jumptrill, two-hand trill), each at every tempo from 60 to 300 BPM in steps of 5, with a left-hand and a right-hand version where the family is played with one hand.
- Each practice chart is generated on first use with its own click audio, so nothing has to be installed.
- Practice charts stay private: they are in no song list, pack, search or music wheel, cannot be picked in multiplayer, cannot be deleted or reloaded from song select, and never become a profile's last song.
- A Lua script starts a practice chart with `TRAININGMAN:StartChart` from song select at rate 1.0, only while song select waits for a song and the play will save its score, and the selected song, difficulty and rate are put back afterwards.
- Plays on practice charts do not feed the player rating or the lists of best scores, and they are left out of recent bests and the song recommendations.
- Those plays are still saved with their replays, still listed among recent plays and still counted in the daily activity calendar.
- The rule goes by chart key, so the same chart inside an ordinary pack is treated the same way.
- Training progress built from saved scores: each hand keeps a working tempo for each drill family, measured from the saved replays in short slices between plays (never during a song) and rebuilt when the profile changes.
- A play counts when at least 75% of the chart was played and no modifier changes which notes are hit (turns, mirror, invert, or added, removed or moved taps).
- Two play days with a clean pass at the working tempo, or one clean pass with 98.5% or better overall and in both halves, move the hand up one step of 5 BPM.
- A hard failure moves the hand down 10 BPM, or 15 BPM below 90%, and two soft failures in a row move it down 5 BPM.
- A hand never works more than one step above the other hand.
- The numbers of these rules are readable from Lua with `GetProgressionRules`.
- Training rating and ten ranks computed from the working tempo of every family, with the next rank and the progress towards it, and, for each play, a verdict that says what the play did to the hand's tempo and which tempos it ended at (`GetRatingSummary`, `GetPillars`, `GetAttempts`).
- Daily routines: a full routine of 15 steps (one per hand for the six one-hand families, one for each of the three two-hand families) and five smaller ones (speed, control, two hands, left hand, right hand).
- A routine step is the chart at the hand's working tempo until the hand has a passing play that play day, and then stays on that chart; each step reports its length, the day's best accuracy and whether it is done, played, next or queued (`GetRoutines`, `GetRoutineSteps`).
- `TrainingProgressChanged` is broadcast when the progress, the play day or the day start hour changes.
- A play day start hour for each profile (0 to 23, default 4, saved with the profile) that decides where pass days and the daily steps change from one day to the next, set with `Profile:SetDayStartHour` and read with `Profile:GetDayStartHour`.

### Changed

- Favorite songs in the recommendations now show their play count, last play, best score, grade and clear lamp, and a favorite played only in another key mode is no longer listed.
- Profile history queries accept a key mode written as a steps type name such as `StepsType_Dance_Single`.

### Fixed

- Fixed a crash when the key mode is switched while the chart preview is open: the preview now shows an empty field instead of drawing notes that do not fit the current style, and a style is kept when no style fits the selected steps right after a game switch.
- Fixed the music wheel reading past its end when switching key mode leaves fewer entries than the current selection.
- Fixed per-game modifiers such as reverse scroll carrying over to the other game when the key mode is switched across games.
- Fixed rating queries ending the game when a script passes an out-of-range skillset or a rate that is not a finite number: `GetMSD` and `GetRelevantSkillsetsByMSDRank` answer 0 or an empty string, and `GetSSRs` and the chart graph treat such a rate as 1.0.
- Failed plays under the osu!mania, Quaver and SC rulesets are now stored as fails, so they no longer show up as personal bests.
- Fixed scores judged under another ruleset showing a stored summary instead of the replay's exact release and overhold counts.
- Hardened the profile history database: a truncated database file is quarantined and rebuilt, and a score that is saved twice or moved no longer leaves a stale personal best.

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
