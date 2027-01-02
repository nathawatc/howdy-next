#![forbid(unsafe_code)]

use std::io::{self, ErrorKind};

use edgefirst_v4l2::uapi::{
    V4L2_COLORSPACE_JPEG, V4L2_COLORSPACE_REC709, V4L2_PIX_FMT_BGR24, V4L2_PIX_FMT_GREY,
    V4L2_PIX_FMT_MJPEG, V4L2_PIX_FMT_NV12, V4L2_PIX_FMT_RGB24, V4L2_PIX_FMT_YUYV,
    V4L2_YCBCR_ENC_709, V4L2_YCBCR_ENC_DEFAULT,
};
use image::RgbImage;
use yuv::{
    YuvBiPlanarImage, YuvConversionMode, YuvPackedImage, YuvRange, YuvStandardMatrix,
    yuv_nv12_to_rgb, yuyv422_to_rgb,
};
use zune_jpeg::{
    JpegDecoder,
    zune_core::{bytestream::ZCursor, colorspace::ColorSpace, options::DecoderOptions},
};

/// Decodable formats, best first: color before grey, common before bulky, and lossy last.
const PREFERENCE: [u32; 6] = [
    V4L2_PIX_FMT_YUYV,
    V4L2_PIX_FMT_NV12,
    V4L2_PIX_FMT_GREY,
    V4L2_PIX_FMT_RGB24,
    V4L2_PIX_FMT_BGR24,
    V4L2_PIX_FMT_MJPEG,
];
const MAX_DIMENSION: u32 = 8192;
const MAX_MJPEG_PIXELS: u32 = 4096 * 2160;

