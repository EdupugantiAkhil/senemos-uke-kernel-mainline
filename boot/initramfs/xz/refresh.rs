// SPDX-License-Identifier: GPL-2.0-only
// Replace release-bound members in the pinned PC template without extracting
// device nodes or following links. Preserve every other header and payload.
use std::{
    collections::BTreeSet,
    env, fs,
    io::{self, Read, Write},
    path::{Component, Path},
};
fn main() -> io::Result<()> {
    let args: Vec<_> = env::args().collect();
    let (root, release, mode) = (Path::new(&args[1]), &args[2], &args[3]);
    let old = "7.4.0-9-unstable";
    let mut src = Vec::new();
    io::stdin().read_to_end(&mut src)?;
    let mut out = io::BufWriter::new(io::stdout().lock());
    let mut seen = BTreeSet::new();
    let mut start = 0;
    let mut updated = 0;
    loop {
        let mut h = src[start..start + 110].to_vec();
        assert_eq!(&h[..6], b"070701");
        let field =
            |i| usize::from_str_radix(std::str::from_utf8(&h[i..i + 8]).unwrap(), 16).unwrap();
        let (len, size, kind) = (field(94), field(54), field(14) & 0o170000);
        let path = std::ffi::CStr::from_bytes_with_nul(&src[start + 110..start + 110 + len])
            .unwrap()
            .to_str()
            .unwrap();
        assert!(
            Path::new(path)
                .components()
                .all(|p| matches!(p, Component::Normal(_) | Component::CurDir))
        );
        let at = (start + 110 + len).next_multiple_of(4);
        let original = &src[at..at + size];
        let end = (at + size).next_multiple_of(4);
        let target = path.replace(old, release);
        assert!(seen.insert(target.clone()) || (target == "dev" && kind == 0o040000));
        let member = match mode.as_str() {
            "android" => target.starts_with(&format!("lib/modules/{release}/")) && kind == 0o100000,
            "base" => matches!(
                path,
                "etc/uke-shared-boot.profile"
                    | "usr/lib/uke-shared-android/manifest"
                    | "usr/lib/uke-shared-android/first-stage.cpio.gz"
            ),
            _ => panic!("unknown mode"),
        };
        if member || target != path {
            let mut content = Vec::new();
            if member {
                let file = root.join(&target);
                assert!(file.symlink_metadata()?.is_file() && kind == 0o100000);
                content = fs::read(file)?;
                updated += 1;
            } else {
                assert!(kind == 0o040000 && size == 0);
            }
            h[54..62].copy_from_slice(format!("{:08X}", content.len()).as_bytes());
            h[94..102].copy_from_slice(format!("{:08X}", target.len() + 1).as_bytes());
            out.write_all(&h)?;
            out.write_all(target.as_bytes())?;
            out.write_all(&[0; 4][..4 - ((110 + target.len()) % 4)])?;
            out.write_all(&content)?;
            out.write_all(&[0; 4][..(4 - content.len() % 4) % 4])?;
        } else {
            assert!(
                !original.windows(old.len()).any(|v| v == old.as_bytes()),
                "stale ABI in {path}"
            );
            out.write_all(&src[start..end])?;
        }
        start = end;
        if path == "TRAILER!!!" {
            assert!(size == 0 && src[end..].iter().all(|b| *b == 0));
            break;
        }
    }
    assert_eq!(updated, if mode == "android" { 40 } else { 3 });
    out.flush()
}
