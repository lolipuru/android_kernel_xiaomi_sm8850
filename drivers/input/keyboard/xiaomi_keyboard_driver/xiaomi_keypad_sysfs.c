// SPDX-License-Identifier: GPL-2.0-only
#include <linux/delay.h>
#include <linux/input/xiaomi_qmi_client.h>
#include <linux/string.h>
#include <linux/sysfs.h>

#include "xiaomi_keyboard_chardev.h"
#include "xiaomi_keyboard_macro.h"
#include "xiaomi_keypad_sysfs.h"

extern struct xiaomi_keypad_pdata *get_keypad_pdata(void);

static int debug_level;

static ssize_t debug_level_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "debug_level=%d\n", debug_level);
}

static ssize_t debug_level_store(struct device *dev,
				 struct device_attribute *attr,
				 const char *buf, size_t count)
{
	u8 msg[16] = { 0x27, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, };
	unsigned int val = 0;

	if (kstrtouint(buf, 10, &val) == 0) {
		debug_level = val;
		msg[1] = (u8)val;
		chardev_client_write(msg, sizeof(msg));
	}

	return count;
}

static ssize_t version_show(struct device *dev,
			    struct device_attribute *attr, char *buf)
{
	struct xiaomi_keypad_pdata *pdata = get_keypad_pdata();
	bool connected;
	bool power;
	bool pogopin_err;
	const char *kb_ver;
	const char *tp_ver;
	const char *hall_str;

	if (IS_ERR_OR_NULL(pdata)) {
		MI_KB_ERR("keypad_pdata is NULL\n");
		return -EINVAL;
	}

	connected = pdata->keyboard_status & 0x01;
	power = (pdata->keyboard_status >> 1) & 0x01;
	pogopin_err = (pdata->keyboard_status >> 6) & 0x01;
	hall_str = pdata->hall_status ? "NEAR" : "FAR";

	if (connected && power) {
		kb_ver = strnlen(pdata->version_keyboard, sizeof(pdata->version_keyboard)) ?
			 pdata->version_keyboard : "null";
		tp_ver = strnlen(pdata->version_touchpad, sizeof(pdata->version_touchpad)) ?
			 pdata->version_touchpad : "null";
		return sysfs_emit(buf,
				  "Connected=[%d] Power=[%d] POGOPIN=[%s] versionKeyboard=[%s] versionTouchpad=[%s] HALL_HOLSTER=[%s]\n",
				  connected, power,
				  pogopin_err ? "ERROR" : "OK",
				  kb_ver, tp_ver, hall_str);
	}

	return sysfs_emit(buf, "Connected=[%d] Power=[%d] HALL_HOLSTER=[%s]\n",
			  connected, power, hall_str);
}

static ssize_t version_store(struct device *dev,
			     struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct xiaomi_keypad_pdata *pdata = get_keypad_pdata();
	u8 hall_cmd[66] = {
		0x32, 0x00, 0x4e, 0x31, 0x80, 0x38, 0xa1, 0x01, 0x01, 0xda,
	};
	u8 ver_cmd[66] = {
		0x32, 0x00, 0x4f, 0x30, 0x80, 0x38, 0x01, 0x00, 0x38,
	};

	if (IS_ERR_OR_NULL(pdata))
		return count;

	rawdata_show("request keyboard hall status", hall_cmd, sizeof(hall_cmd));
	xiaomi_keyboard_data_write((const char *)hall_cmd, sizeof(hall_cmd));

	msleep(10);

	memset(pdata->version_keyboard, 0, sizeof(pdata->version_keyboard));
	memset(pdata->version_touchpad, 0, sizeof(pdata->version_touchpad));

	rawdata_show("request keyboard version", ver_cmd, sizeof(ver_cmd));
	xiaomi_keyboard_data_write((const char *)ver_cmd, sizeof(ver_cmd));

	return count;
}

static ssize_t keyboard_status_param_show(struct device *dev,
					  struct device_attribute *attr,
					  char *buf)
{
	struct xiaomi_keypad_pdata *pdata = dev_get_drvdata(dev);
	struct {
		int status;
		u16 version;
		u16 reserved;
	} __packed param;

	if (IS_ERR_OR_NULL(pdata)) {
		MI_KB_ERR("get_keypad_pdata fail!\n");
		return -1;
	}

	param.status = pdata->notify_status;
	param.version = pdata->notify_version;
	param.reserved = 0;
	memcpy(buf, &param, sizeof(param));
	return sizeof(param);
}

static DEVICE_ATTR(version, 0664, version_show, version_store);
static DEVICE_ATTR(keyboard_status_param, 0444, keyboard_status_param_show, NULL);
static DEVICE_ATTR(debug_level, 0664, debug_level_show, debug_level_store);

static struct attribute *keypad_attr_group[] = {
	&dev_attr_version.attr,
	&dev_attr_keyboard_status_param.attr,
	&dev_attr_debug_level.attr,
	NULL,
};

int xiaomi_keypad_sysfs_init(struct xiaomi_keypad_pdata *pdata)
{
	int ret;

	pdata->attrs.attrs = keypad_attr_group;
	ret = sysfs_create_group(&pdata->dev->kobj, &pdata->attrs);
	if (ret) {
		MI_KB_ERR("Cannot create sysfs structure! ret = %d\n", ret);
		ret = -ENODEV;
	}

	MI_KB_LOG("xiaomi_keypad_sysfs_init success!");
	return ret;
}

void xiaomi_keypad_sysfs_deinit(struct xiaomi_keypad_pdata *pdata)
{
	sysfs_remove_group(&pdata->dev->kobj, &pdata->attrs);
	MI_KB_LOG("xiaomi_keypad_sysfs_deinit success!");
}
