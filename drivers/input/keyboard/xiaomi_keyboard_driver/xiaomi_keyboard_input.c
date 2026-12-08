// SPDX-License-Identifier: GPL-2.0-only
#include <linux/hid.h>
#include <linux/input.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "xiaomi_keyboard.h"
#include "xiaomi_keyboard_input.h"
#include "xiaomi_keyboard_macro.h"
#include "xiaomi_touchpad.h"

static unsigned char hid_keypad_descriptor[61] = {
	0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 0x05, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00,
	0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x81, 0x03, 0x95, 0x05, 0x05, 0x08, 0x19, 0x01,
	0x29, 0x05, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0x95, 0x06, 0x75, 0x08, 0x15, 0x00,
	0x26, 0xa4, 0x00, 0x05, 0x07, 0x19, 0x00, 0x2a, 0xa4, 0x00, 0x81, 0x00, 0xc0,
};

static unsigned char hid_mouse_descriptor[56] = {
	0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, 0x02, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01,
	0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x95, 0x05, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x03,
	0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x16, 0x00, 0x80, 0x26, 0xff, 0x7f,
	0x75, 0x10, 0x95, 0x03, 0x81, 0x06, 0xc0, 0xc0,
};

static unsigned char hid_touchpad_descriptor[316] = {
	0x05, 0x0d, 0x09, 0x05, 0xa1, 0x01, 0x85, 0x19, 0x15, 0x00, 0x25, 0x01, 0x35, 0x00, 0x45, 0x01,
	0x75, 0x01, 0x95, 0x02, 0x05, 0x09, 0x09, 0x01, 0x09, 0x02, 0x81, 0x02, 0x95, 0x06, 0x81, 0x01,
	0x05, 0x0d, 0x09, 0x22, 0xa1, 0x02, 0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01,
	0x81, 0x02, 0x09, 0x32, 0x81, 0x02, 0x09, 0x47, 0x81, 0x02, 0x95, 0x05, 0x81, 0x03, 0x75, 0x08,
	0x09, 0x51, 0x95, 0x01, 0x81, 0x02, 0x15, 0x00, 0x26, 0xff, 0xff, 0x75, 0x10, 0x09, 0x30, 0x95,
	0x01, 0x81, 0x02, 0x05, 0x01, 0x15, 0x00, 0x26, 0x7f, 0x0c, 0x75, 0x10, 0x55, 0x0f, 0x65, 0x11,
	0x09, 0x30, 0x35, 0x00, 0x46, 0x65, 0x00, 0x81, 0x02, 0x09, 0x31, 0x26, 0x57, 0x08, 0x46, 0x31,
	0x00, 0x81, 0x02, 0xc0, 0xa1, 0x02, 0x05, 0x0d, 0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01,
	0x95, 0x01, 0x81, 0x02, 0x09, 0x32, 0x81, 0x02, 0x09, 0x47, 0x81, 0x02, 0x95, 0x05, 0x81, 0x03,
	0x75, 0x08, 0x09, 0x51, 0x95, 0x01, 0x81, 0x02, 0x15, 0x00, 0x26, 0xff, 0xff, 0x75, 0x10, 0x09,
	0x30, 0x95, 0x01, 0x81, 0x02, 0x05, 0x01, 0x15, 0x00, 0x26, 0x7f, 0x0c, 0x75, 0x10, 0x55, 0x0f,
	0x65, 0x11, 0x09, 0x30, 0x35, 0x00, 0x46, 0x65, 0x00, 0x81, 0x02, 0x09, 0x31, 0x26, 0x57, 0x08,
	0x46, 0x31, 0x00, 0x81, 0x02, 0xc0, 0xa1, 0x02, 0x05, 0x0d, 0x09, 0x42, 0x15, 0x00, 0x25, 0x01,
	0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x09, 0x32, 0x81, 0x02, 0x09, 0x47, 0x81, 0x02, 0x95, 0x05,
	0x81, 0x03, 0x75, 0x08, 0x09, 0x51, 0x95, 0x01, 0x81, 0x02, 0x15, 0x00, 0x26, 0xff, 0xff, 0x75,
	0x10, 0x09, 0x30, 0x95, 0x01, 0x81, 0x02, 0x05, 0x01, 0x15, 0x00, 0x26, 0x7f, 0x0c, 0x75, 0x10,
	0x55, 0x0f, 0x65, 0x11, 0x09, 0x30, 0x35, 0x00, 0x46, 0x65, 0x00, 0x81, 0x02, 0x09, 0x31, 0x26,
	0x57, 0x08, 0x46, 0x31, 0x00, 0x81, 0x02, 0xc0, 0x05, 0x0d, 0x09, 0x54, 0x95, 0x01, 0x75, 0x08,
	0x15, 0x00, 0x25, 0x08, 0x81, 0x02, 0x09, 0x55, 0xb1, 0x02, 0x06, 0x00, 0xff, 0x09, 0xc5, 0x15,
	0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x96, 0x00, 0x01, 0xb1, 0x02, 0xc0,
};

