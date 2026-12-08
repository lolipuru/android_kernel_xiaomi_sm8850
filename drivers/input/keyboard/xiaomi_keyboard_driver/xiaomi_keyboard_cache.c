// SPDX-License-Identifier: GPL-2.0-only
#include <linux/jiffies.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/timer.h>
#include <linux/workqueue.h>

#include "xiaomi_keyboard.h"
#include "xiaomi_keyboard_cache.h"
#include "xiaomi_keyboard_input.h"
#include "xiaomi_keyboard_macro.h"

#define KB_CACHE_TIMEOUT	(2 * HZ)

static void keyboard_cache_expire(struct work_struct *work)
{
	struct xiaomi_keyboard_cache_pdata *pdata =
		container_of(work, struct xiaomi_keyboard_cache_pdata, expire_work);

	MI_KB_LOG("cache time expire\n");

	if (IS_ERR_OR_NULL(pdata)) {
		MI_KB_ERR("invalid cache struct\n");
		return;
	}

	mutex_lock(&pdata->cache_mutex);
	while (pdata->cache_cnt) {
		u8 pos = pdata->read_pos % KB_CACHE_MAX_BLOCKS;
		struct kb_cache_slot *node = &pdata->cache_buf[pos];

		rawdata_show("cache put", node->data, node->datalen);
		xiaomi_keyboard_input_write(node->type, node->data, node->datalen);
		pdata->read_pos++;
		pdata->cache_cnt--;
	}
	mutex_unlock(&pdata->cache_mutex);
}

static void keyboard_cache_timer_callback(struct timer_list *t)
{
	struct xiaomi_keyboard_cache_pdata *pdata =
		from_timer(pdata, t, cache_timer);

	if (pdata && pdata->cache_wq)
		queue_work(pdata->cache_wq, &pdata->expire_work);
}

int keyboard_cache_put(void)
{
	struct xiaomi_keyboard_cache_pdata *pdata = get_keyboard_cache_pdata();

	if (IS_ERR_OR_NULL(pdata)) {
		MI_KB_ERR("invalid cache struct\n");
		return -EINVAL;
	}

	if (timer_pending(&pdata->cache_timer))
		del_timer_sync(&pdata->cache_timer);

	mutex_lock(&pdata->cache_mutex);
	while (pdata->cache_cnt) {
		u8 pos = pdata->read_pos % KB_CACHE_MAX_BLOCKS;
		struct kb_cache_slot *node = &pdata->cache_buf[pos];

		if (node->type == KB_INPUT_KEYPAD && node->datalen >= 4 &&
		    node->data[3] == 0x70) {
			MI_KB_LOG("skip keycode 0x70 in cache\n");
		} else {
			rawdata_show("cache put", node->data, node->datalen);
			xiaomi_keyboard_input_write(node->type, node->data, node->datalen);
		}
		pdata->read_pos++;
		pdata->cache_cnt--;
	}
	mutex_unlock(&pdata->cache_mutex);

	return 0;
}

int keyboard_cache_insert(int type, void *data, size_t datalen)
{
	struct xiaomi_keyboard_cache_pdata *pdata = get_keyboard_cache_pdata();
	int ret = 0;

	if (IS_ERR_OR_NULL(pdata)) {
		MI_KB_ERR("invalid cache struct\n");
		return -EINVAL;
	}

	if (!data || !datalen)
		return -EINVAL;

	rawdata_show("cache insert", data, datalen);

	mutex_lock(&pdata->cache_mutex);
	if (pdata->cache_cnt < KB_CACHE_MAX_BLOCKS) {
		u8 pos = pdata->write_pos % KB_CACHE_MAX_BLOCKS;
		size_t copy_len = min_t(size_t, datalen, KB_CACHE_DATA_MAX);

		memcpy(pdata->cache_buf[pos].data, data, copy_len);
		pdata->cache_buf[pos].datalen = copy_len;
		pdata->cache_buf[pos].type = type;
		pdata->write_pos++;
		pdata->cache_cnt++;
		mod_timer(&pdata->cache_timer, jiffies + KB_CACHE_TIMEOUT);
	} else {
		MI_KB_ERR("cache is full\n");
		ret = -ENOSPC;
	}
	mutex_unlock(&pdata->cache_mutex);

	return ret;
}

int xiaomi_keyboard_cache_init(struct xiaomi_keyboard_cache_pdata *pdata)
{
	if (IS_ERR_OR_NULL(pdata))
		return -EINVAL;

	pdata->read_pos = 0;
	pdata->write_pos = 0;
	pdata->cache_cnt = 0;
	mutex_init(&pdata->cache_mutex);
	timer_setup(&pdata->cache_timer, keyboard_cache_timer_callback, 0);

	pdata->cache_wq = create_singlethread_workqueue("nanosic-cache-queue");
	if (!pdata->cache_wq) {
		MI_KB_ERR("create nanosic-cache-queue failed!\n");
		return -ENOMEM;
	}

	INIT_WORK(&pdata->expire_work, keyboard_cache_expire);
	MI_KB_LOG("xiaomi_keyboard_cache_init success!");
	return 0;
}

void xiaomi_keyboard_cache_deinit(struct xiaomi_keyboard_cache_pdata *pdata)
{
	if (IS_ERR_OR_NULL(pdata))
		return;

	del_timer_sync(&pdata->cache_timer);
	cancel_work_sync(&pdata->expire_work);
	if (pdata->cache_wq) {
		destroy_workqueue(pdata->cache_wq);
		pdata->cache_wq = NULL;
	}

	MI_KB_LOG("xiaomi_keyboard_cache_deinit success!");
}
