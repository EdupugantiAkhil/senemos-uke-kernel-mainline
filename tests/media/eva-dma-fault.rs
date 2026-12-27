// SPDX-License-Identifier: GPL-2.0-only
//! Offline diagnostic for one 640x480 local DME pair. Supply only time-ordered
//! dma_alloc / dma_free records for ab00000.qcom,cvp and one matching SMMU
//! context-fault report from the same trial. Do not enable io_page_fault.
//! Optionally include all twelve matching iommu:unmap reports with ftrace
//! task prefixes. That event has no domain ID. Require the releasing task,
//! the exact page span and the complete release order. This event follows
//! page table removal but precedes the caller's final IOTLB sync.
//! Ordering is the order of reports. dma_free is traced BEFORE the unmap.
//! A match never proves when the bus transaction took place or that a PTE
//! was live. No address or input line is printed. No device access.
#![forbid(unsafe_code)]
use std::io::{self, Read};

// uke_eva_dma_prepare, prepare_arp, prepare_dme_persist and prepare_dme_pair.
// The DSP pool is a separate device. Exclude sg mappings and MMIO resources.
const SLOTS: [(&str, u64); 12] = [
    ("host", 4 << 20),
    ("arp", 3 << 20),
    ("persist1", 11_112_448),
    ("persist2", 211_200),
    ("source0", 460_800),
    ("warped0", 460_800),
    ("context0", 0xaa00),
    ("source1", 460_800),
    ("warped1", 460_800),
    ("context1", 0xaa00),
    ("config", 244),
    ("stats", 1024),
];
const FREE: [usize; 12] = [4, 5, 6, 7, 8, 9, 10, 11, 2, 3, 1, 0];
const DEVICE: &str = "ab00000.qcom,cvp";

fn hex(s: &str) -> Option<u64> {
    let n = s.strip_suffix(',').unwrap_or(s);
    let digits = n.strip_prefix("0x").unwrap_or(n);
    if !digits.bytes().all(|b| b.is_ascii_hexdigit()) {
        return None;
    }
    u32::from_str_radix(digits, 16).ok().map(u64::from)
}

fn field<'a>(line: &'a str, prefix: &str) -> Option<&'a str> {
    let mut matches = line
        .split_ascii_whitespace()
        .filter_map(|s| s.strip_prefix(prefix));
    let value = matches.next()?;
    matches.next().is_none().then_some(value)
}

#[derive(Debug, PartialEq)]
struct Report {
    slot: &'static str,
    extent: &'static str,
    release_reported: bool,
    unmap_reported: Option<bool>,
    write: bool,
}

fn task(line: &str) -> Option<u32> {
    let (prefix, _) = line.split_once('[')?;
    let (_, pid) = prefix.trim_end().rsplit_once('-')?;
    pid.parse().ok().filter(|&n| n != 0)
}

fn removal(line: &str, base: u64, bytes: u64) -> Option<()> {
    let mut words = line
        .split_ascii_whitespace()
        .skip_while(|s| !matches!(*s, "unmap:" | "dma_free:" | "dma_alloc:"));
    if words.next()? != "unmap:" || words.next()? != "IOMMU:" {
        return None;
    }
    let span = bytes.next_multiple_of(4096);
    (hex(words.next()?.strip_prefix("iova=")?)? == base
        && words.next()? == "-"
        && hex(words.next()?)? == base + span
        && words.next()?.strip_prefix("size=")?.parse::<u64>().ok()? == span
        && words
            .next()?
            .strip_prefix("unmapped_size=")?
            .parse::<u64>()
            .ok()?
            == span
        && words.next().is_none())
    .then_some(())
}

