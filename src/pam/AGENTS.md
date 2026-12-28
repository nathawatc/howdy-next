# PAM Authentication

Use these guides for implementation and tests:

- [Prompt coordination](src/prompt/AGENTS.md) for conversations, TTY handling, and uinput.
- [Runtime](src/runtime/AGENTS.md) for session descriptors, helper transport, and child processes.

## Module and Options

- Keep `pam_sm_authenticate` thin. Return `PAM_IGNORE` from unsupported hooks. Bind production
  prompt and runtime callbacks only in `src/module/production_entrypoint.cpp`. Keep child management
  and descriptor transport out of `auth_flow.cpp`.
- Change workaround values and defaults in `pam_catalog` for both PAM and the manual. Keep option
  parsing and `ShouldAskForPassword` in the module.
- Require and check `CallerThreadToken` before PAM access, including logging and conversations.
  Preserve that thread boundary in test doubles.
- Preserve the distinction between eligibility, password fallback, and compare results. A successful
  password prompt alone does not authenticate the user. Return `PAM_SYSTEM_ERR` for invalid
  dependencies, unexpected coordinator states, or compare spawn failure.
- When changing `CompareExit`, check `auth_flow.cpp` and `status_mapping.cpp` together. Test the PAM
  status, conversation, and log for each outcome, including unknown exits and signals.
