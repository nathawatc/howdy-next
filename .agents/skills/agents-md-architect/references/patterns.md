# AGENTS.md Patterns

Use the [root engineering gates](../../../../AGENTS.md#edge-cases) as the policy, not a template
for copying into child guides. Add the local detail a reviewer needs to check compliance.

## Replace Vague Rules

| Instead of | Specify |
| --- | --- |
| Consider edge cases during design. | Which sibling entry points and failure classes belong in the pre-edit matrix. |
| Validate paths before use. | Which parser owns the check and which validated type crosses the boundary. |
| Add a test for the reported input. | Which suite must cover the entire failure class across callers. |
| Handle kernel edge cases carefully. | Which contract the boundary enforces and where its documented limits live. |
| Run these commands after every edit. | Which skill to follow and what changes trigger it. |

## Choose a Guide

- **Root:** Use the [repository guide](../../../../AGENTS.md) for the map, global constraints,
  engineering gates, and workflow links.
- **Package:** Follow the [native package](../../../../src/AGENTS.md) for shared contracts and
  subsystem links. State separate package scope explicitly, as in [PAM](../../../../src/pam/AGENTS.md).
- **Subsystem:** Follow the [storage guide](../../../../src/storage/AGENTS.md) for ownership,
  peer links, and testable local rules. Use the outline below, omitting unused sections.

```markdown
# <Subsystem> Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md). Related: [`../<peer>/AGENTS.md`](../<peer>/AGENTS.md).

## Boundaries

- Which component owns the operation, public entry point, and test seam?

## Invariants

- When the boundary changes, which local cases must the owning suite cover?
```
