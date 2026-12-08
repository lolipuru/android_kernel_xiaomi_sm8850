/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _XIAOMI_KEYPAD_H_
#define _XIAOMI_KEYPAD_H_

#include <linux/device.h>
#include <linux/init.h>
#include <linux/input.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/rtc.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/types.h>

#include "xiaomi_keyboard_evdev.h"

struct xiaomi_keypad_pdata {
	struct class *class;
	dev_t dev_num;
	struct device *dev;
	struct attribute_group attrs;

	spinlock_t last_keypad_events_lock;
	struct proc_dir_entry *last_keypad_events_proc;
	struct last_keypad_event last_keypad_events;

	u16 keyboard_status;
	int hall_status;
	int connected;
	int keyboard_sleep;
	char version_keyboard[5];
	char version_touchpad[5];
	int notify_status;
	u16 notify_version;
};

int xiaomi_keypad_init(struct class *class, dev_t dev_num,
		       struct xiaomi_keypad_pdata *keypad_pdata);
void xiaomi_keypad_deinit(struct xiaomi_keypad_pdata *pdata);
void xiaomi_keypad_notify(int status, u16 version);

#endif /* _XIAOMI_KEYPAD_H_ */
