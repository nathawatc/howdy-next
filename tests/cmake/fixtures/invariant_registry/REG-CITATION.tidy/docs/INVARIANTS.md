# Fixture Registry

## Modules

| Module | Tier | Paths |
| --- | --- | --- |
| howdy/demo | 2 | `howdy/src/demo` |

## Invariants

| ID | Invariant | Owner | Tier | Enforced by | Status |
| --- | --- | --- | --- | --- | --- |
| INV-FIX-001 | Fixture invariant | howdy/demo | 2 | `demo-test`, `clang-tidy:modernize-use-nullptr` | enforced |

## Feature Map

| Feature | User entry | Path through modules | Tests | Invariants |
| --- | --- | --- | --- | --- |
| FEAT-DEMO | `demo` | howdy/demo | `demo-test` | `INV-FIX-001` |
