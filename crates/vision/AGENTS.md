# Camera and Recognition

This guide covers `vision`, `template`, and `camera`.

- Change `PIPELINE_ID` when a model, the preprocessing, or the embedding changes. Users must then
  enroll again. `pinned_inference_extracts_one_synthetic_face` fails if the results move.
- Pin a new model in [THIRD_PARTY_NOTICES.md](../../THIRD_PARTY_NOTICES.md) and `assets.rs` together.
- Keep `howdy-next test` honest: its result for a face must match what a login would decide.
- Expect unlit frames. Some infrared emitters flash on every other frame, and the background can stay
  dark while the face is lit.
- For capture changes, run the
  [live camera tests](../../.agents/skills/verify-changes/references/live-camera.md).
