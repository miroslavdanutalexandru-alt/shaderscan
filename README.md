# shaderscan

Fewer shader stutters on first play for statically recompiled PS3 games.

shaderscan finds the graphics shaders in **your own** game files and puts them into the shader cache of the renderer your port uses. The game then compiles them all in its normal start-up step (*Compile shaders before playing*), instead of hitting each new shader for the first time in the middle of a fight. It is used by the Resistance 1, 2 and 3 PC ports.

> **You don't have to run it yourself.** The ports' Setup downloads it and the launcher runs it automatically before Play (a few seconds). This page is for the curious and for other projects that want to use it.

> **No game data is included.** shaderscan only reads your own game files, and the cache it makes stays on your PC. (Full notice: [Legal note and licence](#legal-note-and-licence).)

**Current release: [v1.0.13](https://github.com/miroslavdanutalexandru-alt/shaderscan/releases/latest)**, used by the 0.4.0-beta ports. What changed: [CHANGELOG.md](CHANGELOG.md).

## Supported games

| Game | Port | Back end | Cache written |
|---|---|---|---|
| Resistance 3 (BCES01905 and others) | [Resistance3Port](https://github.com/miroslavdanutalexandru-alt/Resistance3Port) (v0.4.0-beta) | `rpcs3` | `<port>\shadercache\rpcs3\shaders_cache` (RPCS3's Vulkan cache: `raw\*.fp`, `raw\*.vp`, `pipelines\vulkan\v1.95\*.bin`) |
| Resistance 2 | [Resistance2Port](https://github.com/miroslavdanutalexandru-alt/Resistance2Port) (v0.4.0-beta) | `rpcs3` | same |
| Resistance: Fall of Man | [Resistance-Fall-of-Man-Recomp](https://github.com/miroslavdanutalexandru-alt/Resistance-Fall-of-Man-Recomp) (v0.4.0-beta) | `r1d3d12` | `<port>\shadercache` (`<key>.hlsl` + `<key>.dxbc`, the port's own D3D12 renderer) |

## Using it

- **Players:** nothing to do. The launcher runs it on Play when needed (the first time, after an update that changes it, or after *Rebuild shader cache*). The game works without it too.
- **By hand:** `shaderscan.exe --game <port folder> --out <shader cache folder>`. It is a single Windows x64 exe with no installer and no extra DLLs. Every option: [docs/USAGE.md](docs/USAGE.md).
- **Results:** on Resistance 2 and 3 it reproduces every shader the game recorded while playing the opening levels, in about 2-5 seconds. Details: [docs/RESULTS.md](docs/RESULTS.md).

## More documentation

| Page | What's in it |
|---|---|
| [CHANGELOG](CHANGELOG.md) | What changed in each release |
| [HOW_IT_WORKS](docs/HOW_IT_WORKS.md) | How the shaders are found and turned into cache entries; the `rpcs3` and `r1d3d12` back ends |
| [USAGE](docs/USAGE.md) | Command line, exit codes, progress output, the launcher contract, verify mode |
| [RESULTS](docs/RESULTS.md) | Measurements on the Resistance ports |
| [DEVELOPERS](docs/DEVELOPERS.md) | Building from source, the C/C++ API, adding other games and renderers |

## Legal note and licence

shaderscan only reads files the user already has: their own decrypted EBOOT and their own game data. Its output is
a local cache derived from those files. **Generated caches contain game microcode and must not be distributed**;
every user generates their own. The tool and its embedded profiles contain no game data, only state statistics.

- shaderscan is **GPL-2.0-only** (`LICENSE`). The program analysis, hashing and on-disk format follow RPCS3's
  implementation (GPL-2.0), and the tool is a derivative of it.
- PSARC inflate uses **miniz** (MIT), vendored under `third_party\miniz`.
- The `r1d3d12` translators are the Fall of Man port's (MIT), vendored under `third_party\rfom_translators`.
- See `THIRD_PARTY_NOTICES.md`.

Other projects can run the CLI as a separate program without licence effect on themselves.

## Credits

- [RPCS3](https://github.com/RPCS3/rpcs3): the RSX program analysis, ucode hashing and shader cache format
  shaderscan reproduces, and the renderer the R2/R3 ports embed.
- [ps3recomp](https://github.com/sp00nznet) by Ned Heller / sp00nznet: the static recompilation framework the ports
  are built on.
- The Resistance ports (v0.4.0-beta): Resistance: Fall of Man
  (based on [Psyykosis' recomp](https://github.com/Psyykosis/Resistance-Fall-of-Man-Recomp)), whose RSX to HLSL
  translators the `r1d3d12` back end uses; Resistance 2; Resistance 3.
- [miniz](https://github.com/richgel999/miniz) by Rich Geldreich, RAD Game Tools and Valve Software.

## Support

shaderscan is free, and it will stay free: there are no paid builds, no early access and no perks.
If it saved you some stutter and you feel like buying me a coffee, it's genuinely appreciated and keeps
the late-night tooling sessions going ☕
[buymeacoffee.com/damiro98](https://buymeacoffee.com/damiro98)

A tip supports my own tools and time. It is not a payment for any game or port, and nothing is unlocked by it.
If you'd like to support the wider scene, the projects in the credits above deserve it just as much.

*Resistance: Fall of Man*, *Resistance 2* and *Resistance 3* are © Sony Interactive Entertainment, developed by
Insomniac Games. This is an unofficial fan project, not affiliated with or endorsed by Sony or Insomniac.
