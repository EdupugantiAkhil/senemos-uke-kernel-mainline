// SPDX-License-Identifier: GPL-2.0-only
/* Disposable ARM64 loader check. No hardware access or firmware requests. */
#include <dlfcn.h>
#include <stdio.h>

int main(int argc, char **argv)
{
	void *systemd = dlopen("/usr/lib64/systemd/libsystemd-shared-263-rc2-4.fc46.so",
			       RTLD_NOW | RTLD_LOCAL);
	if (!systemd) {
		fprintf(stderr, "%s\n", dlerror());
		return 1;
	}
	int (*crypto)(void) = dlsym(systemd, "dlopen_libcrypto");
	int (*ssl)(void) = dlsym(systemd, "dlopen_libssl");
	if (!crypto || !ssl || crypto() < 0 || ssl() < 0 ||
	    !dlopen("libcrypto.so.4", RTLD_NOLOAD | RTLD_NOW) ||
	    !dlopen("libssl.so.4", RTLD_NOLOAD | RTLD_NOW) ||
	    dlopen("libcrypto.so.3", RTLD_NOLOAD | RTLD_NOW) ||
	    dlopen("libssl.so.3", RTLD_NOLOAD | RTLD_NOW)) {
		fputs("Unexpected systemd OpenSSL selection\n", stderr);
		return 1;
	}
	puts("systemd uses libcrypto.so.4 and libssl.so.4");
	for (int i = 1; i < argc; ++i) {
		if (!dlopen(argv[i], RTLD_NOW | RTLD_LOCAL)) {
			fprintf(stderr, "%s: %s\n", argv[i], dlerror());
			return 1;
		}
		puts(argv[i]);
	}
	return 0;
}
