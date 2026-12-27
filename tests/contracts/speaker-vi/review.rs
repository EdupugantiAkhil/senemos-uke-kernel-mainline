// SPDX-License-Identifier: GPL-2.0-only
//! Compare paired VI moments from two matched 223 diagnostic windows offline.
//! No signal generation, device access, calibration or gain decision.

use std::env;
use std::fs::File;
use std::io::Read;
use std::process::ExitCode;

const HEADER: &str = "moments-v1 lane lo hi lo2 hi2 lohi absL absH railL railH maskL maskH";
const N: i128 = 240;

#[derive(Clone, Copy, Default)]
struct Stats {
    low: f64,
    high: f64,
    magnitude_ratio: f64,
    correlation: f64,
}

fn decode(input: &str) -> Result<[Stats; 4], String> {
    let mut lines = input.lines();
    if lines.next() != Some("frames 240") || lines.next() != Some(HEADER) {
        return Err("expected a complete vi_moments v1 window".into());
    }
    let mut result = [Stats::default(); 4];
    for (i, stats) in result.iter_mut().enumerate() {
        let row = lines.next().ok_or("missing lane")?;
        let fields: Vec<_> = row.split_ascii_whitespace().collect();
        if fields.len() != 12 || fields[0] != i.to_string() {
            return Err(format!("expected lane {i} and eleven values"));
        }
        let mut v = [0i128; 11];
        for (slot, text) in v.iter_mut().zip(&fields[1..]) {
            *slot = i128::from(text.parse::<i64>().map_err(|_| "invalid integer")?);
        }
        let [lo, hi, ll, hh, lh, al, ah, rlo, rhi, mlo, mhi] = v;
        if rlo != 0 || rhi != 0 {
            return Err(format!("lane {i} reached a signed sample endpoint"));
        }
        if mlo != 31 || mhi != 31 {
            return Err(format!("lane {i} has an incomplete activity mask"));
        }
        // Neither S16 endpoint is allowed in this comparison.
        let max_sq = N * 32767 * 32767;
        if lo.abs() > N * 32767
            || hi.abs() > N * 32767
            || !(0..=max_sq).contains(&ll)
            || !(0..=max_sq).contains(&hh)
            || lh.abs() > max_sq
            || (ll - lo) % 2 != 0
            || (hh - hi) % 2 != 0
        {
            return Err(format!("lane {i} has impossible S16 moments"));
        }
        for (sum, sq, mag) in [(lo, ll, al), (hi, hh, ah)] {
            if mag <= 0
                || mag < sum.abs()
                || mag > N * 32767
                || (mag - sum) % 2 != 0
                || mag * mag > N * sq
                || sq > 32767 * mag
                || sq < mag
            {
                return Err(format!("lane {i} has an invalid absolute sum"));
            }
        }
        // Remove constant offsets before converting to floating point.
        let x = N * ll - lo * lo;
        let y = N * hh - hi * hi;
        let xy = N * lh - lo * hi;
        if x <= 0 || y <= 0 || xy * xy > x * y {
            return Err(format!("lane {i} has invalid covariance or no AC signal"));
        }
        *stats = Stats {
            low: (x as f64).sqrt() / N as f64,
            high: (y as f64).sqrt() / N as f64,
            magnitude_ratio: al as f64 / ah as f64,
            correlation: xy as f64 / ((x * y) as f64).sqrt(),
        };
    }
    if lines.next().is_some() {
        return Err("unexpected rows after lane 3".into());
    }
    Ok(result)
}

fn read_window(path: &str) -> Result<[Stats; 4], String> {
    let file = File::open(path).map_err(|e| e.to_string())?;
    if !file.metadata().map_err(|e| e.to_string())?.is_file() {
        return Err("expected a saved report".into());
    }
    let mut text = String::new();
    file.take(1025)
        .read_to_string(&mut text)
        .map_err(|e| e.to_string())?;
    if text.len() > 1024 || !text.ends_with('\n') {
        return Err("oversize or incomplete report".into());
    }
    decode(&text)
}

fn compare() -> Result<(), String> {
    let args: Vec<_> = env::args().skip(1).collect();
    let [before, after] = args.as_slice() else {
        return Err("usage: review BASELINE REPORT".into());
    };
    let a = read_window(before)?;
    let b = read_window(after)?;
    println!("lane lo_rms hi_rms corr_before corr_after lo_delta_dB hi_delta_dB rms_lo_hi_pct abs_lo_hi_pct");
    for i in 0..4 {
        let lo = b[i].low / a[i].low;
        let hi = b[i].high / a[i].high;
        println!(
            "{i} {:.5} {:.5} {:.5} {:.5} {:.5} {:.5} {:.5} {:.5}",
            b[i].low,
            b[i].high,
            a[i].correlation,
            b[i].correlation,
            20.0 * lo.log10(),
            20.0 * hi.log10(),
            100.0 * (lo / hi - 1.0),
            100.0 * (b[i].magnitude_ratio / a[i].magnitude_ratio - 1.0)
        );
    }
    eprintln!("Digital counts only. No physical calibration or protection decision.");
    Ok(())
}

fn main() -> ExitCode {
    match compare() {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("Rejected: {e}");
            ExitCode::FAILURE
        }
    }
}