pub fn preferred(offered: &[u32]) -> Option<u32> {
    PREFERENCE
        .into_iter()
        .find(|format| offered.contains(format))
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
enum PixelFormat {
    Grey,
    Rgb,
    Bgr,
    Yuyv,
    Nv12,
    Mjpeg,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Format {
    encoding: PixelFormat,
    width: u32,
    height: u32,
    stride: u32,
    full_range: bool,
    bt709: bool,
}

impl Format {
    pub fn new(fourcc: u32, width: u32, height: u32, stride: u32) -> io::Result<Self> {
        if !(1..=MAX_DIMENSION).contains(&width) || !(1..=MAX_DIMENSION).contains(&height) {
            return Err(io::Error::new(
                ErrorKind::InvalidInput,
                "unsupported frame dimensions",
            ));
        }

        let encoding = match fourcc {
            V4L2_PIX_FMT_GREY => PixelFormat::Grey,
            V4L2_PIX_FMT_RGB24 => PixelFormat::Rgb,
            V4L2_PIX_FMT_BGR24 => PixelFormat::Bgr,
            V4L2_PIX_FMT_YUYV if width.is_multiple_of(2) => PixelFormat::Yuyv,
            V4L2_PIX_FMT_NV12 if width.is_multiple_of(2) && height.is_multiple_of(2) => {
                PixelFormat::Nv12
            }
            V4L2_PIX_FMT_MJPEG if width * height <= MAX_MJPEG_PIXELS => PixelFormat::Mjpeg,
            _ => {
                return Err(io::Error::new(
                    ErrorKind::InvalidInput,
                    "unsupported pixel format",
                ));
            }
        };

        let format = Self {
            encoding,
            width,
            height,
            stride,
            full_range: false,
            bt709: false,
        };
        let row = format.row_bytes();
        if encoding != PixelFormat::Mjpeg
            && !(row..=MAX_DIMENSION * (row / width)).contains(&stride)
        {
            return Err(io::Error::new(
                ErrorKind::InvalidInput,
                "invalid raw frame stride",
            ));
        }
        Ok(format)
    }

    /// Apply V4L2's documented defaults: limited range and BT.601 unless the driver says otherwise.
    pub fn with_color(mut self, colorspace: u32, encoding: u32, quantization: u32) -> Self {
        // linux/videodev2.h `v4l2_quantization`, absent from edgefirst's bindings.
        const FULL_RANGE: u32 = 1;
        const DEFAULT: u32 = 0;
        self.full_range = quantization == FULL_RANGE
            || quantization == DEFAULT && colorspace == V4L2_COLORSPACE_JPEG;
        self.bt709 = encoding == u32::from(V4L2_YCBCR_ENC_709)
            || encoding == u32::from(V4L2_YCBCR_ENC_DEFAULT)
                && colorspace == V4L2_COLORSPACE_REC709;
        self
    }

    pub const fn accepts_capacity(&self, size: usize) -> bool {
        match self.encoding {
            PixelFormat::Mjpeg => size > 0 && size <= (MAX_MJPEG_PIXELS * 3) as usize,
            _ => size >= self.raw_bytes() && size <= (MAX_DIMENSION * MAX_DIMENSION * 3) as usize,
        }
    }

    const fn row_bytes(&self) -> u32 {
        match self.encoding {
            PixelFormat::Grey | PixelFormat::Nv12 => self.width,
            PixelFormat::Yuyv => self.width * 2,
            PixelFormat::Rgb | PixelFormat::Bgr => self.width * 3,
            PixelFormat::Mjpeg => 0,
        }
    }

    /// Bytes a raw frame needs. The last row may omit stride padding only outside the YUV
    /// converter, which rejects or silently skips a short final row.
    const fn raw_bytes(&self) -> usize {
        let bytes = match self.encoding {
            PixelFormat::Yuyv => self.height * self.stride,
            PixelFormat::Nv12 => (self.height + self.height / 2) * self.stride,
            _ => (self.height - 1) * self.stride + self.row_bytes(),
        };
        bytes as usize
    }

    pub fn decode(&self, bytes: &[u8]) -> io::Result<RgbImage> {
        if self.encoding == PixelFormat::Mjpeg {
            return self.decode_mjpeg(bytes);
        }
        let bytes = bytes
            .get(..self.raw_bytes())
            .ok_or_else(|| io::Error::new(ErrorKind::UnexpectedEof, "truncated raw frame"))?;
        match self.encoding {
            PixelFormat::Grey => Ok(self.decode_pixels(bytes, |[y]| [y; 3])),
            PixelFormat::Rgb => Ok(self.decode_pixels(bytes, |rgb| rgb)),
            PixelFormat::Bgr => Ok(self.decode_pixels(bytes, |[b, g, r]| [r, g, b])),
            _ => self.decode_yuv(bytes),
        }
    }

    fn decode_pixels<const N: usize>(
        &self,
        bytes: &[u8],
        rgb: impl Fn([u8; N]) -> [u8; 3],
    ) -> RgbImage {
        RgbImage::from_fn(self.width, self.height, |x, y| {
            let start = y as usize * self.stride as usize + x as usize * N;
            image::Rgb(rgb(std::array::from_fn(|i| bytes[start + i])))
        })
    }

    fn decode_yuv(&self, bytes: &[u8]) -> io::Result<RgbImage> {
        let (width, height, stride) = (self.width, self.height, self.stride);
        let range = if self.full_range {
            YuvRange::Full
        } else {
            YuvRange::Limited
        };
        let matrix = if self.bt709 {
            YuvStandardMatrix::Bt709
        } else {
            YuvStandardMatrix::Bt601
        };
        let mut image = RgbImage::new(width, height);
        if self.encoding == PixelFormat::Yuyv {
            let packed = YuvPackedImage {
                yuy: bytes,
                yuy_stride: stride,
                width,
                height,
            };
            yuyv422_to_rgb(&packed, image.as_mut(), width * 3, range, matrix)
        } else {
            let (y_plane, uv_plane) = bytes.split_at((stride * height) as usize);
            let planes = YuvBiPlanarImage {
                y_plane,
                y_stride: stride,
                uv_plane,
                uv_stride: stride,
                width,
                height,
            };
            let mode = YuvConversionMode::Balanced;
            yuv_nv12_to_rgb(&planes, image.as_mut(), width * 3, range, matrix, mode)
        }
        .map_err(|error| io::Error::new(ErrorKind::InvalidData, error))?;
        Ok(image)
    }

    fn decode_mjpeg(&self, bytes: &[u8]) -> io::Result<RgbImage> {
        // image's JPEG adapter enables recovery even for incomplete camera scans.
        let options = DecoderOptions::default()
            .set_strict_mode(true)
            .set_max_width(self.width as usize)
            .set_max_height(self.height as usize)
            .jpeg_set_max_scans(1)
            .jpeg_set_max_metadata_size(64 * 1024)
            .jpeg_set_out_colorspace(ColorSpace::RGB);
        let mut decoder = JpegDecoder::new_with_options(ZCursor::new(bytes), options);
        let invalid = |error| io::Error::new(ErrorKind::InvalidData, error);
        decoder.decode_headers().map_err(invalid)?;
        // Whole-frame coefficients mean progressive scans or a first scan missing components.
        if decoder.buffers_all_coefficients() != Some(false)
            || !decoder.info().is_some_and(|info| {
                info.sof.is_sequential_dct()
                    && matches!(info.components, 1 | 3)
                    && u32::from(info.width) == self.width
                    && u32::from(info.height) == self.height
            })
        {
            return Err(io::Error::new(
                ErrorKind::InvalidData,
                "unsupported MJPEG header",
            ));
        }
        let mut image = RgbImage::new(self.width, self.height);
        decoder.decode_into(image.as_mut()).map_err(invalid)?;
        Ok(image)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_best_decodable_format_is_chosen_from_any_offer() {
        const H264: u32 = u32::from_le_bytes(*b"H264");
        for (offered, expected) in [
            (&[][..], None),
            (&[H264], None),
            (&[V4L2_PIX_FMT_GREY], Some(V4L2_PIX_FMT_GREY)),
            (&[H264, V4L2_PIX_FMT_MJPEG], Some(V4L2_PIX_FMT_MJPEG)),
            (
                &[
                    V4L2_PIX_FMT_MJPEG,
                    H264,
                    V4L2_PIX_FMT_GREY,
                    V4L2_PIX_FMT_YUYV,
                ],
                Some(V4L2_PIX_FMT_YUYV),
            ),
        ] {
            assert_eq!(preferred(offered), expected);
        }
        for format in PREFERENCE {
            Format::new(format, 640, 480, 640 * 3).unwrap();
        }
    }

    #[test]
    fn grey_decodes_padded_rows() {
        let format = Format::new(V4L2_PIX_FMT_GREY, 2, 2, 3).expect("valid format");
        let image = format.decode(&[10, 20, 255, 30, 40]).expect("valid frame");
        assert_eq!(
            image.as_raw(),
            &[10, 10, 10, 20, 20, 20, 30, 30, 30, 40, 40, 40]
        );
    }

    #[test]
    fn rejects_invalid_dimensions_stride_and_truncation() {
        for (width, height, stride) in [
            (0, 2, 2),
            (2, 0, 2),
            (2, 2, 1),
            (8193, 1, 8193),
            (2, 8193, 2),
            (2, 2, 8193),
            (2, 2, u32::MAX),
        ] {
            assert!(Format::new(V4L2_PIX_FMT_GREY, width, height, stride).is_err());
        }
        assert!(Format::new(0, 2, 2, 2).is_err());
        let format = Format::new(V4L2_PIX_FMT_GREY, 2, 2, 3).expect("valid format");
        assert_eq!(
            format
                .decode(&[1, 2, 0, 3])
                .expect_err("truncated frame")
                .kind(),
            ErrorKind::UnexpectedEof
        );
    }

    #[test]
    fn packed_rgb_and_bgr_decode_padded_rows() {
        for (fourcc, bytes) in [
            (V4L2_PIX_FMT_RGB24, [1, 2, 3, 0, 4, 5, 6]),
            (V4L2_PIX_FMT_BGR24, [3, 2, 1, 0, 6, 5, 4]),
        ] {
            let format = Format::new(fourcc, 1, 2, 4).unwrap();
            assert_eq!(format.decode(&bytes).unwrap().as_raw(), &[1, 2, 3, 4, 5, 6]);
            assert!(format.decode(&bytes[..6]).is_err());
            assert!(Format::new(fourcc, 1, 2, 2).is_err());
        }
    }

    #[test]
    fn yuv_formats_honor_layout_range_and_matrix() {
        // Two padded rows of one color.
        let yuyv = Format::new(V4L2_PIX_FMT_YUYV, 2, 2, 6).unwrap();
        let nv12 = Format::new(V4L2_PIX_FMT_NV12, 2, 2, 4).unwrap();
        let frame = |luma: u8, cb: u8, cr: u8| {
            (
                [luma, cb, luma, cr, 0, 0, luma, cb, luma, cr, 0, 0],
                [luma, luma, 0, 0, luma, luma, 0, 0, cb, cr, 0, 0],
            )
        };
        let near = |image: &RgbImage, expected: [u8; 3]| {
            assert_eq!(image.dimensions(), (2, 2));
            for pixel in image.pixels() {
                for (actual, expected) in pixel.0.into_iter().zip(expected) {
                    assert!(actual.abs_diff(expected) <= 2, "{pixel:?} != {expected}");
                }
            }
        };
        // colorspace, encoding, quantization, (Y, Cb, Cr), RGB from the BT.601 and BT.709 equations.
        for (color, (luma, cb, cr), expected) in [
            ((8, 1, 0), (16, 128, 128), [0, 0, 0]),
            ((8, 1, 0), (235, 128, 128), [255, 255, 255]),
            ((8, 1, 0), (81, 90, 240), [255, 0, 0]),
            ((8, 0, 0), (81, 90, 240), [255, 0, 0]),
            ((8, 2, 0), (63, 102, 240), [255, 0, 0]),
            ((V4L2_COLORSPACE_REC709, 0, 0), (63, 102, 240), [255, 0, 0]),
            // What the driver states wins over the default of the color space.
            ((V4L2_COLORSPACE_REC709, 1, 0), (81, 90, 240), [255, 0, 0]),
            ((V4L2_COLORSPACE_JPEG, 0, 2), (235, 128, 128), [255; 3]),
            ((V4L2_COLORSPACE_JPEG, 0, 2), (16, 128, 128), [0; 3]),
            ((8, 1, 1), (76, 85, 255), [254, 0, 0]),
            ((8, 1, 1), (40, 128, 128), [40; 3]),
            ((V4L2_COLORSPACE_JPEG, 0, 0), (40, 128, 128), [40; 3]),
        ] {
            let (packed, planar) = frame(luma, cb, cr);
            let (colorspace, encoding, quantization) = color;
            near(
                &yuyv
                    .with_color(colorspace, encoding, quantization)
                    .decode(&packed)
                    .unwrap(),
                expected,
            );
            near(
                &nv12
                    .with_color(colorspace, encoding, quantization)
                    .decode(&planar)
                    .unwrap(),
                expected,
            );
        }
        for format in [yuyv, nv12] {
            assert!(format.accepts_capacity(12));
            assert!(!format.accepts_capacity(11));
            assert_eq!(
                format.decode(&[0; 11]).unwrap_err().kind(),
                ErrorKind::UnexpectedEof
            );
        }
        // Subsampled chroma needs whole pairs of pixels.
        assert!(Format::new(V4L2_PIX_FMT_YUYV, 3, 2, 6).is_err());
        assert!(Format::new(V4L2_PIX_FMT_NV12, 3, 2, 4).is_err());
        assert!(Format::new(V4L2_PIX_FMT_NV12, 2, 3, 4).is_err());
        assert!(Format::new(V4L2_PIX_FMT_YUYV, 2, 2, 3).is_err());
    }

    #[test]
    fn mjpeg_checks_dimensions_and_preserves_color() {
        let mut buffer = io::Cursor::new(Vec::new());
        let source = RgbImage::from_pixel(2, 1, image::Rgb([240, 20, 10]));
        image::DynamicImage::ImageRgb8(source)
            .write_to(&mut buffer, image::ImageFormat::Jpeg)
            .expect("encode synthetic JPEG");
        let jpeg = buffer.into_inner();
        let format = Format::new(V4L2_PIX_FMT_MJPEG, 2, 1, 0).expect("valid format");
        let decoded = format.decode(&jpeg).expect("valid JPEG");
        let pixel = decoded.get_pixel(0, 0).0;
        assert!(pixel[0] > pixel[1] && pixel[0] > pixel[2]);
        for (width, height) in [(1, 2), (1, 1), (4, 1), (2, 2)] {
            let other = Format::new(V4L2_PIX_FMT_MJPEG, width, height, 0).unwrap();
            assert!(other.decode(&jpeg).is_err(), "{width}x{height}");
        }
        assert!(format.decode(b"not jpeg\xff\xd9").is_err());
        assert!(format.decode(&jpeg[..jpeg.len() - 2]).is_err());
        let mut early_end = jpeg;
        let scan = early_end
            .windows(2)
            .position(|pair| pair == [0xff, 0xda])
            .unwrap();
        let header = u16::from_be_bytes([early_end[scan + 2], early_end[scan + 3]]);
        let mut luma = io::Cursor::new(Vec::new());
        image::DynamicImage::ImageLuma8(image::GrayImage::from_pixel(2, 1, image::Luma([90])))
            .write_to(&mut luma, image::ImageFormat::Jpeg)
            .unwrap();
        let luma = luma.into_inner();
        // Infrared cameras can send frames without chroma.
        for value in format.decode(&luma).unwrap().into_raw() {
            assert!(value.abs_diff(90) <= 2, "{value}");
        }
        let luma_scan = luma
            .windows(2)
            .position(|pair| pair == [0xff, 0xda])
            .unwrap();
        let incomplete = [&early_end[..scan], &luma[luma_scan..]].concat();
        assert!(format.decode(&incomplete).is_err(), "missing chroma scans");
        early_end.truncate(scan + 2 + usize::from(header));
        early_end.extend([0xff, 0xd9]);
        assert!(format.decode(&early_end).is_err());
    }

    #[test]
    fn reject_impossible_or_unbounded_buffers() {
        let grey = Format::new(V4L2_PIX_FMT_GREY, 2, 2, 3).unwrap();
        assert!(!grey.accepts_capacity(4));
        assert!(grey.accepts_capacity(5));
        assert!(!grey.accepts_capacity(usize::MAX));
        let mjpeg = Format::new(V4L2_PIX_FMT_MJPEG, 4096, 2160, 0).unwrap();
        assert!(!mjpeg.accepts_capacity(0));
        assert!(!mjpeg.accepts_capacity(usize::MAX));
        assert!(Format::new(V4L2_PIX_FMT_MJPEG, 4096, 2161, 0).is_err());
    }
}