static unsigned char hid_consumer_descriptor[25] = {
	0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x85, 0x06, 0x15, 0x00, 0x26, 0x80, 0x03, 0x19, 0x00, 0x2a,
	0x80, 0x03, 0x75, 0x10, 0x95, 0x01, 0x81, 0x00, 0xc0,
};

static const struct xiaomi_kb_input_dev_desc keypad_device = {
	.name		= "Xiaomi Keyboard",
	.phys		= "",
	.uniq		= "",
	.rd_data	= hid_keypad_descriptor,
	.rd_size	= sizeof(hid_keypad_descriptor),
	.bus		= BUS_VIRTUAL,
	.vendor		= 0x15d9,
	.product	= 0x00a3,
};

static const struct xiaomi_kb_input_dev_desc mouse_device = {
	.name		= "Xiaomi Mouse",
	.phys		= "",
	.uniq		= "",
	.rd_data	= hid_mouse_descriptor,
	.rd_size	= sizeof(hid_mouse_descriptor),
	.bus		= BUS_VIRTUAL,
	.vendor		= 0x15d9,
	.product	= 0x00a2,
};

static const struct xiaomi_kb_input_dev_desc touchpad_device = {
	.name		= "Xiaomi Touch",
	.phys		= "",
	.uniq		= "",
	.rd_data	= hid_touchpad_descriptor,
	.rd_size	= sizeof(hid_touchpad_descriptor),
	.bus		= BUS_VIRTUAL,
	.vendor		= 0x15d9,
	.product	= 0x00a1,
};

static const struct xiaomi_kb_input_dev_desc consumer_device = {
	.name		= "Xiaomi Consumer",
	.phys		= "",
	.uniq		= "",
	.rd_data	= hid_consumer_descriptor,
	.rd_size	= sizeof(hid_consumer_descriptor),
	.bus		= BUS_VIRTUAL,
	.vendor		= 0x15d9,
	.product	= 0x00a4,
};

static int xiaomi_keyboard_input_hid_start(struct hid_device *hid)
{
	return 0;
}

static void xiaomi_keyboard_input_hid_stop(struct hid_device *hid)
{
	hid->claimed = 0;
}

static int xiaomi_keyboard_input_hid_open(struct hid_device *hid)
{
	return 0;
}

static void xiaomi_keyboard_input_hid_close(struct hid_device *hid)
{
}

static int xiaomi_keyboard_input_hid_parse(struct hid_device *hid)
{
	const struct xiaomi_kb_input_dev_desc *desc = hid->driver_data;

	return hid_parse_report(hid, (u8 *)desc->rd_data, desc->rd_size);
}

static int xiaomi_keyboard_input_raw_request(struct hid_device *hdev,
					     unsigned char reportnum,
					     __u8 *buf, size_t len,
					     unsigned char rtype, int reqtype)
{
	return len;
}

static int xiaomi_keyboard_input_set_report(struct hid_device *hid,
					    __u8 *buf, size_t size)
{
	if (IS_ERR_OR_NULL(hid) || !size || IS_ERR_OR_NULL(buf)) {
		MI_KB_ERR("Invaild argment\n");
		return -EINVAL;
	}

	rawdata_show("would not write i2c cmd", buf, size);
	return -EINVAL;
}

static const struct hid_ll_driver xiaomi_keyboard_hid_ll_driver = {
	.start		= xiaomi_keyboard_input_hid_start,
	.stop		= xiaomi_keyboard_input_hid_stop,
	.open		= xiaomi_keyboard_input_hid_open,
	.close		= xiaomi_keyboard_input_hid_close,
	.parse		= xiaomi_keyboard_input_hid_parse,
	.raw_request	= xiaomi_keyboard_input_raw_request,
	.output_report	= xiaomi_keyboard_input_set_report,
};

