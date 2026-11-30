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

Modules follow the current `howdy/` and `pam/` layout until the module restructure gives each its
own directory. Tier 2 modules are reviewed through their artifacts (goldens, state, fault matrices).

| Module             | Tier | Paths                                                  |
| ------------------ | ---- | ------------------------------------------------------ |
| howdy/app          | 1    | `howdy/src/app`, `howdy/include/app`                   |
| howdy/auth_helper  | 2    | `howdy/src/auth_helper`, `howdy/include/auth_helper`   |
| howdy/bin          | 2    | `howdy/src/bin`                                        |
| howdy/cli          | 1    | `howdy/src/cli`, `howdy/include/cli`                   |
| howdy/compare      | 2    | `howdy/src/compare`, `howdy/include/compare`           |
| howdy/config       | 2    | `howdy/src/config`, `howdy/include/config`             |
| howdy/docs         | 1    | `howdy/src/docs`, `howdy/include/docs`                 |
| howdy/howdy        | 1    | `howdy/include/howdy`                                  |
| howdy/model_assets | 2    | `howdy/src/model_assets`, `howdy/include/model_assets` |
| howdy/protocol     | 2    | `howdy/src/protocol`, `howdy/include/protocol`         |
| howdy/storage      | 2    | `howdy/src/storage`, `howdy/include/storage`           |
| howdy/support      | 2    | `howdy/include/support`                                |
| howdy/tools        | 1    | `howdy/src/tools`                                      |
| howdy/vision       | 1    | `howdy/src/vision`, `howdy/include/vision`             |
| pam/module         | 2    | `pam/src/module`, `pam/include/module`                 |
| pam/prompt         | 2    | `pam/src/prompt`, `pam/include/prompt`                 |
| pam/runtime        | 2    | `pam/src/runtime`, `pam/include/runtime`               |

## Invariants

| ID | Invariant | Owner | Tier | Enforced by | Status |
| --- | --- | --- | --- | --- | --- |
| INV-GOLDEN-001 | Linked libraries, exports, the seccomp filter, the install tree, and the test inventory change only through a committed golden diff | repository | 2 | `native-howdy-golden-check`, `native-howdy-needed-libraries`, `pam-module-exports`, `native-compare-seccomp-allowlist`, `native-howdy-install-tree`, `native-howdy-ctest-inventory` | enforced |
| INV-LINK-CLOSURE-001 | A checked link closure is provable at configure time: no conditional link items | repository | 2 | `configure:howdy_link_closure`, `native-howdy-link-closure` | enforced |
| INV-LINT-001 | Every clang-tidy suppression names the checks it silences, without globs | repository | 1 | `native-howdy-module-boundaries` | enforced |
| INV-LINT-002 | Production code passes clang-tidy without suppressions, except the lines in `tests/cmake/lint_suppressions.txt` | repository | 2 | `native-howdy-module-boundaries` | enforced |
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
| INV-VERIFY-001 | `cmake -P cmake/verify.cmake` runs every gate a change's review tier requires, and names the opt-in gates (privileged e2e, containers) it still needs | repository | 2 | `native-howdy-verify` | enforced |
| INV-INSTALL-001 | Staged installs check path components with IS_SYMLINK before acting on them; CMake has no O_NOFOLLOW, so staging trees must not be writable by untrusted users | repository | 2 | `native-howdy-install-config` | judgement |
| INV-PAM-ISO-001 | `pam_howdy` never links vision, OpenCV, the model store writers or codec, yyjson, the CLI, libcurl, OpenSSL, compare, or model assets | pam/module | 2 | `configure:howdy_check_forbidden_closure`, `pam-module-needed-libraries`, `native-howdy-link-closure` | enforced |
| INV-PAM-ABI | The six `pam_sm_*` entry points keep Linux-PAM's fixed signatures and are the module's only exports | pam/module | 2 | `pam-module-exports`, `pam-abi-entrypoints` | enforced |
| INV-PAM-THREAD-001 | The caller thread owns every PAM API call; worker threads never call PAM | pam/prompt | 2 | `pam-prompt-coordinator`, `pam-prompt-coordinator-runtime` | enforced |
| INV-PAM-CHILD-001 | Children are signalled and reaped through a spawn-time pidfd; ECHILD or ESRCH marks a child reaped elsewhere, and it is never touched again | pam/runtime | 2 | `pam-child-spawn`, `pam-process-wait`, `pam-compare-process-runtime` | enforced |
| INV-SSH-WONTFIX | `abort_if_ssh` reads caller-controlled environment markers; it is a convenience, not a security boundary, and its bypass is a settled contract | pam/runtime | 2 | `pam-session-probe` | judgement |
| INV-CMP-ORDER-001 | Compare hardens in order: tracing off, sandbox limits, privilege drop, seccomp, then engine and threads | howdy/compare | 2 | `native-compare-processing`, `native-compare-sandbox`, `native-compare-privileges` | enforced |
| INV-CMP-SECCOMP-001 | The compare seccomp filter changes only through its reviewed golden listing | howdy/compare | 2 | `native-compare-seccomp-allowlist`, `native-compare-sandbox-unsupported-arch` | enforced |
| INV-AUTH-001 | The setuid helper validates the username and descriptor 3 before opening any file, and fails closed | howdy/auth_helper | 2 | `native-auth-helper`, `native-auth-helper-open-guard` | enforced |
| INV-PROTO-001 | Cross-process wire formats go through the shared codec and reject any deviation | howdy/protocol | 2 | `native-runtime-descriptor-message`, `native-runtime-descriptor-message-fuzz-replay` | enforced |
| INV-MODEL-001 | Model readiness and integrity are checked before inference or authentication | howdy/model_assets | 2 | `native-model-file`, `native-model-provenance` | enforced |
| INV-SUP-001 | Path security parses and normalizes once at the `file_security` boundary; every entry point rejects the shared malformed-path matrix | howdy/support | 2 | `native-file-security` | enforced |
| INV-SUP-002 | Staged files commit through fsync and atomic rename; a failed post-rename sync is reported as possibly committed | howdy/support | 2 | `native-atomic-files`, `native-atomic-files-fallback` | enforced |
| INV-CFG-001 | Config reads and writes check ownership and mode, and fail closed on any violation | howdy/config | 2 | `native-config-utils`, `native-runtime-config-load` | enforced |
| INV-STO-001 | Model store transactions keep lock ordering and staged-file semantics, and report an uncertain commit as such | howdy/storage | 2 | `native-user-models` | enforced |
| INV-BIN-001 | The installed binaries' linked libraries change only through reviewed goldens | howdy/bin | 2 | `native-howdy-needed-libraries`, `native-howdy-compare-needed-libraries`, `native-howdy-auth-helper-needed-libraries` | enforced |
| UPS-001 | OpenCV 5.0.0 through 5.1.0 log a false-positive DNN target warning; Howdy filters exactly that record | howdy/vision | 1 | `native-face-model` | enforced |
| UPS-002 | glibc's `<sys/pidfd.h>` lacks include and C++ linkage guards, so one translation unit includes it inside `extern "C"` | pam/runtime | 2 | `pam-child-spawn` | judgement |
| UPS-003 | Kernel UAPI ioctl macros resolve through sub-headers misc-include-cleaner ignores, so `seccomp.cpp` keeps two suppressed includes | howdy/compare | 2 | `native-compare-sandbox` | judgement |
| UPS-004 | GCC's UBSan null-pointer checks make comparing a constexpr array element's address with `nullptr` non-constant, so the asan preset drops those three checks under GCC | repository | 2 | the asan preset build (G5) | judgement |

