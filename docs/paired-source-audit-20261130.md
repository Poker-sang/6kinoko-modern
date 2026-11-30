# DAT offsets, ACT script copying and VM call arguments

Modern source `a68d048170e00497cb1de2716eee49693314813e` and [rebuild `77bc002`](https://github.com/Poker-sang/6kinoko-rebuild/commit/77bc002a48b261c6b19a230c9e00eea9c1751957) include the paired runtime fixes.

- DAT entry lookup passes unsigned offsets to the file service and checks the resulting position. Small fixtures verify the OS cursor on both sides of the 2 GiB boundary.
- ACT text clones use the stored length and stop at an earlier NUL. Writers sample output mode once, so a failed transfer or compilation leaves the live source format intact for a retry. Regression cases compare the original plain wire representation and inspect recompiled bytecode after retry.
- Squirrel reserves VM stack space before transferring thread arguments or expanding argument arrays for `acall` and `pacall`. The source VM regression uses native-width pointers and checks argument order, values and object identity on both Windows architectures.

| Windows build | Directory name under `runtime-builds/` and `build-runs/` | Compiled locally |
| --- | --- | --- |
| x86 Release | `paired-modern-x86-20261130-01` | Full build and 99 contract executables |
| x64 Release | `paired-modern-x64-20261130-01` | Game and the three ACT script, file archive and Squirrel VM contracts |

Each runtime directory contains `kinoko_modern_gpu.exe`, the three original DAT files verified by size and SHA256, fonts and shaders. The matching build trees retain source revisions, build and DAT logs and manifests. The x64 tree also has `contracts-build.log` and `delivery.json`. Gameplay remains pending user validation.

GitHub cancelled both macOS jobs on `macos-14` before runner assignment in the [first run](https://github.com/Poker-sang/6kinoko-modern/actions/runs/46413410797). Commit `54f56f61` updates the runner to `macos-15`. All seven jobs passed in the [subsequent CI run](https://github.com/Poker-sang/6kinoko-modern/actions/runs/46413620103). Windows x86 and x64 each passed all 18 selected contracts. Linux and universal macOS game builds and packaging passed, along with portable compilation on all three systems. The x64 build tree retains the successful log and result JSON, as well as available logs and the runner annotation from the first run.

## Batch 2 — ACT reads, callback ownership and BGM timing

Modern `2b0838c9e947d18f2227391eb31e98061f951c60` and [rebuild `30be2faa`](https://github.com/Poker-sang/6kinoko-rebuild/commit/30be2faa781dc1f63bb6efd709ff37f92bf012b7) include the following fixes.

- ACT script readers publish the path, compiled flag, reusable property schema and payload together. An ordinary file can return success at EOF with fewer bytes than requested. The virtual reader now checks that count. File fixtures cover every truncated prefix and retry the complete input on the same object.
- Explicitly setting `Init`, `Update` or `OnCreate` to `null` releases the previous callback without acquiring an unmatched reference to its environment. The regression repeats the transition from a real closure to null and back, checks the external references and invokes the restored callback on root and child VMs.
- BGM keeps a delayed start pending even when its deadline wraps to zero. Fades use elapsed unsigned milliseconds once started, including when a polling interval crosses the end of an `INT32_MAX`-millisecond fade.

| Windows Release | Directory under both `build-runs/` and `runtime-builds/` | Local compilation |
| --- | --- | --- |
| x86 | `paired-modern-x86-20261130-03` | Game and 100 contract executables |
| x64 | `paired-modern-x64-20261130-03` | Game and the ACT script, ACT callback ownership and audio runtime contracts |

Both runtime directories contain `kinoko_modern_gpu.exe`, fonts, shaders and the three original DAT files verified by size and SHA256. The earlier `-02` builds are retained. Their x64 contract build exposed a dependency on a Win32-only ABI fixture. The delivered build uses a separate native-width callback contract. Local validation comprised compilation and resource verification. Gameplay remains user-owned.

All seven [CI jobs for the delivered source](https://github.com/Poker-sang/6kinoko-modern/actions/runs/46417503436) passed. Windows x86 and x64 each executed and passed all 20 selected contracts, including the ACT file, callback ownership and BGM cases. Linux and universal macOS game builds and packaging passed. The x64 build tree retains the job results and full CI log.

## Batch 3 — collision layers, saves and animation ownership

Game source `8d496f7d0773c3141c0de5dcc8101a153d7ca4a7` includes the same runtime changes as [rebuild `283faf4`](https://github.com/Poker-sang/6kinoko-rebuild/commit/283faf41fad16a161fb4f7c5256c1bf99c5770e4).

- A hidden collision layer now contributes zero new hits to the current move. A hit on the next visible platform can no longer select the hidden platform as the rider's parent. The actor has eight stored scan positions. Additional layers use a fresh scan position and leave the adjacent event cache intact.
- SaveTable and input configuration writes finish and close a sibling temporary file before replacing the destination. The fixture checks old file contents after an abandoned or rejected write, a shorter replacement, and an actual rename failure. It does not simulate a full disk or power loss.
- ACT key cloning reports a failed layout clone to the owning layer or document. Script copies prepare the filename and payload before transferring ownership. PAT animation registration publishes its lookup and continuation links after acquiring ownership. The C API returns a failure status when a texture handle cannot be recorded, so the caller can release that reference.
- A follow-up source review covered ordinary frame advancement, end-of-take and loop behavior, collision support selection and empty map layers. No additional gameplay defect was confirmed on those paths.

The Windows Release builds in `paired-modern-x86-20261130-06` and `paired-modern-x64-20261130-06` retain the game, fonts, shaders and the three DAT files verified by size and SHA256. The x86 build compiled 102 contract executables. The x64 build compiled the five affected contracts for ACT keys, scripts, PAT, collision support and savedata. Local verification covered compilation and staging. Gameplay remains user-owned.

The earlier `-04` build exposed fixture link dependencies. The [Windows jobs for the -05 source](https://github.com/Poker-sang/6kinoko-modern/actions/runs/46421180972) caught the PAT texture reference cleanup crossing a C ABI boundary. The final build uses explicit status returns. Build and CI logs are retained with their respective source revisions.

All seven [CI jobs on the delivered source](https://github.com/Poker-sang/6kinoko-modern/actions/runs/46422761748) passed. Windows x86 and x64 each passed all 23 selected contracts. The Linux and universal macOS builds and packages also passed.

## Batch 4 — event layers, text layout, input and startup

The delivered modern game uses `df2284f90943a0659a34e38404ab101de439d6e0`. The paired rebuild game uses [`9d916739`](https://github.com/Poker-sang/6kinoko-rebuild/commit/9d916739d758ca8d6601dc00f17491c5a7a5c9b4).

- `Actor.GetChipID` still queries every registered event layer. It stores the hit count in the actor only for its eight allocated slots. The collision contract queries the eighth and ninth layers and checks the adjacent bytes. Stage loading and drawing test the native list pointer directly on x64.
- Text layout terminates when a glyph cannot fit on an empty atlas page. An outlined glyph that runs out of room retains zero extent so packing can retry it on the next row or page. Blank glyphs with a nonzero advance keep their spacing. Pending text is scanned once at character boundaries and appended to the displayed string in one operation. The paired review also found negative bearings that needed clipping in rebuild's GDI rasterizer.
- Physical controller polling accepts the 32 button indices present in a controller sample. The input contract exercises indices 31, 32 and 255.
- Both applications return a failure exit code when initialization fails, including a missing boot script. Modern checks the three required DAT indices before opening the window. Rebuild retains its loose-file startup path. VM selection and shutdown now use the same root and wrapper release code, and the Squirrel print callback matches the VM signature.
- Modern records an aborted startup without finalizing a zero-frame recording. A playback desync returns a failed process status, and the failed TAS state survives shutdown. Mailbox and snapshot publication rename the completed temporary file directly. Live and exported recordings share one footer writer.

The source review followed actor allocation and retirement, stage and scene transitions, map queues, the ACT and script bindings, resource and save I/O, input, fonts, texture uploads, audio streaming, window shutdown, and modern replay, TAS, mod loading and packaging. The stock stage and world-map transitions clear borrowed map render entries before the next draw. No additional ordinary-path defect was confirmed there.

Windows x86 compiled the game and 103 contract executables in `paired-modern-x86-20261130-08`. Windows x64 compiled the game and six affected contracts in `paired-modern-x64-20261130-08`. Both runtime directories contain fonts, shaders and all three DAT files verified by SHA256. The first modern builds (`-07`) exposed a missing declaration in the new atlas fixture. Their logs and binaries are retained. The local work covered compilation and staging. Gameplay remains user-owned.

The modern CI run passed all seven jobs. Windows x86 and x64 each passed all 25 selected compatibility tests. The Linux and universal macOS game builds and packages passed, as did all three portable builds. GitHub cancelled the first standalone macOS job before runner assignment due to hosted runner capacity. Retrying that job on the same commit succeeded. Both attempts' logs and the runner annotation are saved in the x64 build tree. [Modern CI](https://github.com/Poker-sang/6kinoko-modern/actions/runs/46434883204)

Rebuild passed all 54 selected Windows x86 tests. The source snapshot and migration preflight also succeeded. [Rebuild Windows CI](https://github.com/Poker-sang/6kinoko-rebuild/actions/runs/46434528028)

## Content and runtime audit

Modern source `e0eb7c7bc05ce14907875ec6198f0119b7e86ace` and rebuild source `fb24141192607d23533ba808d024d2d59eb17bfe` contain the shared fixes below.

- Calling `ResetPriority` from an actor's `Init` callback sets its initial priority. The creation path then inserts the actor once. Previously the callback and creation could each insert a node, causing a double update and leaving a stale node after release. Already registered actors still move in the priority tree. The callback adapter now releases its owned Squirrel argument during native C++ exception unwinding.
- Empty event layers use `INT_MIN` as the maximum chip dimension in stock data. Point queries clamp that sentinel to zero before computing the search rectangle. The original stage script registers two such layers named `vector`, and the player script queries them. The contract verifies that an empty layer clears the previous hit ID and count.
- Each music stream now allocates 262,160 fewer bytes. The removed allocation held an unused scratch region and a sentinel. The actual PCM output buffer retains its bounds checks. A full-track decoding helper with no callers was also removed.
- Modern loads the staged font and shaders from the same executable directory as its DAT files. SDL opens the UTF-8 path on Windows, including installation directories outside the process ANSI code page. The game, preview and input configuration follow the same macOS bundle rule. The binding parser accepts a UTF-8 BOM, and the x64 compiler diagnostic prints line and column values at the VM integer width.

The stock resource review covered all 225 ACT files, 10 PAT files (2,710 frames), 1,225 CV2 images, 100 CV3 effects, 32 Ogg tracks and 25 loop markers. A check of all 175 compiled script resources found seven functions that reference map release. Each clears actor and render-layer state before release. Follow-up source review of stage transitions, actor pool reuse, callback ownership and map query accumulation found no further confirmed major issue on the reviewed paths. Loose WAV files, paletted and RLE images had source-only coverage.

Windows x86 compiled the game and 103 contract executables in `paired-modern-x86-20261130-09`. Windows x64 compiled the game plus the runtime services, callback status, audio, input actions and collision support contracts in `paired-modern-x64-20261130-09`. The corresponding runtime directories contain the three verified original DAT files, font, license and shaders. Local verification comprised compilation and asset checks. Gameplay remains user-owned.

All seven modern CI jobs passed. Windows x64 executed 26 focused tests. Win32 executed the same 26 plus the actor layout contract. The Linux and universal macOS game packages and all three portable builds passed. Rebuild passed its three workflows, including 54 Windows tests. [Modern CI](https://github.com/Poker-sang/6kinoko-modern/actions/runs/46441757547) · [Rebuild Windows CI](https://github.com/Poker-sang/6kinoko-rebuild/actions/runs/46441434136)

## Squirrel argument handling in the game host

Modern `fe04a5d0` restores the vendored Squirrel source and its README to the pre-audit revision. The complete `third_party` tree matches `29789723`. The game host installs the stack-reserving callbacks for `acall`, `pacall` and thread `call` when it opens the root VM. Child threads share these methods. Each array-call regression starts a fresh 64-slot VM so both delegates must independently handle the 96-argument case.

The Windows builds in `paired-modern-x86-20261130-10` and `paired-modern-x64-20261130-10` include the game and its staged resources. The three DAT files beside each executable passed size and SHA256 verification. The x86 build compiled all 103 contract executables. The x64 build also compiled the affected Squirrel contract. Local verification covered compilation and DAT staging. Gameplay remains user-owned.

All seven modern CI jobs passed. The Squirrel regression passed on both Windows architectures among 27 x86 and 26 x64 tests. Rebuild source `9ae02b4d` passed all 54 Windows tests and both additional workflows. [Modern CI](https://github.com/Poker-sang/6kinoko-modern/actions/runs/46446488008) · [Rebuild Windows CI](https://github.com/Poker-sang/6kinoko-rebuild/actions/runs/46446515444)
