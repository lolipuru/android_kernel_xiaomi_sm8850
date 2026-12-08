// SPDX-License-Identifier: GPL-2.0-only
#include <linux/cpumask.h>
#include <linux/input/xiaomi_qmi_client.h>
#include <linux/kthread.h>
#include <linux/sched.h>
#include <linux/sched/types.h>
#include <linux/semaphore.h>
#include <linux/string.h>
#include <linux/unaligned.h>
#include <uapi/linux/sched/types.h>

#include "xiaomi_keyboard.h"
#include "xiaomi_keyboard_cache.h"
#include "xiaomi_keyboard_chardev.h"
#include "xiaomi_keyboard_input.h"
#include "xiaomi_keyboard_ipc_client.h"
#include "xiaomi_keyboard_macro.h"
#include "xiaomi_keyboard_notifier.h"
#include "xiaomi_keypad.h"
#include "xiaomi_touchpad.h"

#define KB_IPC_RT_PRIO		99

static const u8 target_pattern[30] = {
	[0 ... 29] = 0x0a,
};

static void xiaomi_keyboard_specified_packets_detect(const u8 *p)
{
	struct xiaomi_keypad_pdata *kp = get_keypad_pdata();
	struct xiaomi_touchpad_pdata *tp;
	struct xiaomi_keyboard_notifier_pdata *notifier;
	static u8 keyboard_connected;
	static u8 keyboard_power;
	static u8 keyboard_pogo_pin;
	static u16 version_touchpad;
	static u16 version_176x;
	u8 prev_connected;
	u8 sleep_state;

	if (IS_ERR_OR_NULL(kp)) {
		MI_KB_ERR("keypad_pdata err!\n");
		return;
	}

	if (!p || p[0] != 0x38 || p[1] != 0x80)
		return;

	switch (p[2]) {
	case 0x01:
		version_176x = ((u16)p[5] << 8) | p[4];
		version_touchpad = get_unaligned_le16(&p[6]);
		snprintf(kp->version_keyboard, sizeof(kp->version_keyboard), "%x",
			 version_176x);
		snprintf(kp->version_touchpad, sizeof(kp->version_touchpad), "%x",
			 version_touchpad);

		tp = get_touchpad_pdata();
		if (!IS_ERR_OR_NULL(tp)) {
			tp->pid = get_unaligned_le16(&p[9]);
			xiaomi_touchpad_edge_filter_param_set(tp->of_node, tp->pid);
		}

		if (keyboard_connected && keyboard_power) {
			MI_KB_LOG("Connected=[%d] Power=[%d] POGOPIN=[%s] versionKeyboard=[%s] versionTouchpad=[%s]\n",
				  keyboard_connected, keyboard_power,
				  keyboard_pogo_pin ? "ERROR" : "OK",
				  kp->version_keyboard[0] ? kp->version_keyboard : "null",
				  kp->version_touchpad[0] ? kp->version_touchpad : "null");
		} else {
			MI_KB_LOG("Connected=[%d] Power=[%d]\n",
				  keyboard_connected, keyboard_power);
		}
		break;

	case 0xa2:
		prev_connected = keyboard_connected;
		kp->keyboard_status = p[7];
		keyboard_connected = p[7] & 0x01;
		keyboard_power = (p[7] >> 1) & 0x01;
		keyboard_pogo_pin = (p[7] >> 6) & 0x01;
		kp->connected = keyboard_connected;

		MI_KB_LOG("0xA2 keyboard connect=%d, keyboard_power=%d, keyboard_pogo_pin=%d, prev_connected=%d\n",
			  keyboard_connected, keyboard_power, keyboard_pogo_pin,
			  prev_connected);

		if (!prev_connected && keyboard_connected == 1 && keyboard_power == 1) {
			notifier = get_keyboard_notifier_pdata();
			if (!IS_ERR_OR_NULL(notifier)) {
				xiaomi_keyboard_resync_report_rate();
				MI_KB_LOG("keyboard connect, resend target_report_interval_ms=%d\n",
					  notifier->target_report_interval_ms);
			}
		}

		if (keyboard_connected && keyboard_power) {
			MI_KB_LOG("Connected=[%d] Power=[%d] POGOPIN=[%s]\n",
				  keyboard_connected, keyboard_power,
				  keyboard_pogo_pin ? "ERROR" : "OK");
			xiaomi_keypad_notify(keyboard_pogo_pin ? -1 : 1, version_176x);
		} else {
			MI_KB_LOG("Connected=[%d] Power=[%d]\n",
				  keyboard_connected, keyboard_power);
			xiaomi_keypad_notify(0, version_176x);
			if (!keyboard_connected)
				xiaomi_keyboard_touchpad_packet_recovery();
		}
		break;

	case 0xa4:
		kp->hall_status = p[6];
		MI_KB_LOG("Connected=[%d] Power=[%d] POGOPIN=[%s] HALL_N=[%s]\n",
			  keyboard_connected, keyboard_power,
			  keyboard_pogo_pin ? "ERROR" : "OK",
			  kp->hall_status ? "NEAR" : "FAR");
		break;

	case 0x28:
		sleep_state = p[4];
		kp->keyboard_sleep = (sleep_state == 0);
		MI_KB_LOG("KeyboardSleep=[%d]\n", kp->keyboard_sleep);

		if (!sleep_state) {
			tp = get_touchpad_pdata();
			if (!IS_ERR_OR_NULL(tp))
				tp->touchpad_received = 0;
			MI_KB_LOG("keyboard sleep, slot recovery re-armed\n");
		} else {
			notifier = get_keyboard_notifier_pdata();
			if (!IS_ERR_OR_NULL(notifier) &&
			    notifier->target_report_interval_ms !=
			    notifier->last_report_interval_ms) {
				xiaomi_keyboard_resync_report_rate();
				MI_KB_LOG("keyboard wakeup, resync report interval %d\n",
					  notifier->target_report_interval_ms);
			}
			xiaomi_touchpad_slot_recovery();
			MI_KB_LOG("keyboard wakeup, touchpad slot recovery done\n");
		}
		break;

	default:
		break;
	}
}

