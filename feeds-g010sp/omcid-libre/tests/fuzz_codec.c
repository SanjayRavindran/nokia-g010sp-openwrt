/* SPDX-License-Identifier: GPL-2.0-only */
/* Optional libFuzzer entry. The million-iteration loop is in phase1a.c. */
#include "omci.h"

#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static struct omci_mib *mib;
	struct omci_frame frame;
	uint8_t raw[96];
	uint8_t out[OMCI_FRAME_LEN];
	size_t n;
	char err[64];

	if (!mib) {
		mib = omci_mib_new();
		if (!mib)
			return 0;
		if (omci_mib_parse(mib, "2 0 0\n256 0\n", err, sizeof err) != 0)
			return 0;
	}
	n = size;
	if (n > sizeof raw)
		n = sizeof raw;
	if (n && data)
		memcpy(raw, data, n);
	if (omci_decode(raw, n, &frame)) {
		omci_encode(&frame, &omci_passthrough, out);
		omci_encode(&frame, &omci_aal5, out);
	}
	omci_handle_frame(mib, raw, n, NULL, &omci_passthrough, out);
	omci_handle_frame(mib, raw, n, NULL, &omci_aal5, out);
	return 0;
}
