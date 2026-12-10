# How shaderscan works

How shaderscan finds the shaders, how it builds cache entries, and the two back ends. Back to the [README](../README.md).

The core knows nothing about a particular game or renderer. Engine knowledge lives in small **front ends**
(`insomniac`, plus the engine-agnostic `signature` research aid). Renderer knowledge (how a program becomes a cache
entry) lives in **back ends**: `rpcs3` (any port rendering through RPCS3's Vulkan backend) and `r1d3d12`.
`--backend auto` (the default) picks `r1d3d12` for Resistance: Fall of Man and `rpcs3` otherwise.

```
game files ──► front end (per engine) ──► program_set (dedupe by RPCS3 ucode hash)
                                              │
            state profile (embedded + learned from an existing cache)
                                              │
                                              ▼
                     back end ──► the renderer's on-disk cache (atomic writes, stamp last)
```

## How it works

1. **Inputs.** It reads the decrypted `EBOOT.elf` (default `<game>\game\EBOOT.elf`), loose files and PSARC
   archives under `--game` (zlib members are inflated with miniz). By default only the members a front end asks for
   (`wants_file`) are read. `--deep` reads every member: slow, and mainly useful while writing a new front end.
2. **Front end.** `scan()` gets one file image and adds each program it finds to a `program_set`, together with the
   register state it knows: FP texcoord mask, centroid mask, shader control bits, VP output mask.
3. **Analysis and hashing** (`rsx_program.cpp`) mirror RPCS3's `ProgramStateCache.cpp`:
   - FP: `analyse_fragment_program` (start offset, length including embedded constants, texture and BX2 masks), then
     `get_fragment_program_ucode_hash`.
   - VP: `analyse_vertex_program` (the branch walk builds the instruction mask and jump table; unreached slots are
     zeroed), then `get_vertex_program_ucode_hash`.

   Programs are deduplicated by these hashes, so the `raw\` file names are exactly the ones RPCS3 would produce.
4. **States.** A pipeline entry also needs the fragment and vertex state RPCS3 keys on (control bits, texture
   dimensions, MRT count, ...) plus the Vulkan pipeline properties (raster, depth/stencil, blend, render pass). These
   are not in the program, so they come from a **profile**:
   - **embedded** profiles (`profiles\*.inc`) are statistics over the emulator state (template lines only; no game
     data);
   - **learned**: when `--out` (or `--learn <dir>`) already holds a recorded cache with at least 100 pipelines, its
     state templates and VP↔FP pairings are learned and merged in front of the embedded ones. Entries written by
     earlier shaderscan runs (listed in `shaderscan_manifest.txt`) are never learned from.

   Each fragment program gets up to `--variants` state templates × `--td` texture-dimension combinations ×
   `--props` pipeline states. Every vertex program and output mask is emitted at least once.
   RPCS3 sets two control bits from draw state, so the profile's templates that differ from a chosen one only in
   them are added too (`rpcs3`): `EMULATE_DEPTH_COMPARE` (0x08000000, depth-EQUAL passes) always, and
   `TEXTURE_FORMAT_CONVERT` (0x04000000, bound textures that need a format remap) when the template was used at least
   half as often as the least used chosen one. Each keeps its own learned pipeline state.
   **Pass class** (`rpcs3`): the fragment program's own control bits that mark the kind of pass (alpha kill / `KIL`,
   depth export, 32-bit registers, ...; mask `0xCE`). The embedded profiles carry `W` lines
   (`scripts\add_class_weights.py`) counting how often each template served each class in recorded play. After the
   global top `--variants` (and siblings), each program also gets up to `--class-variants` templates its class was
   drawn with that the global picks missed, so wider guesses go only where the pass type was seen.
   When the port's settings turn MSAA off (an upscaler, `RSX_FSR` > 0, `R2_MSAA=0`, or `MSAA: Disabled` in
   `rpcs3_config.yml`), multisampled templates are skipped: the game would never ask for them. This is a deliberate
   change of the default output from v1.0.7 on (the ports enable an upscaler by default, which forces MSAA off).
   The stamp records these settings (and `R2_HIGHP_Z` / `Force High Precision Z buffer`) plus the port root they came
   from, so `--check` rescans when one changes, also for an `--out` outside the port.
   **Alpha to coverage** (`rpcs3`, MSAA off, v1.0.8): with no multisampled surface RPCS3 emulates the game's
   alpha to coverage in the shader (`ALPHA_TO_COVERAGE`, 0x01000000, in the fragment key). Programs the game draws
   with A2C are taken from pipeline records: the port's shared list (`tools\pipeline_seed.bin` or
   `PORT_SHADER_SEED_FILE`, which a new player has) and recorded play (not with `--learn -`). A record counts when
   its fragment control has the bit or its pipeline state has host A2C on. Each of those programs gets every chosen
   variant with and without the bit; the variant with the bit carries the program's centroid mask (v1.0.9): RPCS3 keys
   centroid on the guest surface's AA mode, which is multisampled for every A2C draw even when the host renders
   single-sample. No other program changes. The stamp carries the shared list's A2C
   programs, so `--check` rescans when they change.
   **Depth-EQUAL pass** (`rpcs3`, v1.0.10): RPCS3 adds `EMULATE_DEPTH_COMPARE` (0x08000000) to a depth-EQUAL
   polygon draw, and `TEXTURE_FORMAT_CONVERT` (0x04000000) only when a bound texture needs a format remap, which
   depends on the material. Programs that pipeline records (shared list, recorded play unless `--learn -`) show drawn
   with the first bit and without the second get each `0x0C...` variant also without the format bit. The stamp
   carries the shared list's set of these programs (`edc` line).
   **Texture dimensions from records** (`rpcs3`, v1.0.12): a referenced unit with no texture bound is 0 in RPCS3's
   key, and 2D / cube / 3D follows the material. The dimension words pipeline records (shared list, recorded play unless
   `--learn -`) show for a program are added to its combinations (`tdrec` stamp line).
   **END-only fragment program** (`rpcs3`, v1.0.13): the one-slot NOP|END program (hash `0x100`) that depth-only
   draws bind is too short to discover; it is written when the shared list references it.
5. **Write** (`rpcs3`). It writes `raw\<hash>.fp` (exact guest ucode), `raw\<hash>.vp` (RSXVertexProgram data) and
   a 672-byte `pipeline_data` record per entry. The file name is built from the same four hashes RPCS3 uses (ucode
   hashes, `hash_struct(vk::pipeline_props)`, `hash_array(state params)`). Modification times are placed after every
   recorded pipeline, so the preload order still follows real first use.

### What a generated entry buys you (`rpcs3`)

RPCS3's pipeline key includes state that only exists at run time (which VP is paired with which FP, render pass,
blend state ...). Offline, shaderscan therefore warms three things:

| Level | What is reused at run time | Needs exact state? |
|---|---|---|
| Shader modules (GLSL/SPIR-V decompile + compile of each VP/FP) | Every program it found | VP: output mask only. FP: control bits, texture dims |
| GPL library parts (`R2_VK_GPL`): vertex-input, pre-raster, fragment-shader, fragment-output | Parts whose key matches | Partially |
| Whole pipelines (exact `.bin` name) | Only with a recorded pairing | Yes |

The exact-name rate is low without a recorded cache. The point is to remove the expensive shader-module compiles
and as many GPL parts as possible before the first frame.

### r1d3d12 back end (Resistance: Fall of Man)

R1 has its own D3D12 renderer: RSX ucode → HLSL (`rsx_fp_decompiler.c` / `rsx_vp_decompiler.c`) → `D3DCompile`
(system `d3dcompiler_47`, flags 0, `ps_5_0` / `vs_5_0`) → `shadercache\<key>.dxbc` plus `<key>.hlsl`. The key is
FNV-1a 64 over `"rfom-shc-v1"`, target, entry `"main"` and the HLSL; there is no driver or version check, the key is
the validation. With `RSX_VS_STRICT` on (the port's default unless the GPU is NVIDIA), vertex shaders use the tag
`"rfom-shc-v1s"` and are compiled with `D3DCOMPILE_IEEE_STRICTNESS`; shaderscan detects the GPU the way the game
does.

- **Where the programs live:** only in `game\EBOOT.elf` (329 FP + 171 VP unique). There is no `shaders.dat` and no
  runtime assembly. The `insomniac` front end's EBOOT header scan covers it.
- **Translator:** the port's own translator sources, vendored under `third_party\rfom_translators` (MIT), so the
  generated HLSL is the game's byte for byte. `src\r1d3d12\r1_glue.c` holds verbatim copies of the renderer's text
  steps: FP state wrapper, fog / flat / two-side / border patch, VP and `SV_VertexID` (gf) forms, the motion-vector
  VS/PS, the strict VS text, and the key.
- **Variants:** fragment state (shadow compare, expand, unnormalised dims, clamp/mirror, exp32) comes from draw
  state. It is learned from the recorded `.hlsl` files (`--learn`), the embedded `profiles\r1_profile.inc`, and a
  generic top-K (`--variants`, default 4). The VS gets plain, gf, and the MV forms when `RSX_FSR` > 0.
- **Environment:** `RSX_RES_SCALE`, `RSX_FSR`, `RSX_FSR_REACTIVE`, `RSX_VS_STRICT`, `RSX_FOG`, `RSX_FLAT_SHADE`,
  `RSX_TWO_SIDE_LIGHT`, `RSX_BORDER_COLOR`, `RSX_FP_EXTOPS`, `RSX_FP_RFL`, `RSX_FP_PRECISION`, `RSX_VTX_EXACT`,
  `RSX_GUEST_SAMPLER`, `RSX_GUEST_SAMPLER_ADDR` and `RSX_S0_POINT` are read like the runtime sees them
  (`run.bat` / `settings.bat` `set` lines, then the process environment) and fingerprinted in the stamp, so changing
  the scale makes `--check` ask for a rescan. The stamp also records the motion-shader text revision (`mvtext`) and
  whether vertex shaders were strict (`vsstrict`).
- **Verify:** `--verify <shadercache>` re-derives every key from its `.hlsl` and recompiles it, comparing the DXBC.
- **Not covered:** `pso_manifest_*2.bin` (the game's list of PSOs to build at start-up) needs the root signature,
  blend, raster and render-target state of real draws, so it is left to the game. The first draw of a new state
  still builds a PSO, but no longer compiles shaders.
