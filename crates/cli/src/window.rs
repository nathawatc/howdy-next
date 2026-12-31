use crate::{Result, overlay};
use image::{RgbImage, imageops::FilterType};
use softbuffer::{Context, Surface};
use std::{
    io,
    num::NonZeroU32,
    sync::Arc,
    thread,
    time::{Duration, Instant},
};
use winit::{
    application::ApplicationHandler,
    dpi::PhysicalSize,
    event::{ElementState, MouseButton, WindowEvent},
    event_loop::{ActiveEventLoop, ControlFlow, EventLoop, EventLoopProxy},
    keyboard::{Key, KeyCode, NamedKey, PhysicalKey},
    window::{Window, WindowId},
};

const SLOW_INTERVAL: Duration = Duration::from_millis(500);
const NORMAL_INTERVAL: Duration = Duration::from_millis(16);
const HEARTBEAT_INTERVAL: Duration = Duration::from_secs(2);

type FrameEvent = io::Result<(RgbImage, String)>;

pub fn run(
    mut request_frame: impl FnMut() -> io::Result<()>,
    mut heartbeat: impl FnMut() -> io::Result<()>,
    mut stop: impl FnMut(bool),
    recv_frame: impl FnMut() -> io::Result<(RgbImage, String)> + Send + 'static,
) -> Result<()> {
    let event_loop = EventLoop::<FrameEvent>::with_user_event().build()?;
    let proxy = event_loop.create_proxy();
    let reader = spawn_reader(recv_frame, proxy);
    let mut app = Preview::new(&mut request_frame, &mut heartbeat, &mut stop);
    let loop_result = event_loop.run_app(&mut app);
    app.finish(loop_result);
    let _ = reader.join();
    app.result
}

fn spawn_reader(
    mut recv_frame: impl FnMut() -> io::Result<(RgbImage, String)> + Send + 'static,
    proxy: EventLoopProxy<FrameEvent>,
) -> thread::JoinHandle<()> {
    thread::spawn(move || {
        loop {
            let next = recv_frame();
            let failed = next.is_err();
            if proxy.send_event(next).is_err() || failed {
                break;
            }
        }
    })
}

struct Preview<'a> {
    request_frame: &'a mut dyn FnMut() -> io::Result<()>,
    heartbeat: &'a mut dyn FnMut() -> io::Result<()>,
    stop: &'a mut dyn FnMut(bool),
    stopped: bool,
    surface: Option<Surface<Arc<Window>, Arc<Window>>>,
    size: PhysicalSize<u32>,
    slow: bool,
    in_flight: bool,
    pending: Option<(RgbImage, String)>,
    frame_started: Instant,
    next_frame: Instant,
    result: Result<()>,
    heartbeat_deadline: Instant,
}

impl<'a> Preview<'a> {
    fn new(
        request_frame: &'a mut dyn FnMut() -> io::Result<()>,
        heartbeat: &'a mut dyn FnMut() -> io::Result<()>,
        stop: &'a mut dyn FnMut(bool),
    ) -> Self {
        let now = Instant::now();
        Self {
            request_frame,
            heartbeat,
            stop,
            stopped: false,
            surface: None,
            size: PhysicalSize::default(),
            slow: false,
            in_flight: false,
            pending: None,
            frame_started: now,
            next_frame: now,
            result: Ok(()),
            heartbeat_deadline: now + HEARTBEAT_INTERVAL,
        }
    }

    fn stop_channel(&mut self) {
        if !self.stopped {
            self.stopped = true;
            (self.stop)(self.result.is_ok());
        }
    }