fn classify(input: &str) -> Option<Report> {
    let mut bases = [0; SLOTS.len()];
    let (mut allocated, mut freed, mut unmapped) = (0, 0, 0);
    let detailed = input.split_ascii_whitespace().any(|w| w == "unmap:");
    let mut owner = None;
    let mut fault = None;
    for line in input.lines() {
        if line.contains("Unhandled context fault:") {
            if fault.is_some()
                || allocated != SLOTS.len()
                || hex(field(line, "cbfrsynra=")?)? & 0xffff != 0x1920
                || hex(field(line, "fsr=")?)? & !0x600 != 2
                || field(line, "cb=")?.parse::<u8>().is_err()
            {
                return None;
            }
            let addr = hex(field(line, "iova=")?)?;
            let write = hex(field(line, "fsynr=")?)? & 16 != 0;
            fault = Some((addr, write, freed, unmapped));
            continue;
        }
        if detailed {
            let pid = task(line)?;
            if *owner.get_or_insert(pid) != pid {
                return None;
            }
            if freed > unmapped {
                let i = FREE[unmapped];
                removal(line, bases[i], SLOTS[i].1)?;
                unmapped += 1;
                continue;
            }
        }
        let mut words = line
            .split_ascii_whitespace()
            .skip_while(|s| !matches!(*s, "dma_alloc:" | "dma_free:" | "unmap:"));
        let alloc = match words.next()? {
            "dma_alloc:" => true,
            "dma_free:" => false,
            _ => return None,
        };
        if words.next()? != DEVICE || field(line, "dir=")? != "BIDIRECTIONAL" {
            return None;
        }
        let base = hex(field(line, "dma_addr=")?)?;
        let size = field(line, "size=")?.parse::<u64>().ok()?;
        if alloc {
            if freed != 0
                || size != SLOTS.get(allocated)?.1
                || base % 4096 != 0
                || !(0x4b000000..0xdb000000).contains(&base)
                || base + size > 0xdb000000
            {
                return None;
            }
            for i in 0..allocated {
                if base < bases[i] + SLOTS[i].1 && bases[i] < base + size {
                    return None;
                }
            }
            bases[allocated] = base;
            allocated += 1;
        } else {
            let i = *FREE.get(freed)?;
            if allocated != SLOTS.len() || bases[i] != base || size != SLOTS[i].1 {
                return None;
            }
            freed += 1;
        }
    }
    if freed != FREE.len() || (detailed && unmapped != freed) {
        return None;
    }
    let (addr, write, before, removed) = fault?;
    for (i, &(slot, size)) in SLOTS.iter().enumerate() {
        if addr >= bases[i] && addr < bases[i] + size.next_multiple_of(4096) {
            return Some(Report {
                slot,
                extent: if addr < bases[i] + size {
                    "payload"
                } else {
                    "page-tail"
                },
                release_reported: FREE[..before].contains(&i),
                unmap_reported: detailed.then(|| FREE[..removed].contains(&i)),
                write,
            });
        }
    }
    None
}

fn main() {
    let mut text = String::new();
    if io::stdin().take(32769).read_to_string(&mut text).is_ok() && text.len() <= 32768 {
        if let Some(r) = classify(&text) {
            eprintln!(
                "REJECT EVA slot={} extent={} write={} free_reported_before_fault={} unmap_reported_before_fault={}",
                r.slot, r.extent, r.write, r.release_reported, match r.unmap_reported {
                    Some(true) => "true",
                    Some(false) => "false",
                    None => "unknown",
                }
            );
            std::process::exit(2);
        }
    }
    eprintln!("REJECT EVA incomplete, ambiguous or unmatched DMA evidence");
    std::process::exit(1);
}

#[cfg(test)]
mod tests {
    use super::*;

    fn event(i: usize, alloc: bool) -> String {
        let kind = if alloc { "alloc" } else { "free" };
        format!(
            "dma_{kind}: {DEVICE} dir=BIDIRECTIONAL dma_addr={:x} size={}\n",
            0x50000000 + (i << 24),
            SLOTS[i].1
        )
    }

    fn trial(slot: usize, offset: u64, release_count: usize) -> String {
        let mut text = String::new();
        for i in 0..SLOTS.len() {
            text += &event(i, true);
        }
        for i in 0..=FREE.len() {
            if i == release_count {
                text += &format!("Unhandled context fault: fsr=0x402, iova=0x{:x}, fsynr=0x2, cbfrsynra=0x1920, cb=1\n",
                                 0x50000000 + ((slot as u64) << 24) + offset);
            }
            if let Some(j) = FREE.get(i) {
                text += &event(*j, false);
            }
        }
        text
    }

