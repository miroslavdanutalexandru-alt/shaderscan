# Changelog

## v1.0.13 (unreleased)

- `rpcs3`: the END-only fragment program (a single NOP|END slot, RPCS3 hash `0x100`) is written to `raw\` when the
  port's shared list references it. Games bind it for depth-only draws (R2: 11 recorded pipelines), but 16 bytes are
  too little to tell apart from data, so discovery never finds it. Only the program is written; the game's start-up
  preload builds the shared list's exact records with it. No template entries are made for it, so the output of
  other programs is unchanged; without such a reference the output is byte-identical to v1.0.12.
- The stamp gets an `endfp v1` line when the shared list references it, so `--check` rescans a cache made before
  the reference existed (or by v1.0.12 with the new list). No line otherwise; R1/R3 stamps are unchanged.

## v1.0.12 (unreleased)

- `rpcs3` (R2/R3): texture-dimension words from pipeline records. RPCS3 leaves a referenced texture unit at 0 when
  the material binds nothing there, and a unit's 2D / cube / 3D type is the material's; the profile only has per-unit
  type counts. The `fp_texture_dimensions` values that pipeline records (shared list, recorded play unless
  `--learn -`) show for a program are added to its texture-dimension combinations (records with shadow, redirected
  or multisampled textures excluded). No hashes built in. The stamp gets a `tdrec` line (count and hash of the shared
  list's words), so `--check` asks for one rescan and again when they change.

## v1.0.11 (unreleased)

- `rpcs3`: the stamp's `edc` line is written only when the shared list has depth-EQUAL programs without format
  conversion (R3), so caches of games without them (R2) are not rescanned after the 1.0.10 update. Output unchanged.

## v1.0.10 (unreleased)

- `rpcs3` (R2/R3): a depth-EQUAL polygon draw gets `EMULATE_DEPTH_COMPARE` (0x08000000, with "Emulate Special Depth
  Comparison" on), and `TEXTURE_FORMAT_CONVERT` (0x04000000) depends on the formats of the textures the material
  binds, so one program meets the EQUAL pass with and without it. The profile's EQUAL template is the common
  `0x0C...` one. Programs that pipeline records (shared list, recorded play unless `--learn -`) show drawn with
  `EMULATE_DEPTH_COMPARE` and without `TEXTURE_FORMAT_CONVERT` now also get each such variant without the format bit.
  No hashes built in. R3 tie main pass: the 15 remaining non-pre-pass misses. The stamp gets an `edc` line (count and
  hash of the shared list's programs), so `--check` asks for one rescan and again when that set changes.

## v1.0.9 (unreleased)

- `rpcs3` (R2/R3), MSAA off: the emulated-A2C variant of a program carries the program's centroid mask
  (`fp_lighting_flags`) instead of the template's. RPCS3 keys centroid on the guest surface's AA mode and the guest uses
  A2C only on its multisampled surfaces, so every A2C draw has it, also when the host renders single-sample (1.0.8 wrote
  these variants without it). Programs without centroid inputs are unchanged. R3 tie pre-pass: 65/65. Stamp
  `a2c v2 ...` (one rescan); other programs, MSAA on, R1 and R2 unchanged.

## v1.0.8 (unreleased)

- `rpcs3` (R2/R3), MSAA off: fragment programs the game draws with alpha to coverage also get their variants with
  `RSX_SHADER_CONTROL_ALPHA_TO_COVERAGE` (0x01000000), the shader-emulated A2C RPCS3 uses on single-sample surfaces.
  Which programs: any whose pipeline record (the port's `tools\pipeline_seed.bin` / `PORT_SHADER_SEED_FILE`, and
  recorded play unless `--learn -`) has that bit or host A2C on; no hashes are built in. Output for every other
  program, and with MSAA on, is unchanged. The stamp gets an `a2c` line (count and hash of the shared list's A2C
  programs; `a2c -` with MSAA on), so `--check` asks for one rescan and again whenever the list's A2C set changes.
  R3 tie pre-pass (NATIVE_RE 11b.9): the four A2C programs' 18 recorded single-sample pipelines are now generated.
## v1.0.7 (unreleased)

- `rpcs3` (R2/R3): per pass class (the fragment program's control bits `0xCE`: alpha kill, depth export, 32-bit
  registers, ...) up to `--class-variants` (default 2) extra templates that class was drawn with, learned from
  recorded play as `W` lines in `profiles\r2_profile.inc` and `r3_profile.inc` (`scripts\add_class_weights.py`).
  Control revision `ctrlvar 2`: `--check` asks for one rescan.
- `rpcs3`: the stamp records the port settings that change pipeline keys (MSAA from `RSX_FSR` / `R2_MSAA` /
  `rpcs3_config.yml`; high-precision Z from `R2_HIGHP_Z`, else `Force High Precision Z buffer` in
  `rpcs3_config.yml`, stamped as the parsed boolean) and the port root they were read from (`--game` for an `--out`
  elsewhere), so `--check` reads the same settings and rescans when one changes.
- `rpcs3`: **the default R2/R3 output changes on purpose.** When the settings force MSAA off (an upscaler, which the
  ports turn on by default, or `R2_MSAA=0`), multisampled (`ROP_MULTISAMPLED`) templates are no longer written: the
  game never asks for them. With MSAA on the output is the v1.0.6 set plus the class variants.
- `r1d3d12`: the environment fingerprint also covers the translator switches that change shader text
  (`RSX_FSR_MV_PRUNE`, `RFOM_SHADOW_TAPS`, `RFOM_SHADOW_SCALE`, `RSX_FP_CTRL_AUTO`, `RSX_TEX_CLAMP`, `RSX_MIRROR`,
  `RSX_NPOT_CLAMP`, `RSX_UNNORM*`, `RSX_SHADOWMAP`, `RSX_ZETA_*`), read from the game's settings like the others.
  Only set switches are added, so default stamps are unchanged. `RSX_FSR_MV_PRUNE` is now read from settings.bat too.
- New `--prune-invalid <dir>`: moves torn or truncated cache entries (both back ends) to `<dir>_quarantine`. It skips
  files changed in the last 30 s and any whose size or time changes before the move (the game writes entries in
  place), refuses while a game exe under `--game` or the port root of either `--game` or the cache dir (junctions and
  subst drives resolved) is running unless `--force`, and never overwrites an earlier
  quarantined copy (`.1`, `.2`, ... suffix).

## v1.0.6 (unreleased)

`r1d3d12` back end (Resistance: Fall of Man): matches the port's `RSX_FP_FINITE` (default 1, wip/r1-fpfinite): the
fragment output NaN guard tests the bits (`asuint`) so the driver cannot fold it; +-Inf passes through as on RSX.
Every fragment shader's text and so cache key changes.

- `third_party\rfom_translators`: `rsx_fp_decompiler.c` / `.h` from the port's wip/r1-fpfinite sources, with the
  `rsx_fp_finite_force` hook. `RSX_FP_FINITE` is read from the game's settings like the other translator switches.
- `--learn` also matches recorded fragment shaders made before `RSX_FP_FINITE` (with or without `RSX_FP_PRECISION`).
- `SHADERSCAN_KEYMAP`: the old fragment texts carry the old guard, and the v1.0.5 text (accuracy switches on, old
  guard) is mapped as well, so `tools\shader_seed.py rekey` moves a v1.0.5-keyed shared list.
- Fragment text revision `fptext 5`: `--check` asks for one rescan.

## v1.0.5 (unreleased)

`r1d3d12` back end (Resistance: Fall of Man): matches the port's graphics accuracy pass (wip/accuracy-gfx), whose
three new default-on switches change shader text and so cache keys. Without this every shader the scan seeded
would miss and compile during play.

- `third_party\rfom_translators`: `rsx_fp_decompiler.c` / `.h` from the port's wip/accuracy-gfx sources.
  `RSX_FP_PRECISION` (default 1): H-register writes go through fp16 and prec 2/3 results are clamped.
- GPU-fetch vertex shaders: `RSX_VTX_EXACT` (default 1) uses RPCS3's S1 and CMP scaling in the `vp_gf` helpers.
- `RSX_GUEST_SAMPLER_ADDR` (default 1, with `RSX_GUEST_SAMPLER`): units sampled through the game's own sampler get
  their border from it, so the shader border stays only on mirror-once-border axes (`RSX_S0_POINT` leaves unit 0
  as before). Variants learned from older caches are converted.
- All five switches are read from the game's settings like the other translator switches (`0` = the old text).
- `--learn` also matches recorded fragment shaders made before `RSX_FP_PRECISION` (and GPU-fetch vertex shaders
  made before `RSX_VTX_EXACT`), so an existing cache still teaches its states.
- `SHADERSCAN_KEYMAP=<file>`: writes "old new" cache key pairs (the same program and state built with the three
  switches off and as set now) for re-keying the port's shared shader list (`tools\shader_seed.py rekey`).
  Fragment pairs are also written for every other `RSX_RES_SCALE` found in the `--learn` cache, so list entries
  recorded at another resolution scale are re-keyed too.
- Fragment text revision `fptext 4`: `--check` asks for one rescan of caches seeded by earlier versions.

## v1.0.3 (2026-12-06)

`r1d3d12` back end (Resistance: Fall of Man): matches the fragment shader text of the port's test/all-fixes builds
(0.3.2+), where 15% of the port's shared shader list (`shaderseed\pso_seed_r1.txt`, 264 of 1732 pipelines, 60
fragment shaders) could not be built from the game files and compiled during play instead.

- `third_party\rfom_translators`: `rsx_fp_decompiler.c` / `.h` from the port's current sources. Shadow-map
  compares now use the map-space taps (`RFOM_SHADOW_TAPS`, on by default in the port): the text spells the guest's
  RSX address mode per axis, so a variant carries it (`s<unit>.<func>.<linear>.<unnorm>.<wrap_s>.<wrap_t>`; the
  4-field form is the old text). `--learn` reads the modes back from recorded `.hlsl` files; `RSX_RES_SCALE`
  rescaling handles the inline unnormalised size of the new text.
- `profiles\r1_profile.inc` re-learned from a full playthrough cache (1971 states).
- Measured with `--learn -` (embedded profile only, a fresh install): the port's shared shader list goes from
  1468 / 1732 (84.8%) to 1728 / 1732 (99.8%) buildable pipelines. The 3 shaders left use texel-addressed sizes of
  one window resolution.
- The stamp gets an `fptext 2` line; `--check` asks for one rescan of R1 caches written without it.
## v1.0.2 (2026-11-23)

`rpcs3` back end (Resistance 2 / 3): fragment variants for the two control bits RPCS3 sets from draw state.

- `EMULATE_DEPTH_COMPARE` (0x08000000, polygon draws with depth func EQUAL) and `TEXTURE_FORMAT_CONVERT`
  (0x04000000, a bound texture needs a format remap) give one program several fragment keys. Templates of the
  profile that differ from a chosen one only in these bits are now added, with their own learned pipeline state:
  depth-compare ones always, format-convert ones when used at least half as often as the least used chosen template.
  Embedded profiles: R2 2382 -> 3108 fragment variants, recorded pipelines with a generated fragment state 83 -> 91 %;
  R3 6311 -> 9268, 53 -> 73 % (`--variants 9` alone gets 67 % for the same count).
- The stamp gets a `ctrlvar 1` line. `--check` asks for a rescan of R2/R3 caches written without it (it only adds
  the new entries). `SHADERSCAN_VERSION` stays 1, so R1 (`r1d3d12`) caches are not rescanned.

## v1.0.1 (2026-11-20)

Matches the shader text and keys of Resistance: Fall of Man port v0.3.0-beta. The R2/R3 (`rpcs3`) back end is
unchanged: the ports' RPCS3 cache format and program hashing did not change, so `SHADERSCAN_VERSION` stays 1 and R2/R3
caches are not rescanned.

- `r1d3d12` motion-vector shaders (`RSX_FSR` > 0: FSR / DLSS / XeSS): the PS now uses v0.3.0's text (the `MVK`
  constant buffer, so the draw's own depth range applies, and the negative depth markers for unmatched / ambiguous
  draws). The VS uses the text the port has used since 0.2.0. v1.0.0 seeded the pre-0.2.0 text, keys the game never
  asks for, so every motion shader was still compiled while playing (1-15 s each on a 6-core). A recorded pruned
  motion VS (`RSX_FSR_MV_PRUNE`) counts as covered; the game looks up the full text first, and that is what is seeded.
- `r1d3d12` IEEE-strict vertex shaders (`RSX_VS_STRICT`): when it is on, VS keys use the port's `rfom-shc-v1s` tag
  and are compiled with `D3DCOMPILE_IEEE_STRICTNESS` from the port's strict text. As in the port, it defaults to on
  unless the GPU is NVIDIA. shaderscan picks the adapter the way the game does (high-performance hardware adapter, or
  `CELLMARK_IGPU`) without creating anything on it.
- `r1d3d12` fragment state: the port's fog, flat shading, two-side lighting and border-colour patch
  (`RSX_FOG`, `RSX_FLAT_SHADE`, `RSX_TWO_SIDE_LIGHT`, `RSX_BORDER_COLOR`) is applied. Flat, two-side and border
  variants are learned from a recorded cache. The vertex shader extension variants are seeded for programs a recorded
  cache shows them for. The point-sprite VP gets no `SV_VertexID` form, as in the game.
- `r1d3d12` translator refresh: `rsx_fp_decompiler.*` from the port's v0.3.0-beta (extended ops, `RSX_FP_EXTOPS` /
  `RSX_FP_RFL`) and the port's new `rsx_ext_state.h` (MIT; parts adapted from GoW-Ascension-Recomp, MIT, whose
  licence is now in `third_party\rfom_translators\LICENSE.gow-ascension` and `THIRD_PARTY_NOTICES.md`) are vendored.
- `r1d3d12` environment fingerprint: also covers `RSX_FP_EXTOPS`, `RSX_FP_RFL`, `RSX_FOG`, `RSX_FLAT_SHADE`,
  `RSX_TWO_SIDE_LIGHT`, `RSX_BORDER_COLOR` and `RSX_VS_STRICT`.
- `r1d3d12` stamp: new lines `mvtext 3` and `vsstrict 0|1`. `--check` asks for one rescan when they are missing or
  differ (for example after a GPU change between NVIDIA and AMD / Intel). Only the new shaders are compiled;
  everything else is already present.
- `--verify` (`r1d3d12`): re-derives `rfom-shc-v1s` keys and recompiles them strictly, and accepts the port's
  `cs_5_0` DLSS camera-fill shader.

Checked against a local v0.3.0-beta cache (2679 shaders): `--verify` finds 0 disagreeing keys and 2368 byte-identical
recompiles (0 differ, 0 fail). A scan reproduces both current motion PS and all 127 current-text motion VS of that
cache. A strict scan (`RSX_VS_STRICT=1`) verifies with 684 strict VS, all byte-identical.

## v1.0.0 (2026-11-11)

First standalone release. Before this, shaderscan lived in `ps3recomp\tools\shaderscan` of each Resistance port
and was built from source by each port's `build.bat`.

- Seeds a recompiled game's shader cache offline from the user's own game files, with no playthrough.
- Back ends:
  - `rpcs3`: RPCS3's Vulkan shader cache (`raw\*.fp` / `*.vp` plus `pipelines\vulkan\v1.95\*.bin`). Used by
    Resistance 2 and Resistance 3.
  - `r1d3d12`: the Resistance: Fall of Man port's own D3D12 renderer (`shadercache\<key>.hlsl` / `.dxbc`, key
    tag `rfom-shc-v1`). The port's RSX to HLSL translators are vendored under `third_party\rfom_translators`, so
    the release exe needs no ResistancePort checkout.
- Front ends: `insomniac` (EBOOT program headers plus R3 `shaders.dat` level data, by index tables and byte scan)
  and `signature` (engine-agnostic research aid).
- Embedded state profiles for R1, R2 and R3; templates are learned from an existing recorded cache.
- `--verify` re-derives every key of an existing cache the way the renderer loads it.
- Launcher contract: `--check`, `--progress` (`@progress` / `@done` / `@error`), exit codes 0 / 1 / 2 / 3, atomic
  writes and stamp last.
- New: `--version` prints the release, the cache stamp version (`SHADERSCAN_VERSION 1`) and the built-in back ends.
- The release exe links the C runtime statically (no VC++ redistributable needed).

Cache compatibility: `SHADERSCAN_VERSION` is still 1, so stamps written by the port-built tool stay valid and the
launchers do not rescan. Output is byte-identical to the last port-built tool (checked on R2 and R3; R1 `--verify`
is unchanged).
