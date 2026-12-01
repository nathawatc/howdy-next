# System Invariants and Feature Map

The registry of system invariants, upstream constraints, and the features that cross module
boundaries. `native-howdy-invariant-registry` (`cmake/invariant_registry.cmake`) checks it on every
test run:

- Every cited CTest exists, every `clang-tidy:` check is enabled, and every `configure:` function is
  defined.
- An `enforced` row cites at least one existing test or clang-tidy check.
- Every `INV-` or `UPS-` tag in code, CMake, or `tests/cmake/lint_suppressions.txt` is a row here.
- Every module on disk is listed under Modules, owns a row or sits on a feature path, and every
  Tier 2 module owns at least one `enforced` invariant.

Code cites a row by its ID in a comment, for example `(UPS-001)`. When an agent or reviewer is
corrected, add a check, a type, or a dependency rule first; add a row with status `judgement` only
when none of those can express the rule.

Cells cite items in backticks: a CTest name, `clang-tidy:<check>`, `configure:<CMake function>`,
or `type:<C++ type>`.

## Modules

Modules are the directories under `src/` plus the `bin/` and `tools/` entrypoint trees. Until each
gets its own `howdy_add_module()` target, a module directory may still hold several targets, and
the transitional include roots let any module include another's headers. Tier 2 modules are
reviewed through their artifacts (goldens, state, fault matrices).

| Module              | Tier | Paths                     |
| ------------------- | ---- | ------------------------- |
| app                 | 1    | `src/app`                 |
| base                | 1    | `src/base`                |
| auth_helper         | 2    | `src/auth_helper`         |
| bin                 | 2    | `bin`                     |
| cli                 | 1    | `src/cli`                 |
| command_catalog     | 1    | `src/command_catalog`     |
| compare             | 2    | `src/compare`             |
| compare_privileges  | 2    | `src/compare_privileges`  |
| compare_sandbox     | 2    | `src/compare_sandbox`     |
| config              | 2    | `src/config`              |
| config_defaults     | 1    | `src/config_defaults`     |
| config_file         | 2    | `src/config_file`         |
| config_schema       | 1    | `src/config_schema`       |
| docs                | 1    | `src/docs`                |
| install_paths       | 2    | `src/install_paths`       |
| model_assets        | 2    | `src/model_assets`        |
| pam                 | 2    | `src/pam`                 |
| pam_catalog         | 1    | `src/pam_catalog`         |
| protocol            | 2    | `src/protocol`            |
| runtime_descriptors | 2    | `src/runtime_descriptors` |
| runtime_paths       | 2    | `src/runtime_paths`       |
| storage             | 1    | `src/storage`             |
| storage_readiness   | 2    | `src/storage_readiness`   |
| support             | 2    | `src/support`             |
| tools               | 1    | `tools`                   |
| version             | 1    | `src/version`             |
| vision              | 1    | `src/vision`              |

## Invariants