static bool valid_third_byte(u8 third_byte)
{
	return third_byte == 0x39 || third_byte == 0x4a ||
	       third_byte == 0x5b || third_byte == 0x6c;
}

static void ipc_data_parse(const u8 *buf)
{
	u8 *cursor;
	int rem;
	bool screen_on;

	MI_KB_LOG("datalen=%d\n", XIAOMI_QMI_DATA_MAX_LEN);
	rawdata_show("ipc_data_parse", (char *)buf, XIAOMI_QMI_DATA_MAX_LEN);

	if (IS_ERR_OR_NULL(get_keyboard_notifier_pdata())) {
		MI_KB_LOG("get_keyboard_notifier_pdata failed\n");
		return;
	}

	if (!memcmp(buf, target_pattern, sizeof(target_pattern))) {
		MI_KB_ERR("ADSP crash!\n");
		xiaomi_keyboard_touchpad_packet_recovery();
		return;
	}

	if ((buf[0] & 0x7f) != 0x57) {
		MI_KB_ERR("first_byte error\n");
		rawdata_show("_first_byte_err_", (char *)buf, XIAOMI_QMI_DATA_MAX_LEN);
		return;
	}

	if (!valid_third_byte(buf[2])) {
		if (!buf[2])
			MI_KB_LOG("third_byte is null, invalid data\n");
		else
			MI_KB_ERR("third_byte error\n");
		rawdata_show("_third_byte_error_", (char *)buf, XIAOMI_QMI_DATA_MAX_LEN);
		return;
	}

	cursor = (u8 *)buf + 3;
	rem = XIAOMI_QMI_DATA_MAX_LEN - 3;

	while (rem > 0) {
		u8 type = cursor[0];
		int step;

		switch (type) {
		case 0x02:
			if (rem < 8)
				return;
			xiaomi_keyboard_input_write(KB_INPUT_MOUSE, cursor, 8);
			step = 8;
			break;

		case 0x05:
			if (rem < 9)
				return;
			screen_on = xiaomi_keyboard_is_screen_on();
			if (screen_on) {
				keyboard_cache_put();
				xiaomi_keyboard_input_write(KB_INPUT_KEYPAD, cursor, 9);
			} else {
				xiaomi_keyboard_input_wakeup();
				keyboard_cache_insert(KB_INPUT_KEYPAD, cursor, 9);
				if (cursor[3] != 0x70)
					keyboard_cache_insert(KB_INPUT_KEYPAD, cursor, 9);
			}
			step = 9;
			break;

		case 0x06:
			if (rem < 5)
				return;
			screen_on = xiaomi_keyboard_is_screen_on();
			if (screen_on) {
				keyboard_cache_put();
				xiaomi_keyboard_input_write(KB_INPUT_CONSUMER, cursor, 5);
			} else {
				xiaomi_keyboard_input_wakeup();
				keyboard_cache_insert(KB_INPUT_CONSUMER, cursor, 5);
			}
			step = 5;
			break;

		case 0x19:
			if (rem < 27)
				return;
			screen_on = xiaomi_keyboard_is_screen_on();
			if (screen_on) {
				if (xiaomi_touchpad_edge_filter((char *)cursor))
					xiaomi_keyboard_input_write(KB_INPUT_TOUCHPAD,
								    cursor, 27);
			} else if (cursor[1]) {
				xiaomi_keyboard_input_wakeup();
				xiaomi_keyboard_input_write(KB_INPUT_TOUCHPAD, cursor, 27);
			}
			step = 27;
			break;

		case 0x22:
			if (rem < 16)
				return;
			xiaomi_keyboard_specified_packets_detect(cursor + 2);
			chardev_client_write(cursor, 16);
			rawdata_show("_vendor_one_16byte_", (char *)cursor, 16);
			step = 16;
			break;

		case 0x23:
			if (rem < 32)
				return;
			xiaomi_keyboard_specified_packets_detect(cursor + 2);
			chardev_client_write(cursor, 32);
			xiaomi_keyboard_input_write(4, cursor, 32);
			rawdata_show("_vendor_one_32byte_", (char *)cursor, 32);
			step = 32;
			break;

		case 0x24:
			xiaomi_keyboard_specified_packets_detect(cursor + 2);
			chardev_client_write(cursor, rem);
			rawdata_show("_vendor_one_64byte_", (char *)cursor, rem);
			return;

		case 0x26:
			xiaomi_keyboard_specified_packets_detect(cursor + 2);
			chardev_client_write(cursor, rem);
			rawdata_show("_vendor_two_64byte_", (char *)cursor, rem);
			return;

		default:
			return;
		}

		cursor += step;
		rem -= step;
	}
}

