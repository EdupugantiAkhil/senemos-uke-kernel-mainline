// SPDX-License-Identifier: GPL-2.0-only
//! Validate a single sm7675-eva selftest_status + dme_status snapshot on the PC.
//! The driver's 640x480 pair contains a synthetic (+16,+8) translation.
//! Pass --park-joy only for the hash-checked natural video command.
//! Check both mapping conventions, requiring one consistent direction.
#![forbid(unsafe_code)]
use std::io::{self, Read};

const TOLERANCE: f64 = 2.0;

#[derive(Default)]
struct ErrorStats {
    peak: f64,
    within: usize,
    worst: (u32, u32),
}

fn measure(text: &str, natural: bool) -> Option<(i32, ErrorStats)> {
    let mut lines = text.lines();
    if lines.next()? != "init=0 stop=0 retained=0" || lines.next()? != "result=0 frames=2" {
        return None;
    }
    let mut h = [0.0; 9];
    let (mut width, mut height) = (0u32, 0u32);
    for frame in ["frame=0", "frame=1"] {
        let mut fields = lines.next()?.split(' ');
        if fields.next()? != frame {
            return None;
        }
        let flags = fields.next()?.strip_prefix("flags=")?;
        if flags.len() != 8 || !flags.bytes().all(|b| b.is_ascii_hexdigit()) {
            return None;
        }
        let valid = u32::from_str_radix(flags, 16).ok()? & 1 != 0;
        let (w, y) = fields.next()?.strip_prefix("domain=")?.split_once('x')?;
        width = w.parse().ok()?;
        height = y.parse().ok()?;
        for cell in &mut h {
            let raw = fields.next()?;
            if raw.len() != 16 || !raw.bytes().all(|b| b.is_ascii_hexdigit()) {
                return None;
            }
            *cell = f64::from_bits(u64::from_str_radix(raw, 16).ok()?);
            if !cell.is_finite() {
                return None;
            }
        }
        if fields.next().is_some() || (frame == "frame=1" && !valid) {
            return None;
        }
    }
    if lines.next().is_some() || width == 0 || height == 0 {
        return None;
    }
    let sx = f64::from(width) / 640.0;
    let sy = f64::from(height) / 480.0;
    let mut errors = [ErrorStats::default(), ErrorStats::default()];
    // Fitted Codec2 centered transform, evaluated directly in the DME domain.
    // Independent luma matching on the pinned frames 0 and 3 leaves six
    // points with a mean absolute error margin of at least two levels.
    for (i, x) in [64., 320., 576.].into_iter().enumerate() {
        for (j, y) in [64., 240., 416.].into_iter().enumerate() {
            let (rx, ry) = if natural {
                if i == 0 {
                    continue;
                }
                ([[-7., -7., -8.], [-9., -7., -8.]][i - 1][j], -1.)
            } else {
                (16., 8.)
            };
            let u = (x + 320.) * sx;
            let v = (y + 240.) * sy;
            let w = h[6] * u + h[7] * v + h[8];
            if !w.is_finite() || w.abs() <= 1e-12 {
                return None;
            }
            let dx = ((h[0] * u + h[1] * v + h[2]) / w - u) / sx;
            let dy = ((h[3] * u + h[4] * v + h[5]) / w - v) / sy;
            if !dx.is_finite() || !dy.is_finite() {
                return None;
            }
            for (stats, sign) in errors.iter_mut().zip([1., -1.]) {
                let error = (dx - sign * rx).abs().max((dy - sign * ry).abs());
                stats.within += usize::from(error <= TOLERANCE);
                if error > stats.peak {
                    stats.peak = error;
                    stats.worst = (x as u32, y as u32);
                }
            }
        }
    }
    [1, -1]
        .into_iter()
        .zip(errors)
        .min_by(|(_, a), (_, b)| a.peak.total_cmp(&b.peak))
}

fn main() {
    let mut args = std::env::args_os().skip(1);
    let natural = match (args.next(), args.next()) {
        (None, None) => false,
        (Some(flag), None) if flag == "--park-joy" => true,
        _ => std::process::exit(2),
    };
    let points = if natural { 6 } else { 9 };
    let mut text = String::new();
    if io::stdin().take(4097).read_to_string(&mut text).is_ok() && text.len() <= 4096 {
        if let Some((direction, stats)) = measure(&text, natural) {
            let peak = stats.peak;
            if peak > TOLERANCE {
                eprintln!(
                    "DME outside tolerance within={}/{points} direction={direction} max_axis_error_px={peak:.6} point={},{} tolerance_px={TOLERANCE}",
                    stats.within, stats.worst.0, stats.worst.1
                );
                std::process::exit(1);
            }
            println!("DME points={points} direction={direction} max_axis_error_px={peak:.6}");
            return;
        }
    }
    eprintln!("Missing or invalid paired DME result");
    std::process::exit(1);
}

#[test]
fn validate_motion() {
    fn report(text: &str, natural: bool) -> Option<(i32, f64)> {
        let (direction, stats) = measure(text, natural)?;
        (stats.peak <= TOLERANCE).then_some((direction, stats.peak))
    }
    let sample = |dx: f64, dy: f64, scale: f64| {
        let mut s = String::from("init=0 stop=0 retained=0\nresult=0 frames=2\n");
        for frame in 0..2 {
            s.push_str(&format!("frame={frame} flags={frame:08x} domain=320x240"));
            for value in [1., 0., dx, 0., 1., dy, 0., 0., scale] {
                s.push_str(&format!(" {:016x}", value.to_bits()));
            }
            s.push('\n');
        }
        s
    };
    let valid = sample(8., 4., 1.);
    assert_eq!(report(&valid, false), Some((1, 0.)));
    assert_eq!(report(&sample(-8., -4., 1.), false), Some((-1, 0.)));
    assert_eq!(report(&sample(9., 3., 1.), false), Some((1, 2.)));
    let video = sample(-4., -0.5, 1.);
    assert_eq!(report(&video, true), Some((1, 1.)));
    assert_eq!(report(&sample(4., 0.5, 1.), true), Some((-1, 1.)));
    assert!(report(&sample(-3., -0.5, 1.), true).is_none());
    let (direction, stats) = measure(&sample(-3., -0.5, 1.), true).unwrap();
    assert_eq!(
        (direction, stats.within, stats.peak, stats.worst),
        (1, 5, 3., (576, 64))
    );
    let (direction, stats) = measure(&sample(3., 0.5, 1.), true).unwrap();
    assert_eq!(
        (direction, stats.within, stats.peak, stats.worst),
        (-1, 5, 3., (576, 64))
    );
    assert!(report(&sample(0., 0., 1.), true).is_none());
    assert!(report(&video, false).is_none());
    assert!(report(&valid, true).is_none());
    for bad in [
        sample(9.1, 4., 1.),
        sample(8., -4., 1.),
        sample(0., 0., 1.),
        sample(8., 4., 0.),
        sample(f64::NAN, 4., 1.),
        sample(8., f64::INFINITY, 1.),
        valid.replace("retained=0", "retained=1"),
        valid.replace("320x", "0x"),
        valid.replace("flags=00000001", "flags=00000000"),
        valid.repeat(2),
        valid.replace("frame=0", "frame=1"),
        valid[..valid.len() - 2].to_string(),
    ] {
        assert!(report(&bad, false).is_none());
    }
}
