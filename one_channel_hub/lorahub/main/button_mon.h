/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 Cubicore - Robie Elliz Tizon (@RobieElliz)
 */
#ifndef _BUTTON_MON_H
#define _BUTTON_MON_H

#ifdef __cplusplus
extern "C" {
#endif

typedef void ( *button_double_tap_cb_t )( void );

void button_mon_init( button_double_tap_cb_t on_double_tap );

#ifdef __cplusplus
}
#endif

#endif  // _BUTTON_MON_H
