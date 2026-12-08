/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _XIAOMI_KEYBOARD_IPC_CLIENT_H_
#define _XIAOMI_KEYBOARD_IPC_CLIENT_H_

#include <linux/sched.h>
#include <linux/types.h>

struct xiaomi_keyboard_ipc_client_pdata {
	struct task_struct *task;
	bool stopping;
};

int xiaomi_keyboard_ipc_client_init(struct xiaomi_keyboard_ipc_client_pdata *pdata);
void xiaomi_keyboard_ipc_client_deinit(struct xiaomi_keyboard_ipc_client_pdata *pdata);

#endif /* _XIAOMI_KEYBOARD_IPC_CLIENT_H_ */
