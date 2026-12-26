// SPDX-License-Identifier: GPL-2.0-only
// Copy newc records verbatim, including ownership, modes, devices and padding.
use std::{
    collections::BTreeSet,
    env, fs,
    io::{self, Write},
    process::{Command, Stdio},
};

fn hex(field: &[u8]) -> usize {
    usize::from_str_radix(std::str::from_utf8(field).unwrap(), 16).unwrap()
}

fn check_hash(data: &[u8], expected: &str) {
    let mut p = Command::new("sha256sum")
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    p.stdin.take().unwrap().write_all(data).unwrap();
    let digest = p.wait_with_output().unwrap();
    assert!(digest.status.success());
    assert_eq!(&digest.stdout[..64], expected.as_bytes());
}

fn main() -> io::Result<()> {
    let inputs: Vec<_> = env::args_os().skip(1).collect();
    assert!((1..=2).contains(&inputs.len()));
    let mut out = io::BufWriter::new(io::stdout().lock());
    let mut seen = BTreeSet::new();
    let reviewed: Vec<_> = include_str!("reviewed.sha256")
        .lines()
        .map(|line| line.split_once("  ").unwrap())
        .collect();
    for (index, file) in inputs.iter().enumerate() {
        let src = fs::read(file)?;
        let mut start = 0;
        loop {
            let h = &src[start..start + 110];
            assert_eq!(&h[..6], b"070701");
            let len = hex(&h[94..102]);
            assert!((2..=4096).contains(&len));
            let raw = &src[start + 110..start + 110 + len];
            let name = std::ffi::CStr::from_bytes_with_nul(raw)
                .unwrap()
                .to_str()
                .unwrap();
            let path = name.strip_prefix("./").unwrap_or(name);
            let at = (start + 110 + len).next_multiple_of(4);
            let size = hex(&h[54..62]);
            let data = &src[at..at + size];
            let end = (at + size).next_multiple_of(4);
            let entry = &src[start..end];
            start = end;
            if path == "TRAILER!!!" {
                assert!(size == 0 && src[end..].iter().all(|v| *v == 0));
                if index + 1 == inputs.len() {
                    out.write_all(entry)?;
                }
                break;
            }
            assert!(path == "." || path.split('/').all(|s| !matches!(s, "" | "." | "..")));
            assert!(index == 0 || path.starts_with("usr/lib/modules/"));
            assert!(seen.insert(path.to_owned()), "duplicate {path}");
            let basename = path.rsplit('/').next().unwrap();
            let kind = hex(&h[14..22]) & 0o170000;
            if let Some((sha, _)) = reviewed.iter().find(|(_, p)| *p == path) {
                assert_eq!(kind, 0o100000);
                assert_eq!(hex(&h[38..46]), 1);
                check_hash(data, sha);
            }
            // systemd's reviewed dlopen lists prefer ABI 4 and fall back to 3.
            // Reject any new ELF consumer, including private dlopen users.
            match path {
                "usr/lib64/libcrypto.so.3.5.9" | "usr/lib64/libssl.so.3.5.9" => continue,
                "usr/lib64/libcrypto.so.3" | "usr/lib64/libssl.so.3" => {
                    assert_eq!(kind, 0o120000);
                    assert_eq!(
                        data.strip_suffix(&[0]).unwrap_or(data),
                        format!("{}.5.9", basename).as_bytes()
                    );
                    continue;
                }
                "usr/lib64/libcrypto.so"
                | "usr/lib64/libcrypto.so.4"
                | "usr/lib64/libssl.so"
                | "usr/lib64/libssl.so.4" => {
                    assert_eq!(kind, 0o120000);
                    assert_eq!(
                        data.strip_suffix(&[0]).unwrap_or(data),
                        format!("{}.4.0.3", basename.trim_end_matches(".4")).as_bytes()
                    );
                }
                "usr/lib/systemd/systemd-executor"
                | "usr/lib64/systemd/libsystemd-shared-263-rc2-4.fc46.so" => (),
                _ => {
                    assert!(!path.contains("libcrypto.so.3") && !path.contains("libssl.so.3"));
                    if kind == 0o120000 {
                        for name in ["libcrypto.so.3", "libssl.so.3"] {
                            assert!(
                                !data.windows(name.len()).any(|s| s == name.as_bytes()),
                                "stale link {path}"
                            );
                        }
                    }
                    if data.starts_with(b"\x7fELF") {
                        for tag in ["libcrypto.so.3\0", "libssl.so.3\0"] {
                            assert!(
                                !data.windows(tag.len()).any(|s| s == tag.as_bytes()),
                                "OpenSSL 3 reference in {path}"
                            );
                        }
                    }
                }
            }
            out.write_all(entry)?;
        }
    }
    for (_, path) in reviewed {
        assert!(seen.contains(path), "missing {path}");
    }
    for lib in ["libcrypto", "libssl"] {
        for suffix in ["", ".3", ".4"] {
            assert!(seen.contains(&format!("usr/lib64/{lib}.so{suffix}")));
        }
    }
    out.flush()
}
