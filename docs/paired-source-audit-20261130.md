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
