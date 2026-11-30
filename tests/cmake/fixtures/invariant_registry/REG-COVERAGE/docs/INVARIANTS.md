# Fixture Registry

## Modules

| Module | Tier | Paths |
| --- | --- | --- |
| demo | 2 | `src/demo` |
| other | 1 | `src/other` |

## Invariants

| ID | Invariant | Owner | Tier | Enforced by | Status |
| --- | --- | --- | --- | --- | --- |
| INV-FIX-001 | Fixture invariant | demo | 2 | `demo-test`, `clang-tidy:bugprone-use-after-move` | enforced |

## Feature Map

| Feature | User entry | Path through modules | Tests | Invariants |
| --- | --- | --- | --- | --- |
| FEAT-DEMO | `demo` | demo | `demo-test` | `INV-FIX-001` |
