# PAM and Its Helper

This guide covers `pam`, `helper`, and `runtime`.

- Change both ways of opening files together. Root PAM opens them in its own process, because the
  helper authorizes the real UID, which can differ from the account that PAM authenticates.
  `installed_root_and_helper_agree` must see the same result from both.
- When you change `Verdict` or `Outcome`, check the PAM status, the message, and the log for every
  outcome, including unknown exit codes and signals.
- Assume a hostile host process. It can close standard streams, reap our children, block signals, or
  deny syscalls. Test spawn, wait, and descriptor changes against each of these.
- Restore the terminal on every path. If that fails, return `PAM_SYSTEM_ERR`.
- Wipe each discarded password reply before freeing it. PAM owns its stored token: never free it.
- When you change a module option, update its [manual page](../cli/man/pam_howdy_next.8.in) too.
- Run the installed tests from the
  [verify-changes](../../.agents/skills/verify-changes/SKILL.md) skill. Normal tests skip the real
  module and helper.
