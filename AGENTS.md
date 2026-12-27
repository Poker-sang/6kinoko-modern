# Project instructions

Modern is a source-based project. Diagnose and fix engine/content behavior from
C++ and Squirrel source and existing resource contracts. Do not invoke native
reverse-engineering skills, IDA or x32dbg/x64dbg for modern work.
Keep the three original DAT archives beside the executable for delivery.

不要直接读取git更改，内容太多，有必要时截取少量读取或定向读取。
每次有大量或重要修改告一段落后提交备份。
C:\WorkSpace下的其他项目是以前的失败尝试，参考意义不大。

我随时可能给你提供一些6kinoko运行的主观线索，你可以作为参考去寻找bug，但不要为了迎合我的提示故意去写某些原版不存在的逻辑，而是恢复原版加载逻辑，让其自然而然呈现原版的行为。遇到的函数有必要（迁移后可读性更好，更好维护的话）可以继续迁移到c++

## 当前构建与运行流程

目录约定：

- `build-runs\<build-tree>\` 只存放 CMake 构建树。
- `runtime-builds\<run-dir>\` 只存放生成的 EXE 及其运行文件；不要再套配置名目录。
- 不要在仓库根目录新建构建树；需要新变体时放入 `build-runs\<build-tree>\`。
- 以下命令中的 `<...>` 都替换为本次实际名称或路径，不代表固定目录名。

### 本地增量构建

先提交源码。以下规则取代 README 和旧交接中要求每次新建目录、保留全部本地产物的约定。

- 同一工具链、架构和配置复用一对固定目录，例如 `build-runs\agent-win32-release` 和 `runtime-builds\agent-win32-release`。不同线程不得并发写入同一目录。
- 首次配置时按下文设置 CMake 参数，将 `KINOKO_RUNTIME_DIR` 指向对应的运行目录。之后用 `cmake --build <构建目录> --config Release` 增量编译。
- 不按步骤、提交或日期另存构建树、EXE、DAT 或日志。记录提交号、配置和验证结论，失败时只摘录排错所需的信息。
- 只保留最新需要交付的版本和用户指定的版本。隔离验证结束后只清理本次自己创建的临时副本，不动历史目录、用户存档或其他线程的文件。

### 交付可运行版本

仅在需要交付时使用以下 Win32 脚本或 x64 的 `tools/build_x64_probe.ps1`。这些脚本拒绝覆盖已有目录，因此交付时才需要新名称。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\build_staged.ps1 `
  -Name <交付名称> -SourceDir <原版资源目录> `
  -Generator "Visual Studio 17 2022"
```

脚本配置 Win32 Release 无日志版，构建全部目标并复制校验三个 DAT；不执行游戏或测试。
当前宿主使用 C++17；不得沿用旧 C 变体的 `/TC` 强制编译标志。
需要手工配置时，以顶层 `CMakeLists.txt` 为准，明确设置
`KINOKO_REFERENCE_DIR`、`KINOKO_RUNTIME_DIR` 和 `KINOKO_RETDEC_DISABLE_TRACE=ON`。
构建目录与运行目录分开。CTest 的执行由用户负责。

顶层 CMake 可选诊断/实验开关：

- `-DKINOKO_RETDEC_DISABLE_TRACE=ON`：关闭 RetDec trace 文件。
- `-DKINOKO_RETDEC_TRACE_FILTER=ON`：只保留筛选后的诊断 trace。
- `-DKINOKO_RETDEC_DIAGNOSTIC_NO_BGM_SERVICE=ON`：诊断时停用 BGM 环形缓冲服务。
- `-DKINOKO_RETDEC_DIAGNOSTIC_NO_BGM_WRITE=ON`：诊断时跳过 BGM 写入。
- `-DKINOKO_RETDEC_MAP_FILE=<path>`：输出链接 map 文件。
当前默认链接仓库内 `third_party\squirrel-2.2.2` 的源码 VM；
`KINOKO_ENABLE_SQUIRREL_CPP_VM` 已不是顶层选项，不再用于选择运行模式。

手工交付可运行版本时，必须把原版的三个 DAT 复制到 EXE 同目录。日常编译无需重复复制。

```powershell
$Executable = "runtime-builds\<run-dir>\<executable>.exe"
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\stage_dat.ps1 `
  -Executable $Executable `
  -SourceDir "<reference-dir>"
```