| ID | Invariant | Owner | Tier | Enforced by | Status |
| --- | --- | --- | --- | --- | --- |
| INV-GOLDEN-001 | Linked libraries, exports, the seccomp filter, the install tree, and the test inventory change only through a committed golden diff | repository | 2 | `native-howdy-golden-check`, `native-howdy-needed-libraries`, `pam-module-exports`, `native-compare-seccomp-allowlist`, `native-howdy-install-tree`, `native-howdy-ctest-inventory` | enforced |
| INV-LINK-CLOSURE-001 | A checked link closure is provable at configure time: no conditional link items | repository | 2 | `configure:howdy_link_closure`, `native-howdy-link-closure` | enforced |
| INV-LINT-001 | Every clang-tidy suppression names the checks it silences, without globs | repository | 1 | `native-howdy-module-boundaries` | enforced |
| INV-LINT-002 | Production suppressions match a module or PAM ABI allowlist entry with its constraint tag | repository | 2 | `native-howdy-module-boundaries` | enforced |
| INV-LINT-003 | Production code never silences or retunes compiler diagnostics with pragmas | repository | 2 | `native-howdy-module-boundaries` | enforced |
| INV-LINT-004 | Test-tree suppressions per directory only ratchet down | repository | 2 | `native-howdy-module-boundaries` | enforced |
| INV-LINT-005 | Every `.clang-tidy` change is recorded in `tests/cmake/lint_config.lock` | repository | 2 | `native-howdy-module-boundaries` | enforced |
| INV-BUILD-001 | Partial aggregate initialization is intended: `-Wmissing-field-initializers` is off project-wide and clang-tidy checks member state instead | repository | 2 | `clang-tidy:cppcoreguidelines-pro-type-member-init` | judgement |
| INV-BUILD-002 | Warnings, clang-tidy, and compile_commands coverage are never switched off per target, file, or flag | repository | 2 | `native-howdy-module-boundaries` | enforced |
| INV-TIDY-001 | Each translation unit is linted in its one owning target; targets that rebuild those sources in another configuration stay out of compile_commands.json | repository | 2 | `native-tidy-incremental` | judgement |
| INV-DECL-001 | Production code declares no C linkage, inline assembly, weak symbols, or include_next outside allowlisted sites | repository | 2 | `native-howdy-module-boundaries` | enforced |
| INV-CMT-001 | Deferred-work markers do not land in production or build code | repository | 1 | `native-howdy-module-boundaries` | enforced |
| INV-CMT-002 | Workaround and limitation comments carry a registered tag, and every tag in code is registered | repository | 1 | `native-howdy-module-boundaries`, `native-howdy-invariant-registry` | enforced |
| INV-REG-001 | This registry is consistent with the tests, checks, and modules it cites | repository | 2 | `native-howdy-invariant-registry` | enforced |
| INV-TEST-001 | Installed binaries and converted production modules never link a `*_testing` seam | repository | 2 | `configure:howdy_check_forbidden_closure`, `pam-module-needed-libraries` | enforced |
| INV-MOD-001 | Module include roots expose public interfaces and each direct peer include has a direct dependency. Private headers and test seams stay with their owner | repository | 2 | `configure:howdy_finalize_modules`, `native-howdy-module-boundaries`, `native-howdy-module-boundaries-rules` | enforced |
| INV-MOD-002 | Each `src/` folder is one module target made by `howdy_add_module`, and the module graph is acyclic | repository | 2 | `configure:howdy_finalize_modules`, `native-howdy-module-rules` | enforced |
| INV-MOD-003 | Pure and interface modules (base, command_catalog, pam_catalog, version, install_paths) link only pure and interface modules and are OS-free | repository | 2 | `configure:howdy_finalize_modules`, `native-howdy-module-rules` | enforced |
| INV-MOD-004 | Vision and cli own the OpenCV dependency. Compare reaches it through vision | repository | 2 | `configure:howdy_finalize_modules`, `native-howdy-module-rules`, `native-howdy-needed-libraries` | enforced |
| INV-MOD-005 | Direct POSIX and Linux operations belong to support, protocol, PAM, or the compare sandbox and privileges modules | repository | 2 | `native-howdy-module-boundaries`, `native-howdy-module-boundaries-rules`, `lint:portability-restrict-system-includes`, `lint:bugprone-unsafe-functions` | enforced |
| INV-MOD-006 | Public security targets in config, storage, vision, compare, model assets, and runtime descriptors are typed capabilities | repository | 2 | `native-howdy-module-boundaries`, `native-howdy-module-boundaries-rules` | enforced |
| INV-VERIFY-001 | `cmake -P cmake/verify.cmake` runs every gate a change's review tier requires, and names the opt-in gates (privileged e2e, containers) it still needs | repository | 2 | `native-howdy-verify` | enforced |
| INV-INSTALL-001 | Staged installs check path components with IS_SYMLINK before acting on them; CMake has no O_NOFOLLOW, so staging trees must not be writable by untrusted users | repository | 2 | `native-howdy-install-config` | judgement |
| INV-PATHS-001 | Configured install locations reach code only through `install_paths/install_paths.hpp`, from linking `howdy_install_paths`; no target gets a generated header directory implicitly | install_paths | 2 | `native-runtime-paths`, `native-howdy-docs`, `pam-compare-process-runtime` | enforced |
| INV-APP-001 | app and cli never depend on each other: the command contract (`CommandInvocation`, `CommandMains`) lives in command_catalog, and only `bin/howdy` composes app's dispatcher with cli's `ProductionCommandMains()` | app | 1 | `configure:howdy_check_forbidden_closure`, `native-howdy-production-bindings`, `native-howdy-dispatch` | enforced |
| INV-CLI-001 | The CLI never links the compare process's libraries; what both report (the darkness report) lives in vision | cli | 1 | `configure:howdy_check_forbidden_closure`, `native-add-cli`, `native-compare-entrypoint-success` | enforced |
| INV-DOCS-001 | The pure docs reference library renders the catalogs. Documentation targets and pam_catalog keep PAM libraries out of their link closures | docs | 1 | `configure:howdy_finalize_modules`, `configure:howdy_check_forbidden_closure`, `native-man-reference`, `native-howdy-docs` | enforced |
| INV-PAM-ISO-001 | `pam_howdy` never links vision, OpenCV, the model store writers or codec, yyjson, the CLI, libcurl, OpenSSL, compare, or model assets | pam | 2 | `configure:howdy_check_forbidden_closure`, `pam-module-needed-libraries`, `pam-module-imports`, `native-howdy-link-closure` | enforced |
| INV-PAM-ABI | The six `pam_sm_*` entry points keep Linux-PAM's fixed signatures and are the module's only exports | pam | 2 | `pam-module-exports`, `pam-abi-entrypoints` | enforced |
| INV-PAM-CFG-001 | PAM loads the config only from its configured explicit path: config_defaults and runtime_paths (environment override resolution) are outside `pam_howdy`'s closure, and the config_defaults header refuses to compile under `HOWDY_RUNTIME_CONFIG_EXPLICIT_PATH_ONLY` | pam | 2 | `configure:howdy_check_forbidden_closure`, `native-pam-explicit-config-guard`, `pam-module-needed-libraries` | enforced |
| INV-PAM-THREAD-001 | PAM API wrappers verify the caller thread token before touching the PAM handle | pam | 2 | `pam-conversation`, `pam-prompt-coordinator`, `pam-prompt-coordinator-runtime` | enforced |
| INV-PAM-FLOW-001 | Username, runtime config, eligibility and conversation are checked before compare starts | pam | 2 | `pam-auth-flow-helpers`, `pam-auth-flow-diagram`, `native-howdy-state-coverage` | enforced |
| INV-PAM-CHILD-001 | Children are signalled and reaped through a spawn-time pidfd; ECHILD or ESRCH marks a child reaped elsewhere, and it is never touched again | pam | 2 | `pam-child-spawn`, `pam-process-wait`, `pam-compare-process-runtime`, `pam-child-lifecycle-diagram` | enforced |
| INV-SSH-WONTFIX | `abort_if_ssh` reads caller-controlled environment markers; it is a convenience, not a security boundary, and its bypass is a settled contract | pam | 2 | `pam-session-probe` | judgement |
| INV-CMP-ORDER-001 | Compare hardens in order: tracing off, sandbox limits, privilege drop, seccomp, then engine and threads | compare | 2 | `native-compare-hardening-diagram`, `native-compare-entrypoint-success`, `native-compare-processing`, `native-compare-sandbox`, `native-compare-privileges` | enforced |
| INV-CMP-SANDBOX-001 | Tracer inspection and all sandbox limits must succeed before the corresponding proof is issued | compare_sandbox | 2 | `native-compare-sandbox` | enforced |
| INV-CMP-SECCOMP-001 | The compare seccomp filter changes only through its reviewed golden listing | compare_privileges | 2 | `native-compare-seccomp-allowlist`, `native-compare-sandbox-unsupported-arch` | enforced |
| INV-AUTH-001 | The setuid helper validates the username and descriptor 3 before issuing the request required to open files | auth_helper | 2 | `native-auth-helper-request-diagram`, `native-auth-helper`, `native-auth-helper-open-guard` | enforced |
| INV-PROTO-001 | Cross-process wire formats go through the shared codec and reject any deviation | protocol | 2 | `native-runtime-descriptor-message`, `native-runtime-descriptor-message-fuzz-replay` | enforced |
| INV-PROTO-002 | The helper validates and pins an AF_UNIX SOCK_SEQPACKET socket before opening any runtime file | protocol | 2 | `native-helper-channel`, `native-auth-helper-open-guard` | enforced |
| INV-PATHS-002 | Runtime path overrides are read only with matching real and effective IDs and an environment accepted by secure_getenv | runtime_paths | 2 | `native-runtime-paths`, `native-pam-explicit-config-guard` | enforced |
| INV-SCHEMA-001 | Option metadata, packaged defaults, and runtime config values share one pure module whose only dependency is base | config_schema | 1 | `configure:howdy_finalize_modules`, `native-config-schema`, `native-config-template` | enforced |
| INV-MODEL-001 | Model inference uses the exact bytes whose size and SHA-256 match the pinned YuNet and SFace manifest | model_assets | 2 | `native-model-file`, `native-model-provenance` | enforced |
| INV-SUP-001 | Path security parses and normalizes once at the `file_security` boundary; every entry point rejects the shared malformed-path matrix | support | 2 | `native-file-security` | enforced |
| INV-CAP-001 | A capture device setting is parsed once for spelling (`CaptureDevicePathSyntax`: none, `/dev/video*`, one `/dev/v4l/by-{path,id}` entry, no NUL, no normalization) and verified once against the filesystem (`VerifyCaptureDevice`); config_schema and docs see only the syntax | base | 1 | `native-capture-device-path-syntax`, `native-capture-device-path`, `native-config-reader` | enforced |
| INV-SUP-002 | Staged files commit through fsync and atomic rename; a failed post-rename sync is reported as possibly committed | support | 2 | `native-atomic-files`, `native-atomic-files-fallback`, `native-howdy-state-diagrams` | enforced |
| INV-SUP-003 | Each operation in support's syscall table has a fault case. Atomic commit tests reach all declared transitions and check the resulting file contents and cleanup | support | 2 | `native-howdy-fault-matrix` | enforced |
| INV-SUP-004 | A validated directory pins the walked directory. Files and locks are checked through their descriptors, and staged installs use directory-relative operations | support | 2 | `native-support-secure-open` | enforced |
| INV-SUP-005 | Privilege proofs require non-root real, effective, and saved IDs with no retained permitted capabilities. A failed effective-identity restoration prevents further work | support | 2 | `native-support-identity` | enforced |
| INV-CAP-TOCTOU | OpenCV opens a verified capture device by path, so a device entry can change after verification | support | 2 | `native-capture-device-path` | judgement |
| INV-CFG-001 | Config reads and writes check ownership and mode, and fail closed on any violation | config | 2 | `native-config-utils`, `native-runtime-config-load` | enforced |
| INV-CFG-EDITOR-001 | Config editor exec requires a proven non-root identity. The root parent can install the edited file after the editor exits | cli | 2 | `native-config-cli`, `native-support-identity`, `native-howdy-fault-matrix` | enforced |
| INV-CFG-002 | Every config reader (runtime loader, CLI editor, the helper's and root PAM's descriptor opener) opens through `OpenSecureConfigForRead`: O_NOFOLLOW open, checks through the descriptor, bounded reopen after a replace detected during descriptor verification. Reach the open hook by linking `howdy_config_file_testing` | config_file | 2 | `native-config-entry-points`, `native-auth-helper`, `native-runtime-config-load`, `native-runtime-file-capabilities` | enforced |
| INV-CFG-WRITE-001 | Config replacement stages only after policy and stale-content checks pass, attempts to remove staging files after pre-rename failures, and reports a possibly committed write when directory sync fails | config | 2 | `native-config-utils`, `native-config-fault-matrix`, `native-config-write-state-diagram` | enforced |
| INV-RUNTIME-OPEN-001 | The helper and root PAM share one runtime opener. A failed config open prevents the model open, and a missing or invalid model is reported separately from a usable config | runtime_descriptors | 2 | `native-auth-helper`, `native-config-entry-points`, `pam-runtime-session` | enforced |
| INV-STO-001 | Model store transactions preserve lock ordering, staged commits, and recovery outcomes. The fault matrices exercise every rollback and fail-closed transition | storage | 2 | `native-user-models`, `native-storage-fault-matrix`, `native-storage-transaction-state-diagram`, `native-howdy-state-coverage` | enforced |
| INV-STO-002 | Model store fault hooks exist only in stores built by `MakeUserModelStoreWithFaults` (`howdy_storage_testing`); the public `UserModelLocation` carries none, and the runtime descriptor opener uses `OpenUserModelDescriptor` | storage | 2 | `configure:howdy_check_forbidden_closure`, `native-user-models`, `native-auth-helper` | enforced |
| INV-STO-003 | The readiness module checks the model directory tree and leaf by path, then verifies the actual opened descriptor; the runtime opener shares that path check with the store and pulls no store or codec into PAM | storage_readiness | 2 | `configure:howdy_check_forbidden_closure`, `native-runtime-file-capabilities`, `native-user-models` | enforced |
| INV-RUNTIME-FD-001 | Verified config and model capabilities adopt owned close-on-exec, read-only regular files with the required owner, one link, and no group or other write permission. Models must be nonempty | config_file | 2 | `native-runtime-file-capabilities`, `type:VerifiedConfigFd`, `type:VerifiedModelFd` | enforced |
| INV-VISION-PATH-001 | Callers resolve model paths and verify the manifest before passing a `VerifiedModelAssetSet` to FaceModel | vision | 1 | `configure:howdy_check_forbidden_closure`, `native-face-model` | enforced |
| INV-BIN-001 | The installed binaries' linked libraries change only through reviewed goldens | bin | 2 | `native-howdy-needed-libraries`, `native-howdy-compare-needed-libraries`, `native-howdy-auth-helper-needed-libraries` | enforced |
| UPS-001 | OpenCV 5.0.0 through 5.1.0 log a false-positive DNN target warning; Howdy filters exactly that record | vision | 1 | `native-face-model` | enforced |
| UPS-002 | glibc's `<sys/pidfd.h>` lacks include and C++ linkage guards, so one translation unit includes it inside `extern "C"` | pam | 2 | `pam-child-spawn` | judgement |
| UPS-003 | Kernel UAPI ioctl macros resolve through sub-headers misc-include-cleaner ignores, so `seccomp.cpp` keeps two suppressed includes | compare_privileges | 2 | `native-compare-seccomp` | judgement |
| UPS-004 | GCC's UBSan null-pointer checks make comparing a constexpr array element's address with `nullptr` non-constant, so the asan preset drops those three checks under GCC | repository | 2 | the asan preset build (G5) | judgement |
| UPS-005 | Nix links yyjson statically while Arch links it dynamically, so the `DT_NEEDED` goldens leave `libyyjson.so` out | repository | 2 | `native-howdy-needed-libraries` | judgement |

