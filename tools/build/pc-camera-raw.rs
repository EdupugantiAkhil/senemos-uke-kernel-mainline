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
    // Width in pixels when the SFE write master packs the data, otherwise
    // the number of 128-bit words. CRE always consumes the MIPI byte count.
    pub wm_width: u16,
    pub wm_packer: u8,
    pub sfe_words: u16,
    pub frame_increment: u32,
    pub read_width_bytes: u16,
    pub write_width_pixels: u16,
    pub unpack: u8,
    pub pack: u8,
    pub read_addr: (u32, u8),
    pub write_addr: (u32, u8),
}

// Already packed RDI data. The plain RAW14 word count in the donor
// disagrees with the MIPI payload length, so this route refuses it.
pub fn plan(
    engine: u8,
    width: u16,
    height: u16,
    bits: u8,
    sfe: Plane,
    read: Plane,
    write: Plane,
) -> Option<RawPath> {
    line(engine, width, height, bits, false, [sfe, read, write])
}

// Full CSID860 uses the 880 RDI descriptors. Only RDI0..2 advertise
// RDI_UNPACK_MSB. The caller must confirm that this is the full CSID
// and that it negotiated unpacked MSB output, never a lite or bypass path.
// cam_ife_csid_hw_ver2_need_unpack_mipi -> cam_sfe_bus_config_rdi_wm.
pub fn plan_csid860_msb(
    engine: u8,
    rdi: u8,
    width: u16,
    height: u16,
    bits: u8,
    planes: [Plane; 3],
) -> Option<RawPath> {
    if rdi > 2 || !matches!(bits, 10 | 12 | 14) {
        return None;
    }
    line(engine, width, height, bits, true, planes)
}

fn line(
    engine: u8,
    width: u16,
    height: u16,
    bits: u8,
    msb: bool,
    [sfe, read, write]: [Plane; 3],
) -> Option<RawPath> {
    let (group, packer, unpack, pack, output_bytes) = match bits {
        10 => (4, 0xc, 0xd, 0x5, 2),
        12 => (2, 0xd, 0xe, 0x6, 2),
        14 if msb => (4, 0xe, 0xf, 0x7, 2),
        20 if !msb => (2, 0, 0x13, 0x10, 4),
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
    let wm_width = if msb {
        width.checked_next_multiple_of(8)?
    } else {
        words.try_into().ok()?
    };
    let written = if msb {
        u32::from(wm_width) * u32::from(bits) / 8
    } else {
        bytes
    };
    let end = sfe.end(written.next_multiple_of(16), height, 1 << 32)?;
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
        wm_width,
        wm_packer: if msb { packer } else { 0 },
        sfe_words: written.div_ceil(16).try_into().ok()?,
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
fn full_csid_msb_packing() {
    let src = Plane {
        object: 1,
        iova: 0x10_0000,
        bytes: 1 << 26,
        stride: 8192,
    };
    let dst = Plane {
        object: 2,
        iova: 0x1000_0000,
        stride: 8704,
        ..src
    };
    let planes = [src, src, dst];
    for engine in 0..2 {
        for rdi in 0..3 {
            for (bits, packer, unpack, pack) in [(10, 12, 13, 5), (12, 13, 14, 6), (14, 14, 15, 7)]
            {
                for width in [64, 68, 2104, 3272, 3280, 4208] {
                    let p = plan_csid860_msb(engine, rdi, width, 16, bits, planes).unwrap();
                    assert_eq!(p.wm_width, (width + 7) & !7);
                    assert_eq!((p.wm_packer, p.unpack, p.pack), (packer, unpack, pack));
                    assert_eq!(p.read_width_bytes, width / 4 * u16::from(bits) / 2);
                    assert_eq!(p.write_width_pixels, width);
                }
            }
        }
    }
    for (engine, rdi, width, bits) in [
        (2, 0, 64, 14),
        (0, 3, 64, 14),
        (0, 4, 64, 10),
        (0, 0, 66, 14),
        (0, 0, 64, 20),
        (0, 1, 65532, 10),
    ] {
        assert!(plan_csid860_msb(engine, rdi, width, 16, bits, planes).is_none());
    }
    // 36 RAW14 pixels fit 64 bytes, but the 40-pixel write spans 70.
    let short = Plane { stride: 64, ..src };
    assert!(plan_csid860_msb(0, 0, 36, 16, 14, [short, short, dst]).is_none());
    let padded = plan_csid860_msb(0, 0, 36, 16, 14, planes).unwrap();
    assert_eq!((padded.sfe_words, padded.read_width_bytes), (5, 63));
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
