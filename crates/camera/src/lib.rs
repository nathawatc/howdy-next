//! Single-planar V4L2 capture in the best format the device offers.

mod decode;
mod device;

use std::{
    io,
    os::fd::{AsRawFd, OwnedFd},
    time::{Duration, Instant},
};

use edgefirst_v4l2::{
    ioctl,
    queue::{BufType, Mapping, Memory, Plane, PlaneUsage, Queue},
    uapi,
};
use howdy_next_config::{DevicePath, Rotate};
use image::{
    RgbImage,
    imageops::{rotate90, rotate180_in_place, rotate270},
};

use decode::Format;

const CAPTURE: BufType = BufType::VideoCapture;

/// An exclusive stream. Neither the device nor its mapped buffers escape this type.
#[derive(Debug)]
pub struct Camera {
    stream: Option<Stream>,
    format: Format,
    max_payload: usize,
    rotate: Rotate,
    frames: usize,
}

// Mappings can keep the device open, so release them with the queue on failure.
#[derive(Debug)]
struct Stream {
    buffers: Vec<Mapping>,
    queue: Queue,
}

/// A claimed, mapped capture queue that has not started streaming.
#[derive(Debug)]
pub struct PreparedCamera {
    stream: Stream,
    format: Format,
    max_payload: usize,
}

impl PreparedCamera {
    /// Prepare a configured V4L2 node or persistent alias without starting capture.
    ///
    /// # Errors
    /// Fails for invalid devices, unsupported formats or failed buffer setup.
    #[expect(
        unsafe_code,
        reason = "V4L2 query ioctls and the checked single-plane union"
    )]
    pub fn open(device: &DevicePath) -> io::Result<Self> {
        let fd = device::open(device)?;
        let mut caps = uapi::v4l2_capability::default();
        // SAFETY: fd stays open and caps is a writable kernel ABI structure.
        unsafe { ioctl::vidioc_querycap(fd.as_raw_fd(), &raw mut caps) }
            .map_err(io::Error::other)?;
        check_capabilities(caps.capabilities, caps.device_caps)?;
        select_format(&fd);

        // Duplicate the validated open file and claim the queue
        // before reading a format that another opener could otherwise change.
        let mut queue = Queue::new(&fd, CAPTURE).map_err(io::Error::other)?;
        let count = queue.request(Memory::Mmap, 3).map_err(io::Error::other)?;
        if !(1..=8).contains(&count) {
            return Err(io::Error::other("unexpected V4L2 buffer count"));
        }
        let mut raw = uapi::v4l2_format {
            type_: CAPTURE.raw(),
            ..Default::default()
        };
        // SAFETY: the initialized G_FMT request lives through the ioctl on fd.
        unsafe { ioctl::vidioc_g_fmt(fd.as_raw_fd(), &raw mut raw) }.map_err(io::Error::other)?;
        if raw.type_ != CAPTURE.raw() {
            return Err(io::Error::other("unexpected capture buffer type"));
        }
        // SAFETY: the returned type selects the single-planar pixel format.
        let pix = unsafe { raw.pix() };
        let format = Format::new(pix.pixelformat, pix.width, pix.height, pix.bytesperline)?
            .with_color(pix.colorspace, pix.ycbcr_enc, pix.quantization);
        let max_payload = pix.sizeimage as usize;
        if pix.field != uapi::V4L2_FIELD_NONE || !format.accepts_capacity(max_payload) {
            return Err(io::Error::other("unsupported field order or frame size"));
        }

        let mut buffers = Vec::new();
        for index in 0..count {
            let [mapping]: [_; 1] = queue
                .map(index)
                .map_err(io::Error::other)?
                .try_into()
                .map_err(|_| io::Error::other("expected one mapped plane"))?;
            if mapping.len() < max_payload {
                return Err(io::Error::other("short V4L2 mapping"));
            }
            buffers.push(mapping);
            queue
                .enqueue(index, &[Plane::mmap()], None)
                .map_err(io::Error::other)?;
        }
        Ok(Self {
            stream: Stream { buffers, queue },
            format,
            max_payload,
        })
    }

    /// # Errors
    /// Fails if the driver cannot start streaming from the prepared queue.
    pub fn start(self, rotate: Rotate) -> io::Result<Camera> {
        self.stream.queue.stream_on().map_err(io::Error::other)?;
        Ok(Camera {
            stream: Some(self.stream),
            format: self.format,
            max_payload: self.max_payload,
            rotate,
            frames: 0,
        })
    }
}

