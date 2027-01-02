# Comparison Worker

- Keep the startup order in [startup.rs](src/startup.rs). Open anything new before the privilege drop.
- After an `rten`, `libseccomp`, or `edgefirst-v4l2` update, run the installed tests from the
  [verify-changes](../../.agents/skills/verify-changes/SKILL.md) skill. A new syscall kills the
  worker, and only those tests run recognition under the filter.
- Before you allow a syscall, name the call that needs it. Restrict its arguments when only some are
  safe, and add a forbidden case to `live_filter`.
- Use `startup::report` before the filter and `startup::report_filtered` after it. PAM reads one
  message, so write one line.
- Keep missing or incompatible enrollments apart from damaged ones. They lead to different messages.
- Publish the verdict last, right before the process exits.
