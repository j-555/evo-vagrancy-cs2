# evo (vagrancy)

evo is a source-only internal counter-strike 2 skin changer and visuals suite. the in-menu name is **vagrancy**. it was built on [chadware2](https://www.unknowncheats.me/forum/counter-strike-2-a/769568-source-chadware2-internal-skin-knife-glove-agent-changer.html), a source-only skin, knife, glove and agent changer, and has since grown into a larger project with its own menu, loader, feature set, signature registry and offline update tooling.

release identity lives in `version.json` (`version`, `build`, `channel`, `cs2_known_builds`). the current tree is the `1.4.0` beta line, build `15`.

the loader and hook hardening measures (phantom winmm proxy staging, private present vtable, encrypted identifiers, fingerprint-gated updates) are documented in detail below.

## screenshots

![skins menu with ak-47 preview](images/menu-skins.png)

![ghost chams on the first-person ak](images/chams-ak.png)

![visuals menu](images/menu-visuals.png)

![ghost chams on knife and arms](images/chams-knife.png)

![local music player](images/music-player.png)

## features

### skins and preview

- weapon paint kits, knives, gloves, agents and keychains.
- wear, seed, stat trak kills, custom name tags and sticker slots with placement controls (very buggy, disabled for now).
- schema-driven econ item handling with loadout integration and hud/killfeed cleanup.
- panorama-based 3d model preview using real game models, driven only by explicit menu selection.
- searchable cosmetic browsers with previews and copy/paste sticker actions.

### visuals

- player boxes, names, health bars and health gradients, with enemy-only filtering and colours.
- chams for enemies, the local player, first-person arms and weapons.
- independent visible/occluded materials and colours; original, textured, glow, ghost, flat, chrome, hologram and pearlescent.
- history chams for backtrack records.
- world and lighting modulation, exposure/brightness, sky, sun and cloud colours.
- native energy burst and spark shower kill effects.
- floating weather particles and rotating stars using the game's particle system.
- chromatic aberration and motion blur, applied before the menu and overlays.

### aim and movement

- legit aim assistance with fov, smoothing, hitbox multiselect, aim-point markers and an activation keybind (always / hold / toggle).
- backtrack inside the server's existing lag-compensation window using native hitbox history. currently not working. see limitations.
- autostrafe with WASD and view-direction modes.
- autobhop. **bunnyhop is still an open issue** and loses momentum on landing in live tests.

### interface and audio

- aimbot, visuals, movement, skins, misc and config tabs.
- config manager, shared themes and a steam-name watermark.
- optional local music player under misc: mp3, flac, m4a, ogg vorbis and wav, folder scanning, metadata/cover art, search, seeking, shuffle and repeat.
- music playback can continue with the menu closed, but never starts automatically at launch.

## how it works

the loader is a staged chain, not a single `LoadLibrary` from the launcher.

1. the launcher writes `proxy\winmm.dll` into `game\bin\win64` and points `evo_payload.cfg` at `evo.dll`.
2. `tier0.dll` statically imports `winmm.dll`. windows resolves it from the game directory first, so the proxy loads during process bootstrap, before in-process hooks or module trust checks exist.
3. the proxy forwards the real winmm exports by ordinal, loads the payload, and reports progress to `%TEMP%\evo_proxy.log`.
4. the payload maps at game start but does nothing until the launcher signals `Local\evo_go_<pid>`.
5. the launcher waits outside the process for the visible game window plus the client, engine and dx11 renderer modules, then signals go. the payload replies with `Local\evo_ready_<pid>` or `Local\evo_failed_<pid>`.
6. init resolves schemas, interfaces and signatures, then installs the render and gameplay hooks. the menu is available with `Delete`; `PageDown` triggers the clean unload path.

the handshake exists because hooking or scanning during source 2 startup races the engine and can crash it. every stage is observable from outside the process through the ready/failed events and the temp logs.

### signatures

signature patterns are declared in `source/patterns.h` and resolve through one central registry, `source/evo/utils/memory/signatures/`. the registry:

- resolves every entry once at init instead of lazy-scanning from feature code.
- splits entries into required core and optional feature groups.
- supports a primary recipe plus fallbacks, byte anchors and pointer fallbacks.
- requires exactly one executable hit for function targets; pointer targets may use a validated first-valid-pointer fallback.
- validates cached addresses instead of trusting them, with per-recipe and global work budgets.
- fails closed: a dead core signature aborts init; a dead optional signature disables only its feature.

`tools/sigmap.json` mirrors the registry's home module and required flag per pattern, and the tools fail if the map drifts from `signatures.cpp`.

## the dumper and update day

`tools/evo_dumper.py` is the offline signature health checker. it never launches the game and needs no debugger.

```powershell
python tools/evo_dumper.py <client.dll> [scenesystem.dll panorama.dll ...]
python tools/evo_dumper.py --strings <client.dll>
```

it parses `source/patterns.h`, reads the executable code range of each supplied dll, scans each pattern in its home module only, and reports `0 / 1 / N` hits as `MISSING`, `OK` or `MULTI`. `--strings` adds a rizin string inventory for manual re-anchoring. supply every home module listed in `tools/sigmap.json`; a pattern whose module is missing is reported `SKIP` and fails the release gate. this mirrors the in-game resolver policy: exactly one hit in executable code is healthy.

`tools/evo_probe.py` prints hex context around pattern hits when narrowing a multi-match or re-anchoring a missing primary:

```powershell
python tools/evo_probe.py <dll> <pattern> [--before 64] [--after 96]
```

when cs2 updates:

1. dump the new dlls offline.
2. triage `MISSING` and `MULTI` entries, then inspect `%TEMP%\evo_sigs.log` after one inject for runtime diagnostics.
3. patch the affected recipes in `patterns.h` / the registry, narrow bytes for multis, or add an anchor for a moved function.
4. verify in game, add the new `<size>.<mtime>` fingerprint to `version.json` -> `cs2_known_builds`, and release.

`tools/check_sigmap.py` checks that `tools/sigmap.json` still matches the authoritative registry. `tools/release.ps1` runs that check before the dumper, so a release cannot silently ship a drifting map.

## loader, hook and anti-detection hardening

evo uses layered user-mode hardening rather than a single loader trick. these measures reduce obvious static and runtime surfaces and keep failures contained. they are not a promise of undetectability and do not bypass server-side or kernel anti-cheat.

### loader chain

- **phantom winmm proxy.** `tier0.dll` statically imports `winmm.dll`, and valve does not ship one in `game\bin\win64`. the launcher stages a proxy there, so the windows loader resolves evo during process bootstrap, before source 2's later in-process module trust checks.
- **complete export fidelity.** the proxy forwards all 181 real winmm exports by ordinal to `System32\winmm.dll`, so game code sees normal winmm behavior instead of a stub.
- **no remote injection.** the launcher never opens the game process, allocates remote memory, writes shellcode or creates a remote thread. it stages the proxy, starts cs2 through steam, observes readiness from outside, and uses named events for the go/ready/failed handshake.
- **early map, delayed action.** the payload maps at startup but does not scan or hook until the launcher confirms the game window and core modules are ready. this avoids source 2 init races and keeps early runtime activity minimal.
- **in-memory module removal.** after the ready/failed handshake, the proxy unlinks itself and the payload from the peb's three loader lists and zeroes the first page of each image's headers. the files remain on disk; only module enumeration and header scans lose the loaded images.
- **hide kill switch.** `EVO_PROXY_NO_HIDE=1` or `hide=0` in `evo_payload.cfg` disables unlink and header wipe for startup-av bisection.
- **manual-map support.** the payload also self-installs its static tls slot for manually mapped images, including threads created after attach. the bundled launcher uses the proxy/`LoadLibrary` path; no manual mapper is shipped.

### hook surface

- **private Present vtable.** Present is hooked by swapping only the loaded game swapchain object's vptr to a private copy of its vtable. there is no global patch to `dxgi!Present`, so the hook is scoped to the game's own COM object.
- **validated targets.** swapchain hooks verify process/window ownership, and inline hooks verify the target is committed executable memory before installing.
- **trampoline restore.** ResizeBuffers and gameplay hooks use MinHook and are disabled or restored on unload; callback guards keep the image alive while a hook is executing.
- **per-build hook bodies.** `EVO_POLY()` emits a compile-time-selected junk sled derived from the build seed in hot hook entries. each link gets different bytes and the same behavior, so byte signatures covering those hook bodies do not carry from one build to the next.

### identifiers, state and release safety

- **compile-time string encryption.** ipc event names, log filenames, window classes and config identifiers are stored encrypted and decrypted into short-lived stack or tls buffers. `CRYPT_W_INTO` is the SEH-safe stack variant used from DllMain and loader-lock paths. menu text and diagnostics remain plaintext on purpose.
- **local-only by design.** evo has no network code, account backend, telemetry or auto-update service. the launcher has no login and talks to no server: it goes straight to the dashboard. configs live under `%USERPROFILE%\.standalone_skinchanger\`, logs under `%TEMP%`. launching cs2 through steam still uses steam.
- **module-identity cache.** resolved signature offsets are cached against a sha-256 of the target module's executable code range and revalidated before use. a copied dll with preserved timestamps cannot inherit another build's offsets.
- **exact-one-hit resolver.** function targets require one validated executable hit; optional targets may use a validated first-valid-pointer fallback. core failures abort init, optional failures disable only their feature.
- **fingerprint gate.** the launcher compares `client.dll` size/mtime against `known_builds.txt`. unknown builds still load, but are flagged as safe mode and the resolver disables anything that no longer validates instead of assuming it is healthy.
- **manifest-checked updates.** releases are staged, hashed and verified before an atomic move. the launcher accepts only `evo.dll`, enforces schema, channel, path and size limits, and verifies the artifact hash again before replacing.

## build

requirements: windows 10/11 x64, visual studio 2026 with the v145 toolset, and the windows 11 sdk (`10.0.26100`). earlier toolsets are untested.

open `Evo.sln`, select `Release | x64`, build. the output directory contains:

- `evo.dll` - the payload
- `evo_launcher.exe` - the gui launcher (keep the `fonts` folder beside it)
- `evo_cmd.exe` - console companion with the same staging and handshake
- `proxy\winmm.dll` - the loader proxy

keep the layout intact: `proxy\winmm.dll` must be a subfolder of the launcher directory, and `evo.dll` must sit beside the launcher/console exe.

## run

start `evo_launcher.exe` (or `evo_cmd.exe` from a terminal). the launcher stages the proxy, starts cs2 through steam if needed, waits for the game to become hookable, signals go and reports ready/failed. it can also sync into an already-running game when the proxy was staged before launch, and can remove the staged hijack.

the bundled launcher is optional. any injector can load `evo.dll`: the payload waits for the launcher go-signal and proceeds on its own after a timeout (240 seconds by default, shortened with `EVO_GO_TIMEOUT_SEC`), so expect a delay with a plain injector. `evo_cmd` signals go right away.

`evo_cmd` is the quiet path:

```powershell
evo_cmd.exe
evo_cmd.exe --verbose
```

normal mode keeps output to the banner, high-level launch status and the compact `[ evo ]` / `[ hooks ]` stream. `--verbose` also tails the detailed init, signature and proxy logs.

the menu opens with `Delete`. `PageDown` starts a clean unload.

## logs and troubleshooting

- `%TEMP%\evo_status.log` - compact `[ evo ]` / `[ hooks ]` status lines, cleared each init. this is what `evo_cmd` follows by default.
- `%TEMP%\evo_init.log` - timestamped detailed init steps.
- `%TEMP%\evo_sigs.log` - signature resolution diagnostics and named failures.
- `%TEMP%\evo_proxy.log` - proxy bootstrap stages.
- `%TEMP%\evo_movement.log` - movement diagnostics, including bhop attempt state.

if init fails, start with `evo_status.log`, then `evo_init.log` and `evo_sigs.log`. the signature log names the failing entry and reason.

## release

`version.json` is the single source of release truth. cut a release with:

```powershell
powershell -ExecutionPolicy Bypass -File tools/release.ps1 -Dlls <client.dll>,<panorama.dll>,... -NewFingerprint <fp> -ConfirmFingerprint
```

the pipeline runs:

1. `check_sigmap.py` - `tools/sigmap.json` matches the registry.
2. `evo_dumper.py --required-only` - required signatures are healthy in their home modules.
3. fingerprint gate - the new fingerprint must match a supplied dll and already exist in `version.json`.
4. `publish.ps1` - stamp `version.h`, build `Release | x64`, hash artifacts, generate `evo-manifest.json` / `SHA256SUMS` / `known_builds.txt`, verify, then move into `publish/evo-<version>/`.

`-ConfirmFingerprint` records that a human completed in-game validation; it is a record, not proof. the tooling enforces the automated checks and stays quiet about what it cannot prove.

install an update by copying `evo.dll` as `evo.dll.new` plus `evo-manifest.json` beside the launcher and restarting it. the launcher verifies the artifact against the manifest hash before the swap. a fresh install also needs the launcher, console exe and `proxy\winmm.dll` in the layout above.

the whole pipeline is offline: local dll bytes in, local metadata out. no game launch, injection, hooking or server is involved.

## current limitations

- bunnyhop is not fixed; live landing momentum still fails the acceptance test.
- backtrack stopped working after a cs2 update. this has been worked on and off for a few months; after a month or two away from injecting, an update landed and the suite still worked, but backtrack had stopped. fix planned, just not yet.
- offline signature checks prove pattern health, not live feature behavior.
- unknown cs2 builds run with degraded features rather than a guarantee that every feature works.

## credits

- chadware for the original skin changer base.
- dear imgui, miniaudio, stb and the terminus font authors.
- mostly vibe coded with opus 5.5, muse spark 1.3 and gpt 6.1 sol, directed by me.
- source only. do not repack or sell it.

## disclaimer

provided as-is for education and research. game hacking violates the game's terms and can result in bans. use at your own risk.
