// SPDX-License-Identifier: GPL-2.0-only
//! PC-only projection of the linear image and plane fields in the fitted
//! hfi_session_defs.h (same source and copyright as pc-camera-icp.rs).
//! This does not construct an IQ/CDM program or submit buffers. The IOMMU
//! owner must supply the actual per-device mappings and completion identity.

use crate::raw::Plane;
use core::num::NonZeroU32;

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Format {
    P010 = 19,
    Nv12 = 20,
}

#[derive(Clone, Copy)]
pub struct Picture {
    pub format: Format,
    pub width: u16,
    pub height: u16,
    // One linear allocation with UV directly after the padded luma extent.
    pub storage: Plane,
    pub lines: u16,
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Port {
    BpsFull,
    IpeInput,
    IpeDisplay,
    IpeVideo,
}

impl Port {
    fn offsets(self) -> (usize, usize, usize) {
        // Only the first IPE frameset is described here.
        match self {
            Self::BpsFull => (60, 40 + 16, 184),
            Self::IpeInput => (0, 112, 4592),
            Self::IpeDisplay => (8 * 60, 112 + 8 * 16, 4592),
            Self::IpeVideo => (9 * 60, 112 + 9 * 16, 4592),
        }
    }
}

fn put(out: &mut [u8], offset: usize, value: u32) {
    out[offset..offset + 4].copy_from_slice(&value.to_le_bytes());
}

impl Picture {
    fn planes(self) -> Option<[u32; 2]> {
        let plane = self.storage;
        let bytes = if self.format == Format::P010 { 2 } else { 1 };
        let luma = u64::from(self.lines) * u64::from(plane.stride);
        let extent = luma + luma / 2;
        if self.width == 0
            || self.height == 0
            || self.width % 2 != 0
            || self.height % 2 != 0
            || self.lines < self.height
            || self.lines % 2 != 0
            || plane.stride < u32::from(self.width) * bytes
            || plane.stride % 16 != 0
            || plane.object == 0
            || plane.bytes < extent
            || plane.iova % 4 != 0
            || plane.iova < 0xf950_0000
            || plane.iova.checked_add(extent)? > (1u64 << 32)
        {
            return None;
        }
        Some([plane.iova as u32, (plane.iova + luma) as u32])
    }

    // Only fill unclaimed image slots. Leave other fields and opaque
    // target settings untouched, including on validation failure.
    pub fn project(self, port: Port, config: &mut [u8], frame: &mut [u8]) -> bool {
        let Some([y, uv]) = self.planes() else {
            return false;
        };
        let (image, buf, required) = port.offsets();
        let cfg_size = if port == Port::BpsFull { 540 } else { 1028 };
        if config.len() < cfg_size
            || frame.len() != required
            || config[image..image + 60]
                .iter()
                .chain(&frame[buf..buf + 16])
                .any(|v| *v != 0)
        {
            return false;
        }
        put(config, image, self.format as u32);
        put(config, image + 4, self.width.into());
        put(config, image + 8, self.height.into());
        for i in 0..2 {
            put(config, image + 28 + 8 * i, self.storage.stride);
            put(config, image + 32 + 8 * i, u32::from(self.lines) >> i);
        }
        put(frame, buf, y);
        put(frame, buf + 4, uv);
        true
    }
}

// Match the already retired producer to the consumer mapping. Never copy a
// BPS IOVA into a different context, even when the underlying object is shared.
pub fn handoff(sent: NonZeroU32, retired: Option<NonZeroU32>, bps: Picture, ipe: Picture) -> bool {
    retired == Some(sent)
        && bps.storage.object == ipe.storage.object
        && bps.storage.bytes == ipe.storage.bytes
        && bps.storage.stride == ipe.storage.stride
        && bps.format == ipe.format
        && bps.width == ipe.width
        && bps.height == ipe.height
        && bps.lines == ipe.lines
        && bps.planes().is_some()
        && ipe.planes().is_some()
}

#[test]
fn fitted_plane_slots() {
    for (width, height) in [(1920u16, 1080u16), (3840, 2160), (4208, 3120)] {
        for format in [Format::P010, Format::Nv12] {
            let stride = u32::from(width) * if format == Format::P010 { 2 } else { 1 };
            let y = u64::from(height) * u64::from(stride);
            let storage = Plane {
                object: 21,
                iova: 0xf950_0000,
                bytes: y * 3 / 2,
                stride,
            };
            let pic = Picture {
                format,
                width,
                height,
                storage,
                lines: height,
            };
            for (port, image, buf, len) in [
                (Port::BpsFull, 60, 56, 184),
                (Port::IpeInput, 0, 112, 4592),
                (Port::IpeDisplay, 480, 240, 4592),
                (Port::IpeVideo, 540, 256, 4592),
            ] {
                let mut config = [0u8; 1028];
                let mut frame = [0u8; 4592];
                let mut bad = pic;
                bad.storage.bytes -= 1;
                assert!(!bad.project(port, &mut config, &mut frame[..len]));
                assert!(!pic.project(port, &mut config, &mut frame[..len - 1]));
                assert_eq!(frame, [0; 4592]);
                assert_eq!(config, [0; 1028]);
                assert!(pic.project(port, &mut config, &mut frame[..len]));
                assert_eq!(config[image], format as u8);
                assert_eq!(
                    &config[image + 40..image + 44],
                    &u32::from(height / 2).to_le_bytes()
                );
                assert_eq!(&frame[buf..buf + 4], &(storage.iova as u32).to_le_bytes());
                assert_eq!(
                    &frame[buf + 4..buf + 8],
                    &((storage.iova + y) as u32).to_le_bytes()
                );
                let before = (config, frame);
                assert!(!pic.project(port, &mut config, &mut frame[..len]));
                assert_eq!(before, (config, frame));
            }
            let mut input = pic;
            input.storage.iova += 0x100000;
            let id = NonZeroU32::new(7).unwrap();
            assert!(handoff(id, Some(id), pic, input));
            assert!(!handoff(id, None, pic, input));
            assert!(!handoff(id, NonZeroU32::new(6), pic, input));
            let mut alias = input;
            alias.storage.object += 1;
            assert!(!handoff(id, Some(id), pic, alias));
            for addr in [0xf94f_fffc, 0xffff_fff8, u64::MAX - 3] {
                input.storage.iova = addr;
                assert!(!handoff(id, Some(id), pic, input));
            }
        }
    }
}