static int keyboard_ipc_loop(void *arg)
{
	struct xiaomi_keyboard_ipc_client_pdata *pdata = arg;

	while (!kthread_should_stop() && !READ_ONCE(pdata->stopping)) {
		u8 *item;

		if (down_interruptible(&xiaomi_keyboard_shared_data.sem))
			break;

		if (kthread_should_stop() || READ_ONCE(pdata->stopping))
			break;

		mutex_lock(&xiaomi_keyboard_shared_data.lock);
		if (!xiaomi_keyboard_shared_data.items) {
			MI_KB_LOG("xiaomi_keyboard_shared_data.items is NULL");
			mutex_unlock(&xiaomi_keyboard_shared_data.lock);
			continue;
		}

		if (xiaomi_keyboard_shared_data.count) {
			item = xiaomi_keyboard_shared_data.items[xiaomi_keyboard_shared_data.read_index];
			ipc_data_parse(item);
			xiaomi_keyboard_shared_data.read_index =
				(xiaomi_keyboard_shared_data.read_index + 1) %
				xiaomi_keyboard_shared_data.capacity;
			xiaomi_keyboard_shared_data.count--;
			MI_KB_LOG("count = %d, read index = %d.",
				  xiaomi_keyboard_shared_data.count,
				  xiaomi_keyboard_shared_data.read_index);
		}
		mutex_unlock(&xiaomi_keyboard_shared_data.lock);
	}

	return 0;
}

int xiaomi_keyboard_ipc_client_init(struct xiaomi_keyboard_ipc_client_pdata *pdata)
{
	struct sched_param param = {
		.sched_priority = KB_IPC_RT_PRIO,
	};
	cpumask_t cpumask;
	struct task_struct *task;
	int cpu;

	if (IS_ERR_OR_NULL(pdata))
		return -EINVAL;

	pdata->stopping = false;
	task = kthread_run(keyboard_ipc_loop, pdata, "keyboard_ipc_loop");
	pdata->task = task;
	if (IS_ERR_OR_NULL(task))
		return IS_ERR(task) ? PTR_ERR(task) : -ECHILD;

	MI_KB_LOG("%s prio improve to %d", __func__, param.sched_priority);
	sched_setscheduler_nocheck(task, SCHED_FIFO, &param);

	cpumask_clear(&cpumask);
	for (cpu = 0; cpu < 3; cpu++) {
		if (cpu_possible(cpu))
			cpumask_set_cpu(cpu, &cpumask);
	}
	if (!cpumask_empty(&cpumask))
		set_cpus_allowed_ptr(task, &cpumask);

	MI_KB_LOG("%s CPU affinity %d ", __func__, task->nr_cpus_allowed);
	MI_KB_LOG("xiaomi_keyboard_ipc_client_init success!");
	return 0;
}

void xiaomi_keyboard_ipc_client_deinit(struct xiaomi_keyboard_ipc_client_pdata *pdata)
{
	if (IS_ERR_OR_NULL(pdata))
		return;

	if (!IS_ERR_OR_NULL(pdata->task)) {
		WRITE_ONCE(pdata->stopping, true);
		up(&xiaomi_keyboard_shared_data.sem);
		kthread_stop(pdata->task);
		pdata->task = NULL;
	}

	MI_KB_LOG("xiaomi_keyboard_ipc_client_deinit success!");
}