static struct hid_device *
xiaomi_keyboard_input_create(const struct xiaomi_kb_input_dev_desc *ev)
{
	struct hid_device *hid;
	int ret;

	hid = hid_allocate_device();
	if (IS_ERR_OR_NULL(hid))
		return NULL;

	strscpy(hid->name, ev->name, sizeof(hid->name));
	strscpy(hid->phys, ev->phys, sizeof(hid->phys));
	strscpy(hid->uniq, ev->uniq, sizeof(hid->uniq));

	hid->ll_driver = &xiaomi_keyboard_hid_ll_driver;
	hid->bus = ev->bus;
	hid->vendor = ev->vendor;
	hid->product = ev->product;
	hid->version = ev->version;
	hid->country = ev->country;
	hid->driver_data = (void *)ev;
	hid->dev.parent = NULL;

	ret = hid_add_device(hid);
	if (ret) {
		hid_err(hid, "Cannot register HID device\n");
		hid_destroy_device(hid);
		return NULL;
	}

	return hid;
}

int xiaomi_keyboard_input_write(int type, void *buf, size_t len)
{
	struct xiaomi_keyboard_input_pdata *pdata = get_keyboard_input_pdata();
	struct xiaomi_touchpad_pdata *tp;
	u8 *bytes = buf;
	int ret;

	if (IS_ERR_OR_NULL(pdata)) {
		MI_KB_ERR("Invaild pdata\n");
		return -EINVAL;
	}

	rawdata_show("xiaomi_keyboard_input_write", bytes, len);

	switch (type) {
	case KB_INPUT_KEYPAD:
		xiaomi_touchpoad_dynamic_set(bytes, len);
		ret = hid_input_report(pdata->keypad_dev, HID_INPUT_REPORT,
				       bytes, min_t(size_t, len, 100), 0);
		if (ret)
			MI_KB_ERR("xiaomi_keyboard_input_write: report keyboard event err: %d \n",
				  ret);
		break;

	case KB_INPUT_CONSUMER:
		ret = hid_input_report(pdata->consumer_dev, HID_INPUT_REPORT,
				       bytes, min_t(size_t, len, 100), 0);
		if (ret)
			MI_KB_ERR("xiaomi_keyboard_input_write: report keyboard event err: %d \n",
				  ret);
		break;

	case KB_INPUT_MOUSE:
		hid_input_report(pdata->mouse_dev, HID_INPUT_REPORT,
				 bytes, min_t(size_t, len, 100), 0);
		break;

	case KB_INPUT_TOUCHPAD:
		if (len > 0 && bytes[0] == 0x19) {
			tp = get_touchpad_pdata();
			if (!IS_ERR_OR_NULL(tp)) {
				size_t copy_len = min_t(size_t, len,
							sizeof(tp->last_touchpad_buf));

				memcpy(tp->last_touchpad_buf, bytes, copy_len);
				tp->last_touchpad_len = len;
				rawdata_show("first_byte_ptr[0] == 0x19", bytes, len);
				tp->touchpad_received = 1;
			}
		}
		hid_input_report(pdata->touchpad_dev, HID_INPUT_REPORT,
				 bytes, min_t(size_t, len, 100), 0);
		break;

	default:
		break;
	}

	return 0;
}

void xiaomi_keyboard_touchpad_packet_recovery(void)
{
	struct xiaomi_touchpad_pdata *tp = get_touchpad_pdata();
	u8 release_keypad[9] = { 0x05, };

	if (!IS_ERR_OR_NULL(tp)) {
		tp->last_touchpad_buf[2] = 0x04;
		tp->last_touchpad_buf[10] = 0x04;
		tp->last_touchpad_buf[18] = 0x04;
		rawdata_show("xiaomi_keyboard_touchpad_packet_recovery",
			     tp->last_touchpad_buf, tp->last_touchpad_len);
		if (xiaomi_touchpad_edge_filter((char *)tp->last_touchpad_buf))
			xiaomi_keyboard_input_write(KB_INPUT_TOUCHPAD,
						    tp->last_touchpad_buf,
						    TOUCHPAD_PACKAGE_LENGTH);
	}

	xiaomi_keyboard_input_write(KB_INPUT_KEYPAD, release_keypad,
				    sizeof(release_keypad));
}

void xiaomi_touchpad_slot_recovery(void)
{
	struct xiaomi_touchpad_pdata *tp = get_touchpad_pdata();

	if (IS_ERR_OR_NULL(tp))
		return;

	if (tp->touchpad_received) {
		MI_KB_LOG("xiaomi_touchpad_slot_recovery: new touch already received, skip\n");
		return;
	}

	if (tp->last_touchpad_len < TOUCHPAD_PACKAGE_LENGTH)
		return;

	tp->last_touchpad_buf[2] = 0x04;
	tp->last_touchpad_buf[10] = 0x04;
	tp->last_touchpad_buf[18] = 0x04;
	rawdata_show("xiaomi_touchpad_slot_recovery",
		     tp->last_touchpad_buf, tp->last_touchpad_len);
	if (xiaomi_touchpad_edge_filter((char *)tp->last_touchpad_buf))
		xiaomi_keyboard_input_write(KB_INPUT_TOUCHPAD,
					    tp->last_touchpad_buf,
					    tp->last_touchpad_len);
}

