/* SPDX-License-Identifier: 0BSD */
/*
 * Copyright (C) 2026 by buhflipexplode <buhflipexplode@proton.me>
 *
 * rfkill: Linux /dev/rfkill and /sys/class/rfkill radio control helpers.
 */

#ifndef CURVENET_RFKILL_H
#define CURVENET_RFKILL_H

#define CN_RFKILL_WLAN      1
#define CN_RFKILL_BLUETOOTH 2

int cn_rfkill_get(int type, int *soft_blocked, int *hard_blocked, int *found);
int cn_rfkill_set(int type, int block);

#endif /* CURVENET_RFKILL_H */