impl Camera {
    /// Prepare the configured device and start capture.
    ///
    /// # Errors
    /// Fails if device preparation or stream activation fails.
    pub fn open(device: &DevicePath, rotate: Rotate) -> io::Result<Self> {
        PreparedCamera::open(device)?.start(rotate)
    }

    /// Wait up to `timeout` for the next frame, then decode it into owned RGB pixels and turn it
    /// to the next configured orientation.
    ///
    /// # Errors
    /// Returns an error on timeout or driver failure. Undecodable frames are skipped; a timeout
    /// after only such frames carries the last decoding error.
    /// A failed queue ownership transition requires dropping and reopening the camera.
    pub fn frame(&mut self, timeout: Duration) -> io::Result<RgbImage> {
        let frame = next_frame(&mut self.stream, &self.format, self.max_payload, timeout)?;
        Ok(turn(frame, self.rotate, &mut self.frames))
    }
}

/// Replace whatever format the last application left behind, near the detector's input size.
///
/// Failure is not an error: the caller checks the resulting format once it owns the queue.
#[expect(unsafe_code, reason = "V4L2 format ioctls and the single-plane union")]
fn select_format(fd: &OwnedFd) {
    // Listing first needs one S_FMT, which can be a slow USB negotiation, instead of one per try.
    let offered: Vec<u32> = (0..64)
        .map_while(|index| {
            let mut entry = uapi::v4l2_fmtdesc {
                index,
                type_: CAPTURE.raw(),
                ..Default::default()
            };
            // SAFETY: the initialized ENUM_FMT request lives through the ioctl on fd.
            unsafe { ioctl::vidioc_enum_fmt(fd.as_raw_fd(), &raw mut entry) }.ok()?;
            Some(entry.pixelformat)
        })
        .collect();
    let Some(pixelformat) = decode::preferred(&offered) else {
        return;
    };
    let mut raw = uapi::v4l2_format {
        type_: CAPTURE.raw(),
        ..Default::default()
    };
    // SAFETY: the type set above selects the single-planar pixel format.
    let pix = unsafe { raw.pix() };
    (pix.width, pix.height) = (640, 480);
    pix.pixelformat = pixelformat;
    pix.field = uapi::V4L2_FIELD_NONE;
    // SAFETY: the initialized S_FMT request lives through the ioctl on fd.
    let _ = unsafe { ioctl::vidioc_s_fmt(fd.as_raw_fd(), &raw mut raw) };
    select_rate(fd);
}

/// Setting a format resets the rate to the driver's default, which can be 15 fps or lower.
#[expect(unsafe_code, reason = "V4L2 frame rate ioctls")]
fn select_rate(fd: &OwnedFd) {
    let mut raw = uapi::v4l2_streamparm {
        type_: CAPTURE.raw(),
        ..Default::default()
    };
    // SAFETY: the initialized G_PARM request lives through the ioctl on fd.
    if unsafe { ioctl::vidioc_g_parm(fd.as_raw_fd(), &raw mut raw) }.is_err() {
        return;
    }
    let mut capture = raw.capture();
    capture.timeperframe = uapi::v4l2_fract {
        numerator: 1,
        denominator: 30,
    };
    raw.set_capture(capture);
    // SAFETY: the initialized S_PARM request lives through the ioctl on fd.
    let _ = unsafe { ioctl::vidioc_s_parm(fd.as_raw_fd(), &raw mut raw) };
}