    fn finish<E: std::error::Error + 'static>(&mut self, loop_result: std::result::Result<(), E>) {
        if !self.stopped
            && self.result.is_ok()
            && let Err(error) = loop_result
        {
            self.result = Err(error.into());
        }
        self.stop_channel();
    }

    fn close(&mut self, event_loop: &ActiveEventLoop) {
        self.stop_channel();
        event_loop.exit();
    }

    fn resume(&mut self, event_loop: &ActiveEventLoop) -> Result<()> {
        if self.surface.is_none() {
            let window = Arc::new(
                event_loop
                    .create_window(Window::default_attributes().with_title("Howdy preview"))?,
            );
            let context = Context::new(Arc::clone(&window))?;
            let surface = Surface::new(&context, window)?;
            self.size = surface.window().inner_size();
            surface.window().request_redraw();
            self.surface = Some(surface);
        }
        Ok(())
    }

    fn handle(&mut self, event_loop: &ActiveEventLoop, result: Result<()>) {
        if let Err(error) = result {
            self.result = Err(error);
            self.close(event_loop);
        }
    }

    fn maybe_request(&mut self, now: Instant) -> Result<()> {
        if can_request(
            self.surface.is_some(),
            self.size,
            self.in_flight,
            self.pending.is_some(),
            now,
            self.next_frame,
        ) {
            (self.request_frame)()?;
            self.in_flight = true;
            self.frame_started = now;
            self.heartbeat_deadline = now + HEARTBEAT_INTERVAL;
        }
        Ok(())
    }

    fn draw(&mut self, event_loop: &ActiveEventLoop) -> Result<()> {
        let Some(surface) = self.surface.as_mut() else {
            return Ok(());
        };
        let (Some(width), Some(height)) = (
            NonZeroU32::new(self.size.width),
            NonZeroU32::new(self.size.height),
        ) else {
            event_loop.set_control_flow(ControlFlow::WaitUntil(self.heartbeat_deadline));
            return Ok(());
        };
        let Some((mut image, title)) = self.pending.take() else {
            self.maybe_request(Instant::now())?;
            return Ok(());
        };
        if image.width() == 0 || image.height() == 0 {
            return Err(io::Error::other("preview frame has zero dimensions").into());
        }
        if self.slow {
            overlay::slow_mode(&mut image);
        }
        let expected = (self.size.width as usize)
            .checked_mul(self.size.height as usize)
            .filter(|&pixels| pixels <= 8192 * 8192)
            .ok_or("unsupported preview window dimensions")?;
        surface.resize(width, height)?;
        let window = Arc::clone(surface.window());
        let mut buffer = surface.buffer_mut()?;
        if buffer.len() != expected {
            return Err(io::Error::other("renderer returned an invalid buffer size").into());
        }
        window.set_title(&title);
        render(image, self.size.width, self.size.height, &mut buffer);
        window.pre_present_notify();
        buffer.present()?;
        self.next_frame = self.frame_started + interval(self.slow);
        self.heartbeat_deadline = Instant::now() + HEARTBEAT_INTERVAL;
        event_loop.set_control_flow(ControlFlow::WaitUntil(self.next_frame));
        Ok(())
    }
}

impl ApplicationHandler<FrameEvent> for Preview<'_> {
    fn resumed(&mut self, event_loop: &ActiveEventLoop) {
        if !running(event_loop.exiting(), &self.result) {
            return;
        }
        let result = self.resume(event_loop);
        self.handle(event_loop, result);
    }

    fn user_event(&mut self, event_loop: &ActiveEventLoop, event: FrameEvent) {
        if !running(event_loop.exiting(), &self.result) {
            return;
        }
        self.in_flight = false;
        match event {
            Ok(frame) => {
                self.pending = Some(frame);
                if let Some(surface) = &self.surface {
                    surface.window().request_redraw();
                }
            }
            Err(error) => self.handle(event_loop, Err(error.into())),
        }
    }

    fn window_event(&mut self, event_loop: &ActiveEventLoop, _: WindowId, event: WindowEvent) {
        if !running(event_loop.exiting(), &self.result) {
            return;
        }
        let result = match event {
            WindowEvent::CloseRequested => {
                self.close(event_loop);
                Ok(())
            }
            WindowEvent::Resized(size) => {
                self.size = size;
                if let Some(surface) = &self.surface {
                    surface.window().request_redraw();
                }
                Ok(())
            }
            WindowEvent::RedrawRequested => self.draw(event_loop),
            WindowEvent::KeyboardInput { event, .. }
                if event.state == ElementState::Pressed
                    && quits(&event.logical_key, event.physical_key) =>
            {
                self.close(event_loop);
                Ok(())
            }
            WindowEvent::MouseInput {
                state: ElementState::Pressed,
                button: MouseButton::Left,
                ..
            } => {
                self.slow = !self.slow;
                self.next_frame = Instant::now() + interval(self.slow);
                event_loop.set_control_flow(ControlFlow::WaitUntil(self.next_frame));
                Ok(())
            }
            _ => Ok(()),
        };
        self.handle(event_loop, result);
    }

    fn about_to_wait(&mut self, event_loop: &ActiveEventLoop) {
        if !running(event_loop.exiting(), &self.result) {
            return;
        }
        let now = Instant::now();
        if now >= self.heartbeat_deadline {
            if let Err(error) = (self.heartbeat)() {
                self.handle(event_loop, Err(error.into()));
                return;
            }
            self.heartbeat_deadline = now + HEARTBEAT_INTERVAL;
        }
        let result = self.maybe_request(now);
        self.handle(event_loop, result);
        if !running(event_loop.exiting(), &self.result) {
            return;
        }
        let frame_deadline = (!self.in_flight && self.surface.is_some() && renderable(self.size))
            .then_some(self.next_frame);
        event_loop.set_control_flow(ControlFlow::WaitUntil(next_deadline(
            now,
            frame_deadline,
            self.heartbeat_deadline,
        )));
    }
}

