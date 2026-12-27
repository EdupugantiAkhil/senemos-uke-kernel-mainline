// SPDX-License-Identifier: GPL-2.0-only
//! Cliffs ICP wire protocol. No transport, device access or DMA.
//! Wire definitions from MiCode camera-kernel 699fa15a, drivers/cam_icp/fw_inc/
//! hfi_sys_defs.h and hfi_session_defs.h (The Linux Foundation, 2017-2021,
//! Qualcomm Innovation Center, Inc., 2022-2023). Only the empty init property
//! response is qualified here. Never treat a firmware echo as a pointer.
#![no_std]
#![forbid(unsafe_code)]

#[path = "pc-camera-frames.rs"]
pub mod frames;
#[path = "pc-camera-raw.rs"]
pub mod raw;

use core::num::{NonZeroU32, NonZeroU64};

#[repr(u32)]
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Stream {
    BpsOffline = 1,
    IpeRealtime = 2,
    IpeOffline = 3,
    IpeSemiRealtime = 4,
    BpsRealtime = 5,
    BpsSemiRealtime = 6,
}

impl Stream {
    fn destroy(self) -> u32 {
        match self {
            Self::BpsOffline | Self::BpsRealtime | Self::BpsSemiRealtime => 4,
            Self::IpeRealtime | Self::IpeOffline | Self::IpeSemiRealtime => 8,
        }
    }
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
enum Phase {
    Init,
    Ping,
    Create,
    Configure(NonZeroU32, NonZeroU32, u32),
    Frame(NonZeroU32, NonZeroU32),
    Abort(NonZeroU32),
    // With a live handle, the default command is destroy unless the caller
    // selects a configuration or a frame before requesting the next packet.
    Open(NonZeroU32),
    PrepareCollapse,
    Done,
    Failed,
}

pub struct Session {
    stream: Stream,
    cookie: NonZeroU64,
    phase: Phase,
    pending: bool,
    configured: bool,
    scratch_needed: u32,
    last_request: u32,
    bps_output: Option<frames::Picture>,
}

impl Session {
    // ICP tables, mailboxes, global sync and the hardware mutex are not
    // command storage. An indirect payload must fit one mapped window and
    // the 32-bit HFI pointer, even on a 36-bit image stream. The transport
    // must additionally prove ownership of every backing page.
    fn range(address: u64, length: u32) -> Option<NonZeroU32> {
        let end = address.checked_add(length.into())?;
        let shared = address >= 0xc070_0000 && end <= 0xf950_0000;
        let io = address >= 0xf950_0000 && end <= 1 << 32;
        if length == 0 || address % 4 != 0 || !(shared || io) {
            return None;
        }
        NonZeroU32::new(address as u32)
    }

    pub fn configure(&mut self, address: u64, length: u32, scratch_budget: u32) -> bool {
        let Phase::Open(h) = self.phase else {
            return false;
        };
        let Some(ptr) = Self::range(address, length) else {
            return false;
        };
        // The public header defines IPE's entire descriptor and BPS's
        // image slots, but not the target-specific trailing BPS settings.
        let minimum = if self.stream.destroy() == 8 {
            1028
        } else {
            9 * 60
        };
        if self.pending || self.configured || length < minimum {
            return false;
        }
        self.phase = Phase::Configure(h, ptr, scratch_budget);
        true
    }

    pub fn frame(
        &mut self,
        address: u64,
        length: u32,
        request: NonZeroU32,
        scratch_bytes: u32,
    ) -> bool {
        let Phase::Open(h) = self.phase else {
            return false;
        };
        let Some(ptr) = Self::range(address, length) else {
            return false;
        };
        let minimum = if self.stream.destroy() == 8 {
            4592
        } else {
            184
        };
        if self.pending
            || !self.configured
            || length < minimum
            || request.get() <= self.last_request
            || scratch_bytes < self.scratch_needed
        {
            return false;
        }
        self.last_request = request.get();
        self.bps_output = None;
        self.phase = Phase::Frame(h, ptr);
        true
    }