## Feature Map

| Feature | User entry | Path through modules | Tests | Invariants |
| --- | --- | --- | --- | --- |
| FEAT-ADD | `howdy add` | howdy/bin, howdy/app, howdy/cli, howdy/vision, howdy/storage, howdy/config | `native-add-cli`, `native-enrollment-capture` | `INV-STO-001` |
| FEAT-TEST | `howdy test` | howdy/bin, howdy/app, howdy/cli, howdy/vision | `native-test-cli`, `native-test-preview-session` | `UPS-001` |
| FEAT-CONFIG | `howdy config`, `howdy set` | howdy/bin, howdy/app, howdy/cli, howdy/config | `native-config-cli`, `native-set-cli` | `INV-CFG-001` |
| FEAT-VERSION | `howdy version` | howdy/bin, howdy/app, howdy/howdy | `native-howdy-version`, `native-version-metadata` | `INV-BIN-001` |
| FEAT-DOCS | build: man pages and packaged config | howdy/tools, howdy/docs, howdy/config | `native-howdy-docs`, `native-howdy-docs-generator`, `native-config-generator` | `INV-GOLDEN-001` |
| FEAT-PAM-AUTH | `pam_sm_authenticate` | pam/module, pam/prompt, pam/runtime, howdy/auth_helper, howdy/compare, howdy/protocol, howdy/model_assets, howdy/support | `pam-auth-flow-helpers`, `pam-compare-process-runtime`, `native-auth-helper`, `native-compare-entrypoint-success` | `INV-PAM-ISO-001`, `INV-PAM-THREAD-001`, `INV-PAM-CHILD-001`, `INV-CMP-ORDER-001`, `INV-AUTH-001` |

## Capabilities

Capability types (validated descriptors and privilege proofs with private constructors) are listed
here as later phases add them: type, owner, factory, and the APIs that must accept it.
