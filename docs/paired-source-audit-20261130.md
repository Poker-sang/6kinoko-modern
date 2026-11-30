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
