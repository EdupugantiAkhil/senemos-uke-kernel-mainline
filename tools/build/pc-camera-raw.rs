// SPDX-License-Identifier: GPL-2.0-only
//! Offline plane planning for the two SFE860 RDI paths and CRE.
//! Layouts from MiCode camera-kernel 699fa15a (Qualcomm Innovation Center):
//! cam_sfe_bus_wr.c, cre_bus_rd.c, cre_bus_wr.c and cam_common_util.h.
//! No mapping or register writes. The owner must validate the request's
//! backing objects, exclusive access and fences before programming a device.

#[derive(Clone, Copy)]
pub struct Plane {
    // Stable identity of the backing object, independent of the IOMMU context.
    pub object: u64,
    pub iova: u64,
    pub bytes: u64,
    pub stride: u32,
}

impl Plane {
    fn end(self, row: u32, height: u16, limit: u64) -> Option<u64> {
        let span = u64::from(self.stride) * u64::from(height);
        let end = self.iova.checked_add(span)?;
        if self.object == 0
            || self.iova < 0x10_0000
            || end > limit
            || span > self.bytes
            || height == 0
            || self.stride < row
            || self.stride % 16 != 0
            || self.stride > 0xffffff
        {
            return None;
        }
        Some(end)
    }

    fn split(self) -> (u32, u8) {
        ((self.iova >> 8) as u32, self.iova as u8)
    }
}

#[derive(Debug, PartialEq)]
pub struct RawPath {
    pub sfe_words: u16,
    pub frame_increment: u32,
    pub read_width_bytes: u16,
    pub write_width_pixels: u16,
    pub unpack: u8,
    pub pack: u8,
    pub read_addr: (u32, u8),
    pub write_addr: (u32, u8),
}

// Unpacked plain16_10/12 or plain32_20 output. Refuse RAW14 here:
// SFE's line count in the donor differs from the MIPI payload length.
pub fn plan(
    engine: u8,
    width: u16,
    height: u16,
    bits: u8,
    sfe: Plane,
    read: Plane,
    write: Plane,
) -> Option<RawPath> {
    let (group, unpack, pack, output_bytes) = match bits {
        10 => (4, 0xd, 0x5, 2),
        12 => (2, 0xe, 0x6, 2),
        20 => (2, 0x13, 0x10, 4),
        _ => return None,
    };
    if engine > 1
        || width == 0
        || width % group != 0
        || sfe.object != read.object
        || read.object == write.object
        || sfe.stride != read.stride
    {
        return None;
    }
    let bytes = u32::from(width) * u32::from(bits) / 8;
    let words = bytes.div_ceil(16);
    let end = sfe.end(words * 16, height, 1 << 32)?;
    let inc = end - sfe.iova;
    // Expanded mode stores the frame increment in 256-byte units.
    if inc % 256 != 0 {
        return None;
    }
    // CRE's byte-addressable IO window ends before the top guard page range.
    let read_end = read.end(bytes, height, 0xfff0_0000)?;
    let write_end = write.end(u32::from(width) * output_bytes, height, 0xfff0_0000)?;
    if read.iova < write_end && write.iova < read_end {
        return None;
    }
    Some(RawPath {
        sfe_words: words.try_into().ok()?,
        frame_increment: (inc >> 8).try_into().ok()?,
        read_width_bytes: bytes.try_into().ok()?,
        write_width_pixels: width,
        unpack,
        pack,
        read_addr: read.split(),
        write_addr: write.split(),
    })
}

#[test]
fn fitted_raw_routes() {
    for (width, height, words) in [(4208, 3120, 329), (3272, 2460, 256), (2104, 1560, 165)] {
        let stride = (words * 16u32).next_multiple_of(256);
        let a = Plane {
            object: 1,
            iova: 0x10_0000,
            bytes: 1 << 26,
            stride,
        };
        let b = Plane {
            iova: 0x2000_0080,
            ..a
        };
        let c = Plane {
            object: 2,
            iova: 0x4000_0040,
            stride: 16384,
            ..a
        };
        for engine in 0..2 {
            let result = plan(engine, width, height, 10, a, b, c).unwrap();
            assert_eq!(u32::from(result.sfe_words), words);
            assert_eq!(result.read_width_bytes, width / 4 * 5);
            assert_eq!(result.frame_increment * 256, stride * u32::from(height));
            assert_eq!(result.read_addr, (0x20_0000, 128));
            assert_eq!(result.write_addr, (0x40_0000, 64));
            assert_eq!((result.unpack, result.pack), (13, 5));
        }
    }
}

#[test]
fn plane_ownership_and_bounds() {
    let a = Plane {
        object: 1,
        iova: 0x10_0000,
        bytes: 4096,
        stride: 256,
    };
    let c = Plane {
        object: 2,
        iova: 0x20_0000,
        ..a
    };
    let ok = |x, y, z| plan(0, 64, 16, 10, x, y, z).is_some();
    assert!(ok(a, a, c));
    for bad in [
        Plane {
            iova: u64::MAX,
            ..a
        },
        Plane { bytes: 4095, ..a },
        Plane { iova: 0, ..a },
        Plane { object: 0, ..a },
        Plane { stride: 64, ..a },
    ] {
        assert!(!ok(bad, a, c) && !ok(a, bad, c) && !ok(a, a, bad));
    }
    assert!(!ok(a, c, a));
    assert!(!ok(a, a, Plane { object: 1, ..c }));
    assert!(!ok(
        a,
        a,
        Plane {
            iova: a.iova + 4095,
            ..c
        }
    ));
    assert!(ok(
        a,
        a,
        Plane {
            iova: a.iova + 4096,
            ..c
        }
    ));
    assert!(!ok(
        a,
        a,
        Plane {
            iova: 0xffef_f001,
            ..c
        }
    ));
    assert!(ok(
        a,
        a,
        Plane {
            iova: 0xffef_f000,
            ..c
        }
    ));
    assert!(ok(
        Plane {
            iova: 0xffff_f000,
            ..a
        },
        a,
        c
    ));
    assert!(!ok(
        Plane {
            iova: 0xffff_f001,
            ..a
        },
        a,
        c
    ));
    assert!(plan(1, 64, 16, 12, a, a, c).is_some());
    assert!(plan(1, 64, 16, 20, a, a, c).is_some());
    assert!(plan(1, 64, 16, 14, a, a, c).is_none());
    assert!(plan(2, 64, 16, 10, a, a, c).is_none());
    assert!(plan(1, 63, 16, 10, a, a, c).is_none());
}
