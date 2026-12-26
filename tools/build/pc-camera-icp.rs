// SPDX-License-Identifier: GPL-2.0-only
//! Offline Cliffs ICP control exchange. No device access, frame requests or DMA.
//! Wire definitions from MiCode camera-kernel 699fa15a, drivers/cam_icp/fw_inc/
//! hfi_sys_defs.h and hfi_session_defs.h (The Linux Foundation, 2017-2021,
//! Qualcomm Innovation Center, Inc., 2022-2023). Only the empty property
//! response is qualified here. Never treat a firmware echo as a pointer.
#![no_std]
#![forbid(unsafe_code)]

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
    Destroy(NonZeroU32),
    PrepareCollapse,
    Done,
    Failed,
}

pub struct Session {
    stream: Stream,
    cookie: NonZeroU64,
    phase: Phase,
    pending: bool,
}

impl Session {
    pub fn new(stream: Stream, cookie: NonZeroU64) -> Self {
        Self {
            stream,
            cookie,
            phase: Phase::Init,
            pending: false,
        }
    }

    fn token(&self) -> (u32, u32) {
        (self.cookie.get() as u32, (self.cookie.get() >> 32) as u32)
    }

    pub fn command<'a>(&mut self, out: &'a mut [u8; 44]) -> Option<&'a [u8]> {
        if self.pending {
            return None;
        }
        let (lo, hi) = self.token();
        let words: &[u32] = match self.phase {
            Phase::Init => &[8, 0x10001],
            Phase::Ping => &[16, 0x10005, lo, hi],
            Phase::Create => &[28, 0x1010008, self.stream as u32, lo, hi, 0, 0],
            Phase::Destroy(h) => &[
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
    }

    // A malformed or late reply invalidates this exchange. An actual transport
    // would still have to drain the queues and reclaim any outstanding handles.
    pub fn accept(&mut self, packet: &[u8]) -> bool {
        let prev = self.phase;
        let pending = self.pending;
        self.cancel();
        if !pending || packet.len() > 36 || packet.len() % 4 != 0 {
            return false;
        }
        let mut words = [0u32; 9];
        for (word, src) in words.iter_mut().zip(packet.chunks_exact(4)) {
            *word = u32::from_le_bytes([src[0], src[1], src[2], src[3]]);
        }
        let token = self.token();
        self.phase = match (prev, &words[..packet.len() / 4]) {
            (Phase::Init, [20, 0x20001, 0, 0, 0]) => Phase::Ping,
            (Phase::Ping, [16, 0x20006, lo, hi]) if (*lo, *hi) == token => Phase::Create,
            (Phase::Create, [32, 0x1020008, 0, handle, lo, hi, 0, 0]) if (*lo, *hi) == token => {
                let Some(handle) = NonZeroU32::new(*handle) else {
                    return false;
                };
                Phase::Destroy(handle)
            }
            (Phase::Destroy(_), [36, 0x102000a, op, lo, hi, 0, 0, 0, 0])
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
    use super::*;
    use Stream::*;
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
        let mut out = [0xcc; 44];
        let samples: [(&[u32], &[u32]); 5] = [
            (&[8, 65537], &[20, 131073, 0, 0, 0]),
            (&[16, 65541, LO, HI], &[16, 131078, LO, HI]),
            (
                &[28, 16842760, kind, LO, HI, 0, 0],
                &[32, 16908296, 0, 13, LO, HI, 0, 0],
            ),
            (
                &[44, 16842762, op, LO, HI, 0, 0, 1, 13, 0, 0],
                &[36, 16908298, op, LO, HI, 0, 0, 0, 0],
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
                    let mut buf = [0; 40];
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
            for (step, words) in [5, 4, 8, 9, 3].into_iter().enumerate() {
                for bad in 0..4 + words {
                    exchange(stream, kind, op, Some((step, bad)));
                }
            }
        }
    }
}
