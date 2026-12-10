# Building and extending shaderscan

Building from source, the C/C++ API, and writing front ends and back ends for other games. Back to the [README](../README.md).

## Building

Requirements: Windows x64, Visual Studio 2022 C++ build tools (MSVC v143 and the Windows SDK), CMake ≥ 3.20 and
Ninja (both ship with Visual Studio). clang-cl (LLVM) is used when it is installed; release builds use it.

```
build.bat
```

or by hand, from a "x64 Native Tools" prompt:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
cmake --build build
```

The result is `build\shaderscan.exe`, a single exe with the C runtime linked statically.

CMake options:

| Option | Default | Meaning |
|---|---|---|
| `SHADERSCAN_R1_VIDEO_DIR` | `third_party/rfom_translators/libs/video` | Fall of Man translator sources for the `r1d3d12` back end. Point it at `<ResistancePort>\ps3recomp\libs\video` to build against a port checkout (its `rsx_d3d12_backend.c` must carry the `rfom-shc-v1` key). Empty = build without `r1d3d12`. Windows only. |
| `SHADERSCAN_MINIZ_DIR` | `third_party/miniz` | miniz sources |

Each push and pull request is built by GitHub Actions (`.github/workflows/build.yml`), which uploads
`shaderscan.exe` as an artifact. A `v*` tag attaches the exe and `shaderscan.exe.sha256` to the GitHub release,
unless the release already has a `shaderscan.exe` (a hand-made release keeps its exe, so hashes pinned by the ports
stay valid).

## Extending it

### C/C++ API

`include\shaderscan.h` (link `shaderscan_core`):

```c
shaderscan_opts o = {0};
o.game_dir = "D:\\Games\\MyPort";                        /* UTF-8 */
o.out_dir  = "D:\\Games\\MyPort\\shadercache\\rpcs3\\shaders_cache";
shaderscan_result r;
int rc = shaderscan_run(&o, my_progress, my_ctx, &r);    /* SHADERSCAN_OK / _FAILED / _NOTHING_FOUND */
if (shaderscan_needs_run(o.out_dir)) { ... }
```

- `my_progress(const char* phase, unsigned done, unsigned total, void* user)` is called from the calling thread.
- `opts.extra` / `extra_count` let a caller pass programs it extracted itself (for example from a memory dump or a
  custom container) as `shaderscan_program` records. They go through the same dedupe and write path.
- `opts.discovery` is `"tables"`, `"scan"`, `"both"` or NULL (= both). Any other value fails the run.
- `result` reports program counts, entries written/existing, and coverage against the learned cache.

Linking `shaderscan_core` into a program makes that program subject to GPL-2.0. Spawning the CLI (the launcher
contract in [USAGE.md](USAGE.md#launcher-contract)) has no licence effect on the caller.

### Writing a front end

Implement `shaderscan::frontend` (`src\frontend.h`):

```cpp
class my_engine_frontend final : public frontend {
public:
    const char* name() const override { return "my_engine"; }
    bool wants_file(const std::string& lower_path) const override { return lower_path.ends_with(".shaderpack"); }
    size_t scan(const u8* d, size_t n, const std::string& source, program_set& out) override {
        // find your container's program records, then for each:
        //   out.add_fp(ucode, max_bytes, texcoord_mask, centroid_mask, shader_ctrl, source);
        //   out.add_vp(words_host_order, instruction_count, entry, output_mask, source);
        return added;
    }
};
```

Then register a factory next to `make_insomniac_frontend()` in `shaderscan.cpp`'s front-end switch.

Optional hooks (all default to no-ops), for front ends that need several files at once:
- `set_discovery(mode)` receives `--discovery`.
- `begin_group(name)` / `end_group(out)` bracket each archive, and each directory of loose files. Loose files are
  grouped by directory, so files that index each other arrive together.
- `finish(out)` runs after all inputs; programs added here come after everything else.
- `report()` returns text that is logged after the scan.

Guidelines:
- **Pass the real register state when the container has it.** The FP texcoord control and centroid masks and the
  shader-control low byte, and the VP output mask, are part of RPCS3's key. With wrong values, the entries compile
  but never match.
- `add_fp` takes the bytes exactly as they sit in guest memory (RSX FP ucode is halfword-swapped little-endian; do
  not convert). `add_vp` takes host-order u32 words, as they are uploaded through `NV4097_SET_TRANSFORM_PROGRAM`.
- **Validate your matches.** `add_fp` rejects programs that don't terminate inside `avail` or use opcodes outside
  the RSX FP set. Front ends should add structural checks of their own; the Insomniac one requires the analysed
  program to fill the declared size exactly. That is what keeps `--deep` from picking up header look-alikes in
  movie files.
- **Check the result against a recorded cache:** play a little, then run with `--learn <that cache> --dry-run`. The
  `recorded cache: FP x/y, VP x/y` line is your recall.

#### Insomniac front end (`insomniac`)

Programs carry a 0x20-byte big-endian header (layout in `fe_insomniac.cpp`): FP size, texcoord/centroid masks,
`0x84xx` control word and ucode offset; VP instruction count, output mask, `0x20/0xFFFF` marker and ucode offset.
They are found in the EBOOT (engine shaders and all VPs) and, for R3, in `built\levels\<lvl>\shaders.dat` inside
each `level_cached.psarc`.

Level programs in `shaders.dat` are found in two ways (`--discovery`):

- **scan**: a byte-scan of `shaders.dat` for program headers.
- **tables**: an exact walk of the engine's own index, implemented from the format description only (IGHW
  container; no code from other tools):
  1. `assetlookup.dat` (IGHW) section `0x1D100` holds `{u64 tuid, u32 offset, u32 length}` records, each pointing
     at one shader blob in `shaders.dat`.
  2. Each blob is itself IGHW. Section `0x33002` holds `{u64 hash, u32 size, u32 offset}` records. The offset is
     into section `0x33001`, which holds the FP headers and microcode.
  3. Each record must pass every check, or it is rejected: offsets and sizes in bounds and 16-aligned; control
     word `0x84xx` and a zero word at `+0xC`; ucode offset and size consistent with the record size (at most
     64 KiB); the program analyses with no unknown opcode and ends exactly at the declared size.

  Every IGHW header, section and pointer is bounds-checked, and malformed input is rejected rather than read. The
  walk was fuzzed with 240 mutated copies of an R3 level, under a release build and an AddressSanitizer build.
- **both** (default): runs both and deduplicates. Programs found by the tables are added after the scan, so the
  output order (and the files written) is identical to the scan alone.

In `tables` mode, a level with no `assetlookup.dat`, no blob holding `0x33002` (R2, R3 `lobby`), or any rejected
entry is byte-scanned instead. The run log carries a `discovery` block with the counts per method.

| | R3 | R2 |
|---|---|---|
| levels via tables / fallback | 26 / 1 (`lobby`: no programs) | 0 / 27 (material-only blobs) |
| table entries / rejected | 45 155 / 0 | n/a |
| unique level FPs: tables / scan / both / tables-only | 190 / 190 / 190 / 0 | 0 / 0 (R2 programs are all in the EBOOT) |
| output vs. byte-scan-only build | byte-identical (7445 files) in every mode | identical |

R1 has no IGHW level data (its programs are only in the EBOOT); `--discovery` has no effect there.

#### Signature scanner (`--frontend signature`)

Engine-agnostic: it looks for runs of slots that decode as valid RSX FP / VP instructions ending in an END bit.

| | recall FP | recall VP | candidates (FP / VP) | exact FP state |
|---|---|---|---|---|
| R3 EBOOT | 97/144 (67 %) | 68/70 (97 %) | 20 345 / 41 948 | 0 % |
| R2 EBOOT | 133/385 (35 %) | 94/94 (100 %) | 24 462 / 29 712 | 0 % |

Precision is around 1–3 %, and the register state around the microcode is unknown. **Use it as a research aid** to
locate programs while writing a real front end, not to seed a user's cache: it would write over 100 k entries.

### Writing a back end (your recomp's own renderer)

The core (`src\shaderscan.cpp`) finds the game files, runs the front ends, dedups programs, and owns progress, the
"nothing found" stamp and the C API. Everything renderer-specific sits behind `shaderscan::backend` in
`src\backend.h`:

| method | duty |
|---|---|
| `name()` | id used by `--backend` and in the stamp |
| `begin(ctx)` | load what `out_dir` already holds: recorded entries, earlier manifests, learned/embedded state |
| `emit_program(ctx, ref)` | called once per unique program, front-end programs first, then `opts.extra` / runtime-harvested ones |
| `emit_pipeline(ctx, hint)` | optional caller-supplied pipeline record in the back end's own format (may ignore) |
| `finish(ctx, progs)` | expand state variants, translate, compile, write each file atomically (temp + rename), skip what exists, write the manifest, write the stamp **last** |
| `clean(ctx)` | remove only files listed in its own manifest, never recorded entries |
| `needs_run(out)` | 1 when there is no current stamp (game root, tool/translator version, env fingerprint): `--check` |
| `verify(opts, dir, report)` | re-derive every recorded key from its content; 0 means the back end reproduces the runtime exactly |
| `emit_profile(opts, f, sym)` | optional: write learned state as a C include for `profiles\` |

To add one:
1. Write `src\backend_<name>.cpp` with a `make_<name>_backend()` factory and declare it in `backend.h`.
2. Register it in `select_backend()` (`shaderscan.cpp`) and teach `auto` how to recognise the game (PARAM.SFO
   title/ID, layout) or the cache in `out_dir` (file extensions).
3. Reuse the renderer's own translator rather than reimplementing it: compile its sources into a static lib in
   `CMakeLists.txt`, plus a thin C glue that reproduces every text step between "RSX ucode" and "compiler input"
   byte for byte (defines, wrappers, key hash). Anything the runtime reads from the environment (resolution scale,
   upscaler) must be read the same way and folded into the stamp fingerprint.
4. Implement `verify` first. Run it against a cache the game recorded; until it reports 0 mismatches, nothing the
   back end writes will ever be hit.
5. Measure coverage: generate into an empty dir and count recorded keys reproduced; a hold-out (learn from half,
   test on the other) estimates what a fresh install gets.

### Runtime harvest via the game's own recompiled code

When a game builds RSX programs at run time, the static recompilation already contains the exact builder. Call the
recompiled builder (or record what it produces) and hand each result to `shaderscan_ingest_program()`
(`src\ingest.cpp`). It hashes the program exactly as RPCS3 does (FP: leading NOP slots skipped, walk to END; VP:
`analyse_vertex_program`) and writes `raw\<hash>.fp/.vp` atomically when `out_dir` is set. It is thread-safe, so it
can run on a loading or worker thread. It writes no pipeline entry: a later `shaderscan_run` pairs the raw programs
with learned state, or the renderer's own cache store does it on first use.

```c
shaderscan_program p = { SHADERSCAN_FP, ucode_ptr, ucode_bytes };
shaderscan_ingest_info info;
if (shaderscan_ingest_program(&p, "<port>\\shadercache\\rpcs3\\shaders_cache", &info) == SHADERSCAN_OK)
    printf("%s %s\n", info.file_name, info.written ? "new" : "known");
```

Before writing a harness, check the gap is real: if the recorded programs you don't find are all suffixes of known
programs on the copy granularity, or known heads followed by zeros or texture bytes, written in one short window,
they are torn reads and the fix belongs in the FIFO or sync, not in the cache. On R2 the bind chain
(`setFragmentProgram` → a copy of `hdr + hdr[0x10]` into a per-frame ring) showed that no instructions are
generated, so the `insomniac` front end already finds every R2 program.
