# ARM64 XZ boot archive

Use `prepare.sh BASE.cpio.gz NEW.cpio.xz [EARLY_MODULES.cpio.gz]` to produce
the outer Linux archive. A complete shared, capture or provisioning archive
already containing its own modules takes only two arguments. For a split
input, pass the early modules for the same kernel build as the last argument.
The output must be new. The encoder uses one thread, the ARM64 BCJ filter,
an 8 MiB LZMA2 dictionary and CRC32. The target requires RD_XZ and XZ_DEC_ARM64.

The selected Fedora userspace includes OpenSSL 4.0.3 and its original provider
files. The host checks the reviewed systemd loaders, both generations of the
input libraries and their links. Re-evaluate `reviewed.sha256` and the loader
checks when Fedora updates these inputs. All retained newc records, including
applications and their modes, pass through verbatim. The Android first stage
retains its inner gzip format. Recovery has its own separate Zstandard archive.

For a local Senemos image-only build, set `SENEMOS_INITRAMFS_COMMON` to the
workspace's `ortak` directory, `SENEMOS_INCREMENTAL=0`, the release from
`./derle.sh 7.4.x --kernelrelease` as `SENEMOS_IMAGE_RELEASE`, and the lane's
`SOURCE_DATE_EPOCH`. Use `./senemos-derle.sh --image-only` with the matching
source and seed. This path selects signed early modules from that build.
The embedded archive and its checksum are included in the development output.

Run `check-input.sh ORIGINAL.gz` for the input policy and
`check.sh ORIGINAL.gz NEW.xz` with the PC toolchain and the ARM64 emulator
environment for a comparison of two equivalent shared archives. Both embedded
inspectors accept old gzip and new XZ CRC32 images and report the actual
archive extension. Keep the usual release checks, signed Recovery pairing
and A/B device validation before deployment.

The PC template predates the selected kernel ABI. For split builds
`refresh.sh` first updates the shared boot profile, Android module paths,
dependency metadata and inner manifest from the current signed modules.
The recompression step preserves this refreshed Android payload.

Run `check-linked.sh LINUX_TREE COMMON DEVELOPMENT_OUTPUT` to validate the
linked image, the release-specific profile, both module signature sets and
the first-stage manifest. The check uses a disposable boot image and never
writes to a partition. A local ABI label does not confer release status.
