/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _XIAOMI_QMI_CLIENT_H_
#define _XIAOMI_QMI_CLIENT_H_

#include <linux/mutex.h>
#include <linux/semaphore.h>
#include <linux/types.h>

#define XIAOMI_QMI_DATA_MAX_LEN 128
#define XIAOMI_QMI_FIFO_DEPTH 10

struct xiaomi_keyboard_shared_data {
	u8 (*items)[XIAOMI_QMI_DATA_MAX_LEN];
	u8 read_index;
	u8 write_index;
	u8 capacity;
	u8 count;
	struct mutex lock;
	struct semaphore sem;
};

extern struct xiaomi_keyboard_shared_data xiaomi_keyboard_shared_data;
ssize_t xiaomi_keyboard_data_write(const char *buf, size_t count);

#endif /* _XIAOMI_QMI_CLIENT_H_ */
