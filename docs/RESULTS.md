# Results

Measurements on the Resistance ports. Back to the [README](../README.md).

Measured on the Resistance ports with the user's own data. The recorded caches are the ones the games wrote while
playing the opening levels; they are only read.

| | R3 | R2 |
|---|---|---|
| Programs found (FP / VP) | 746 / 209 | 358 / 191 |
| Recorded raw FP reproduced (same hash, equal under RPCS3's compare) | **144 / 144** | **164 / 164** genuine |
| Recorded raw VP reproduced (byte-identical) | **70 / 70** | **94 / 94** |
| Entries written (defaults, embedded profile only) | 6324 | 2382 |
| Run time (scan + write) | ≈ 5 s | ≈ 1.6 s |
| `--verify` on generated cache | OK, 0 disagreements | OK, 0 disagreements |
| `--verify` on the game's own recorded cache | 1505/1505 keys re-derived | 2035/2035 keys re-derived (1656/1656 after the torn entries were purged) |
| Recorded pipelines whose VP module is warmed | 1505/1505 | 2035/2035 |
| ... whose FP module is warmed | 970/1505 | 1305/2035 |
| ... whose GPL pre-raster / fragment-output part is warmed | 594 / 692 | 931 / 1054 |
| Launcher mode (learning from the recorded cache): exact recorded pipelines reproduced | 149 | 90 |

R2's recorded cache once held 221 extra fragment programs that were torn reads of ring-buffer copies (a FIFO bug
since fixed in the port), not real programs; every genuine recorded FP is reproduced. Byte differences in recorded
`.fp` files are expected: the engine patches FP constants at run time, and RPCS3's `fragment_program_compare` skips
constant slots.

**Variants trade-off** (R3, embedded profile). More templates per program give more exact fragment states, at the
cost of more entries to compile in the preload:

| `--variants` / `--td` | entries | recorded pipelines with a generated FP state |
|---|---|---|
| 6 / 2 (default) | 6.3 k | 970 / 1505 |
| 12 / 2 | 12.3 k | 1289 / 1505 |
| 24 / 4 | 24.1 k | 1362 / 1505 (saturates) |

Control-bit siblings (v1.0.2, embedded profile, defaults, measured on another recorded cache):

| game | fragment variants v1.0.1 → v1.0.2 | recorded pipelines with a generated FP state |
|---|---|---|
| R2 | 2382 → 3108 | 349 → 383 / 419 (83 → 91 %) |
| R3 | 6311 → 9268 | 274 → 373 / 514 (53 → 73 %); `--variants 9` alone: 9268 variants, 344 / 514 |

**r1d3d12** (R1, keys normalised to a 3× scale):

| mode | PS | VS | entries |
|---|---|---|---|
| `--verify` recorded cache | 190 keys, 0 disagree | 313 keys, 0 disagree | DXBC byte-identical |
| learned (`--learn` recorded cache) | 172/172 | 313/313 | 2058 |
| fresh install, embedded profile | 190/190 | 313/313 | 2058 |
| hold-out (learn half, test other half) | 66/91 (73 %); 73/91 with `--variants 8` | 160/160 | 2141 |
