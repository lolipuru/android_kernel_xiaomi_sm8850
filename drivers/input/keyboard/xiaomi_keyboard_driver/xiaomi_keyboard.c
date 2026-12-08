// SPDX-License-Identifier: GPL-2.0-only
#include "xiaomi_keyboard_macro.h"
#include "xiaomi_keyboard.h"

static struct xiaomi_keyboard_pdata *keyboard_pdata;

struct xiaomi_keyboard_pdata *get_keyboard_pdata(void)
{
	return keyboard_pdata;
}

struct xiaomi_touchpad_pdata *get_touchpad_pdata(void)
{
	if (IS_ERR_OR_NULL(keyboard_pdata))
		return NULL;

	return &keyboard_pdata->touchpad_pdata;
}

struct xiaomi_keypad_pdata *get_keypad_pdata(void)
{
	if (IS_ERR_OR_NULL(keyboard_pdata))
		return NULL;

	return &keyboard_pdata->keypad_pdata;
}

struct xiaomi_keyboard_ipc_client_pdata *get_keyboard_ipc_client_pdata(void)
{
	if (IS_ERR_OR_NULL(keyboard_pdata))
		return NULL;

	return &keyboard_pdata->ipc_client_pdata;
}

struct xiaomi_keyboard_notifier_pdata *get_keyboard_notifier_pdata(void)
{
	if (IS_ERR_OR_NULL(keyboard_pdata))
		return NULL;

	return &keyboard_pdata->notifier_pdata;
}

struct xiaomi_keyboard_chardev_pdata *get_keyboard_chardev_pdata(void)
{
	if (IS_ERR_OR_NULL(keyboard_pdata))
		return NULL;

	return &keyboard_pdata->chardev_pdata;
}

struct xiaomi_keyboard_cache_pdata *get_keyboard_cache_pdata(void)
{
	if (IS_ERR_OR_NULL(keyboard_pdata))
		return NULL;

	return &keyboard_pdata->cache_pdata;
}

struct xiaomi_keyboard_input_pdata *get_keyboard_input_pdata(void)
{
	if (IS_ERR_OR_NULL(keyboard_pdata))
		return NULL;

	return &keyboard_pdata->input_pdata;
}

