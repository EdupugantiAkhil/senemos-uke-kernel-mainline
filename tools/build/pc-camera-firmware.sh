#!/usr/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# PC only. Compare private Global 304 inputs with the candidate MDT loader.
set -euo pipefail
umask 077
export LC_ALL=C
[[ $# == 2 ]] || { echo "usage: $0 prepared-source firmware-directory" >&2; exit 2; }
here=$(dirname "$(realpath -e "$0")")
root=$(realpath -e "$1")
fw=$(realpath -e "$2")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"

# Keep a bounded private snapshot, so the checked bytes are the bytes parsed.
pairs=(CAMERA_ICP.mbn:578200 CAMERA_ICP.mdt:5484 evass-lt.mbn:2028136)
# Older private captures only contained the monolithic EVA image.
if [[ -e $fw/../../../camera-runtime-source.json || -e $fw/evass-lt.mdt || -L $fw/evass-lt.mdt ]]; then
    pairs+=(evass-lt.mdt:5404)
fi
for pair in "${pairs[@]}"; do
    name=${pair%:*}
    size=${pair#*:}
    [[ -f $fw/$name && $(stat -Lc %s "$fw/$name") == "$size" ]] || {
        echo "Missing or unexpected firmware size: $name" >&2
        exit 1
    }
    head -c "$size" "$fw/$name" >"$name"
done
sha256sum --strict -c - <<'SUMS'
c31e680f599eed537f52e429df3ca8aacc9334c093c33d49b05527bdf1765d8f  CAMERA_ICP.mbn
1f1422185cbcb092491018c160938580b947e2ccd1f42d2ba881121c70eaa771  CAMERA_ICP.mdt
387913bf1d3f37c01c1c1bf59eef61f0da31613c86bf49d4ac39fe196a8c5b28  evass-lt.mbn
SUMS
if [[ -f evass-lt.mdt ]]; then
    echo 'ddf4e8ef4ce066be6fc99dbdedcb5016ebce845fc525eabd7d967b721747da7a  evass-lt.mdt' | sha256sum --strict -c -
fi

# Use the kernel's real ELF acceptance, segment selection and allocation size.
sed -n '/^static bool mdt_header_valid(/,/^}/p
        /^static bool mdt_phdr_loadable(/,/^}/p
        /^ssize_t qcom_mdt_get_size(/,/^}/p' "$root/drivers/soc/qcom/mdt_loader.c" >loader.h
cat >check.c <<'C'
#include <elf.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#define elf32_hdr Elf32_Ehdr
#define elf32_phdr Elf32_Phdr
#define elf32_shdr Elf32_Shdr
#define PHYS_ADDR_MAX UINT64_MAX
#define QCOM_MDT_TYPE_MASK (7u << 24)
#define QCOM_MDT_TYPE_HASH (2u << 24)
#define QCOM_MDT_RELOCATABLE (1u << 27)
#define SZ_4K 4096ull
#define ALIGN(v, n) (((v) + (n) - 1) & ~((n) - 1))
typedef uint64_t phys_addr_t;
/* ELF32 offsets and 16-bit entry counts fit the 64-bit PC size type. */
_Static_assert(sizeof(size_t) >= 8, "64-bit host required");
static size_t size_add(size_t a, size_t b) { return a + b; }
static size_t size_mul(size_t a, size_t b) { return a * b; }
struct firmware { size_t size; unsigned char *data; };
#include "loader.h"

static void require(bool ok, const char *why)
{
	if (!ok) {
		fprintf(stderr, "Camera firmware rejected: %s\n", why);
		exit(1);
	}
}

static void check(const char *name, size_t bytes, size_t reserved, bool icp, const char *metadata)
{
	struct firmware fw = { bytes, malloc(bytes) };
	FILE *f = fopen(name, "rb");

	require(f && fw.data && fread(fw.data, 1, bytes, f) == bytes, name);
	fclose(f);
	ssize_t needed = qcom_mdt_get_size(&fw);
	require(needed == 7 * 1024 * 1024 && (size_t)needed <= reserved, "MDT footprint");
	const Elf32_Ehdr *h = (const void *)fw.data;
	const Elf32_Phdr *ph = (const void *)(fw.data + h->e_phoff);
	const Elf32_Phdr *hash = NULL;
	unsigned loads = 0;
	require(h->e_machine == EM_XTENSA && h->e_type == ET_EXEC, "image type");
	for (unsigned i = 0; i < h->e_phnum; i++) {
		const Elf32_Phdr *p = &ph[i];
		require(p->p_offset <= bytes && p->p_filesz <= bytes - p->p_offset, "split image");
		if ((p->p_flags & QCOM_MDT_TYPE_MASK) == QCOM_MDT_TYPE_HASH) {
			require(!hash && p->p_filesz, "metadata segment");
			hash = p;
		}
		if (!mdt_phdr_loadable(p))
			continue;
		require((p->p_flags & QCOM_MDT_RELOCATABLE) && p->p_filesz <= p->p_memsz,
			"load segment");
		loads++;
	}
	require(hash && loads == (icp ? 15 : 14), "load count");
	if (metadata) {
		unsigned char mdt[5484];
		size_t length = icp ? sizeof(mdt) : 5404;
		FILE *m = fopen(metadata, "rb");
		require(m && fread(mdt, 1, length, m) == length, metadata);
		fclose(m);
		size_t n = ph[0].p_filesz;
		require(n == h->e_phoff + h->e_phnum * sizeof(*ph) &&
			n + hash->p_filesz == length &&
			!memcmp(mdt, fw.data, n) &&
			!memcmp(mdt + n, fw.data + hash->p_offset, hash->p_filesz), metadata);
	}
	printf("%s: %u load segments, %zd of %zu bytes\n", name, loads, needed, reserved);
	free(fw.data);
}

int main(int argc, char **argv)
{
	check("CAMERA_ICP.mbn", 578200, 8 * 1024 * 1024, true, "CAMERA_ICP.mdt");
	check("evass-lt.mbn", 2028136, 7 * 1024 * 1024, false, argc == 2 ? argv[1] : NULL);
	return 0;
}
C
# glibc names its ELF structs with typedefs, Linux uses struct tags.
sed -i -E 's/struct (elf32_(hdr|phdr|shdr))/\1/g' loader.h
"${CC:-cc}" -std=gnu11 -O2 -Wall -Werror check.c -o check
if [[ -f evass-lt.mdt ]]; then ./check evass-lt.mdt; else ./check; fi

# Compile the actual fixed-offset EVA reader and HFI builders, with private memory only.
media=$root/drivers/media/platform/qcom
sed -n '/^#define EVA_IPC_BASE /,/^static bool eva_ipc_topology(/{ /^static bool eva_ipc_topology(/!p; }' \
    "$media/sm7675-eva-platform.c" >eva-reader.h
# Extract only the CPU-side pair layout and descriptor builder.
sed -n '/^struct uke_eva_dme_dma_region {/,/^struct uke_eva_dma {/{ /^struct uke_eva_dma {/!p; }' \
    "$media/uke-eva-dma.h" >eva-pair.h
echo 'struct uke_eva_dma { struct uke_eva_dme_dma_pair dme_pair; };' >>eva-pair.h
sed -n '/^static struct uke_eva_dme_buffer$/,/^}/p
        /^int uke_eva_dma_dme_pair_frame(/,/^}/p' "$media/uke-eva-dma.c" >>eva-pair.h
owner_flags=()
if grep -q "^static int eva_ipc_start(" "$media/sm7675-eva-platform.c"; then
    sed -n '/^static int eva_ipc_claim(/,/^}/p
            /^static int eva_ipc_start(.*)$/,/^}/p
            /^static int eva_ipc_ack(.*)$/,/^}/p' "$media/sm7675-eva-platform.c" >eva-owner.h
    sed -n '/^struct sm7675_eva_input {/,/^};/p
            /^static int sm7675_eva_start([^;]*$/,/^}/p
            /^static ssize_t selftest_store(/,/^}/p' "$media/sm7675-eva-platform.c" >eva-session.h
    owner_flags=(-DTEST_EVA_OWNER)
    if grep -Fq 'qcom_uke_eva_faulted()' "$media/sm7675-eva-platform.c"; then
        owner_flags+=(-DTEST_EVA_DMA_FAULT)
        sed -n '/^static ssize_t dme_status_show(/,/^}/p' "$media/sm7675-eva-platform.c" >>eva-session.h
        sed -n '/^static int eva_vpu5_issue(/,/^}/p
                /^static int eva_vpu5_wait(/,/^}/p' "$media/uke-eva-vpu5.c" >eva-transfer.h
    fi
    if grep -Fq 'sysfs_streq(buf, "check-ipc")' "$media/sm7675-eva-platform.c"; then
        owner_flags+=(-DTEST_EVA_CHECK_IPC)
    fi
    if grep -Fq 'sysfs_streq(buf, "run-local-init")' "$media/sm7675-eva-platform.c"; then
        owner_flags+=(-DTEST_EVA_LOCAL)
        if grep -Fq 'uke_eva_ipc, "local-v2"' "$media/sm7675-eva-platform.c"; then
            owner_flags+=(-DTEST_EVA_DELAYED_ACK)
            if grep -Fq 'sysfs_streq(buf, "run-local-dme-video")' "$media/sm7675-eva-platform.c"; then
                owner_flags+=(-DTEST_EVA_LOCAL_VIDEO)
            fi
        fi
    fi
fi
"${CC:-cc}" -std=gnu11 -O2 -Wall -Werror "${owner_flags[@]}" -I. -I"$media" "$here/pc-camera-ipc.c" -o ipc
./ipc

# Check the ICP control protocol against synthetic messages only.
"${RUSTC:-rustc}" --edition=2021 --test -Dwarnings "$here/pc-camera-icp.rs" -o icp
./icp
