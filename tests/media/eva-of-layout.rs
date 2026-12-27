// SPDX-License-Identifier: GPL-2.0-only
//! PC-only calculation for the OFExt sizing query. No descriptors or firmware commands.
#![forbid(unsafe_code)]
fn persist2(w: u32, h: u32) -> Option<u32> {
    if !(128..=1920).contains(&w) || w % 4 != 0 || !(128..=1440).contains(&h) || h % 8 != 0 {
        return None;
    }
    // SGM uses twelve individually aligned line buffers. The limits above
    // bound all products, including the two banks, within u32.
    let lines = [
        2048 * h,
        32 * h,
        72 * h,
        120 * h.div_ceil(10),
        224 * h,
        240 * h,
        28 * h,
        1536 * (h / 8),
        16 * h,
        32 * h,
        32 * h,
        1,
    ];
    let lb: u32 = lines.map(|n| n.next_multiple_of(256)).iter().sum();
    let first = (w / 2).next_multiple_of(256) * (h / 8).next_multiple_of(2);
    let second = w.next_multiple_of(256) * (h / 4);
    Some(
        2 * (lb.next_multiple_of(4096)
            + first.next_multiple_of(4096)
            + 2 * second.next_multiple_of(4096)),
    )
}

// Both image formats are linear NV12, so use the same pitch for Y and UV.
fn nv12(w: u32, h: u32) -> u32 {
    w.next_multiple_of(128) * (h.next_multiple_of(32) + h.div_ceil(2).next_multiple_of(16))
}

// One OFExt requirements profile only. The two input images use format 2,
// the scale shift is one and the optional type 44 buffer is absent.
// Requirement IDs are not firmware descriptor positions. Do not sum these
// as a physical working set or substitute them for the DME descriptors.
fn requirements(w: u32, h: u32) -> Option<[(u32, u32); 13]> {
    persist2(w, h)?;
    let session = persist2(1920, 1440)?;
    let image = nv12(w, h);
    let level = |n: u32, d| n.div_ceil(d).next_multiple_of(2);
    let pyramid = nv12(level(w, 4), level(h, 4)) + nv12(level(w, 8), level(h, 8));
    let half = ((w / 2).next_multiple_of(128) * (h / 2)).next_multiple_of(256);
    let grid = (w / 2).next_multiple_of(64) * (h / 2) * 4;
    let fine = (w / 4).next_multiple_of(32) * (h / 4) * 4;
    let coarse = w.div_ceil(16).next_multiple_of(16) * h.div_ceil(16) * 8;
    Some([
        (110, session),
        (2, image),
        (4, image),
        (3, pyramid),
        (28, pyramid),
        (68, 24),
        (66, 128),
        (67, 1840),
        (46, half),
        (47, half),
        (48, grid),
        (50, fine),
        (51, coarse),
    ])
}

fn main() {
    let mut args = std::env::args().skip(1);
    let value = match (args.next(), args.next(), args.next(), args.next()) {
        (Some(w), Some(h), option, None) if option.as_deref().is_none_or(|s| s == "--nv12") => w
            .parse()
            .ok()
            .zip(h.parse().ok())
            .and_then(|(w, h)| Some((persist2(w, h)?, requirements(w, h)?, option.is_some()))),
        _ => None,
    };
    if let Some((n, layout, detail)) = value {
        println!("ofext_persist2_bytes={n}");
        println!("ofext_session_persist2_bytes={}", layout[0].1);
        if detail {
            for (id, bytes) in layout {
                println!("id={id} bytes={bytes} alignment=4096");
            }
        }
    } else {
        eprintln!(
            "expected OFExt width 128..1920 in steps of 4 and height 128..1440 in steps of 8 [--nv12]"
        );
        std::process::exit(2);
    }
}
#[test]
fn nv12_half_scale_requirements() {
    let entries = requirements(1920, 1080).unwrap();
    assert_eq!(
        entries,
        [
            (110, 11755520),
            (2, 3133440),
            (4, 3133440),
            (3, 282624),
            (28, 282624),
            (68, 24),
            (66, 128),
            (67, 1840),
            (46, 552960),
            (47, 552960),
            (48, 2073600),
            (50, 518400),
            (51, 69632),
        ]
    );
    assert_ne!(entries[0].1, persist2(1920, 1080).unwrap());
}

#[test]
fn reference_dimensions() {
    for (w, h, bytes) in [
        (128, 128, 794624),
        (640, 480, 3260416),
        (1280, 720, 5292032),
        (1920, 1080, 8822784),
        (1920, 1440, 11755520),
    ] {
        assert_eq!(persist2(w, h), Some(bytes));
    }
}
#[test]
fn reject_incompatible_dimensions() {
    for (w, h) in [
        (0, 0),
        (1, 1),
        (124, 128),
        (128, 120),
        (1924, 1080),
        (134, 128),
        (320, 246),
        (1920, 1448),
        (3840, 2160),
        (u32::MAX, 1440),
        (1920, u32::MAX),
    ] {
        assert_eq!(persist2(w, h), None);
        assert_eq!(requirements(w, h), None);
    }
}
#[test]
fn alignment_and_growth() {
    let mut cases = 0;
    for w in (128..=1920).step_by(4) {
        for h in (128..=1440).step_by(8) {
            let bytes = persist2(w, h).unwrap();
            let entries = requirements(w, h).unwrap();
            assert_eq!(entries[0], (110, 11_755_520));
            assert!(entries[0].1 >= bytes);
            for (i, (id, len)) in entries.iter().enumerate() {
                assert!(*len > 0 && entries[..i].iter().all(|(other, _)| other != id));
            }
            assert!(bytes > 0 && bytes <= 11_755_520 && bytes % 8192 == 0);
            if w > 128 {
                assert!(bytes >= persist2(w - 4, h).unwrap());
            }
            if h > 128 {
                assert!(bytes >= persist2(w, h - 8).unwrap());
            }
            cases += 1;
        }
    }
    assert_eq!(cases, 74085);
}
