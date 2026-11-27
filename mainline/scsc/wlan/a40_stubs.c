// SPDX-License-Identifier: GPL-2.0-only
/* Stubs for features not built in the A40 mainline port (nl80211 vendor / GSCAN) */
#include "dev.h"
#include "nl80211_vendor.h"

void slsi_check_num_radios(struct slsi_dev *sdev)
{
	sdev->lls_num_radio = 1;
}