## Feature Map

| Feature | User entry | Path through modules | Tests | Invariants |
| --- | --- | --- | --- | --- |
| FEAT-ADD | `howdy add` | bin, app, command_catalog, cli, vision, storage, config, config_defaults | `native-add-cli`, `native-enrollment-capture` | `INV-STO-001` |
| FEAT-TEST | `howdy test` | bin, app, command_catalog, cli, vision, config_defaults | `native-test-cli`, `native-test-preview-session` | `UPS-001` |
| FEAT-CONFIG | `howdy config`, `howdy set` | bin, app, command_catalog, cli, config | `native-config-cli`, `native-set-cli` | `INV-CFG-001` |
| FEAT-VERSION | `howdy version` | bin, app, command_catalog, version | `native-howdy-version`, `native-version-metadata` | `INV-BIN-001` |
| FEAT-DOCS | build: man pages and packaged config | tools, docs, pam_catalog, config | `native-howdy-docs`, `native-howdy-docs-generator`, `native-config-generator` | `INV-GOLDEN-001` |
| FEAT-PAM-AUTH | `pam_sm_authenticate` | pam, auth_helper, compare, protocol, model_assets, support | `pam-auth-flow-helpers`, `pam-compare-process-runtime`, `native-auth-helper`, `native-compare-entrypoint-success` | `INV-PAM-ISO-001`, `INV-PAM-THREAD-001`, `INV-PAM-CHILD-001`, `INV-CMP-ORDER-001`, `INV-AUTH-001` |

