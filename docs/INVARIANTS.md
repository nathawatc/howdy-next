# System Invariants and Feature Map

The registry of system invariants, upstream constraints, and the features that cross module
boundaries. Code cites a row by its ID in a comment, for example `(UPS-001)`. When an agent or
reviewer is corrected, add a check, a type, or a dependency rule first; add a row with status
`judgement` only when none of those can express the rule.

Cells cite items in backticks: a CTest name, `clang-tidy:<check>`, `configure:<CMake function>`,
or `type:<C++ type>`.

For INV-TEST-002, the repository scan catches literal C++ skip diagnostics and raw exit codes.
CTest appends `FAIL_REGULAR_EXPRESSION` for reserved skip diagnostics, so discarding a skip
cannot turn it into a pass. A registered exit 77 still reports SKIP.
Whether a branch omits a verification, a prerequisite is legitimate, and every child and cleanup
failure takes precedence over a skip require [review judgement](../tests/AGENTS.md#rules).

## Modules

Modules live under `src/` plus the `bin/` and `tools/` entrypoint trees.

| Module              | Paths                     |
| ------------------- | ------------------------- |
| app                 | `src/app`                 |
| base                | `src/base`                |
| auth_helper         | `src/auth_helper`         |
| bin                 | `bin`                     |
| cli                 | `src/cli`                 |
| command_catalog     | `src/command_catalog`     |
| compare             | `src/compare`             |
| compare_privileges  | `src/compare_privileges`  |
| compare_sandbox     | `src/compare_sandbox`     |
| config              | `src/config`              |
| config_defaults     | `src/config_defaults`     |
| config_file         | `src/config_file`         |
| config_schema       | `src/config_schema`       |
| docs                | `src/docs`                |
| install_paths       | `src/install_paths`       |
| model_assets        | `src/model_assets`        |
| pam                 | `src/pam`                 |
| pam_catalog         | `src/pam_catalog`         |
| protocol            | `src/protocol`            |
| runtime_descriptors | `src/runtime_descriptors` |
| runtime_paths       | `src/runtime_paths`       |
| storage             | `src/storage`             |
| storage_readiness   | `src/storage_readiness`   |
| support             | `src/support`             |
| tools               | `tools`                   |
| version             | `src/version`             |
| vision              | `src/vision`              |

## Invariants

| ID | Invariant | Owner | Enforced by | Status |
| --- | --- | --- | --- | --- |
| INV-LINK-CLOSURE-001 | A checked link closure is provable at configure time: no conditional link items | repository | `configure:howdy_link_closure`, `native-howdy-link-closure` | enforced |
| INV-LINT-001 | Every clang-tidy suppression names the checks it silences, without globs | repository | `native-howdy-module-boundaries` | enforced |
| INV-LINT-002 | Named production clang-tidy suppressions are limited to OS and PAM ABI boundaries | repository | `native-howdy-module-boundaries` | enforced |
| INV-LINT-003 | Production code never silences or retunes compiler diagnostics with pragmas | repository | `native-howdy-module-boundaries` | enforced |
| INV-BUILD-001 | Partial aggregate initialization is intended: `-Wmissing-field-initializers` is off project-wide and clang-tidy checks member state instead | repository | `clang-tidy:cppcoreguidelines-pro-type-member-init` | judgement |
| INV-TIDY-001 | Each translation unit is linted in its one owning target; targets that rebuild those sources in another configuration stay out of compile_commands.json | repository | `native-tidy-incremental` | judgement |
| INV-TEST-001 | Installed binaries and converted production modules never link a `*_testing` seam | repository | `configure:howdy_check_forbidden_closure`, `native-howdy-link-closure` | enforced |
| INV-TEST-002 | CTest outcomes are explicit: only `SKIP_RETURN_CODE 77`, never `SKIP_REGULAR_EXPRESSION`. C++ skips require explicit exit-code extraction. CI requires nonempty JUnit with no skipped, disabled, failed or errored cases | repository | `type:howdy::test::SkipResult`, `configure:howdy_set_test_timeouts`, `native-test-outcomes`, `native-howdy-docs-render`, `native-howdy-module-boundaries`, `native-howdy-module-boundaries-rules`, `ci/check_ctest.py` | enforced |
| INV-MOD-001 | Module include roots expose public interfaces and each direct peer include has a direct dependency. Private headers and test seams stay with their owner | repository | `configure:howdy_finalize_modules`, `native-howdy-module-boundaries`, `native-howdy-module-boundaries-rules` | enforced |
| INV-MOD-002 | Each `src/` folder is one module target made by `howdy_add_module`, and the module graph is acyclic | repository | `configure:howdy_finalize_modules`, `native-howdy-module-rules` | enforced |
| INV-MOD-003 | Pure and interface modules (base, command_catalog, config_schema, docs, pam_catalog, version, install_paths) link only pure and interface modules and are OS-free | repository | `configure:howdy_finalize_modules`, `native-howdy-module-rules` | enforced |
| INV-MOD-004 | Vision and cli own the OpenCV dependency. Compare reaches it through vision | repository | `configure:howdy_finalize_modules`, `native-howdy-module-rules` | enforced |
| INV-MOD-005 | Direct POSIX and Linux operations belong to support, protocol, PAM, or the compare sandbox and privileges modules | repository | `clang-tidy:portability-restrict-system-includes`, `clang-tidy:bugprone-unsafe-functions` | enforced |
| INV-MOD-006 | Public security targets in config, storage, vision, compare, model assets, and runtime descriptors are typed capabilities | repository | `native-howdy-module-boundaries`, `native-howdy-module-boundaries-rules` | enforced |
| INV-INSTALL-001 | Staged installs check path components with IS_SYMLINK before acting on them; CMake has no O_NOFOLLOW, so staging trees must not be writable by untrusted users | repository | `native-howdy-install-config` | judgement |
| INV-PATHS-001 | Configured install locations reach code only through `install_paths/install_paths.hpp`, from linking `howdy_install_paths`; no target gets a generated header directory implicitly | install_paths | `native-runtime-paths`, `native-howdy-docs`, `pam-compare-process-runtime` | enforced |
| INV-APP-001 | app and cli never depend on each other: the command contract (`CommandInvocation`, `CommandMains`) lives in command_catalog, and only `bin/howdy` composes app's dispatcher with cli's `ProductionCommandMains()` | app | `configure:howdy_check_forbidden_closure`, `native-howdy-production-bindings`, `native-howdy-dispatch` | enforced |
| INV-CLI-001 | The CLI never links the compare process's libraries; what both report (the darkness report) lives in vision | cli | `configure:howdy_check_forbidden_closure`, `native-add-cli`, `native-compare-entrypoint-success` | enforced |
| INV-DOCS-001 | The pure docs reference library renders the catalogs. Documentation targets and pam_catalog keep PAM libraries out of their link closures | docs | `configure:howdy_finalize_modules`, `configure:howdy_check_forbidden_closure`, `native-man-reference`, `native-howdy-docs`, `native-howdy-docs-render` | enforced |
| INV-PAM-ISO-001 | `pam_howdy` never links vision, OpenCV, the model store writers or codec, yyjson, the CLI, libcurl, OpenSSL, compare, or model assets | pam | `configure:howdy_check_forbidden_closure`, `native-howdy-link-closure` | enforced |
| INV-PAM-ABI | The six `pam_sm_*` entry points keep Linux-PAM's fixed signatures and are the module's only exports | pam | `pam-module-exports`, `pam-abi-entrypoints` | enforced |
| INV-PAM-CFG-001 | PAM loads the config only from its configured explicit path: config_defaults and runtime_paths (environment override resolution) are outside `pam_howdy`'s closure, and the config_defaults header refuses to compile under `HOWDY_RUNTIME_CONFIG_EXPLICIT_PATH_ONLY` | pam | `configure:howdy_check_forbidden_closure`, `native-pam-explicit-config-guard` | enforced |
| INV-PAM-THREAD-001 | PAM API wrappers verify the caller thread token before touching the PAM handle | pam | `pam-conversation`, `pam-prompt-coordinator`, `pam-prompt-coordinator-runtime` | enforced |
| INV-PAM-FLOW-001 | Username, runtime config, eligibility and conversation are checked before compare starts | pam | `pam-auth-flow-helpers` | enforced |
| INV-PAM-CHILD-001 | Children are signalled and reaped through a spawn-time pidfd; ECHILD or ESRCH marks a child reaped elsewhere, and it is never touched again | pam | `pam-child-spawn`, `pam-child-spawn-pidfd`, `pam-process-wait`, `pam-compare-process-runtime`, `pam-compare-process-runtime-pidfd` | enforced |
| INV-SSH-WONTFIX | `abort_if_ssh` reads caller-controlled environment markers; it is a convenience, not a security boundary, and its bypass is a settled contract | pam | `pam-session-probe` | judgement |
| INV-CMP-ORDER-001 | Compare hardens in order: tracing off, sandbox limits, privilege drop, seccomp, then engine and threads | compare | `native-compare-entrypoint-success`, `native-compare-processing`, `native-compare-sandbox`, `native-compare-sandbox-tracing`, `native-compare-privileges` | enforced |
| INV-CMP-SANDBOX-001 | Tracer inspection and all sandbox limits must succeed before the corresponding proof is issued | compare_sandbox | `native-compare-sandbox` | enforced |
| INV-CMP-SECCOMP-001 | Compare enforces the syscall filter on supported systems and fails closed if construction or installation fails | compare_privileges | `native-compare-seccomp`, `native-compare-seccomp-live`, `native-compare-seccomp-emulated`, `native-compare-sandbox-unsupported-arch` | enforced |
| INV-AUTH-001 | The setuid helper validates the username and descriptor 3 before opening files and never links parsers, vision, CLI, PAM, or compare | auth_helper | `configure:howdy_check_forbidden_closure`, `native-auth-helper`, `native-auth-helper-open-guard` | enforced |
| INV-PROTO-001 | Cross-process wire formats go through the shared codec and reject any deviation | protocol | `native-runtime-descriptor-message`, `native-runtime-descriptor-message-leaks`, `native-runtime-descriptor-message-fuzz-replay` | enforced |
| INV-PROTO-002 | The helper validates and pins an AF_UNIX SOCK_SEQPACKET socket before opening any runtime file | protocol | `native-helper-channel`, `native-auth-helper-open-guard` | enforced |
| INV-PATHS-002 | Runtime path overrides are read only with matching real and effective IDs and an environment accepted by secure_getenv | runtime_paths | `native-runtime-paths`, `native-pam-explicit-config-guard` | enforced |
| INV-SCHEMA-001 | Option metadata, packaged defaults, and runtime config values share one pure module whose only dependency is base | config_schema | `configure:howdy_finalize_modules`, `native-config-schema`, `native-config-template` | enforced |
| INV-MODEL-001 | Runtime model loading reads the pinned YuNet and SFace bytes from a validated directory/FD after owner, permission, regular-file, link-count, and exact manifest size checks, passing those bytes directly to OpenCV without runtime SHA-256 (full-file SHA-256 verification belongs in `download-models`). Arch and Nix CI prefetch manifest-pinned fixtures at image build time and verify them offline through that downloader before real inference | model_assets | `configure:howdy_check_forbidden_closure`, `native-model-file`, `native-model-file-permissions`, `native-model-provenance`, `native-download-models`, `native-face-model-pinned` | enforced |
| INV-SUP-001 | Path security parses and normalizes once at the `file_security` boundary; all entry points reject malformed paths (`""`, relative, `..`, NUL), file targets reject trailing `/` or `/.`, and directory targets/roots normalize trailing `/` or `/.` while still rejecting symlink leaves | support | `native-file-security` | enforced |
| INV-CAP-001 | A capture device setting is parsed once for spelling (`CaptureDevicePathSyntax`: none, `/dev/video*`, one `/dev/v4l/by-{path,id}` entry, no NUL, CR or LF, no normalization) and verified once against the filesystem (`VerifyCaptureDevice`); config_schema and docs see only the syntax | base | `native-capture-device-path-syntax`, `native-capture-device-path`, `native-config-reader`, `native-config-validation` | enforced |
| INV-SUP-002 | Staged files commit through fsync and atomic rename; a failed post-rename sync is reported as possibly committed | support | `native-atomic-files`, `native-atomic-files-fallback` | enforced |
| INV-SUP-003 | Every operation in support's syscall table has a fault injected and fired during the support fault matrix, checking file contents and cleanup | support | `native-howdy-fault-matrix` | enforced |
| INV-SUP-004 | A validated directory pins the walked directory. Files and locks are checked through their descriptors, and staged installs use directory-relative operations | support | `native-support-secure-open` | enforced |
| INV-SUP-005 | Privilege proofs require non-root real, effective, and saved IDs with no retained permitted capabilities. A failed effective-identity restoration prevents further work | support | `native-support-identity`, `native-effective-identity`, `native-permanent-privilege-drop` | enforced |
| INV-CAP-TOCTOU | OpenCV opens a verified capture device by path, so a device entry can change after verification | support | `native-capture-device-path` | judgement |
| INV-CFG-001 | Config reads and writes check ownership and mode, and fail closed on any violation | config | `native-config-utils`, `native-config-utils-permissions`, `native-runtime-config-load` | enforced |
| INV-CFG-EDITOR-001 | Config editor exec requires a proven non-root identity. The root parent can install the edited file after the editor exits | cli | `native-config-cli`, `native-config-cli-editor-signals`, `native-config-cli-permissions`, `native-config-cli-owner-change`, `native-support-identity`, `native-support-identity-root`, `native-support-identity-nonroot`, `native-howdy-fault-matrix` | enforced |
| INV-CFG-002 | Every config reader (runtime loader, CLI editor, the helper's and root PAM's descriptor opener) opens through `OpenSecureConfigForRead`: O_NOFOLLOW open, checks through the descriptor, bounded reopen after a replace detected during descriptor verification. Reach the open hook by linking `howdy_config_file_testing` | config_file | `native-config-entry-points`, `native-auth-helper`, `native-runtime-config-load`, `native-runtime-file-capabilities` | enforced |
| INV-CFG-WRITE-001 | Config replacement stages only after policy and stale-content checks pass, attempts to remove staging files after pre-rename failures, and reports a possibly committed write when directory sync fails | config | `native-config-utils`, `native-config-utils-proc-locks`, `native-config-fault-matrix` | enforced |
| INV-RUNTIME-OPEN-001 | The helper and root PAM share one runtime opener. A failed config open prevents the model open, and a missing or invalid model is reported separately from a usable config | runtime_descriptors | `native-auth-helper`, `native-config-entry-points`, `pam-runtime-session` | enforced |
| INV-STO-001 | Model store transactions preserve lock ordering, staged commits, and recovery outcomes. The fault matrices exercise every rollback and fail-closed transition | storage | `native-user-models`, `native-user-models-permissions`, `native-user-models-production`, `native-storage-fault-matrix` | enforced |
| INV-STO-002 | Model store fault hooks exist only in stores built by `MakeUserModelStoreWithFaults` (`howdy_storage_testing`); the public `UserModelLocation` carries none, and the runtime descriptor opener uses `OpenUserModelDescriptor` | storage | `configure:howdy_check_forbidden_closure`, `native-user-models`, `native-auth-helper` | enforced |
| INV-STO-003 | The readiness module checks the model directory tree and leaf by path, then verifies the actual opened descriptor; the runtime opener shares that path check with the store and pulls no store or codec into PAM | storage_readiness | `configure:howdy_check_forbidden_closure`, `native-runtime-file-capabilities`, `native-user-models` | enforced |
| INV-RUNTIME-FD-001 | Verified config and model capabilities adopt owned close-on-exec, read-only regular files with the required owner, one link, and no group or other write permission. Models must be nonempty | config_file | `native-runtime-file-capabilities`, `type:VerifiedConfigFd`, `type:VerifiedModelFd` | enforced |
| INV-VISION-PATH-001 | Callers resolve model paths and validate directory/FD, trust metadata, and manifest size before passing a `ValidatedModelAssetSet` to FaceModel | vision | `configure:howdy_check_forbidden_closure`, `native-face-model` | enforced |
| UPS-001 | OpenCV 5.0.0 through 5.1.0 log a false-positive DNN target warning; Howdy filters exactly that record | vision | `native-face-model` | enforced |
| UPS-002 | glibc's `<sys/pidfd.h>` lacks include and C++ linkage guards, so one translation unit includes it inside `extern "C"` | pam | `pam-child-spawn` | judgement |
| UPS-003 | Kernel UAPI ioctl macros resolve through sub-headers misc-include-cleaner ignores, so `seccomp.cpp` keeps two suppressed includes | compare_privileges | `native-compare-seccomp` | judgement |
| UPS-004 | GCC's UBSan null-pointer checks make comparing a constexpr array element's address with `nullptr` non-constant, so the asan preset drops those three checks under GCC | repository | the asan preset build | judgement |

## Feature Map

| Feature | User entry | Path through modules | Tests | Invariants |
| --- | --- | --- | --- | --- |
| FEAT-ADD | `howdy add` | bin, app, command_catalog, cli, vision, storage, config, config_defaults | `native-add-cli`, `native-enrollment-capture` | `INV-STO-001` |
| FEAT-TEST | `howdy test` | bin, app, command_catalog, cli, vision, config_defaults | `native-test-cli`, `native-test-preview-session` | `UPS-001` |
| FEAT-CONFIG | `howdy config`, `howdy set` | bin, app, command_catalog, cli, config | `native-config-cli`, `native-set-cli`, `native-config-reader-dutch`, `native-config-utils-dutch` | `INV-CFG-001` |
| FEAT-VERSION | `howdy version` | bin, app, command_catalog, version | `native-howdy-version`, `native-version-metadata`, `native-version-metadata-git` | `INV-APP-001` |
| FEAT-DOCS | build: man pages and packaged config | tools, docs, pam_catalog, config | `native-howdy-docs`, `native-howdy-docs-render`, `native-howdy-docs-generator`, `native-config-generator` | `INV-DOCS-001` |
| FEAT-PAM-AUTH | `pam_sm_authenticate` | pam, auth_helper, compare, protocol, model_assets, support | `pam-auth-flow-helpers`, `pam-auth-flow-helpers-utf8`, `pam-message-locale-utf8`, `pam-status-mapping-thai`, `pam-compare-process-runtime`, `native-auth-helper`, `native-compare-entrypoint-success` | `INV-PAM-ISO-001`, `INV-PAM-THREAD-001`, `INV-PAM-CHILD-001`, `INV-CMP-ORDER-001`, `INV-AUTH-001` |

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
| `ValidatedModelAssetSet` | model_assets | `LoadValidatedModelAssets` | `FaceModel::Create` |
