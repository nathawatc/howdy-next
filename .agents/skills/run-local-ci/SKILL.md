---
name: run-local-ci
description: >-
  Run local CI, individual native builds, incremental clang-tidy, fuzzing or offline Nix checks,
  and maintain CI images.
---

# Run Local CI

Use [the CLI](../../../ci/tools/main.py) with Python 3.11+ and the dependencies in
[requirements.txt](../../../requirements.txt). Container checks require local Podman.
Read `ci/tools/main.py --help` and the selected command's help before running it.

- Choose a single [matrix ID](../../../.github/workflows/ci-native.yml) for focused iteration.
  Full native verification needs network access for pinned models. Report the host architecture
  and checks actually run; a local run covers only that host's jobs.
- Use existing local images for contributor checks. Report missing images, stale Nix inputs or
  changed dependencies to the maintainer rather than pulling or provisioning during a check.
- For image maintenance, apply [the release gates](../../../ci/AGENTS.md#images) and the target's
  trust requirements. Obtain explicit authorization before publishing.
