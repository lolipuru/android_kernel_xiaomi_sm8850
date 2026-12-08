/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _XIAOMI_KEYBOARD_INPUT_H_
#define _XIAOMI_KEYBOARD_INPUT_H_

#include <linux/hid.h>
#include <linux/input.h>
#include <linux/types.h>

enum xiaomi_kb_input_type {
	KB_INPUT_KEYPAD = 0,
	KB_INPUT_CONSUMER = 1,
	KB_INPUT_MOUSE = 2,
	KB_INPUT_TOUCHPAD = 3,
};

struct xiaomi_kb_input_dev_desc {
	const char *name;
	const char *phys;
	const char *uniq;
	const u8 *rd_data;
	size_t rd_size;
	u16 bus;
	u16 vendor;
	u16 product;
	u16 version;
	u16 country;
};

struct xiaomi_keyboard_input_pdata {
	struct hid_device *consumer_dev;
	struct hid_device *keypad_dev;
	struct hid_device *mouse_dev;
	struct hid_device *touchpad_dev;
	struct input_dev *wakeup_dev;
};

int xiaomi_keyboard_input_init(struct xiaomi_keyboard_input_pdata *pdata);
void xiaomi_keyboard_input_deinit(struct xiaomi_keyboard_input_pdata *pdata);
int xiaomi_keyboard_input_write(int type, void *buf, size_t len);
void xiaomi_keyboard_touchpad_packet_recovery(void);
void xiaomi_touchpad_slot_recovery(void);
void xiaomi_keyboard_input_wakeup(void);

#endif /* _XIAOMI_KEYBOARD_INPUT_H_ */