void xiaomi_keyboard_input_wakeup(void)
{
	struct xiaomi_keyboard_input_pdata *pdata = get_keyboard_input_pdata();

	if (IS_ERR_OR_NULL(pdata) || IS_ERR_OR_NULL(pdata->wakeup_dev))
		return;

	input_report_key(pdata->wakeup_dev, KEY_WAKEUP, 1);
	input_sync(pdata->wakeup_dev);
	input_report_key(pdata->wakeup_dev, KEY_WAKEUP, 0);
	input_sync(pdata->wakeup_dev);
}

int xiaomi_keyboard_input_init(struct xiaomi_keyboard_input_pdata *pdata)
{
	struct input_dev *wakeup_dev;
	int ret;

	if (IS_ERR_OR_NULL(pdata))
		return -EINVAL;

	pdata->keypad_dev = xiaomi_keyboard_input_create(&keypad_device);
	if (!pdata->keypad_dev)
		goto err_keypad;

	pdata->mouse_dev = xiaomi_keyboard_input_create(&mouse_device);
	if (!pdata->mouse_dev)
		goto err_mouse;

	pdata->touchpad_dev = xiaomi_keyboard_input_create(&touchpad_device);
	if (!pdata->touchpad_dev)
		goto err_touchpad;

	pdata->consumer_dev = xiaomi_keyboard_input_create(&consumer_device);
	if (!pdata->consumer_dev)
		goto err_consumer;

	wakeup_dev = input_allocate_device();
	if (!wakeup_dev) {
		ret = -ENOMEM;
		goto err_alloc_wakeup;
	}

	wakeup_dev->name = "xiaomi keyboard WakeUp";
	wakeup_dev->id.bustype = BUS_VIRTUAL;
	wakeup_dev->id.vendor = 0x0827;
	wakeup_dev->id.product = 0x0094;
	__set_bit(EV_KEY, wakeup_dev->evbit);
	__set_bit(KEY_WAKEUP, wakeup_dev->keybit);

	ret = input_register_device(wakeup_dev);
	if (ret) {
		input_free_device(wakeup_dev);
		goto err_alloc_wakeup;
	}

	pdata->wakeup_dev = wakeup_dev;
	MI_KB_LOG("xiaomi_keyboard_input_init success!");
	return 0;

err_alloc_wakeup:
	hid_destroy_device(pdata->consumer_dev);
	pdata->consumer_dev = NULL;
err_consumer:
	hid_destroy_device(pdata->touchpad_dev);
	pdata->touchpad_dev = NULL;
err_touchpad:
	hid_destroy_device(pdata->mouse_dev);
	pdata->mouse_dev = NULL;
err_mouse:
	hid_destroy_device(pdata->keypad_dev);
	pdata->keypad_dev = NULL;
err_keypad:
	MI_KB_ERR("xiaomi_keyboard_input_init fail!\n");
	return -ENODEV;
}

void xiaomi_keyboard_input_deinit(struct xiaomi_keyboard_input_pdata *pdata)
{
	if (IS_ERR_OR_NULL(pdata))
		return;

	if (!IS_ERR_OR_NULL(pdata->wakeup_dev)) {
		input_unregister_device(pdata->wakeup_dev);
		pdata->wakeup_dev = NULL;
	}

	if (!IS_ERR_OR_NULL(pdata->consumer_dev)) {
		hid_destroy_device(pdata->consumer_dev);
		pdata->consumer_dev = NULL;
	}

	if (!IS_ERR_OR_NULL(pdata->touchpad_dev)) {
		hid_destroy_device(pdata->touchpad_dev);
		pdata->touchpad_dev = NULL;
	}

	if (!IS_ERR_OR_NULL(pdata->mouse_dev)) {
		hid_destroy_device(pdata->mouse_dev);
		pdata->mouse_dev = NULL;
	}

	if (!IS_ERR_OR_NULL(pdata->keypad_dev)) {
		hid_destroy_device(pdata->keypad_dev);
		pdata->keypad_dev = NULL;
	}

	MI_KB_LOG("xiaomi_keyboard_input_deinit success!");
}
