# Using shaderscan

Command line, exit codes, progress output, the launcher contract and verify mode. Back to the [README](../README.md).

## Command line

```
shaderscan --game <port or USRDIR dir> --out <shader cache dir> [options]
  --backend <name>     auto (default) | rpcs3 (RPCS3 Vulkan ...\shadercache\rpcs3\shaders_cache)
                       | r1d3d12 (Fall of Man D3D12 <port>\shadercache)
  --eboot <file>       decrypted EBOOT.elf (default <game>\game\EBOOT.elf)
  --frontend <name>    insomniac (default) | signature | none
  --discovery <mode>   how level containers are searched: both (default: byte-scan + index tables,
                       deduplicated) | tables (index tables; byte-scan only where unusable) | scan
  --profile <name>     embedded state profile: r3 | r2 | generic | auto (default, from PARAM.SFO)
                       | none (r1d3d12: learned states only)
  --learn <dir|->      shaders_cache to learn state templates from (default: --out; '-' = embedded only)
  --variants <K>       state templates per fragment program (default 6; r1d3d12: 4)
  --props <N>          pipeline states per fragment variant (default 1)
  --td <M>             texture-dimension combinations per variant (default 2)
  --class-variants <C> rpcs3: extra templates per program from its pass class (default 2, 0 = none)
  --cache-version <v>  pipeline directory version (default v1.95)
  --deep               scan every archived file, not only shader containers
  --dry-run            count only
  --clean              remove entries written by earlier runs
  --progress           machine-readable progress on stdout (@progress/@done/@error lines)
  --check              exit 0 if the cache is already seeded by this version, 1 otherwise
  --verify <dir>       load a cache like the renderer does and re-derive every key; exit 0 when consistent
  --prune-invalid <dir>  move entries that fail --verify's checks (torn/truncated) to <dir>_quarantine
  --force              --prune-invalid: run even while the port's game exe is running
  --emit-profile <f> <symbol>   write the back end's profile learned from --learn as a C include
  -q                   quiet
  --version            print the release, the cache stamp version and the built-in back ends
```

All arguments are Unicode (`wmain`); paths with spaces and non-ASCII characters work.

### Exit codes

| Code | Meaning |
|---|---|
| `0` | done (`--check`: the cache is already seeded by this version; `--verify`: consistent) |
| `1` | failed; an `@error` line (with `--progress`) or a `shaderscan: ` line explains why (`--check`: a run is needed) |
| `2` | usage error |
| `3` | no supported programs found. The stamp is still written, so a launcher does not retry on every start |

### Progress output

With `--progress`, stdout gets one flushed line per event, at most about 20 per second (always the first and last
step of a phase):

```
@progress <phase> <done> <total>      phase = scan | write | clean
@done <entries_written> <entries_total>
@error <text>
```

Without `--progress`, human-readable progress goes to stderr as `[<phase>] <done>/<total>`.

### Versions and stamps

`shaderscan.stamp` in the output dir records `SHADERSCAN_VERSION` (currently **1**), the back end, and for
`r1d3d12` the game root and environment fingerprint, for `rpcs3` the control-bit variant revision (`ctrlvar`).
`--check` exits 1 when that does not match, which makes a launcher rescan. `SHADERSCAN_VERSION` is only raised when the output changes; release numbers (`v1.0.0`, ...) can
change without it, so updating the exe does not force a rescan. `shaderscan --version` prints both.

## Launcher contract

This is the contract used by the Resistance launchers (R1, R2, R3). Any launcher can use it.

```
shaderscan.exe --check --out "<root>\shadercache\rpcs3\shaders_cache"          # exit 1 = run needed
shaderscan.exe --game "<root>" --out "<root>\shadercache\rpcs3\shaders_cache" --progress
```

(R1: `--out "<root>\shadercache"`; `--backend auto` recognises the game.)

- The exe is looked up as `<root>\shaderscan.exe`, then `<root>\tools\shaderscan.exe`. No exe = no hook; the game
  works without it.
- On **Play**, before the game starts, the launcher runs `--check`; exit 1 means a scan is needed (first launch, a
  new `SHADERSCAN_VERSION`, or after "Rebuild shader cache", which deletes `shaderscan.stamp`). If `--check` exits
  with anything other than 0 or 1, or takes more than 10 s, the launcher skips the scan for this launch.
- cwd = `<root>`, no console window, stdout and stderr on one pipe, below-normal priority. Nothing else is passed:
  the defaults (`--frontend auto`, `--profile auto`, EBOOT at `<root>\game\EBOOT.elf`, learn from `--out`) do the
  right thing for each port.
- The launcher shows the `@progress` lines in a progress panel with a Cancel / Skip button. It also accepts the
  stderr `[<phase>] <done>/<total>` format.
- Exit codes: `0` starts the game; `1` / `2` show the `@error` text and start the game (retried on the next Play);
  `3` starts the game silently (stamp written, not retried).

**Crash safety.** A launcher may `TerminateProcess` the tool at any time:
- Every file is written to `<out>\shaderscan.tmp\` and renamed into place. That dir is outside `pipelines\`, because
  RPCS3 counts every file in the pipelines dir and deletes wrong-sized ones.
- Each manifest line (`shaderscan_manifest.txt`) is flushed before its file appears.
- The stamp (`shaderscan.stamp`) is written last.

A rerun skips existing entries and finishes the job. Deleting the stamp forces a rescan, which only adds what is
missing. `--clean` removes only what the manifest lists, never entries the game recorded.

### Verify mode

`--verify <dir>` (`rpcs3`) mirrors `rsx::shaders_cache::load()` / `unpack()`, read-only:
- the record size must be 672;
- the raw VP must be at least 16 bytes and the raw FP non-empty;
- the VP instruction mask must not reach past the data;
- the FP must analyse from offset 0 with exactly the file's length;
- the jump table must be sorted and terminated.

It then **re-derives the file name** from the raw programs and the record. Run on a cache RPCS3 itself wrote, it is
a check of shaderscan's hashing. Run on generated output, it shows RPCS3 will accept and correctly key every entry.
`r1d3d12` re-derives every `.hlsl` key and recompiles each one, comparing against its `.dxbc`.

`--prune-invalid <dir>` moves every entry that fails these checks (a short or torn record, a missing or torn raw
program; `r1d3d12`: an empty file, a `.dxbc` whose container header or size is wrong, an `.hlsl` whose key does not
re-derive) to `<dir>_quarantine\` with the same relative path. Nothing is deleted; an earlier quarantined copy is
kept (the new one gets a `.1`, `.2`, ... suffix). The game writes entries in place, so files changed in the last 30 s,
or whose size or time changes just before the move, are skipped, and it refuses to run while a game exe is running
under `--game`, the port above it, or the port above the cache dir (the nearest parent with `run.bat` /
`settings.bat` / `Launcher.exe`), unless `--force`. Paths are compared after resolving junctions and subst drives.
Run it after a crash or a full disk tore the cache; run `--verify` afterwards to confirm.
