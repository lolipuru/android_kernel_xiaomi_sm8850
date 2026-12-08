/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _XIAOMI_KEYBOARD_CACHE_H_
#define _XIAOMI_KEYBOARD_CACHE_H_

#include <linux/mutex.h>
#include <linux/timer.h>
#include <linux/types.h>
#include <linux/workqueue.h>

#define KB_CACHE_MAX_BLOCKS	30
#define KB_CACHE_DATA_MAX	10

struct kb_cache_slot {
	int type;
	int datalen;
	u8 data[KB_CACHE_DATA_MAX];
};

struct xiaomi_keyboard_cache_pdata {
	struct kb_cache_slot cache_buf[KB_CACHE_MAX_BLOCKS];
	u8 read_pos;
	u8 write_pos;
	struct mutex cache_mutex;
	struct timer_list cache_timer;
	u8 cache_cnt;
	struct workqueue_struct *cache_wq;
	struct work_struct expire_work;
};

int xiaomi_keyboard_cache_init(struct xiaomi_keyboard_cache_pdata *pdata);
void xiaomi_keyboard_cache_deinit(struct xiaomi_keyboard_cache_pdata *pdata);
int keyboard_cache_insert(int type, void *data, size_t datalen);
int keyboard_cache_put(void);

#endif /* _XIAOMI_KEYBOARD_CACHE_H_ */