    #[test]
    fn boundaries_and_release_order() {
        for (i, &(slot, size)) in SLOTS.iter().enumerate() {
            for n in 0..=FREE.len() {
                for offset in [0, size - 1] {
                    let hit = classify(&trial(i, offset, n)).unwrap();
                    assert_eq!(hit.slot, slot);
                    assert_eq!(hit.extent, "payload");
                    assert_eq!(hit.release_reported, FREE[..n].contains(&i));
                    assert_eq!(hit.unmap_reported, None);
                    assert!(!hit.write);
                }
            }
            if size % 4096 != 0 {
                assert_eq!(classify(&trial(i, size, 0)).unwrap().extent, "page-tail");
            }
            assert!(classify(&trial(i, size.next_multiple_of(4096), 0)).is_none());
        }
    }

    #[test]
    fn page_table_removal_records() {
        let mut s = String::new();
        let task = "sh-123 [001] ...1. 4.000001: ";
        for i in 0..SLOTS.len() {
            s += task;
            s += &event(i, true);
        }
        let mut cuts = vec![s.len()];
        for i in FREE {
            s += task;
            s += &event(i, false);
            cuts.push(s.len());
            let base = 0x50000000 + ((i as u64) << 24);
            let n = SLOTS[i].1.next_multiple_of(4096);
            s += &format!(
                "{task}unmap: IOMMU: iova=0x{base:016x} - 0x{:016x} size={n} unmapped_size={n}\n",
                base + n
            );
            cuts.push(s.len());
        }
        let fault = "Unhandled context fault: fsr=0x402, iova=0x52000001, fsynr=0x2, cbfrsynra=0x1920, cb=1\n";
        for (n, &pos) in cuts.iter().enumerate() {
            let mut text = s.clone();
            text.insert_str(pos, fault);
            let report = classify(&text).unwrap();
            assert_eq!(report.release_reported, n >= 17);
            assert_eq!(report.unmap_reported, Some(n >= 18));
        }
        s += fault;
        for bad in [
            s.replacen("unmapped_size=462848", "unmapped_size=0", 1),
            s.replacen("unmap:", "unmap: unmap:", 1),
            s.replacen("unmap:", "map:", 1),
            s.replacen("size=462848", "size=460800", 1),
            s.replacen("0x0000000054071000", "0x0000000054071001", 1),
            s.replacen("iova=0x0000000054000000", "iova=0x0000000055000000", 1),
            s.replacen(&format!("{task}unmap:"), "sh-444 [001] unmap:", 1),
            s.replacen(&s[cuts[1]..cuts[2]], "", 1),
            s.replacen(&s[cuts[23]..cuts[24]], "", 1),
            s.replacen(&s[cuts[1]..cuts[2]], &s[cuts[1]..cuts[2]].repeat(2), 1),
        ] {
            assert_ne!(s, bad);
            assert!(classify(&bad).is_none());
        }
    }

    #[test]
    fn damaged_or_ambiguous_evidence() {
        let good = trial(2, 0, 0);
        assert!(
            classify(&good.replace("fsynr=0x2", "fsynr=0x12"))
                .unwrap()
                .write
        );
        for bad in [
            good.repeat(2),
            good.replace("0x1920", "0x1940"),
            good.replace("0x402", "0x80000402"),
            good.replace("0x402", "0x408"),
            good.replace("BIDIRECTIONAL", "TO_DEVICE"),
            good.replace(DEVICE, "pool"),
            good.replace("52000000", "51000000"),
            good.replace("52000000", "52000001"),
            good.replace("52000000", "dafff000"),
            good.replace("size=244", "size=256"),
            good.replace(&event(2, false), ""),
            good.replace(&event(6, true), ""),
            good.replace("iova=", "iova=0x0 iova="),
            good.replace("cbfrsynra=", "missing="),
            good.replace(&event(8, false), &event(7, false)),
            format!("LOST EVENTS\n{good}"),
        ] {
            assert!(classify(&bad).is_none());
        }
    }
}
