// SPDX-License-Identifier: GPL-2.0-only
#include <drm/drm_panel.h>
#include <linux/input/xiaomi_qmi_client.h>
#include <linux/of.h>
#include <linux/soc/qcom/panel_event_notifier.h>
#include <linux/string.h>
#include <linux/workqueue.h>

#include "xiaomi_keyboard.h"
#include "xiaomi_keyboard_cache.h"
#include "xiaomi_keyboard_macro.h"
#include "xiaomi_keyboard_notifier.h"

#define KB_CMD_LEN	66

static void keyboard_early_resume_work(struct work_struct *work)
{
	MI_KB_LOG("early resume work\n");
}

static void keyboard_resume_work(struct work_struct *work)
{
	struct xiaomi_keyboard_notifier_pdata *pdata =
		container_of(work, struct xiaomi_keyboard_notifier_pdata, resume_work);
	u8 cmd[KB_CMD_LEN] = {
		0x32, 0x00, 0x4e, 0x31, 0x80, 0x38, 0x25, 0x01, 0x01, 0x5e,
	};

	keyboard_cache_put();
	pdata->screen_on = 1;

	rawdata_show("write resume cmd", cmd, sizeof(cmd));
	if (xiaomi_keyboard_data_write((const char *)cmd, sizeof(cmd)) < 0)
		MI_KB_ERR("send resume cmd failed\n");
}

static void keyboard_early_suspend_work(struct work_struct *work)
{
	u8 cmd[KB_CMD_LEN] = {
		0x32, 0x00, 0x4e, 0x31, 0x80, 0x38, 0x25, 0x01, 0x00, 0x5d,
	};

	rawdata_show("write early suspend cmd", cmd, sizeof(cmd));
	if (xiaomi_keyboard_data_write((const char *)cmd, sizeof(cmd)) < 0)
		MI_KB_ERR("send early suspend cmd failed\n");
}

static void keyboard_suspend_work(struct work_struct *work)
{
	struct xiaomi_keyboard_notifier_pdata *pdata =
		container_of(work, struct xiaomi_keyboard_notifier_pdata, suspend_work);

	pdata->screen_on = 0;
}

static void touchpad_update_report_rate_work(struct work_struct *work)
{
	struct xiaomi_keyboard_notifier_pdata *pdata =
		container_of(work, struct xiaomi_keyboard_notifier_pdata, report_rate_work);
	u8 cmd[KB_CMD_LEN] = {
		0x32, 0x00, 0x4e, 0x31, 0x80, 0x38, 0x1f, 0x01,
	};
	u32 interval;
	int ret;

	if (IS_ERR_OR_NULL(pdata)) {
		MI_KB_ERR("pdata err!\n");
		return;
	}

	interval = pdata->target_report_interval_ms;
	cmd[8] = (u8)interval;
	cmd[9] = (u8)(interval + 0x57);

	MI_KB_LOG("set touchpad report interval:%d ms\n", interval);
	rawdata_show("write report rate cmd", cmd, sizeof(cmd));

	ret = xiaomi_keyboard_data_write((const char *)cmd, sizeof(cmd));
	if (ret < 0) {
		MI_KB_ERR("send report interval err:%d\n", ret);
		return;
	}

	pdata->last_report_interval_ms = pdata->target_report_interval_ms;
}

static void keyboard_drm_notifier_callback(enum panel_event_notifier_tag tag,
					   struct panel_event_notification *notification,
					   void *pvt_data)
{
	struct xiaomi_keyboard_notifier_pdata *pdata = pvt_data;
	u32 interval;

	if (!notification || !pdata) {
		MI_KB_ERR("Invalid notification\n");
		return;
	}

	switch (notification->notif_type) {
	case DRM_PANEL_EVENT_BLANK:
	case DRM_PANEL_EVENT_BLANK_LP:
		if (notification->notif_data.early_trigger) {
			MI_KB_LOG("early_trigger keyboard suspend\n");
			queue_work(pdata->event_wq, &pdata->early_suspend_work);
		} else {
			MI_KB_LOG("keyboard suspend\n");
			queue_work(pdata->event_wq, &pdata->suspend_work);
		}
		break;

	case DRM_PANEL_EVENT_UNBLANK:
		if (notification->notif_data.early_trigger) {
			MI_KB_LOG("early_trigger keyboard resume\n");
			queue_work(pdata->event_wq, &pdata->early_resume_work);
		} else {
			MI_KB_LOG("keyboard resume\n");
			queue_work(pdata->event_wq, &pdata->resume_work);
		}
		break;

	case DRM_PANEL_EVENT_FPS_CHANGE:
		if (notification->notif_data.early_trigger)
			break;

		if (!pdata->screen_on) {
			MI_KB_LOG("ignore fps change when panel off\n");
			break;
		}

		if (notification->notif_data.new_fps <= 50) {
			MI_KB_LOG("ignore idle fps: %d\n",
				  notification->notif_data.new_fps);
			break;
		}

		switch (notification->notif_data.new_fps) {
		case 60:
			interval = 8;
			break;
		case 90:
			interval = 11;
			break;
		case 120:
			interval = 8;
			break;
		case 144:
			interval = 7;
			break;
		default:
			MI_KB_LOG("unmapped fps: %d\n",
				  notification->notif_data.new_fps);
			return;
		}

		pdata->target_report_interval_ms = interval;
		MI_KB_LOG("fps=%u -> touchpad report interval=%u ms\n",
			  notification->notif_data.new_fps, interval);
		queue_work(pdata->event_wq, &pdata->report_rate_work);
		break;

	default:
		break;
	}
}

