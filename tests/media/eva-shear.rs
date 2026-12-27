// SPDX-License-Identifier: GPL-2.0-only
//! PC-only NV12 fixture and raw matrix check. No device access.
//! The second image moves each reference row by 2 + (y - 240) / 32
//! pixels. A translation alone cannot discriminate matrix origins.
#![forbid(unsafe_code)]
use std::io::{self, IsTerminal, Read, Write};

const WIDTH: usize = 640;
const HEIGHT: usize = 480;
const LUMA: usize = WIDTH * HEIGHT;
const BYTES: usize = LUMA * 3 / 2;

fn pair() -> Vec<u8> {
    let mut data = vec![128; 2 * BYTES];
    let (first, second) = data.split_at_mut(BYTES);
    let mut seed = 0xa3ca_2911u32;
    for y in (0..HEIGHT).step_by(4) {
        for x in (0..WIDTH).step_by(4) {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            for j in y..y + 4 {
                first[j * WIDTH + x..j * WIDTH + x + 4].fill(16 + (seed % 220) as u8);
            }
        }
    }
    for y in 0..HEIGHT {
        let sample = |x: i32| {
            if (0..WIDTH as i32).contains(&x) {
                i32::from(first[y * WIDTH + x as usize])
            } else {
                16
            }
        };
        // Inverse sample with 5 fractional bits, rounded to nearest luma.
        for x in 0..WIDTH {
            let pos = (x as i32 - 2) * 32 - (y as i32 - 240);
            let left = pos.div_euclid(32);
            let frac = pos.rem_euclid(32);
            second[y * WIDTH + x] =
                ((sample(left) * (32 - frac) + sample(left + 1) * frac + 16) / 32) as u8;
        }
    }
    data
}

fn domain(s: &str) -> Option<f64> {
    let n: u32 = s.parse().ok()?;
    (n > 0).then_some(f64::from(n))
}

fn measure(line: &str) -> Option<(i32, i32, f64)> {
    let line = line.strip_suffix('\n').unwrap_or(line);
    if line.contains(['\n', '\r']) {
        return None;
    }
    let mut words = line.split_ascii_whitespace();
    let (w, h) = words.next()?.strip_prefix("domain=")?.split_once('x')?;
    let (sx, sy) = (domain(w)? / WIDTH as f64, domain(h)? / HEIGHT as f64);
    let flags = words.next()?.strip_prefix("flags=")?;
    if flags.len() != 8
        || !flags.bytes().all(|b| b.is_ascii_hexdigit())
        || u32::from_str_radix(flags, 16).ok()? & 1 == 0
    {
        return None;
    }
    let mut m = [0f64; 9];
    for v in &mut m {
        *v = words.next()?.parse().ok()?;
        if !v.is_finite() {
            return None;
        }
    }
    if words.next().is_some() || m[8] == 0. {
        return None;
    }
    let mut found = None;
    for origin in [-1, 0, 1] {
        let u = |x: f64| (x + f64::from(origin) * 320.) * sx;
        let v = |y: f64| (y + f64::from(origin) * 240.) * sy;
        let denom = |x, y| m[6] * u(x) + m[7] * v(y) + m[8];
        let corners = [
            denom(0., 0.),
            denom(639., 0.),
            denom(0., 479.),
            denom(639., 479.),
        ];
        if corners.iter().any(|d| {
            !d.is_finite()
                || d.abs() <= 1e-12
                || d.is_sign_negative() != corners[0].is_sign_negative()
        }) {
            continue;
        }
        for direction in [-1, 1] {
            let mut worst = 0f64;
            for y in [48., 144., 240., 336., 432.] {
                let shift = 2. + (y - 240.) / 32.;
                for x in [112., 320., 528.] {
                    let (start, end) = if direction == 1 {
                        (x, x + shift)
                    } else {
                        (x + shift, x)
                    };
                    let den = denom(start, y);
                    let ex = ((m[0] * u(start) + m[1] * v(y) + m[2]) / den - u(end)) / sx;
                    let ey = ((m[3] * u(start) + m[4] * v(y) + m[5]) / den - v(y)) / sy;
                    if !ex.is_finite() || !ey.is_finite() {
                        return None;
                    }
                    worst = worst.max(ex.abs()).max(ey.abs());
                }
            }
            if worst <= 2. {
                if found.is_some() {
                    return None;
                }
                found = Some((origin, direction, worst));
            }
        }
    }
    found
}

fn main() -> io::Result<()> {
    let args: Vec<_> = std::env::args_os().skip(1).collect();
    if args.len() == 1 && args[0] == "--pair" && !io::stdout().is_terminal() {
        let mut out = io::stdout().lock();
        out.write_all(&pair())?;
        return out.flush();
    }
    if args.len() == 1 && args[0] == "--check" {
        let mut line = String::new();
        io::stdin().take(1025).read_to_string(&mut line)?;
        if line.len() <= 1024 {
            if let Some((origin, direction, peak)) = measure(&line) {
                println!("shear points=15 center_offset={origin} direction={direction} max_axis_error_px={peak:.6}");
                return Ok(());
            }
        }
        eprintln!("no unique shear mapping within two pixels");
        std::process::exit(1);
    }
    eprintln!("use --pair > pair.nv12 or --check < raw-motion.txt");
    std::process::exit(2);
}

#[test]
fn fixture_rows() {
    let data = pair();
    assert_eq!(data.len(), 921600);
    for (y, dx) in [(48, -4), (144, -1), (240, 2), (336, 5), (432, 8)] {
        for x in 16..624 {
            let p: usize = y * 640 + x;
            assert_eq!(data[p], data[BYTES + p.checked_add_signed(dx).unwrap()]);
        }
    }
    for frame in data.chunks_exact(BYTES) {
        assert!(frame[LUMA..].iter().all(|b| *b == 128));
        assert!(frame[..LUMA].iter().all(|b| (16..=235).contains(b)));
    }
}

#[test]
fn raw_domain_and_direction() {
    for (bias, offset) in [(2., -1), (-5.5, 0), (-13., 1)] {
        for dir in [-1, 1] {
            let d = f64::from(dir);
            for (w, h, sx, sy) in [(640, 480, 1., 1.), (160, 240, 0.25, 0.5)] {
                let line = format!(
                    "domain={w}x{h} flags=00000007 1 {} {} 0 1 0 0 0 1",
                    d * sx / sy / 32.,
                    bias * d * sx
                );
                assert_eq!(measure(&line), Some((offset, dir, 0.)));
            }
        }
    }
    let valid = "domain=640x480 flags=00000001 1 0.03125 -5.5 0 1 0 0 0 1";
    assert_eq!(measure(&format!("{valid}\n")), Some((0, 1, 0.)));
    assert_eq!(measure(&valid.replace("-5.5", "-3.5")), Some((0, 1, 2.)));
    for bad in [
        valid.replace(" flags", "\nflags"),
        valid.replace("0.03125", "0"),
        valid.replace("-5.5", "NaN"),
        valid.replace("-5.5", "-3.49"),
        valid.replace("domain", "pixels"),
        valid.replace("640x", "0x"),
        valid.replace("00000001", "00000000"),
        valid.replace("0 0 1", "0 -0.01 1"),
        valid.repeat(2),
    ] {
        assert_eq!(measure(&bad), None);
    }
}