fn turn(mut frame: RgbImage, rotate: Rotate, frames: &mut usize) -> RgbImage {
    let count = *frames;
    *frames = count.wrapping_add(1);
    let degrees: &[u16] = match rotate {
        Rotate::Upright => &[0],
        Rotate::UprightAndSideways => &[270, 90, 0],
        Rotate::Sideways => &[90, 270],
        Rotate::UpsideDown => &[180],
    };
    // IR emitters can flash on every other frame. Hold each orientation for two frames, or one
    // could only ever get unlit ones.
    match degrees[count / 2 % degrees.len()] {
        90 => rotate90(&frame),
        180 => {
            rotate180_in_place(&mut frame);
            frame
        }
        270 => rotate270(&frame),
        _ => frame,
    }
}

struct DequeuedMeta {
    index: u32,
    sequence: u32,
    flags: u32,
    field: u32,
    plane: Option<PlaneUsage>,
}

trait CaptureStream {
    fn wait(&self, timeout: Option<Duration>) -> io::Result<bool>;
    fn dequeue(&mut self) -> io::Result<Option<DequeuedMeta>>;
    fn enqueue(&mut self, index: u32) -> io::Result<()>;
    fn buffer_count(&self) -> usize;
    fn decode(&mut self, index: usize, used: usize, format: &Format) -> io::Result<RgbImage>;
}

impl CaptureStream for Stream {
    fn wait(&self, timeout: Option<Duration>) -> io::Result<bool> {
        self.queue.wait(timeout).map_err(io::Error::other)
    }

    fn dequeue(&mut self) -> io::Result<Option<DequeuedMeta>> {
        Ok(self
            .queue
            .dequeue()
            .map_err(io::Error::other)?
            .map(|frame| {
                let plane = match frame.planes() {
                    [plane] => Some(PlaneUsage {
                        bytesused: plane.bytesused,
                        length: plane.length,
                        data_offset: plane.data_offset,
                    }),
                    _ => None,
                };
                DequeuedMeta {
                    index: frame.index,
                    sequence: frame.sequence,
                    flags: frame.flags.raw(),
                    field: frame.field,
                    plane,
                }
            }))
    }

    fn enqueue(&mut self, index: u32) -> io::Result<()> {
        self.queue
            .enqueue(index, &[Plane::mmap()], None)
            .map_err(io::Error::other)
    }

    fn buffer_count(&self) -> usize {
        self.buffers.len()
    }

    #[expect(unsafe_code, reason = "read a dequeued V4L2 mapping before requeue")]
    fn decode(&mut self, index: usize, used: usize, format: &Format) -> io::Result<RgbImage> {
        // SAFETY: this index was dequeued, only this stream owns the queue,
        // and decode returns owned pixels before the buffer is requeued.
        let bytes = unsafe { self.buffers[index].as_slice() };
        format.decode(&bytes[..used])
    }
}

fn next_frame<S: CaptureStream>(
    slot: &mut Option<S>,
    format: &Format,
    max_payload: usize,
    timeout: Duration,
) -> io::Result<RgbImage> {
    if timeout > Duration::from_millis(i32::MAX as u64) {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "timeout exceeds poll range",
        ));
    }
    let deadline = Instant::now() + timeout;
    let mut remaining = timeout;
    let mut undecodable = None;
    let timed_out = |cause: Option<io::Error>| {
        cause.map_or_else(
            || io::ErrorKind::TimedOut.into(),
            |cause| {
                let text = format!("no usable camera frame: {cause}");
                io::Error::new(io::ErrorKind::TimedOut, text)
            },
        )
    };
    loop {
        // Only restore the stream after ownership of every slot is known.
        let mut stream = slot.take().ok_or(io::ErrorKind::NotConnected)?;
        if !stream.wait(Some(remaining))? {
            *slot = Some(stream);
            return Err(timed_out(undecodable));
        }
        let result = if let Some(frame) = stream.dequeue()? {
            let index = frame.index as usize;
            check_dequeued(frame.flags, index, stream.buffer_count())?;
            let result = decode_frame(
                &frame,
                &mut stream,
                index,
                format,
                max_payload,
                &mut undecodable,
            );
            stream.enqueue(frame.index)?;
            result
        } else {
            Ok(None)
        };
        *slot = Some(stream);
        if let Some(image) = result? {
            return Ok(image);
        }
        remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err(timed_out(undecodable));
        }
    }
}

