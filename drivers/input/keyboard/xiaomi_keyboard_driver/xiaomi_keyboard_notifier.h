/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _XIAOMI_KEYBOARD_NOTIFIER_H_
#define _XIAOMI_KEYBOARD_NOTIFIER_H_

#include <drm/drm_panel.h>
#include <linux/of.h>
#include <linux/types.h>
#include <linux/workqueue.h>

struct xiaomi_keyboard_notifier_pdata {
	struct drm_panel *active_panel;
	void *notifier_cookie;
	struct workqueue_struct *event_wq;
	struct work_struct early_resume_work;
	struct work_struct resume_work;
	struct work_struct early_suspend_work;
	struct work_struct suspend_work;
	struct work_struct report_rate_work;
	u32 target_report_interval_ms;
	u32 last_report_interval_ms;
	int screen_on;
};

int xiaomi_keyboard_notifier_init(struct xiaomi_keyboard_notifier_pdata *pdata,
				  struct device_node *np);
void xiaomi_keyboard_notifier_deinit(struct xiaomi_keyboard_notifier_pdata *pdata);
bool xiaomi_keyboard_is_screen_on(void);
void xiaomi_keyboard_resync_report_rate(void);

#endif /* _XIAOMI_KEYBOARD_NOTIFIER_H_ */