/// Q by letter or by position, since a non-Latin layout such as Thai reports another letter.
fn quits(logical: &Key, physical: PhysicalKey) -> bool {
    physical == PhysicalKey::Code(KeyCode::KeyQ)
        || match logical {
            Key::Character(key) => key.eq_ignore_ascii_case("q"),
            key => *key == Key::Named(NamedKey::Escape),
        }
}

fn can_request(
    has_surface: bool,
    size: PhysicalSize<u32>,
    in_flight: bool,
    has_pending: bool,
    now: Instant,
    next_frame: Instant,
) -> bool {
    has_surface && renderable(size) && !in_flight && !has_pending && now >= next_frame
}

const fn renderable(size: PhysicalSize<u32>) -> bool {
    size.width > 0 && size.height > 0
}

const fn running(exiting: bool, result: &Result<()>) -> bool {
    !exiting && result.is_ok()
}

fn next_deadline(now: Instant, frame: Option<Instant>, heartbeat: Instant) -> Instant {
    frame
        .filter(|deadline| *deadline > now)
        .map_or(heartbeat, |deadline| deadline.min(heartbeat))
}

const fn interval(slow: bool) -> Duration {
    if slow { SLOW_INTERVAL } else { NORMAL_INTERVAL }
}

fn render(image: RgbImage, width: u32, height: u32, output: &mut [u32]) {
    let resized = image::DynamicImage::ImageRgb8(image)
        .resize(width, height, FilterType::Nearest)
        .into_rgb8();
    let (draw_width, draw_height) = resized.dimensions();
    let left = (width - draw_width) / 2;
    let top = (height - draw_height) / 2;
    output.fill(0);
    for y in 0..draw_height {
        for x in 0..draw_width {
            let [red, green, blue] = resized.get_pixel(x, y).0;
            let index = ((top + y) as usize) * (width as usize) + (left + x) as usize;
            if let Some(pixel) = output.get_mut(index) {
                *pixel = (u32::from(red) << 16) | (u32::from(green) << 8) | u32::from(blue);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn render_letterboxes_a_wide_image() {
        let image = RgbImage::from_fn(2, 1, |x, _| {
            if x == 0 {
                image::Rgb([255, 0, 0])
            } else {
                image::Rgb([0, 0, 255])
            }
        });
        let mut output = [u32::MAX; 16];
        render(image, 4, 4, &mut output);
        assert_eq!(
            output,
            [
                0,
                0,
                0,
                0,
                0x00ff_0000,
                0x00ff_0000,
                255,
                255,
                0x00ff_0000,
                0x00ff_0000,
                255,
                255,
                0,
                0,
                0,
                0,
            ]
        );
    }

    #[test]
    fn render_letterboxes_a_tall_image() {
        let image = RgbImage::from_pixel(1, 2, image::Rgb([0, 0, 255]));
        let mut output = [u32::MAX; 16];
        render(image, 4, 4, &mut output);
        assert_eq!(output, [[0, 255, 255, 0]; 4].as_flattened());
    }

    #[test]
    fn q_quits_on_any_layout() {
        let key = |text: &str| Key::Character(text.into());
        for (logical, code, expected) in [
            (key("q"), KeyCode::KeyQ, true),
            (key("Q"), KeyCode::KeyQ, true),
            (key("ๆ"), KeyCode::KeyQ, true),
            (key("q"), KeyCode::KeyA, true),
            (Key::Named(NamedKey::Escape), KeyCode::Escape, true),
            (Key::Named(NamedKey::Enter), KeyCode::Enter, false),
            (key("a"), KeyCode::KeyA, false),
        ] {
            assert_eq!(quits(&logical, PhysicalKey::Code(code)), expected);
        }
    }

    #[test]
    fn slow_mode_toggles_between_normal_and_half_second_intervals() {
        assert_eq!(interval(false), Duration::from_millis(16));
        assert_eq!(interval(true), Duration::from_millis(500));
    }

    #[test]
    fn heartbeat_deadline_wakes_when_frames_are_not_ready() {
        let now = Instant::now();
        let frame = now + Duration::from_millis(16);
        let heartbeat = now + HEARTBEAT_INTERVAL;
        assert_eq!(next_deadline(now, Some(frame), heartbeat), frame);
        assert_eq!(next_deadline(now, None, heartbeat), heartbeat);
        // A frame that is already due must not turn the wait into a busy loop.
        assert_eq!(next_deadline(now, Some(now), heartbeat), heartbeat);
        assert_eq!(HEARTBEAT_INTERVAL, Duration::from_secs(2));
    }

    #[test]
    fn frame_requests_stop_on_failure_exit_or_zero_size() {
        let now = Instant::now();
        assert!(renderable(PhysicalSize::new(10, 10)));
        assert!(!renderable(PhysicalSize::new(0, 10)));
        let size = PhysicalSize::new(10, 10);
        assert!(can_request(true, size, false, false, now, now));
        assert!(!can_request(false, size, false, false, now, now));
        // At most one in-flight frame request at a time.
        assert!(!can_request(true, size, true, false, now, now));
        assert!(!can_request(true, size, false, true, now, now));
        // Slow mode waits for its interval.
        let next = now + interval(true);
        assert!(!can_request(true, size, false, false, now, next));
        let failed: Result<()> = Err("failed".into());
        assert!(running(false, &Ok(())));
        assert!(!running(false, &failed));
        assert!(!running(true, &Ok(())));
    }

    #[test]
    fn finish_reports_clean_and_error_outcomes_idempotently() {
        let mut calls = Vec::new();
        let mut req = || Ok(());
        let mut hb = || Ok(());
        let mut stop = |clean| calls.push(clean);
        let mut app = Preview::new(&mut req, &mut hb, &mut stop);
        app.finish(Ok::<(), io::Error>(()));
        app.finish(Err(io::Error::other("late")));
        assert!(app.result.is_ok());
        drop(app);
        assert_eq!(calls, [true]);

        // An event-loop error while app.result is still Ok must signal unclean stop (D, not Q).
        let mut calls = Vec::new();
        let mut stop = |clean| calls.push(clean);
        let mut app = Preview::new(&mut req, &mut hb, &mut stop);
        app.finish(Err(io::Error::other("display lost")));
        assert!(app.result.is_err());
        app.stop_channel();
        drop(app);
        assert_eq!(calls, [false]);

        // An existing app error keeps clean == false and preserves the first error.
        let mut calls = Vec::new();
        let mut stop = |clean| calls.push(clean);
        let mut app = Preview::new(&mut req, &mut hb, &mut stop);
        app.result = Err("surface failed".into());
        app.finish(Err(io::Error::other("late")));
        assert_eq!(
            app.result.as_ref().unwrap_err().to_string(),
            "surface failed"
        );
        drop(app);
        assert_eq!(calls, [false]);
    }
}
