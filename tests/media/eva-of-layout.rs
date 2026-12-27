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

// This is a single memory requirement, not the total working set.
fn main() {
    let mut args = std::env::args().skip(1);
    let value = match (args.next(), args.next(), args.next()) {
        (Some(w), Some(h), None) => w
            .parse()
            .ok()
            .zip(h.parse().ok())
            .and_then(|(w, h)| persist2(w, h)),
        _ => None,
    };
    if let Some(n) = value {
        println!("ofext_persist2_bytes={n}");
    } else {
        eprintln!(
            "expected OFExt width 128..1920 in steps of 4 and height 128..1440 in steps of 8"
        );
        std::process::exit(2);
    }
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
    }
}
#[test]
fn alignment_and_growth() {
    let mut cases = 0;
    for w in (128..=1920).step_by(4) {
        for h in (128..=1440).step_by(8) {
            let bytes = persist2(w, h).unwrap();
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