    // Bind the projected BPS full output to this exact HFI request.
    pub fn bps_frame(
        &mut self,
        address: u64,
        request: NonZeroU32,
        output: frames::Picture,
    ) -> bool {
        if self.stream.destroy() != 4 || !output.valid() || !self.frame(address, 184, request, 0) {
            return false;
        }
        self.bps_output = Some(output);
        true
    }

    // HFI acceptance alone is insufficient. Also require the caller's
    // completed producer fence and consume the handoff only once.
    pub fn take_bps_output(&mut self, retired: NonZeroU32, input: frames::Picture) -> bool {
        let Some(output) = self.bps_output else {
            return false;
        };
        let Some(sent) = NonZeroU32::new(self.last_request) else {
            return false;
        };
        if self.pending
            || !matches!(self.phase, Phase::Open(_))
            || !frames::handoff(sent, Some(retired), output, input)
        {
            return false;
        }
        self.bps_output = None;
        true
    }

    // Abort the entire handle, as in the vendor handle abort.
    // A racing frame acknowledgement never completes an aborted job.
    pub fn abort(&mut self) -> bool {
        let Phase::Frame(h, _) = self.phase else {
            return false;
        };
        if !self.pending {
            return false;
        }
        self.pending = false;
        self.bps_output = None;
        self.phase = Phase::Abort(h);
        true
    }

    pub fn new(stream: Stream, cookie: NonZeroU64) -> Self {
        Self {
            stream,
            cookie,
            phase: Phase::Init,
            pending: false,
            configured: false,
            scratch_needed: 0,
            last_request: 0,
            bps_output: None,
        }
    }

    fn token(&self) -> (u32, u32) {
        (self.cookie.get() as u32, (self.cookie.get() >> 32) as u32)
    }

