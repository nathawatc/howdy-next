# Howdy Test Guidelines

Parent: [`../AGENTS.md`](../AGENTS.md). Read the matching `src/<subsystem>/AGENTS.md` before
changing tests for a subsystem.

## Rules

- Prefer injected filesystem, clock, capture, renderer, process, and inference dependencies over
  host side effects.
- Declare test dependencies on the target. A suite uses root test fixtures and its module's
  own test headers. Link cross-module seams through the owning module's testing target.
- Protocol decoders (`src/protocol/tests/runtime_descriptor_message_fuzz*.cpp`) and the INI editor
  (`src/config/tests/config_key_file_fuzz*.cpp`, differential against inih) have fuzz targets: fixed-input
  replay runs in every build; libFuzzer targets build automatically when `HOWDY_ENABLE_FUZZING`
  (`AUTO`) finds Clang libFuzzer.