fn decode_frame<S: CaptureStream>(
    frame: &DequeuedMeta,
    stream: &mut S,
    index: usize,
    format: &Format,
    max_payload: usize,
    undecodable: &mut Option<io::Error>,
) -> io::Result<Option<RgbImage>> {
    let Some(plane) = frame.plane.as_ref() else {
        return Err(io::Error::other("expected one capture plane"));
    };
    if frame.flags & uapi::V4L2_BUF_FLAG_LAST != 0 || frame.field != uapi::V4L2_FIELD_NONE {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            format!(
                "invalid V4L2 frame {}: flags={:#x}, field={}",
                frame.sequence, frame.flags, frame.field
            ),
        ));
    }
    // V4L2_BUF_FLAG_ERROR is recoverable: reuse the buffer, never its pixels.
    if frame.flags & uapi::V4L2_BUF_FLAG_ERROR != 0 {
        return Ok(None);
    }
    // Webcams also truncate frames without that flag, typically just after streaming starts.
    match payload_length(plane, max_payload).and_then(|used| stream.decode(index, used, format)) {
        Ok(image) => Ok(Some(image)),
        Err(error) => {
            *undecodable = Some(error);
            Ok(None)
        }
    }
}

fn check_dequeued(flags: u32, index: usize, count: usize) -> io::Result<()> {
    if flags & uapi::V4L2_BUF_FLAG_QUEUED != 0 || index >= count {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "inconsistent V4L2 buffer ownership",
        ));
    }
    Ok(())
}

fn payload_length(plane: &PlaneUsage, limit: usize) -> io::Result<usize> {
    let used = plane.bytesused as usize;
    if plane.data_offset != 0 || used == 0 || used > limit || plane.bytesused > plane.length {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "invalid V4L2 payload",
        ));
    }
    Ok(used)
}