    pub fn command<'a>(&mut self, out: &'a mut [u8; 52]) -> Option<&'a [u8]> {
        if self.pending {
            return None;
        }
        let (lo, hi) = self.token();
        let words: &[u32] = match self.phase {
            Phase::Init => &[8, 0x10001],
            Phase::Ping => &[16, 0x10005, lo, hi],
            Phase::Create => &[28, 0x1010008, self.stream as u32, lo, hi, 0, 0],
            Phase::Configure(h, ptr, _) => &[
                40,
                0x101000e,
                self.stream.destroy() - 3,
                lo,
                hi,
                0,
                0,
                1,
                h.get(),
                ptr.get(),
            ],
            Phase::Frame(h, ptr) => &[
                40,
                0x101000e,
                self.stream.destroy() - 2,
                lo,
                hi,
                self.last_request,
                0,
                1,
                h.get(),
                ptr.get(),
            ],
            Phase::Abort(h) => &[
                52,
                0x101000a,
                self.stream.destroy() - 1,
                lo,
                hi,
                0,
                0,
                1,
                h.get(),
                0,
                0,
                0,
                0,
            ],
            Phase::Open(h) => &[
                44,
                0x101000a,
                self.stream.destroy(),
                lo,
                hi,
                0,
                0,
                1,
                h.get(),
                0,
                0,
            ],
            Phase::PrepareCollapse => &[8, 0x10002],
            Phase::Done | Phase::Failed => return None,
        };
        for (dst, src) in out.chunks_exact_mut(4).zip(words) {
            dst.copy_from_slice(&src.to_le_bytes());
        }
        self.pending = true;
        Some(&out[..words.len() * 4])
    }

    pub fn cancel(&mut self) {
        self.phase = Phase::Failed;
        self.pending = false;
        self.bps_output = None;
    }

    // A malformed or late reply invalidates this exchange. An actual transport
    // would still have to drain the queues and reclaim any outstanding handles.
    pub fn accept(&mut self, packet: &[u8]) -> bool {
        let prev = self.phase;
        let pending = self.pending;
        let output = self.bps_output;
        self.cancel();
        if !pending || packet.len() > 48 || packet.len() % 4 != 0 {
            return false;
        }
        let mut words = [0u32; 12];
        for (word, src) in words.iter_mut().zip(packet.chunks_exact(4)) {
            *word = u32::from_le_bytes([src[0], src[1], src[2], src[3]]);
        }
        let token = self.token();
        self.phase = match (prev, &words[..packet.len() / 4]) {
            (Phase::Configure(h, _, _), [44, 0x102000e, 1, lo, hi, 0, 0, 0, 0, 0, 0])
                if self.stream.destroy() == 4 && (*lo, *hi) == token =>
            {
                self.configured = true;
                Phase::Open(h)
            }
            (
                Phase::Configure(h, _, limit),
                [48, 0x102000e, 5, lo, hi, 0, 0, 0, 0, bytes, 0, 0],
            ) if self.stream.destroy() == 8 && (*lo, *hi) == token && *bytes <= limit => {
                self.scratch_needed = *bytes;
                self.configured = true;
                Phase::Open(h)
            }
            (Phase::Frame(h, _), [40, 0x102000e, op, lo, hi, id, 0, 0, 0, 0])
                if *op == self.stream.destroy() - 2
                    && (*lo, *hi) == token
                    && *id == self.last_request =>
            {
                self.bps_output = output;
                Phase::Open(h)
            }
            (Phase::Abort(h), [44, 0x102000a, op, lo, hi, 0, 0, 0, 0, 0, 0])
                if *op == self.stream.destroy() - 1 && (*lo, *hi) == token =>
            {
                Phase::Open(h)
            }
            (Phase::Init, [20, 0x20001, 0, 0, 0]) => Phase::Ping,
            (Phase::Ping, [16, 0x20006, lo, hi]) if (*lo, *hi) == token => Phase::Create,
            (Phase::Create, [32, 0x1020008, 0, handle, lo, hi, 0, 0]) if (*lo, *hi) == token => {
                let Some(handle) = NonZeroU32::new(*handle) else {
                    return false;
                };
                Phase::Open(handle)
            }
            (Phase::Open(_), [44, 0x102000a, op, lo, hi, 0, 0, 0, 0, 0, 0])
                if *op == self.stream.destroy() && (*lo, *hi) == token =>
            {
                Phase::PrepareCollapse
            }
            (Phase::PrepareCollapse, [12, 0x20002, 0]) => Phase::Done,
            _ => return false,
        };
        true
    }

    pub fn completed(&self) -> bool {
        self.phase == Phase::Done
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn fitted_indirect_windows() {
        for addr in [
            0x1000,
            0xc0100000,
            0xc0200000,
            0xc0300000,
            0xc06ffffc,
            0xc0700001,
            0xf94ffffc,
            0xfffffffc,
            1 << 32,
            u64::MAX,
        ] {
            assert!(Session::range(addr, 8).is_none(), "{addr:#x}");
        }
        for addr in [0xc0700000, 0xf94ffff8, 0xf9500000, 0xfffffff8] {
            assert_eq!(Session::range(addr, 8).unwrap().get() as u64, addr);
        }
        assert!(Session::range(0xc0700000, 0).is_none());
        for (stream, _, op) in STREAMS {
            let mut s = configured(stream, op, false);
            let request = NonZeroU32::new(1).unwrap();
            assert!(!s.frame(0xc0200000, 4592, request, 8192));
            assert!(!s.frame(0xf94ff000, 4592, request, 8192));
            assert!(s.frame(0xf9500000, 4592, request, 8192));
        }
    }
    use super::*;
    use Stream::*;

    #[test]
    fn producer_fence_after_good_reply_only() {
        let id = NonZeroU32::new(37).unwrap();
        let other = NonZeroU32::new(38).unwrap();
        let output = frames::Picture {
            format: frames::Format::Nv12,
            width: 1920,
            height: 1080,
            lines: 1088,
            storage: raw::Plane {
                object: 42,
                iova: 0xf950_0000,
                bytes: 4 << 20,
                stride: 1920,
            },
        };
        let mut input = output;
        input.storage.iova += 4 << 20;
        let mut out = [0; 52];
        for (stream, _, op) in STREAMS {
            for abort in [false, true] {
                let mut s = configured(stream, op, false);
                assert_eq!(s.bps_frame(0xc070_8000, id, output), op == 4);
                if op != 4 {
                    continue;
                }
                assert!(!s.take_bps_output(id, input));
                s.command(&mut out).unwrap();
                assert!(!s.take_bps_output(id, input));
                if abort {
                    assert!(s.abort());
                    s.command(&mut out).unwrap();
                    assert!(
                        s.accept(&[44, 16908298, 3, LO, HI, 0, 0, 0, 0, 0, 0].as_flattened_bytes())
                    );
                } else {
                    assert!(
                        s.accept(&[40, 16908302, 2, LO, HI, 37, 0, 0, 0, 0].as_flattened_bytes())
                    );
                }
                let mut alien = input;
                alien.storage.object += 1;
                assert!(!s.take_bps_output(id, alien));
                assert!(!s.take_bps_output(other, input));
                assert_eq!(s.take_bps_output(id, input), !abort);
                assert!(!s.take_bps_output(id, input));
            }
        }
    }

    fn configured(stream: Stream, op: u32, corrupt: bool) -> Session {
        let mut s = Session::new(stream, NonZeroU64::new(0x89abcdef01234567).unwrap());
        let mut out = [0; 52];
        for ack in [
            &[20, 131073, 0, 0, 0][..],
            &[16, 131078, LO, HI],
            &[32, 16908296, 0, 13, LO, HI, 0, 0],
        ] {
            s.command(&mut out).unwrap();
            assert!(s.accept(&ack.as_flattened_bytes()));
        }
        assert!(!s.configure(0, 4096, 0));
        assert!(!s.configure(0xfffe, 4096, 0));
        assert!(!s.configure(0xffff_ff00, 4096, 0));
        assert!(!s.configure(0xc070_1000, 4, 0));
        assert!(s.configure(0xc070_1000, 4096, 8192));
        assert_eq!(
            s.command(&mut out).unwrap(),
            [40, 16842766, op - 3, LO, HI, 0, 0, 1, 13, 0xc070_1000].as_flattened_bytes()
        );
        let mut ack = if op == 4 {
            [44, 16908302, 1, LO, HI, 0, 0, 0, 0, 0, 0].as_flattened_bytes()
        } else {
            [48, 16908302, 5, LO, HI, 0, 0, 0, 0, 8192, 0, 0].as_flattened_bytes()
        };
        if corrupt {
            ack[36] ^= 1;
        }
        assert_eq!(s.accept(&ack), !corrupt);
        assert!(!s.configure(0xc070_1000, 4096, 8192));
        s
    }

    #[test]
    fn indirect_frames_and_abort() {
        for (stream, _, op) in STREAMS {
            let mut out = [0; 52];
            let mut bad = configured(stream, op, true);
            assert!(bad.command(&mut out).is_none());
            for variant in 0..16 {
                let mut s = configured(stream, op, false);
                let id = NonZeroU32::new(37).unwrap();
                assert!(!s.frame(0xc070_8000, 4, id, 8192));
                if op == 8 {
                    assert!(!s.frame(0xc070_8000, 4592, id, 8191));
                }
                assert!(s.frame(0xc070_8000, 4592, id, 8192));
                assert!(!s.abort());
                assert_eq!(
                    s.command(&mut out).unwrap(),
                    [40, 16842766, op - 2, LO, HI, 37, 0, 1, 13, 0xc070_8000].as_flattened_bytes()
                );
                assert!(!s.frame(0xc070_8000, 4592, id, 8192));
                let mut ack = [40, 16908302, op - 2, LO, HI, 37, 0, 0, 0, 0].as_flattened_bytes();
                match variant {
                    0 => assert!(s.accept(&ack)),
                    1 | 2 => {
                        assert!(s.abort());
                        assert_eq!(
                            s.command(&mut out).unwrap(),
                            [52, 16842762, op - 1, LO, HI, 0, 0, 1, 13, 0, 0, 0, 0]
                                .as_flattened_bytes()
                        );
                        if variant == 2 {
                            assert!(!s.accept(&ack));
                            assert!(s.command(&mut out).is_none());
                            continue;
                        }
                        assert!(s.accept(
                            &[44, 16908298, op - 1, LO, HI, 0, 0, 0, 0, 0, 0].as_flattened_bytes()
                        ));
                    }
                    _ => {
                        match variant {
                            3 => s.cancel(),
                            4 => {
                                ack.pop();
                            }
                            5 => ack.extend([0; 4]),
                            n => ack[4 * (n - 6)] ^= 1,
                        }
                        assert!(!s.accept(&ack));
                        assert!(s.command(&mut out).is_none());
                        continue;
                    }
                }
                assert!(!s.frame(0xc070_8000, 4592, id, 8192));
                assert_eq!(s.command(&mut out).unwrap().len(), 44);
                assert!(
                    s.accept(&[44, 16908298, op, LO, HI, 0, 0, 0, 0, 0, 0].as_flattened_bytes())
                );
                assert_eq!(s.command(&mut out).unwrap().len(), 8);
                assert!(s.accept(&[12, 131074, 0].as_flattened_bytes()));
                assert!(s.completed());
            }
        }
    }
    const LO: u32 = 0x01234567;
    const HI: u32 = 0x89abcdef;
    const STREAMS: [(Stream, u32, u32); 6] = [
        (BpsOffline, 1, 4),
        (IpeRealtime, 2, 8),
        (IpeOffline, 3, 8),
        (IpeSemiRealtime, 4, 8),
        (BpsRealtime, 5, 4),
        (BpsSemiRealtime, 6, 4),
    ];

    fn exchange(stream: Stream, kind: u32, op: u32, corrupt: Option<(usize, usize)>) {
        let mut s = Session::new(stream, NonZeroU64::new(0x89abcdef01234567).unwrap());
        let mut out = [0xcc; 52];
        let samples: [(&[u32], &[u32]); 5] = [
            (&[8, 65537], &[20, 131073, 0, 0, 0]),
            (&[16, 65541, LO, HI], &[16, 131078, LO, HI]),
            (
                &[28, 16842760, kind, LO, HI, 0, 0],
                &[32, 16908296, 0, 13, LO, HI, 0, 0],
            ),
            (
                &[44, 16842762, op, LO, HI, 0, 0, 1, 13, 0, 0],
                &[44, 16908298, op, LO, HI, 0, 0, 0, 0, 0, 0],
            ),
            (&[8, 65538], &[12, 131074, 0]),
        ];
        for (step, (cmd, ack)) in samples.into_iter().enumerate() {
            assert!(!s.completed());
            assert_eq!(s.command(&mut out).unwrap(), cmd.as_flattened_bytes());
            assert!(s.command(&mut out).is_none());
            let bytes = ack.as_flattened_bytes();
            if let Some((target, bad)) = corrupt {
                if target == step {
                    let mut buf = [0; 52];
                    buf[..bytes.len()].copy_from_slice(&bytes);
                    match bad {
                        0 => s.cancel(),
                        1 => assert!(!s.accept(&buf[..bytes.len() - 1])),
                        2 => assert!(!s.accept(&buf[..bytes.len() + 4])),
                        3 => assert!(!s.accept(&[])),
                        _ => {
                            let word = bad - 4;
                            buf[4 * word] ^= 1;
                            if target == 2 && word == 3 {
                                buf[12] = 0;
                            }
                            assert!(!s.accept(&buf[..bytes.len()]));
                        }
                    }
                    assert!(!s.accept(&bytes));
                    assert!(s.command(&mut out).is_none());
                    assert!(!s.completed());
                    return;
                }
            }
            assert!(s.accept(&bytes));
        }
        assert!(s.completed());
        assert!(s.command(&mut out).is_none());
    }

    extern crate std;
    trait Wire {
        fn as_flattened_bytes(&self) -> std::vec::Vec<u8>;
    }
    impl Wire for [u32] {
        fn as_flattened_bytes(&self) -> std::vec::Vec<u8> {
            self.iter().flat_map(|x| x.to_le_bytes()).collect()
        }
    }

    #[test]
    fn control_exchange() {
        for (stream, kind, op) in STREAMS {
            exchange(stream, kind, op, None);
        }
    }

    #[test]
    fn invalid_acknowledgements() {
        for (stream, kind, op) in STREAMS {
            for (step, words) in [5, 4, 8, 11, 3].into_iter().enumerate() {
                for bad in 0..4 + words {
                    exchange(stream, kind, op, Some((step, bad)));
                }
            }
        }
    }
}
