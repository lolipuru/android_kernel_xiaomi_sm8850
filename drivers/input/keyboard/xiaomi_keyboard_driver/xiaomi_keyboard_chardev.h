/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _XIAOMI_KEYBOARD_CHARDEV_H_
#define _XIAOMI_KEYBOARD_CHARDEV_H_

#include <linux/device.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/types.h>
#include <linux/wait.h>

#define KB_CHARDEV_BUF_SLOTS	10
#define KB_CHARDEV_DATA_LEN	68

struct xiaomi_keyboard_chardev_pdata {
	int major;
	struct class *class;
	struct device *dev;
};

int xiaomi_keyboard_chardev_init(struct class *class,
				 struct xiaomi_keyboard_chardev_pdata *pdata);
void xiaomi_keyboard_chardev_deinit(struct xiaomi_keyboard_chardev_pdata *pdata);
int chardev_client_write(void *data, size_t len);

#endif /* _XIAOMI_KEYBOARD_CHARDEV_H_ */