fn check_capabilities(device: u32, node: u32) -> io::Result<()> {
    let caps = if device & uapi::V4L2_CAP_DEVICE_CAPS == 0 {
        device
    } else {
        node
    };
    let required = uapi::V4L2_CAP_VIDEO_CAPTURE | uapi::V4L2_CAP_STREAMING;
    if caps & required != required {
        return Err(io::Error::new(
            io::ErrorKind::Unsupported,
            "not a streaming capture node",
        ));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::RefCell;
    use std::collections::VecDeque;

    struct FakeStream {
        buffers: Vec<Vec<u8>>,
        waits: RefCell<VecDeque<io::Result<bool>>>,
        waited: RefCell<Vec<Option<Duration>>>,
        dequeues: VecDeque<io::Result<Option<DequeuedMeta>>>,
        enqueues: VecDeque<io::Result<()>>,
        requeued: Vec<u32>,
    }

    impl FakeStream {
        fn new(buffers: Vec<Vec<u8>>) -> Self {
            Self {
                buffers,
                waits: RefCell::new(VecDeque::new()),
                waited: RefCell::default(),
                dequeues: VecDeque::new(),
                enqueues: VecDeque::new(),
                requeued: Vec::new(),
            }
        }
    }

    impl CaptureStream for FakeStream {
        fn wait(&self, timeout: Option<Duration>) -> io::Result<bool> {
            self.waited.borrow_mut().push(timeout);
            self.waits.borrow_mut().pop_front().unwrap_or(Ok(true))
        }

        fn dequeue(&mut self) -> io::Result<Option<DequeuedMeta>> {
            self.dequeues.pop_front().unwrap_or(Ok(None))
        }

        fn enqueue(&mut self, index: u32) -> io::Result<()> {
            self.requeued.push(index);
            self.enqueues.pop_front().unwrap_or(Ok(()))
        }

        fn buffer_count(&self) -> usize {
            self.buffers.len()
        }

        fn decode(&mut self, index: usize, used: usize, format: &Format) -> io::Result<RgbImage> {
            format.decode(&self.buffers[index][..used])
        }
    }

    fn meta(index: u32, flags: u32, field: u32, bytesused: u32) -> DequeuedMeta {
        DequeuedMeta {
            index,
            sequence: 1,
            flags,
            field,
            plane: Some(PlaneUsage {
                bytesused,
                length: 4,
                data_offset: 0,
            }),
        }
    }

    #[test]
    fn each_orientation_gets_a_lit_and_an_unlit_frame() {
        // The bright pixel starts at the top left and marks where the top left corner went.
        let mut frame = RgbImage::new(3, 2);
        frame.put_pixel(0, 0, image::Rgb([255; 3]));
        let (upright, right, down, left) = ((3, 2, 0, 0), (2, 3, 1, 0), (3, 2, 2, 1), (2, 3, 0, 2));
        for (rotate, expected) in [
            (Rotate::Upright, vec![upright]),
            (Rotate::UprightAndSideways, vec![left, right, upright]),
            (Rotate::Sideways, vec![right, left]),
            (Rotate::UpsideDown, vec![down]),
        ] {
            let mut frames = 0;
            for count in 0..12 {
                let turned = turn(frame.clone(), rotate, &mut frames);
                let (x, y, _) = turned
                    .enumerate_pixels()
                    .find(|(_, _, pixel)| pixel[0] == 255)
                    .unwrap();
                assert_eq!(
                    (turned.width(), turned.height(), x, y),
                    expected[count / 2 % expected.len()],
                    "{rotate:?} {count}"
                );
            }
        }
    }

    #[test]
    fn undecodable_frames_are_skipped_and_explain_a_timeout() {
        let format = Format::new(uapi::V4L2_PIX_FMT_GREY, 2, 2, 2).unwrap();
        let good_pixels = vec![42; 4];
        // Truncated and empty payloads are skipped without ending the stream.
        let truncated = || Ok(Some(meta(0, 0, uapi::V4L2_FIELD_NONE, 2)));
        let mut fake = FakeStream::new(vec![good_pixels.clone(), vec![99; 4]]);
        fake.dequeues.extend([
            truncated(),
            Ok(Some(meta(0, 0, uapi::V4L2_FIELD_NONE, 0))),
            Ok(Some(meta(1, 0, uapi::V4L2_FIELD_NONE, 4))),
        ]);
        let mut slot = Some(fake);
        let image = next_frame(&mut slot, &format, 4, Duration::from_millis(50)).unwrap();
        assert_eq!(image.get_pixel(0, 0).0, [99; 3]);
        assert_eq!(slot.as_ref().unwrap().requeued, vec![0, 0, 1]);

        // Only undecodable frames until the deadline: report the timeout with its cause.
        let mut fake = FakeStream::new(vec![good_pixels]);
        fake.waits.borrow_mut().extend([Ok(true), Ok(false)]);
        fake.dequeues.push_back(truncated());
        let mut slot = Some(fake);
        let error = next_frame(&mut slot, &format, 4, Duration::from_millis(50)).unwrap_err();
        assert_eq!(error.kind(), io::ErrorKind::TimedOut);
        assert!(error.to_string().contains("truncated raw frame"));
        // Skipped frames use up the time, or a broken camera could hold a login forever.
        let waited = slot.unwrap().waited.into_inner();
        assert_eq!(waited[0], Some(Duration::from_millis(50)));
        assert!(waited[1] < waited[0], "{waited:?}");
    }

    #[test]
    fn frame_state_machine_recovers_or_invalidates_stream_on_errors() {
        let format = Format::new(uapi::V4L2_PIX_FMT_GREY, 2, 2, 2).unwrap();
        let good_pixels = vec![42; 4];

        // Timeout preserves stream; excessive timeout returns InvalidInput without touching stream.
        let fake = FakeStream::new(vec![good_pixels.clone()]);
        fake.waits.borrow_mut().push_back(Ok(false));
        let mut slot = Some(fake);
        assert_eq!(
            next_frame(&mut slot, &format, 4, Duration::MAX)
                .unwrap_err()
                .kind(),
            io::ErrorKind::InvalidInput
        );
        assert_eq!(
            next_frame(&mut slot, &format, 4, Duration::from_millis(50))
                .unwrap_err()
                .kind(),
            io::ErrorKind::TimedOut
        );
        assert!(slot.is_some());

        // Zero timeout does not spin on spurious readiness.
        let mut fake = FakeStream::new(vec![good_pixels.clone()]);
        fake.waits.borrow_mut().push_back(Ok(true));
        fake.dequeues.push_back(Ok(None));
        let mut slot = Some(fake);
        assert_eq!(
            next_frame(&mut slot, &format, 4, Duration::ZERO)
                .unwrap_err()
                .kind(),
            io::ErrorKind::TimedOut
        );
        assert!(slot.is_some());

        // Spurious readiness + recoverable V4L2_BUF_FLAG_ERROR retry and requeue before succeeding.
        let mut fake = FakeStream::new(vec![good_pixels.clone(), vec![99; 4]]);
        fake.dequeues.extend([
            Ok(None),
            Ok(Some(meta(
                0,
                uapi::V4L2_BUF_FLAG_ERROR,
                uapi::V4L2_FIELD_NONE,
                4,
            ))),
            Ok(Some(meta(1, 0, uapi::V4L2_FIELD_NONE, 4))),
        ]);
        let mut slot = Some(fake);
        let image = next_frame(&mut slot, &format, 4, Duration::from_millis(50)).unwrap();
        assert_eq!(image.get_pixel(0, 0).0, [99; 3]);
        assert_eq!(slot.as_ref().unwrap().requeued, vec![0, 1]);

        // V4L2_BUF_FLAG_LAST and bad field still requeue once and preserve stream.
        for bad in [
            meta(0, uapi::V4L2_BUF_FLAG_LAST, uapi::V4L2_FIELD_NONE, 4),
            meta(0, 0, uapi::V4L2_FIELD_NONE + 1, 4),
        ] {
            let mut fake = FakeStream::new(vec![good_pixels.clone()]);
            fake.dequeues.push_back(Ok(Some(bad)));
            let mut slot = Some(fake);
            assert!(next_frame(&mut slot, &format, 4, Duration::from_millis(50)).is_err());
            assert_eq!(slot.as_ref().unwrap().requeued, vec![0]);
        }

        // Ownership violations (QUEUED flag, OOB index) and wait/dequeue/enqueue errors drop the stream.
        let mut cases: Vec<FakeStream> = Vec::new();
        let mut queued = FakeStream::new(vec![good_pixels.clone()]);
        queued.dequeues.push_back(Ok(Some(meta(
            0,
            uapi::V4L2_BUF_FLAG_QUEUED,
            uapi::V4L2_FIELD_NONE,
            4,
        ))));
        cases.push(queued);

        let mut oob = FakeStream::new(vec![good_pixels.clone()]);
        oob.dequeues
            .push_back(Ok(Some(meta(1, 0, uapi::V4L2_FIELD_NONE, 4))));
        cases.push(oob);

        let wait_err = FakeStream::new(vec![good_pixels.clone()]);
        wait_err
            .waits
            .borrow_mut()
            .push_back(Err(io::Error::other("poll failed")));
        cases.push(wait_err);

        let mut dq_err = FakeStream::new(vec![good_pixels.clone()]);
        dq_err
            .dequeues
            .push_back(Err(io::Error::other("dqbuf failed")));
        cases.push(dq_err);

        let mut q_err = FakeStream::new(vec![good_pixels]);
        q_err
            .dequeues
            .push_back(Ok(Some(meta(0, 0, uapi::V4L2_FIELD_NONE, 4))));
        q_err
            .enqueues
            .push_back(Err(io::Error::other("qbuf failed")));
        cases.push(q_err);

        for fake in cases {
            let mut slot = Some(fake);
            assert!(next_frame(&mut slot, &format, 4, Duration::from_millis(50)).is_err());
            assert!(slot.is_none());
            assert_eq!(
                next_frame(&mut slot, &format, 4, Duration::from_millis(50))
                    .unwrap_err()
                    .kind(),
                io::ErrorKind::NotConnected
            );
        }
    }

    #[test]
    fn node_capabilities_override_device_wide_flags() {
        let capture = uapi::V4L2_CAP_VIDEO_CAPTURE;
        let streaming = uapi::V4L2_CAP_STREAMING;
        let both = capture | streaming;
        assert!(check_capabilities(both, 0).is_ok());
        for missing in [
            0,
            capture,
            streaming,
            uapi::V4L2_CAP_META_CAPTURE | streaming,
        ] {
            assert!(check_capabilities(missing, both).is_err());
            assert!(check_capabilities(both | uapi::V4L2_CAP_DEVICE_CAPS, missing).is_err());
        }
    }

    #[test]
    fn rejects_inconsistent_dequeue_before_borrow_or_requeue() {
        assert!(check_dequeued(0, 1, 2).is_ok());
        assert!(check_dequeued(0, 2, 2).is_err());
        assert!(check_dequeued(uapi::V4L2_BUF_FLAG_QUEUED, 0, 1).is_err());
    }

    #[test]
    fn payload_stays_within_both_plane_and_format() {
        for (bytesused, length, data_offset, valid) in [
            (0, 8, 0, false),
            (8, 7, 0, false),
            (9, 9, 0, false),
            (8, 8, 1, false),
            (8, 8, 0, true),
        ] {
            let plane = PlaneUsage {
                bytesused,
                length,
                data_offset,
            };
            assert_eq!(payload_length(&plane, 8).is_ok(), valid, "{plane:?}");
        }
    }

    #[test]
    #[ignore = "requires consent and HOWDY_NEXT_VIDEO_INDEX for a physical camera"]
    fn live_capture() -> io::Result<()> {
        let index: u32 = std::env::var("HOWDY_NEXT_VIDEO_INDEX")
            .expect("specify camera index")
            .parse()
            .expect("numeric camera index");
        let device = format!("/dev/video{index}").parse().unwrap();
        let mut camera = Camera::open(&device, Rotate::Upright)?;
        eprintln!("video{index}: {:?}", camera.format);
        assert_eq!(
            camera.frame(Duration::MAX).unwrap_err().kind(),
            io::ErrorKind::InvalidInput
        );
        for _ in 0..=camera.stream.as_ref().unwrap().buffers.len() {
            let image = camera.frame(Duration::from_secs(2))?;
            assert!(!image.is_empty());
        }
        drop(camera.stream.take());
        assert_eq!(
            camera.frame(Duration::ZERO).unwrap_err().kind(),
            io::ErrorKind::NotConnected
        );
        // A retained mapping from the previous stream would keep the node busy.
        let reopened = Camera::open(&device, Rotate::Upright)?;
        reopened
            .stream
            .unwrap()
            .queue
            .stream_off()
            .map_err(io::Error::other)
    }
}
