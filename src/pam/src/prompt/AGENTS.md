# Prompt Coordination

- Keep the run lifecycle in `PromptCoordinator` and native TTY handling in `native_prompt_conversation.cpp`.
  Use `PromptCoordinatorOperations` for child operations. The coordinator owns the pidfd and verdict
  socket for the run. Wait and cancellation borrow them.
- If spawn fails or throws after returning a positive PID and pidfd, cancel and reap the child.
  Leave cleanup without a pidfd to spawn. Join the worker before releasing shared prompt state.
- Keep PAM calls on the caller thread. `CompareWorker` waits and publishes completion. On success
  it can request a native abort or submit input. Test submission against password return,
  cancellation, and changes of prompt generation.
- Require a foreground TTY and verified descriptor identity for native prompts. Move long-lived
  internal descriptors above `STDERR_FILENO` even when the host closes standard streams.
- Require the original conversation and terminal state back. Return `PAM_SYSTEM_ERR` on restoration
  failure, even if a fail-closed callback replaced the original. Quarantine unsafe callback contexts.
- Erase discarded response strings before release. Leave PAM authentication tokens under PAM ownership.