static int xiaomi_keyboard_probe(struct platform_device *pdev)
{
	struct xiaomi_keyboard_pdata *pdata;
	int ret;

	MI_KB_LOG("xiaomi_keyboard_probe!");

	pdata = kzalloc(sizeof(*pdata), GFP_KERNEL);
	if (!pdata)
		return -ENOMEM;

	/* Publish early so sub-init helpers calling get_*_pdata() see valid storage */
	keyboard_pdata = pdata;

	ret = xiaomi_keyboard_notifier_init(&pdata->notifier_pdata, pdev->dev.of_node);
	if (ret) {
		if (ret == -EPROBE_DEFER)
			MI_KB_LOG("wait retry\n");
		else
			MI_KB_ERR("xiaomi_keyboard_notifier_init fail! ret = %d", ret);
		goto err_notifier_init;
	}

	pdata->class = class_create("keyboard");
	if (IS_ERR_OR_NULL(pdata->class)) {
		ret = -ENODEV;
		goto err_class_create;
	}

	ret = xiaomi_keyboard_chardev_init(pdata->class, &pdata->chardev_pdata);
	if (ret) {
		MI_KB_ERR("xiaomi_keyboard_chardev_init fail! ret = %d", ret);
		goto err_chardev_init;
	}

	ret = xiaomi_keypad_init(pdata->class,
				 MKDEV(pdata->chardev_pdata.major, 1),
				 &pdata->keypad_pdata);
	if (ret) {
		MI_KB_ERR("xiaomi_keypad_init fail! ret = %d", ret);
		goto err_xiaomi_keypad_init;
	}

	ret = xiaomi_touchpad_init(pdata->class,
				   MKDEV(pdata->chardev_pdata.major, 2),
				   &pdev->dev,
				   &pdata->touchpad_pdata);
	if (ret) {
		MI_KB_ERR("xiaomi_touchpad_init fail! ret = %d", ret);
		goto err_xiaomi_touchpad_init;
	}

	ret = xiaomi_keyboard_evdev_init(pdata);
	if (ret) {
		MI_KB_ERR("xiaomi_keyboard_evdev_init fail! ret = %d", ret);
		goto err_evdev_init;
	}

	ret = xiaomi_keyboard_input_init(&pdata->input_pdata);
	if (ret < 0) {
		MI_KB_ERR("xiaomi_keyboard_input_init fail! ret = %d", ret);
		goto err_input_init;
	}

	ret = xiaomi_keyboard_cache_init(&pdata->cache_pdata);
	if (ret) {
		MI_KB_ERR("xiaomi_keyboard_cache_init fail! ret = %d", ret);
		goto err_cache_init;
	}

	ret = xiaomi_keyboard_ipc_client_init(&pdata->ipc_client_pdata);
	if (ret) {
		MI_KB_ERR("xiaomi_keyboard_ipc_client_init fail! ret = %d", ret);
		goto err_ipc_init;
	}

	platform_set_drvdata(pdev, pdata);
	MI_KB_LOG("xiaomi_keyboard_probe success!");
	return 0;

err_ipc_init:
	xiaomi_keyboard_cache_deinit(&pdata->cache_pdata);
err_cache_init:
	xiaomi_keyboard_input_deinit(&pdata->input_pdata);
err_input_init:
	xiaomi_keyboard_evdev_exit(pdata);
err_evdev_init:
	xiaomi_touchpad_deinit(&pdata->touchpad_pdata);
err_xiaomi_touchpad_init:
	xiaomi_keypad_deinit(&pdata->keypad_pdata);
err_xiaomi_keypad_init:
	xiaomi_keyboard_chardev_deinit(&pdata->chardev_pdata);
err_chardev_init:
	class_destroy(pdata->class);
err_class_create:
	xiaomi_keyboard_notifier_deinit(&pdata->notifier_pdata);
err_notifier_init:
	keyboard_pdata = NULL;
	kfree(pdata);
	return ret;
}

static void xiaomi_keyboard_remove(struct platform_device *pdev)
{
	struct xiaomi_keyboard_pdata *pdata = keyboard_pdata;

	MI_KB_LOG("xiaomi_keyboard_remove!");

	if (IS_ERR_OR_NULL(pdata))
		return;

	xiaomi_keyboard_ipc_client_deinit(&pdata->ipc_client_pdata);
	xiaomi_keyboard_cache_deinit(&pdata->cache_pdata);
	xiaomi_keyboard_input_deinit(&pdata->input_pdata);
	xiaomi_keyboard_evdev_exit(pdata);
	xiaomi_touchpad_deinit(&pdata->touchpad_pdata);
	xiaomi_keypad_deinit(&pdata->keypad_pdata);
	xiaomi_keyboard_chardev_deinit(&pdata->chardev_pdata);
	class_destroy(pdata->class);
	xiaomi_keyboard_notifier_deinit(&pdata->notifier_pdata);

	keyboard_pdata = NULL;
	kfree(pdata);
}

static const struct of_device_id xiaomi_keyboard_of_match[] = {
	{ .compatible = "xiaomi-keyboard" },
	{},
};
MODULE_DEVICE_TABLE(of, xiaomi_keyboard_of_match);

static struct platform_driver xiaomi_keyboard_driver = {
	.probe	= xiaomi_keyboard_probe,
	.remove	= xiaomi_keyboard_remove,
	.driver	= {
		.name		= "xiaomi-keyboard",
		.of_match_table	= xiaomi_keyboard_of_match,
	},
};

module_platform_driver(xiaomi_keyboard_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("huangcheng8@xiaomi.com");