bool xiaomi_keyboard_is_screen_on(void)
{
	struct xiaomi_keyboard_notifier_pdata *pdata = get_keyboard_notifier_pdata();

	if (IS_ERR_OR_NULL(pdata))
		return true;

	return pdata->screen_on != 0;
}

void xiaomi_keyboard_resync_report_rate(void)
{
	struct xiaomi_keyboard_notifier_pdata *pdata = get_keyboard_notifier_pdata();

	if (IS_ERR_OR_NULL(pdata) || !pdata->event_wq)
		return;

	queue_work(pdata->event_wq, &pdata->report_rate_work);
}

static int keyboard_check_panel(struct xiaomi_keyboard_notifier_pdata *pdata,
				struct device_node *np)
{
	struct device_node *node;
	struct drm_panel *panel;
	int count;
	int i;

	count = of_count_phandle_with_args(np, "panel", NULL);
	MI_KB_LOG("panel count=%d\n", count);
	if (count < 1)
		return -ENODEV;

	for (i = 0; i < count; i++) {
		node = of_parse_phandle(np, "panel", i);
		panel = of_drm_find_panel(node);
		of_node_put(node);
		if (!IS_ERR(panel)) {
			pdata->active_panel = panel;
			return 0;
		}
	}

	return -EPROBE_DEFER;
}

int xiaomi_keyboard_notifier_init(struct xiaomi_keyboard_notifier_pdata *pdata,
				  struct device_node *np)
{
	void *cookie;
	int ret;

	MI_KB_LOG("enter\n");

	if (IS_ERR_OR_NULL(pdata) || IS_ERR_OR_NULL(np))
		return -EINVAL;

	ret = keyboard_check_panel(pdata, np);
	if (ret) {
		MI_KB_LOG("keyboard_check_panel ret=%d\n", ret);
		return ret;
	}

	pdata->event_wq = create_singlethread_workqueue("kb-event-queue");
	if (!pdata->event_wq) {
		MI_KB_ERR("create kb-event-queue failed!\n");
		return -ENOMEM;
	}

	pdata->target_report_interval_ms = 8;
	pdata->last_report_interval_ms = 8;
	INIT_WORK(&pdata->early_resume_work, keyboard_early_resume_work);
	INIT_WORK(&pdata->resume_work, keyboard_resume_work);
	INIT_WORK(&pdata->early_suspend_work, keyboard_early_suspend_work);
	INIT_WORK(&pdata->suspend_work, keyboard_suspend_work);
	INIT_WORK(&pdata->report_rate_work, touchpad_update_report_rate_work);

	if (pdata->active_panel) {
		cookie = panel_event_notifier_register(PANEL_EVENT_NOTIFICATION_PRIMARY,
						       PANEL_EVENT_NOTIFIER_CLIENT_KEYBOARD,
						       pdata->active_panel,
						       keyboard_drm_notifier_callback,
						       pdata);
		pdata->notifier_cookie = cookie;
		if (!cookie || IS_ERR(cookie)) {
			MI_KB_LOG("register drm_notifier failed. \n");
			destroy_workqueue(pdata->event_wq);
			pdata->event_wq = NULL;
			return IS_ERR(cookie) ? PTR_ERR(cookie) : -EINVAL;
		}
	}

	pdata->screen_on = 1;
	MI_KB_LOG("success. \n");
	return 0;
}

void xiaomi_keyboard_notifier_deinit(struct xiaomi_keyboard_notifier_pdata *pdata)
{
	if (IS_ERR_OR_NULL(pdata))
		return;

	if (!IS_ERR_OR_NULL(pdata->notifier_cookie)) {
		panel_event_notifier_unregister(pdata->notifier_cookie);
		pdata->notifier_cookie = NULL;
	}

	if (pdata->event_wq) {
		flush_workqueue(pdata->event_wq);
		destroy_workqueue(pdata->event_wq);
		pdata->event_wq = NULL;
	}

	MI_KB_LOG("xiaomi_keyboard_notifier_deinit success!");
}
