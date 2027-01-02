# Live Camera Tests

These tests turn on a physical camera. Get consent from each person in view before every run. The
tests keep frames in memory and save no images or scores.

Set `HOWDY_NEXT_VIDEO_INDEX` to the number in `/dev/videoN`. Repeat both tests for each RGB and
infrared camera, and require an explicit pass for each one.

1. Test capture:

   ```sh
   cargo test --offline --locked -p howdy-next-camera --lib tests::live_capture -- \
     --exact --ignored --nocapture
   ```

2. With the models in `target/models` and exactly one person in view, test recognition:

   ```sh
   cargo test --offline --locked --release -p howdy-next-vision pinned::live_inference -- --ignored
   ```

A pass does not show that recognition can tell people apart, or that a login works.