## Capabilities

| Type | Owner | Factory | Capability consumer |
| --- | --- | --- | --- |
| `AbsolutePath`, `PathComponent` | base | `AbsolutePath::Parse`, `PathComponent::Parse` | Runtime path selection and file operations |
| `ModelUserName` | base | `ModelUserName::Parse` | User-model lookup, read and mutation |
| `ValidatedDirFd` | support | `OpenValidatedDirectory` | Directory-relative open, lock, and staging operations |
| `ValidatedFileFd<Access>` | support | `OpenValidatedFile`, `AdoptValidatedFile` | Secure file and descriptor consumers |
| `ValidatedLock` | support | `AcquireValidatedLock` | Writers hold the lock while updating its namespace |
| `ValidatedStagedFile` | support | `StageFile` | `Commit` consumes the pending stage and reports durability |
| `InvokingUser` | support | `ResolveInvokingIdentity` | Effective identity and permanent credential drops |
| `ScopedEffectiveIdentity` | support | `AssumeEffectiveIdentity` | Probes with temporary effective credentials |
| `PermanentlyDroppedPrivileges` | support | `DropPrivilegesPermanently`, `ConfirmUnprivilegedProcess` | `RunChildAsUser`, foreground editor exec |
| `VerifiedCaptureDevice` | support | `VerifyCaptureDevice` | Capture paths checked before opening a camera |
| `VerdictSocket` | protocol | `FindVerdictSocket` | Compare exit verdict reporting |
| `HelperChannel` | protocol | `ValidateHelperChannel` | Auth-helper descriptor sends |
| `VerifiedConfigFd` | config_file | `OpenSecureConfigForRead`, `VerifyInheritedConfigFd` | Runtime config loading and descriptor handoff |
| `VerifiedModelFd` | storage_readiness | `OpenUserModelDescriptor`, `VerifyInheritedModelFd` | Model loading and descriptor handoff |
| `UserModelLocation` | storage_readiness | `AbsolutePath::Parse` and an explicit trust owner | User-model stores and runtime descriptor opening |
| `VerifiedModelAssetSet` | model_assets | `LoadVerifiedModelAssets` | `FaceModel::Create` |