`stage_dat.ps1` 只复制 `6kinoko_a.dat`、`6kinoko_b.dat`、
`6kinoko_c.dat`，并校验大小和 SHA256；不复制 `index.dat`。

运行时使用：

```powershell
$Executable = "runtime-builds\<run-dir>\<executable>.exe"
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\run_staged.ps1 `
  -Executable $Executable `
  -Wait
```

`run_staged.ps1` 只检查三个 DAT 已经位于 EXE 同目录，然后直接启动传入的
EXE。不得把参考目录作为 `WorkingDirectory`，也不得依赖 `-SourceDir`、
`-RunsRoot`、`-RunName` 或另一个 staging EXE；资源必须由 EXE 从自身目录加载。
普通运行不要使用 `--data-dir` 或 `KINOKO_DATA_DIR` 绕过这个规则。

## 反编译 Squirrel 经验

- RetDec 生成的 C 函数若出现“未初始化局部变量通过固定偏移访问”（例如
  `v1 + 24`、`v1 + 28`），优先判定为原始 `__thiscall` 的 ECX 接收者丢失；必须从
  已恢复源码和调用点确认显式 `this`，不能依赖偶然的栈布局。
- Squirrel 的复合算术指令要按 VM 字节码格式解码操作数。`COMPARITH` 中高 16
  位是左值/接收者索引，`arg2` 是键索引，低 16 位是增量索引；不要按 RetDec
  临时变量名称猜测。
- 关闭诊断时只在输出端静默日志并停用截图；不要把整个 VM 的 trace 调用编译掉，
  否则会改变栈形状和时序，掩盖或暴露与诊断无关的生命周期错误。
- 后续默认只构建和测试无日志版，不再要求诊断版与无日志版双测（2026-09-20 用户更新）。
  确认 DAT 仍从 EXE 自身目录加载、窗口响应且第二阶段画面存在。
- 每次游戏运行验证限于：进入第一关、尝试跳跃、看到怪物后退出。达到这三个
  条件就结束本次验证，不继续延长游玩或重复排查迁移前已有的崩溃。
- 每批测试前先提交当时代码，并记录测试结果对应的 commit。

## 用户更新：测试交接（2026-09-20）

- 用户明确要求后续测试由其执行；继续修改、构建和提交，不再自行运行游戏或本地自动测试。
- 交付无日志版时复制并校验三个 DAT，告知版本和 EXE 路径即可，不要求用户立即测试。
- 保留新增回归测试源码供后续使用，但区分“已编译”和“已执行通过”。
- r59、r60、r66 已由用户确认正常；不得将用户验证记成代理亲自完成的冒烟测试。

## 用户更新：迁移优先级（2026-09-21）

- R125 已由用户确认正常，仍不得记为代理运行验证。
- 后续优先整理 `function_xxx` 地址名称、固定偏移、固定跳转和裸指针等反编译遗留；以原版证据恢复具名接口、字段布局和所有权，而非只改函数名。
- 此处“裸指针”特指硬编码数值地址再转为指针，不是禁止 `T*` 指针类型。合理的普通指针、借用指针和真实虚调用可以保留，不应为消除 `*` 而引入包装。
- 已确认是真实指针的参数、返回值和字段应直接使用合适的指针类型，不必继续用 `int32_t` 表示。与未迁移整数槽、原始二进制布局或诊断接口交接时才在明确边界转换，不能仅因接口是 C ABI 就保留整数指针。

## 用户更新：每批推送（2026-09-22）

- 历史批次基于 PR #9 分支推进；当前分支状态以最新交接为准。每个完整批次完成修改、提交和构建后，将源码及交接记录提交推送到对应 PR 分支，无需再次询问。交付可运行版本时还需校验 DAT。
- 推送不代表合并 PR；不把本地构建成功记作游戏运行或测试执行通过。

## 当前合并状态（PR #13 收尾）

- PR #13 已合并至 `master`，合并提交 `76443ccbcb15b93112fcb677f57b1c00c3615ac8`。
- 用户已确认 `internal-types-59` 运行正常；记为用户反馈，不记为代理运行或 65 个 contract 执行通过。
- 内部类型整理范围与保留项见 `docs/internal-types-20260926/README.md`。旧批次待办不自动代表当前缺口，不重复开启已经完成的 ACT 整体整理。
- 平台后端和 x64 迁移属于后续范围。当前文档收尾已获用户授权直接推送主分支。

## 用户更新：工作流修复（2026-09-26）

