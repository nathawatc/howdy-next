# Compare Sandbox Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md). Related: [`../compare/AGENTS.md`](../compare/AGENTS.md).

- Clear `PR_SET_DUMPABLE` and verify every task's tracer status before issuing a tracing proof.
  A missing or unreadable `/proc/self/task` fails closed. The limitations are documented at the
  owning boundary (INV-CMP-ORDER-001).
- Set `PR_SET_NO_NEW_PRIVS` before applying resource limits. Issue a limits proof only after every
  required limit succeeds.
