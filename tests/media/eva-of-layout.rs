// SPDX-License-Identifier: GPL-2.0-only
//! Offline OFExt sizing and frame inspection. No device or firmware access.
#![forbid(unsafe_code)]
use std::io::Read;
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

// Single pass, linear NV12 at half scale, confidence and SLIC enabled.
// GME and SLIC are mutually exclusive. Source and reference contexts
// alternate between frames and have identical sizes. Persist2 is separate.
const FRAME_HEADER: usize = 16 * 4;
const DESCRIPTOR: usize = 11 * 4;
const FRAME_BYTES: usize = FRAME_HEADER + 13 * DESCRIPTOR;
const FRAME_ROLES: [(&str, Option<u32>); 13] = [
    ("frame-config", Some(66)),
    ("config-data", Some(67)),
    ("frame-data", Some(68)),
    ("source-context", Some(3)),
    ("reference-context", Some(28)),
    ("reference", Some(4)),
    ("source", Some(2)),
    ("external-motion", None),
    ("flow", Some(48)),
    ("confidence", Some(47)),
    ("slic", Some(46)),
    ("gme-8x8", None),
    ("gme-32x32", None),
];

fn frame_sizes(layout: &[(u32, u32); 13]) -> [u32; 13] {
    FRAME_ROLES.map(|(_, id)| match id {
        Some(id) => layout.iter().find(|entry| entry.0 == id).unwrap().1,
        None => 0,
    })
}

// Inspect a single pre-mapping command. Never dereference or print handles.
// Require exact lengths and zero offsets for this profile. A matching
// declaration cannot establish the backing storage or its contents.
fn check_frame(packet: &[u8], layout: &[(u32, u32); 13]) -> bool {
    if packet.len() != FRAME_BYTES {
        return false;
    }
    let word = |i| u32::from_le_bytes(packet[i..i + 4].try_into().unwrap());
    if word(0) != FRAME_BYTES as u32 || word(4) != 0x0401_105a {
        return false;
    }
    frame_sizes(layout).iter().enumerate().all(|(i, &need)| {
        let pos = FRAME_HEADER + DESCRIPTOR * i;
        word(pos + 4) == need && word(pos + 8) == 0 && (need == 0 || word(pos) <= i32::MAX as u32)
    })
}

fn main() {
    let mut args = std::env::args().skip(1);
    let value = match (args.next(), args.next(), args.next(), args.next()) {
        (Some(w), Some(h), option, None)
            if matches!(
                option.as_deref(),
                None | Some("--nv12" | "--frame" | "--check-frame")
            ) =>
        {
            w.parse()
                .ok()
                .zip(h.parse().ok())
                .and_then(|(w, h)| Some((persist2(w, h)?, requirements(w, h)?, option)))
        }
        _ => None,
    };
    if let Some((n, layout, detail)) = value {
        if detail.as_deref() == Some("--check-frame") {
            let mut packet = Vec::new();
            if std::io::stdin()
                .take(FRAME_BYTES as u64 + 1)
                .read_to_end(&mut packet)
                .is_err()
                || !check_frame(&packet, &layout)
            {
                eprintln!("unexpected OFExt frame header or buffer layout");
                std::process::exit(1);
            }
            println!("matched OFExt single-pass descriptor layout");
            return;
        }
        println!("ofext_persist2_bytes={n}");
        println!("ofext_session_persist2_bytes={}", layout[0].1);
        if detail.as_deref() == Some("--nv12") {
            for (id, bytes) in layout {
                println!("id={id} bytes={bytes} alignment=4096");
            }
        } else if detail.as_deref() == Some("--frame") {
            for (i, bytes) in frame_sizes(&layout).into_iter().enumerate() {
                let offset = FRAME_HEADER + i * DESCRIPTOR;
                println!(
                    "slot={i} offset={offset} role={} bytes={bytes}",
                    FRAME_ROLES[i].0
                );
            }
        }
    } else {
        eprintln!(
            "expected OFExt width 128..1920 in steps of 4 and height 128..1440 in steps of 8 [--nv12|--frame|--check-frame]"
        );
        std::process::exit(2);
    }
}
#[test]
fn check_single_pass_frame() {
    // Declared descriptor lengths in the 1080p confidence + SLIC profile.
    let sizes: [u32; 13] = [
        128, 1840, 24, 282624, 282624, 3133440, 3133440, 0, 2073600, 552960, 552960, 0, 0,
    ];
    let layout = requirements(1920, 1080).unwrap();
    let mut packet = [0u8; 636];
    packet[..8].copy_from_slice(&[0x7c, 2, 0, 0, 0x5a, 0x10, 1, 4]);
    for (i, bytes) in sizes.iter().enumerate() {
        let pos = 64 + i * 44;
        packet[pos + 4..pos + 8].copy_from_slice(&bytes.to_le_bytes());
    }
    assert!(check_frame(&packet, &layout));
    for i in 0..packet.len() {
        assert!(!check_frame(&packet[..i], &layout));
    }
    assert!(!check_frame(&[packet.as_slice(), &[0]].concat(), &layout));
    for i in 0..8 {
        let mut bad = packet;
        bad[i] ^= 1;
        assert!(!check_frame(&bad, &layout));
    }
    for (i, bytes) in sizes.iter().enumerate() {
        let pos = 64 + i * 44;
        let mut bad = packet;
        bad[pos + 4] ^= 1;
        assert!(!check_frame(&bad, &layout));
        if *bytes > 0 {
            bad = packet;
            bad[pos..pos + 4].fill(0xff);
            assert!(!check_frame(&bad, &layout));
            bad = packet;
            bad[pos + 8] = 4;
            assert!(!check_frame(&bad, &layout));
        }
    }
    assert!(!check_frame(&packet, &requirements(640, 480).unwrap()));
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