- 本批允许代理在本地执行自动测试以修复工作流，游戏游玩仍由用户验证。
- 主 README 位于 .github/README.md，以英文为主；.github/README.zh-CN.md 保持相同章节、事实和命令。


## Modern fork (2026-09-27)

This repository is 6kinoko-modern, branched from rebuild af5dd9a. Push only to
Poker-sang/6kinoko-modern, never to rebuild. Modernization deliberately replaces
platform implementations and compatible dependencies; preserve gameplay/data contracts.
SDL portable modules build with KINOKO_PLATFORM_ONLY=ON. The complete game builds for Windows x86 and experimental Windows x64.
The x64 runtime is unvalidated; remaining Windows services still limit other platforms.
Commit before builds. Stage three DAT beside the EXE for delivery.
Do not run the game or local tests; compile contracts and label unexecuted results.
See docs/modern-platform/README.md and dependencies.json.

## Modern default renderer (2026-09-27)

The staged build produces kinoko_modern_gpu.exe and compiles all active contracts.
The old comparison target and -LegacyComparison/-ModernOnly switches are removed.
COM fixture evidence lives in docs/legacy-render-contracts and is not built.
SDL's D3D9 backend/loader are disabled; local vendor changes are documented in
third_party/SDL3-3.4.16/KINOKO_PATCHES.md. Preserve these when updating SDL.

## User update: obsolete 32-bit logic (2026-09-28)

Remove unused 32-bit-only adapters/logic when migrating their callers; retaining
obsolete code for comparison is not required. Preserve original DAT/save wire
widths and active Win32 support. User confirmed modern-x64-savedata-01 works;
record this as user feedback, not agent-executed tests.

## User update: portable APIs first (2026-09-29)

Prefer SDL3 or the standard C++ library for platform services. Check their APIs
before introducing per-platform implementations. Keep OS-specific adapters only
where a concrete compatibility requirement cannot be met by shared APIs, and
document the reason. Continue committing each batch before builds and pushing
source plus delivery records to the modern repository.

## Full native build checkpoint (2026-09-29)

Full Windows x86/x64, Linux x86_64 and universal macOS builds now succeed.
See docs/modern-platform/full-native-game.md for source/CI/package evidence.
Native gameplay is not validated. Keep the user-run testing policy. Preserve
fonts/ and shaders/ alongside the executable and three DAT; CI packages exclude
proprietary DAT. Retain dynamic text for future localization (do not delete it
because most current UI uses image assets). Ordinary services remain SDL/C++.

## User update: macOS accepted and WSL execution authorized (2026-09-29)

User confirmed modern-macos-render-02 works on Apple Silicon. Record this as
user validation, not agent gameplay. User explicitly authorized configuring
local WSL2 and running the Linux version there; this overrides the prior
no-agent-execution policy for this WSL validation task.
Do not automatically reboot Windows. Current setup
was rebooted and Ubuntu imported successfully; see
docs/modern-platform/wsl-validation-02.md for current state. Linux game startup
and main-menu rendering were observed by the agent through WSLg, using CPU
Vulkan (llvmpipe), not hardware acceleration. Linux/macOS missing star and
stomp-score effects remain user-reported issues; same-source Windows x64 is
user-confirmed unaffected. Do not equate startup with gameplay validation.

## User update: cross-platform closeout (2026-09-29)

User confirmed all three missing-effect symptoms fixed after the WSL run of
067fc414. Record this as user feedback for that Linux build, not a new macOS
validation. User accepted the full closeout plan: focused automated numeric,
save/resource compatibility regressions, transfer-contract investigation,
same-source packages and normal/diagnostic launchers. Focused non-gameplay
contracts may run in CI and WSL. Gameplay remains user-owned. Preserve test
fixtures. Do not touch docs/font-resource-investigation (unrelated local work).

## User update: Windows validation focus (2026-09-29)

User requested Windows-only testing because validating other platforms is
tedious. Deliver Windows builds for user gameplay checks; do not request Linux
or macOS manual tests. Retain cross-platform automated compilation for portability.
Keep previously completed cross-platform results as evidence, not new user validation.

## User update: fast seek optimization scope (2026-10-01)

Preserve ordinary gameplay and normal replay behavior when optimizing TAS seeking.
Prefer gating seek-specific work behind fast_seeking(). User authorized background
Windows replay benchmarks using isolated save/session directories. Compare real
recording outputs and target images and report measured
benefit. Avoid large changes for small gains; prioritize measured bottlenecks and
defer full VM snapshots unless separately requested.
