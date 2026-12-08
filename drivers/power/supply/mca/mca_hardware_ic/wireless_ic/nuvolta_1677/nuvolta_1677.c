// SPDX-License-Identifier: GPL-2.0
/*
 * Nuvolta NU1677 Stylus Wireless TX Charger Driver
 *
 * Copyright (c) 2026 Xiaomi, Inc.
 */

#include <linux/delay.h>
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/gpio.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/pinctrl/consumer.h>
#include <linux/pm.h>
#include <linux/regmap.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/workqueue.h>
#include <linux/unaligned.h>

#include <mca/common/mca_event.h>
#include <mca/common/mca_log.h>
#include <mca/common/mca_parse_dts.h>
#include <mca/platform/platform_wireless_class.h>
#include <mca/strategy/strategy_class.h>

#include "inc/nuvolta_1677.h"
#include "inc/fw_update_nu1677.h"

#ifndef MCA_LOG_TAG
#define MCA_LOG_TAG "nu1677"
#endif

static unsigned char fw_arrange_data[NU1677_FW_SIZE];

static const struct regmap_config nu1677_regmap_config = {
	.reg_bits = 16,
	.val_bits = 8,
};

static int nu1677_read(struct nu1677_device_info *chip, u8 *val, u16 addr)
{
	unsigned int rval = 0;
	int ret;

	mutex_lock(&chip->i2c_rw_lock);
	ret = regmap_read(chip->regmap, addr, &rval);
	if (ret < 0)
		mca_log_err("[%s] [0x%04x] err=%d\n", __func__, addr, ret);
	else
		*val = (u8)rval;
	mutex_unlock(&chip->i2c_rw_lock);

	return ret;
}

static int nu1677_write(struct nu1677_device_info *chip, u8 val, u16 addr)
{
	int ret;

	mutex_lock(&chip->i2c_rw_lock);
	ret = regmap_write(chip->regmap, addr, val);
	if (ret < 0)
		mca_log_err("[%s] [0x%04x] err=%d\n", __func__, addr, ret);
	mutex_unlock(&chip->i2c_rw_lock);

	return ret;
}

static bool nu1677_tx_active(struct nu1677_device_info *chip)
{
	return (chip->up_hall_n_online || chip->down_hall_n_online) &&
	       chip->reverse_chg_en;
}

static int nu1677_tx_info_update(struct nu1677_device_info *chip)
{
	int ret;

	msleep(20);
	ret = regmap_bulk_read(chip->regmap, NU1677_REG_TX_INFO_BASE,
			       chip->sram_buffer, NU1677_TX_INFO_LEN);
	if (ret < 0)
		mca_log_err("Update nu1677 tx info update failed!\n");

	return ret;
}

static int nu1677_mtp_enter(struct nu1677_device_info *chip)
{
	static const u8 dtm0_seq[] = { 0x00, 0x2d, 0xd2, 0x22, 0xdd };
	static const u8 dtm1_seq[] = { 0x00, 0x4b, 0xb4, 0x44, 0xbb };
	u8 val = 0;
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(dtm0_seq); i++) {
		ret = nu1677_write(chip, dtm0_seq[i], NU1677_REG_DTM_UNLOCK0);
		if (ret < 0)
			return ret;
	}
	ret = nu1677_read(chip, &val, NU1677_REG_DTM_UNLOCK0);
	if (ret < 0)
		return ret;
	mca_log_err("[%s] reg-0x1f23=0x%x\n", __func__, val);

	for (i = 0; i < ARRAY_SIZE(dtm1_seq); i++) {
		ret = nu1677_write(chip, dtm1_seq[i], NU1677_REG_DTM_UNLOCK1);
		if (ret < 0)
			return ret;
	}
	ret = nu1677_read(chip, &val, NU1677_REG_DTM_UNLOCK1);
	if (ret < 0)
		return ret;
	mca_log_err("[%s] reg-0x1f26=0x%x\n", __func__, val);

	ret = nu1677_write(chip, 0xc8, NU1677_REG_MCU_CTRL);
	if (ret < 0)
		return ret;
	ret = nu1677_read(chip, &val, NU1677_REG_MTP_CFG);
	if (ret < 0)
		return ret;
	mca_log_err("[%s] reg-0x008c=0x%x\n", __func__, val);

	ret = nu1677_write(chip, 0x82, NU1677_REG_MTP_CFG);
	if (ret < 0)
		return ret;
	ret = nu1677_read(chip, &val, NU1677_REG_MTP_CFG);
	if (ret < 0)
		return ret;
	mca_log_err("[%s] reg-0x008c=0x%x\n", __func__, val);

	ret = nu1677_write(chip, 0x00, NU1677_REG_DTM_UNLOCK1);
	if (ret < 0)
		return ret;
	ret = nu1677_read(chip, &val, NU1677_REG_MTP_CFG);
	if (ret < 0)
		return ret;
	mca_log_err("[%s] reg-0x008c=0x%x\n", __func__, val);

	ret = nu1677_write(chip, 0x40, NU1677_REG_MTP_SLEEP);
	ret |= nu1677_write(chip, 0x01, NU1677_REG_ANA_4A28);
	ret |= nu1677_write(chip, 0x08, NU1677_REG_ANA_4A43);
	ret |= nu1677_write(chip, 0x44, NU1677_REG_ANA_4A32);
	ret |= nu1677_write(chip, 0x1b, NU1677_REG_ANA_4A33);
	ret |= nu1677_write(chip, 0x21, NU1677_REG_ANA_4A30);
	ret |= nu1677_write(chip, 0x80, NU1677_REG_ANA_4918);
	if (ret < 0)
		return ret;

	ret = nu1677_read(chip, &val, NU1677_REG_MTP_CFG);
	if (ret < 0)
		return ret;
	mca_log_err("[%s] reg-0x008c=0x%x\n", __func__, val);

	ret = nu1677_write(chip, 0x10, NU1677_REG_MTP_CTRL_MODE);
	ret |= nu1677_write(chip, 0x00, NU1677_REG_MTP_CTRL1);
	ret |= nu1677_write(chip, 0x0f, NU1677_REG_MTP_SECTOR);

	return ret;
}

static int nu1677_mtp_wait_status(struct nu1677_device_info *chip, int retries)
{
	u8 status = 0;
	int i, ret;

	for (i = 0; i < retries; i++) {
		ret = nu1677_read(chip, &status, NU1677_REG_MTP_STATUS);
		if (ret < 0)
			return ret;
		if (!(status & NU1677_MTP_STATUS_BUSY)) {
			if (status & NU1677_MTP_STATUS_ERR)
				return -EIO;
			return 0;
		}
		usleep_range(100, 110);
	}

	return 0;
}

static int nu1677_mtp_wait_busy(struct nu1677_device_info *chip)
{
	u8 busy = 0;
	int i, ret;

	for (i = 0; i < NU1677_MTP_BUSY_RETRY; i++) {
		ret = nu1677_read(chip, &busy, NU1677_REG_MTP_BUSY);
		if (ret < 0)
			return ret;
		if (!busy)
			return 0;
		msleep(3);
	}

	return 0;
}

static int nu1677_mtp_burst_program(struct nu1677_device_info *chip,
				    const u8 *buf0, const u8 *buf1)
{
	int ret;

	ret = regmap_bulk_write(chip->regmap, NU1677_REG_MTP_BUF0,
				buf0, NU1677_MTP_BURST);
	if (ret < 0)
		return ret;
	ret = nu1677_write(chip, 0x02, NU1677_REG_MTP_CTRL1);
	ret |= nu1677_write(chip, 0x06, NU1677_REG_MTP_CTRL1);
	if (ret < 0)
		return ret;
	ret = nu1677_mtp_wait_busy(chip);
	if (ret < 0)
		return ret;

	ret = regmap_bulk_write(chip->regmap, NU1677_REG_MTP_BUF1,
				buf1, NU1677_MTP_BURST);
	if (ret < 0)
		return ret;
	ret = nu1677_write(chip, 0x02, NU1677_REG_MTP_CTRL1);
	ret |= nu1677_write(chip, 0x0a, NU1677_REG_MTP_CTRL1);
	if (ret < 0)
		return ret;

	return nu1677_mtp_wait_busy(chip);
}

static int nu1677_mtp_exit_reset(struct nu1677_device_info *chip)
{
	u8 val = 0;
	int ret;

	ret = nu1677_read(chip, &val, NU1677_REG_MTP_BUSY);
	if (ret < 0)
		return ret;
	mca_log_info("[%s] val:0x%x\n", __func__, val);

	ret = nu1677_write(chip, 0x00, NU1677_REG_MTP_CTRL0);
	ret |= nu1677_write(chip, 0x00, NU1677_REG_MTP_CTRL2);
	ret |= nu1677_write(chip, 0x00, NU1677_REG_ANA_4918);
	ret |= nu1677_write(chip, 0x00, NU1677_REG_ANA_4A30);
	ret |= nu1677_write(chip, 0x08, NU1677_REG_MCU_CTRL);
	ret |= nu1677_write(chip, 0x01, NU1677_REG_RST_5000);
	ret |= nu1677_write(chip, 0x03, NU1677_REG_RST_5008);
	ret |= nu1677_write(chip, 0x00, NU1677_REG_MTP_SLEEP);
	ret |= nu1677_write(chip, 0x00, NU1677_REG_MCU_CTRL);
	ret |= nu1677_write(chip, 0x00, NU1677_REG_DTM_UNLOCK0);
	if (ret < 0)
		return ret;

	msleep(100);
	return 0;
}

static int nu1677_erase_firmware(struct nu1677_device_info *chip)
{
	static u8 fw_data_ff[NU1677_MTP_BURST];
	int i, ret;

	mca_log_info("[%s] enter\n", __func__);

	ret = nu1677_mtp_enter(chip);
	if (ret < 0)
		return 1;

	memset(fw_data_ff, 0, sizeof(fw_data_ff));
	ret = nu1677_write(chip, 0x00, NU1677_REG_MTP_START_ADDR_L);
	ret |= nu1677_write(chip, 0x00, NU1677_REG_MTP_START_ADDR_H);
	for (i = 0; i < 4; i++)
		ret |= nu1677_write(chip, 0xff, NU1677_REG_MTP_DATA(i));
	ret |= nu1677_write(chip, 0x01, NU1677_REG_MTP_CTRL0);
	ret |= nu1677_write(chip, 0x01, NU1677_REG_MTP_CTRL1);
	ret |= nu1677_write(chip, 0x00, NU1677_REG_MTP_CTRL1);
	if (ret < 0)
		return 1;

	ret = nu1677_mtp_wait_status(chip, NU1677_MTP_ERASE_RETRY);
	if (ret < 0)
		return 1;

	ret = nu1677_write(chip, 0x6a, NU1677_REG_MTP_CTRL2);
	if (ret < 0)
		return 1;

	mca_log_info("[%s] start write FW data\n", __func__);
	for (i = 0; i < NU1677_MTP_TOTAL_SECTORS; i += 2) {
		ret = nu1677_mtp_burst_program(chip, fw_data_ff, fw_data_ff);
		if (ret < 0)
			return 1;
	}

	ret = nu1677_mtp_exit_reset(chip);
	return ret < 0 ? 1 : 0;
}

static int nu1677_download_fw_data(struct nu1677_device_info *chip, const u8 *fw)
{
	int i, ret;

	ret = nu1677_mtp_enter(chip);
	if (ret < 0)
		return ret;

	memset(fw_arrange_data, 0, NU1677_FW_SIZE);
	for (i = 0; i < NU1677_FW_SIZE; i += 4) {
		fw_arrange_data[i + 0] = fw[i + 3];
		fw_arrange_data[i + 1] = fw[i + 2];
		fw_arrange_data[i + 2] = fw[i + 1];
		fw_arrange_data[i + 3] = fw[i + 0];
	}

	ret = nu1677_write(chip, 0x00, NU1677_REG_MTP_START_ADDR_L);
	ret |= nu1677_write(chip, 0x00, NU1677_REG_MTP_START_ADDR_H);
	for (i = 0; i < 4; i++)
		ret |= nu1677_write(chip, fw_arrange_data[i],
				    NU1677_REG_MTP_DATA(i));
	ret |= nu1677_write(chip, 0x01, NU1677_REG_MTP_CTRL0);
	ret |= nu1677_write(chip, 0x01, NU1677_REG_MTP_CTRL1);
	ret |= nu1677_write(chip, 0x00, NU1677_REG_MTP_CTRL1);
	if (ret < 0)
		return ret;

	ret = nu1677_mtp_wait_status(chip, NU1677_MTP_DL_RETRY);
	if (ret == -EIO)
		return -EINVAL;
	if (ret < 0)
		return ret;

	ret = nu1677_write(chip, 0x6a, NU1677_REG_MTP_CTRL2);
	if (ret < 0)
		return ret;

	mca_log_info("[%s] start write FW data\n", __func__);
	for (i = 0; i < NU1677_MTP_TOTAL_SECTORS; i += 2) {
		const u8 *b0 = fw_arrange_data + (i * NU1677_MTP_BURST);
		const u8 *b1 = fw_arrange_data + ((i + 1) * NU1677_MTP_BURST);

		ret = nu1677_mtp_burst_program(chip, b0, b1);
		if (ret < 0)
			return ret;
	}

	return nu1677_mtp_exit_reset(chip);
}

static int nu1677_check_sum_firmware(struct nu1677_device_info *chip)
{
	u8 val = 0;
	int ret;

	mca_log_info("[%s] enter\n", __func__);

	ret = nu1677_write(chip, NU1677_TRX_CTRL_FW_CHECK, NU1677_REG_TRX_CTRL);
	if (ret < 0) {
		mca_log_err("write 0x63 reg fail!\n");
		return ret;
	}

	msleep(100);

	ret = nu1677_read(chip, &val, NU1677_REG_FW_CHECK);
	if (ret < 0) {
		mca_log_err("read 0x28 reg fail!\n");
		return ret;
	}

	mca_log_err("checksum val: 0x%x\n", val);
	return (val == NU1677_FW_CHECK_CRC_OK) ? 0 : -1;
}

static int nu1677_finish_fw_download(struct nu1677_device_info *chip,
				     const u8 *fw)
{
	int ret;

	nu1677_erase_firmware(chip);
	ret = nu1677_download_fw_data(chip, fw);
	if (ret < 0) {
		mca_log_err("nu1677_download_firmware fail!!!\n");
		return ret;
	}

	msleep(100);
	ret = nu1677_check_sum_firmware(chip);
	if (ret < 0) {
		chip->fw_ver.boot = NU1677_FW_VERSION_INVALID;
		chip->fw_ver.rx = NU1677_FW_VERSION_INVALID;
		chip->fw_ver.tx = NU1677_FW_VERSION_INVALID;
		mca_log_err("nu1677 check sum firmware fail, update fw version: 0xfe.\n");
		return ret;
	}

	mca_log_info("nu1677 check sum firmware successfully\n");
	return 0;
}

static int nu1677_download_fw_from_image(void *data)
{
	struct nu1677_device_info *chip = data;

	if (!chip)
		return -EINVAL;

	mca_log_info("download firmware normal\n");
	return nu1677_finish_fw_download(chip, chip->fw_data);
}

static int nu1677_download_fw_from_bin(void *data)
{
	struct nu1677_device_info *chip = data;
	int i, ret;

	if (!chip)
		return -EINVAL;

	mca_log_err("enter download firmware from bin\n");
	if (chip->fw_bin_length <= 0 || chip->fw_bin_length > NU1677_FW_SIZE) {
		mca_log_err("invalid fw_bin_length: %d\n",
			    chip->fw_bin_length);
		return -EINVAL;
	}

	for (i = 0; i < chip->fw_bin_length; i++)
		chip->fw_bin[i] = ~chip->fw_bin[i];

	ret = nu1677_finish_fw_download(chip, chip->fw_bin);
	chip->fw_bin_length = 0;

	return ret;
}

static int nu1677_erase_fw(void *data)
{
	struct nu1677_device_info *chip = data;

	if (!chip)
		return -EINVAL;

	return nu1677_erase_firmware(chip);
}

static int nu1677_set_fw_bin(const char *buf, int count, void *data)
{
	static u16 total_length;
	static u8 serial_number;
	static u8 fw_area;
	struct nu1677_device_info *chip = data;
	u32 offset;

	if (!chip || !buf || count <= 0)
		return -EINVAL;

	mca_log_info("buf:%s, count:%d\n", buf, count);

	if (!strncmp(buf, "length:", 7)) {
		if (kstrtou16(buf + 7, 10, &total_length))
			return -EINVAL;
		if (total_length > NU1677_FW_SIZE) {
			mca_log_err("fw_bin length %d exceeds max size %zu\n",
				    total_length, (size_t)NU1677_FW_SIZE);
			return -EINVAL;
		}
		chip->fw_bin_length = total_length;
		serial_number = 0;
		mca_log_info("total_length:%d, serial_number:%d\n",
			     total_length, serial_number);
		return count;
	}

	if (!strncmp(buf, "area:", 5)) {
		if (kstrtou8(buf + 5, 10, &fw_area))
			return -EINVAL;
		mca_log_info("area:%d\n", fw_area);
		return count;
	}

	if (serial_number && count > U32_MAX / serial_number) {
		mca_log_err("fw_bin overflow: serial_number=%u * count=%d would overflow\n",
			    serial_number, count);
		return -EINVAL;
	}

	offset = (u32)serial_number * (u32)count;
	if (offset > U32_MAX - (u32)count) {
		mca_log_err("fw_bin overflow: offset=%u + count=%d would overflow\n",
			    offset, count);
		return -EINVAL;
	}

	if ((int)(offset + count) > chip->fw_bin_length) {
		mca_log_err("fw_bin overflow: offset=%u, count=%d, total=%d\n",
			    offset, count, chip->fw_bin_length);
		return -EINVAL;
	}

	if (offset + count > NU1677_FW_SIZE) {
		mca_log_err("fw_bin buffer overflow: offset=%u, count=%d, buffer_size=%zu\n",
			    offset, count, (size_t)NU1677_FW_SIZE);
		return -EINVAL;
	}

	memcpy(chip->fw_bin + offset, buf, count);
	serial_number++;
	mca_log_info("serial_number:%d, count:%d\n", serial_number, count);

	return count;
}

static int nu1677_get_fw_version_check(u8 *check_result, void *data)
{
	struct nu1677_device_info *chip = data;
	u8 buf[NU1677_FW_CHECK_LEN] = { 0 };
	u8 img_ver;
	int ret;

	if (!chip || !check_result)
		return -EINVAL;

	ret = nu1677_write(chip, NU1677_TRX_CTRL_FW_CHECK, NU1677_REG_TRX_CTRL);
	if (ret < 0)
		return ret;

	msleep(100);

	ret = regmap_bulk_read(chip->regmap, NU1677_REG_FW_CHECK,
			       buf, sizeof(buf));
	if (ret < 0)
		return ret;

	chip->fw_ver.tx = (buf[0] == NU1677_FW_CHECK_CRC_OK) ?
			  buf[4] : NU1677_FW_VERSION_INVALID;
	chip->fw_ver.boot = (buf[1] == NU1677_FW_CHECK_CRC_OK) ?
			    buf[4] : NU1677_FW_VERSION_INVALID;
	chip->fw_ver.rx = (buf[2] == NU1677_FW_CHECK_CRC_OK) ?
			  buf[4] : NU1677_FW_VERSION_INVALID;

	img_ver = chip->fw_data[NU1677_FW_VERSION_OFFSET] ^ 0xff;
	if (chip->fw_ver.tx != NU1677_FW_VERSION_INVALID &&
	    chip->fw_ver.tx >= img_ver)
		*check_result |= BIT(2);
	if (chip->fw_ver.boot != NU1677_FW_VERSION_INVALID &&
	    chip->fw_ver.boot >= img_ver)
		*check_result |= BIT(0);
	if (chip->fw_ver.rx != NU1677_FW_VERSION_INVALID &&
	    chip->fw_ver.rx >= img_ver)
		*check_result |= BIT(1);

	mca_log_info("fw_data_1677 version: boot = 0x%x, rx = 0x%x, tx = 0x%x\n",
		     img_ver, img_ver, img_ver);
	mca_log_info("ic fw version: boot = 0x%x, rx = 0x%x, tx = 0x%x, check:0x%x\n",
		     chip->fw_ver.tx, chip->fw_ver.boot, chip->fw_ver.rx,
		     *check_result);

	return 0;
}

static int nu1677_get_firmware_version(char *buf, void *data)
{
	struct nu1677_device_info *chip = data;

	if (!chip || !buf)
		return -EINVAL;

	scnprintf(buf, 10, "%02x.%02x.%02x",
		  chip->fw_ver.tx, chip->fw_ver.boot, chip->fw_ver.rx);
	mca_log_info("rx firmware version: boot = 0x%x, rx = 0x%x, tx = 0x%x\n",
		     chip->fw_ver.tx, chip->fw_ver.boot, chip->fw_ver.rx);

	return 0;
}

static int nu1677_ops_check_i2c(void *data)
{
	struct nu1677_device_info *chip = data;
	u8 val = 0;
	int ret;

	if (!chip)
		return -EINVAL;

	ret = nu1677_write(chip, NU1677_I2C_CHECK_MAGIC, NU1677_REG_CMD);
	if (ret < 0)
		return ret;

	msleep(10);

	ret = nu1677_read(chip, &val, NU1677_REG_CMD);
	if (ret < 0)
		return ret;

	if (val == NU1677_I2C_CHECK_MAGIC) {
		mca_log_info("nu1677 i2c check ok\n");
		return 0;
	}

	mca_log_err("nu1677 i2c check fail, val=0x%02x\n", val);
	return -EIO;
}

static int nu1677_set_external_boost_enable(bool enable, void *data)
{
	struct nu1677_device_info *chip = data;

	if (!chip)
		return -EINVAL;

	mca_log_info("set external boost enable=%d\n", enable);
	chip->reverse_chg_en = enable;

	if (enable) {
		if (gpio_is_valid(chip->reverse_txon_gpio))
			gpio_direction_output(chip->reverse_txon_gpio, 1);
		if (gpio_is_valid(chip->reverse_boost_gpio))
			gpio_direction_output(chip->reverse_boost_gpio, 1);
	} else {
		if (gpio_is_valid(chip->reverse_boost_gpio))
			gpio_direction_output(chip->reverse_boost_gpio, 0);
		msleep(100);
		if (gpio_is_valid(chip->reverse_txon_gpio))
			gpio_direction_output(chip->reverse_txon_gpio, 0);
	}

	return 0;
}

static int nu1677_set_hboost_enable(bool enable, void *data)
{
	return nu1677_set_external_boost_enable(enable, data);
}

static int nu1677_enable_reverse_chg(bool enable, void *data)
{
	struct nu1677_device_info *chip = data;

	if (!chip)
		return -EINVAL;

	mca_log_info("enable reverse chg=%d\n", enable);
	if (enable)
		msleep(50);

	return nu1677_write(chip,
			    enable ? NU1677_TRX_CTRL_ENABLE :
				     NU1677_TRX_CTRL_DISABLE,
			    NU1677_REG_TRX_CTRL);
}

static int nu1677_set_charge_type(int type, void *data)
{
	struct nu1677_device_info *chip = data;

	if (!chip)
		return -EINVAL;

	mca_log_info("set charge type=%d\n", type);
	return nu1677_write(chip, (u8)type, NU1677_REG_CHARGE_TYPE);
}

static int nu1677_get_tx_vout(int *vout, void *data)
{
	struct nu1677_device_info *chip = data;
	u8 buf[2] = { 0 };
	int ret;

	if (!chip || !vout) {
		mca_log_err("chip is NULL\n");
		return -EINVAL;
	}

	if (!nu1677_tx_active(chip)) {
		*vout = 0;
		return 0;
	}

	ret = regmap_bulk_read(chip->regmap, NU1677_REG_TX_VOUT,
			       buf, sizeof(buf));
	if (ret < 0) {
		mca_log_err("get tx vout failed\n");
		*vout = 0;
		return 0;
	}

	*vout = get_unaligned_le16(buf);
	mca_log_info("get tx vout: %d\n", *vout);
	return 0;
}

static int nu1677_get_tx_iout(int *iout, void *data)
{
	struct nu1677_device_info *chip = data;
	u8 buf[2] = { 0 };
	int ret;

	if (!chip || !iout) {
		mca_log_err("chip is NULL\n");
		return -EINVAL;
	}

	if (!nu1677_tx_active(chip)) {
		*iout = 0;
		return 0;
	}

	ret = regmap_bulk_read(chip->regmap, NU1677_REG_TX_IOUT,
			       buf, sizeof(buf));
	if (ret < 0) {
		mca_log_err("get tx iout failed\n");
		*iout = 0;
		return 0;
	}

	*iout = get_unaligned_le16(buf);
	mca_log_info("get tx iout: %d\n", *iout);
	return 0;
}

static int nu1677_get_tx_tdie(int *temp, void *data)
{
	struct nu1677_device_info *chip = data;
	u8 buf[2] = { 0 };
	int ret;

	if (!chip || !temp)
		return -EINVAL;

	if (!nu1677_tx_active(chip)) {
		*temp = 0;
		return 0;
	}

	ret = regmap_bulk_read(chip->regmap, NU1677_REG_TX_TDIE,
			       buf, sizeof(buf));
	if (ret < 0) {
		mca_log_err("get tx tdie failed\n");
		*temp = 0;
		return 0;
	}

	*temp = (s16)get_unaligned_le16(buf);
	mca_log_info("get tx tdie: %d\n", *temp);
	return 0;
}

static int nu1677_get_tx_ss(int *ss, void *data)
{
	struct nu1677_device_info *chip = data;
	u8 val = 0;
	int ret;

	if (!chip || !ss)
		return -EINVAL;

	if (!nu1677_tx_active(chip)) {
		*ss = 0;
		return 0;
	}

	ret = nu1677_read(chip, &val, NU1677_REG_TX_SS);
	if (ret < 0) {
		mca_log_err("get tx ss failed\n");
		*ss = 0;
		return 0;
	}

	*ss = val;
	mca_log_info("get tx ss: %d\n", *ss);
	return 0;
}

static int nu1677_get_pen_mac(u8 *mac, void *data)
{
	struct nu1677_device_info *chip = data;
	int ret;

	if (!chip || !mac)
		return -EINVAL;

	memset(mac, 0, sizeof(u64));
	if (!nu1677_tx_active(chip))
		return 0;

	ret = nu1677_tx_info_update(chip);
	if (ret < 0) {
		mca_log_err("get pen mac failed\n");
		return 0;
	}

	memcpy(chip->ble_mac, &chip->sram_buffer[NU1677_SRAM_OFF_PEN_MAC],
	       NU1677_MAC_LEN);
	mca_log_info("nu1677 raw data of pen mac: 0x%02x:0x%02x:0x%02x:0x%02x:0x%02x:0x%02x\n",
		     chip->ble_mac[0], chip->ble_mac[1], chip->ble_mac[2],
		     chip->ble_mac[3], chip->ble_mac[4], chip->ble_mac[5]);

	/* mca_wireless_revchg reads mac as little-endian u64 */
	memcpy(mac, chip->ble_mac, NU1677_MAC_LEN);
	return 0;
}

static int nu1677_get_pen_soc(int *soc, void *data)
{
	struct nu1677_device_info *chip = data;
	u8 val;
	int ret;

	if (!chip || !soc)
		return -EINVAL;

	if (!nu1677_tx_active(chip)) {
		*soc = 0;
		return 0;
	}

	ret = nu1677_tx_info_update(chip);
	if (ret < 0) {
		*soc = NU1677_PEN_SOC_INVALID;
		return 0;
	}

	val = chip->sram_buffer[NU1677_SRAM_OFF_PEN_SOC];
	if (val > 100) {
		val = NU1677_PEN_SOC_INVALID;
	} else if (val == 0 && !chip->soc_updated) {
		mca_log_err("battery level is 0 when soc not update\n");
		val = NU1677_PEN_SOC_INVALID;
	}

	*soc = val;
	mca_log_info("nu1677 get pen soc: %d\n", *soc);
	return 0;
}

static int nu1677_get_pen_full_flag(bool *full, void *data)
{
	struct nu1677_device_info *chip = data;
	int ret;

	if (!chip || !full)
		return -EINVAL;

	if (!nu1677_tx_active(chip)) {
		*full = false;
		return 0;
	}

	ret = nu1677_tx_info_update(chip);
	if (ret < 0) {
		mca_log_err("get pen full flag failed\n");
		*full = false;
		return 0;
	}

	*full = !!chip->sram_buffer[NU1677_SRAM_OFF_PEN_FULL];
	mca_log_info("nu1677 pen full flag: %d\n", *full);
	return 0;
}

static int nu1677_get_pen_up_hall_n(int *val, void *data)
{
	struct nu1677_device_info *chip = data;

	*val = gpio_is_valid(chip->up_hall_n_gpio) ?
	       gpio_get_value(chip->up_hall_n_gpio) : 1;
	return 0;
}

static int nu1677_get_pen_down_hall_n(int *val, void *data)
{
	struct nu1677_device_info *chip = data;

	*val = gpio_is_valid(chip->down_hall_n_gpio) ?
	       gpio_get_value(chip->down_hall_n_gpio) : 1;
	return 0;
}

static int nu1677_get_pen_up_hall_s(int *val, void *data)
{
	struct nu1677_device_info *chip = data;

	*val = gpio_is_valid(chip->up_hall_s_gpio) ?
	       gpio_get_value(chip->up_hall_s_gpio) : 1;
	return 0;
}

static int nu1677_get_pen_down_hall_s(int *val, void *data)
{
	struct nu1677_device_info *chip = data;

	*val = gpio_is_valid(chip->down_hall_s_gpio) ?
	       gpio_get_value(chip->down_hall_s_gpio) : 1;
	return 0;
}

static int nu1677_get_pen_hall_ppe_n(int *val, void *data)
{
	struct nu1677_device_info *chip = data;

	*val = gpio_is_valid(chip->hall_ppe_n_gpio) ?
	       gpio_get_value(chip->hall_ppe_n_gpio) : 1;
	return 0;
}

static int nu1677_get_pen_hall_ppe_s(int *val, void *data)
{
	struct nu1677_device_info *chip = data;

	*val = gpio_is_valid(chip->hall_ppe_s_gpio) ?
	       gpio_get_value(chip->hall_ppe_s_gpio) : 1;
	return 0;
}

static int nu1677_get_hall_n_gpio_status(int *status, void *data)
{
	struct nu1677_device_info *chip = data;

	*status = (chip->up_hall_n_online || chip->down_hall_n_online) ? 1 : 0;
	return 0;
}

static int nu1677_get_hall_s_gpio_status(int *status, void *data)
{
	struct nu1677_device_info *chip = data;

	*status = (chip->up_hall_s_online || chip->down_hall_s_online) ? 1 : 0;
	return 0;
}

static int nu1677_get_pen_place_err(int *err, void *data)
{
	struct nu1677_device_info *chip = data;

	*err = chip->pen_place_err;
	return 0;
}

static int nu1677_set_pen_place_err(int err, void *data)
{
	struct nu1677_device_info *chip = data;

	chip->pen_place_err = err;
	return 0;
}

static int nu1677_get_reverse_chg_en(bool *enable, void *data)
{
	struct nu1677_device_info *chip = data;

	*enable = chip->reverse_chg_en;
	return 0;
}

static int nu1677_get_project_vendor(int *vendor, void *data)
{
	struct nu1677_device_info *chip = data;

	*vendor = chip->project_vendor;
	return 0;
}

static int nu1677_get_rx_rtx_mode(int *mode, void *data)
{
	*mode = NU1677_RTX_MODE;
	return 0;
}

static int nu1677_get_rx_int_flag(int *flag, void *data)
{
	struct nu1677_device_info *chip = data;

	*flag = chip->int_flag;
	return 0;
}

static int nu1677_is_present(int *present, void *data)
{
	struct nu1677_device_info *chip = data;

	*present = chip->present;
	return 0;
}

static int nu1677_get_tx_adapter(int *adapter, void *data)
{
	struct nu1677_device_info *chip = data;

	*adapter = chip->tx_adapter;
	return 0;
}

static int nu1677_get_tx_adapter_by_i2c(int *adapter, void *data)
{
	struct nu1677_device_info *chip = data;

	*adapter = chip->tx_adapter;
	return 0;
}

static int nu1677_get_tx_max_power(u8 *power, void *data)
{
	struct nu1677_device_info *chip = data;

	*power = chip->tx_max_power;
	return 0;
}

static int nu1677_is_car_adapter(bool *enable, void *data)
{
	struct nu1677_device_info *chip = data;

	*enable = chip->car_adapter;
	return 0;
}

/* No-op callbacks for RX/legacy interface slots unused by TX-only NU1677 */
static int nu1677_set_vout(int vout, void *data) { return 0; }
static int nu1677_get_tx_type(int *type, void *data) { *type = 0; return 0; }
static int nu1677_set_enable_mode(int en_type, bool en, void *data) { return 0; }
static int nu1677_get_rx_power_mode(u8 *mode, void *data) { *mode = 0; return 0; }
static int nu1677_set_input_current_limit(int value, void *data) { return 0; }
static int nu1677_get_auth_value(int *val, void *data) { *val = 0; return 0; }
static int nu1677_set_adapter_voltage(int vol, void *data) { return 0; }
static int nu1677_get_tx_uuid(u8 *uuid, void *data) { return 0; }
static int nu1677_set_fod_params(int val, void *data) { return 0; }
static int nu1677_get_rx_fastcharge_status(u8 *st, void *data) { *st = 0; return 0; }
static int nu1677_receive_transparent_data(u8 *buf, int len, int *rlen, void *data) { return 0; }
static int nu1677_send_transparent_data(u8 *buf, u8 len, void *data) { return 0; }
static int nu1677_do_renego(u8 max_power, void *data) { return 0; }
static int nu1677_set_parallel_charge(bool en, void *data) { return 0; }
static int nu1677_get_vout_setted(int *vout, void *data) { *vout = 0; return 0; }
static int nu1677_get_rx_err_code(u8 *err, void *data) { *err = 0; return 0; }
static int nu1677_get_tx_err_code(u8 *err, void *data) { *err = 0; return 0; }
static int nu1677_set_confirm_data(void *data, u8 val) { return 0; }
static int nu1677_get_magnetic_case_flag(bool *flag, void *data) { *flag = false; return 0; }
static int nu1677_check_firmware_state(bool *state, void *data) { return 0; }
static int nu1677_set_debug_fod(int *args, int count, void *data) { return 0; }
static int nu1677_get_debug_fod_type(WLS_DEBUG_SET_FOD_TYPE *type, void *data)
{
	*type = WLS_DEBUG_SET_FOD_NONE;
	return 0;
}
static int nu1677_set_debug_fod_params(void *data) { return 0; }
static int nu1677_set_tx_cust_operation(void *data) { return 0; }
static int nu1677_set_tx_fan_speed(int speed, void *data) { return 0; }
static int nu1677_get_tx_fan_speed(int *speed, void *data) { *speed = 0; return 0; }
static int nu1677_set_rx_offset(int offset, void *data) { return 0; }
static int nu1677_get_rx_offset(int *offset, void *data) { *offset = 0; return 0; }
static int nu1677_set_rx_sleep_mode(int mode, void *data) { return 0; }
static int nu1677_enable_vsys_ctrl(bool en, void *data) { return 0; }
static int nu1677_get_trx_isense(int *isense, void *data) { *isense = 0; return 0; }
static int nu1677_get_phone_case_category(int *cat, void *data) { *cat = 0; return 0; }
static int nu1677_set_phone_case_category(int cat, void *data) { return 0; }
static int nu1677_get_fw_upgrade_fail_info(char **info, void *data) { *info = NULL; return 0; }
static int nu1677_get_rsv_eppmode_fail(int *fail, void *data) { *fail = 0; return 0; }
static int nu1677_switch_bridge(bool full, void *data) { return 0; }
static int nu1677_get_rx_brg_status(int *status, void *data) { *status = 0; return 0; }
static int nu1677_set_cp_mode(int mode, void *data) { return 0; }
static int nu1677_update_tx_magnetic_case_status(void *data) { return 0; }

static struct platform_class_wireless_ops nu1677_wls_ops = {
	.wls_enable_reverse_chg = nu1677_enable_reverse_chg,
	.wls_is_present = nu1677_is_present,
	.wls_set_vout = nu1677_set_vout,
	.wls_get_vout = nu1677_get_tx_vout,
	.wls_get_iout = nu1677_get_tx_iout,
	.wls_get_vrect = nu1677_get_tx_vout,
	.wls_get_tx_adapter = nu1677_get_tx_adapter,
	.wls_get_tx_type = nu1677_get_tx_type,
	.wls_get_tx_adapter_by_i2c = nu1677_get_tx_adapter_by_i2c,
	.wls_get_temp = nu1677_get_tx_tdie,
	.wls_set_enable_mode = nu1677_set_enable_mode,
	.wls_is_car_adapter = nu1677_is_car_adapter,
	.wls_get_fw_version = nu1677_get_firmware_version,
	.wls_get_rx_rtx_mode = nu1677_get_rx_rtx_mode,
	.wls_set_fw_bin = nu1677_set_fw_bin,
	.wls_set_input_current_limit = nu1677_set_input_current_limit,
	.wls_get_rx_int_flag = nu1677_get_rx_int_flag,
	.wls_get_rx_power_mode = nu1677_get_rx_power_mode,
	.wls_get_tx_max_power = nu1677_get_tx_max_power,
	.wls_get_auth_value = nu1677_get_auth_value,
	.wls_set_adapter_voltage = nu1677_set_adapter_voltage,
	.wls_get_tx_uuid = nu1677_get_tx_uuid,
	.wls_set_fod_params = nu1677_set_fod_params,
	.wls_get_rx_fastcharge_status = nu1677_get_rx_fastcharge_status,
	.wls_receive_transparent_data = nu1677_receive_transparent_data,
	.wls_send_transparent_data = nu1677_send_transparent_data,
	.wls_get_ss_voltage = nu1677_get_tx_ss,
	.wls_do_renego = nu1677_do_renego,
	.wls_set_parallel_charge = nu1677_set_parallel_charge,
	.wls_get_vout_setted = nu1677_get_vout_setted,
	.wls_get_rx_err_code = nu1677_get_rx_err_code,
	.wls_get_tx_err_code = nu1677_get_tx_err_code,
	.wls_get_project_vendor = nu1677_get_project_vendor,
	.wls_check_i2c_is_ok = nu1677_ops_check_i2c,
	.wls_download_fw_from_bin = nu1677_download_fw_from_bin,
	.wls_erase_fw = nu1677_erase_fw,
	.wls_get_fw_version_check = nu1677_get_fw_version_check,
	.wls_download_fw = nu1677_download_fw_from_image,
	.wls_download_fw_from_image = nu1677_download_fw_from_image,
	.wls_set_confirm_data = nu1677_set_confirm_data,
	.wls_get_magnetic_case_flag = nu1677_get_magnetic_case_flag,
	.wls_check_firmware_state = nu1677_check_firmware_state,
	.wls_set_debug_fod = nu1677_set_debug_fod,
	.wls_get_debug_fod_type = nu1677_get_debug_fod_type,
	.wls_set_debug_fod_params = nu1677_set_debug_fod_params,
	.wls_enable_vsys_ctrl = nu1677_enable_vsys_ctrl,
	.wls_get_trx_isense = nu1677_get_trx_isense,
	.wls_set_external_boost_enable = nu1677_set_external_boost_enable,
	.wls_get_phone_case_category = nu1677_get_phone_case_category,
	.wls_set_phone_case_category = nu1677_set_phone_case_category,
	.wls_switch_bridge = nu1677_switch_bridge,
	.wls_get_pen_hall3 = nu1677_get_pen_up_hall_n,
	.wls_get_pen_hall3_s = nu1677_get_pen_up_hall_s,
	.wls_get_pen_hall4 = nu1677_get_pen_down_hall_n,
	.wls_get_pen_hall4_s = nu1677_get_pen_down_hall_s,
	.wls_get_pen_hall_ppe_n = nu1677_get_pen_hall_ppe_n,
	.wls_get_pen_hall_ppe_s = nu1677_get_pen_hall_ppe_s,
	.wls_get_pen_full_flag = nu1677_get_pen_full_flag,
	.wls_get_pen_place_err = nu1677_get_pen_place_err,
	.wls_set_pen_place_err = nu1677_set_pen_place_err,
	.wls_get_pen_mac = nu1677_get_pen_mac,
	.wls_get_pen_soc = nu1677_get_pen_soc,
	.wls_get_reverse_chg_en = nu1677_get_reverse_chg_en,
	.wls_set_hboost_enable = nu1677_set_hboost_enable,
	.wls_set_charge_type = nu1677_set_charge_type,
	.wls_get_tx_iout = nu1677_get_tx_iout,
	.wls_get_tx_vout = nu1677_get_tx_vout,
	.wls_get_rx_brg_status = nu1677_get_rx_brg_status,
	.wls_get_hall_n_gpio_status = nu1677_get_hall_n_gpio_status,
	.wls_get_hall_s_gpio_status = nu1677_get_hall_s_gpio_status,
	.wls_check_fw_update = nu1677_check_firmware_state,
	.wls_set_tx_cust_operation = nu1677_set_tx_cust_operation,
	.wls_set_tx_fan_speed = nu1677_set_tx_fan_speed,
	.wls_get_tx_fan_speed = nu1677_get_tx_fan_speed,
	.wls_set_rx_offset = nu1677_set_rx_offset,
	.wls_get_rx_offset = nu1677_get_rx_offset,
	.wls_set_rx_sleep_mode = nu1677_set_rx_sleep_mode,
	.wls_get_fw_upgrade_fail_info = nu1677_get_fw_upgrade_fail_info,
	.wls_get_rsv_eppmode_fail = nu1677_get_rsv_eppmode_fail,
	.wls_set_cp_mode = nu1677_set_cp_mode,
	.wls_update_tx_magnetic_case_status = nu1677_update_tx_magnetic_case_status,
};

static void nu1677_clear_interrupt(struct nu1677_device_info *chip,
				   u8 lo, u8 hi)
{
	int ret;

	ret = nu1677_write(chip, NU1677_CMD_CLEAR_INT, NU1677_REG_CMD);
	ret |= nu1677_write(chip, NU1677_CLEAR_INT_LEN, NU1677_REG_CMD_LEN);
	ret |= nu1677_write(chip, lo, NU1677_REG_CMD_DATA0);
	ret |= nu1677_write(chip, hi, NU1677_REG_CMD_DATA1);
	ret |= nu1677_write(chip, NU1677_CLEAR_INT_TRIGGER, NU1677_REG_TRIGGER);
	if (ret < 0)
		mca_log_err("clear int failed: %d\n", ret);
}

static void nu1677_interrupt_work(struct work_struct *work)
{
	struct nu1677_device_info *chip = container_of(work,
						       struct nu1677_device_info,
						       interrupt_work.work);
	u8 lo = 0, hi = 0;
	u16 int_flag;
	int ret;

	mutex_lock(&chip->wireless_chg_int_lock);

	ret = nu1677_read(chip, &lo, NU1677_REG_INT_FLAG_L);
	ret |= nu1677_read(chip, &hi, NU1677_REG_INT_FLAG_H);
	if (ret < 0) {
		mca_log_err("read int flag failed\n");
		goto out;
	}

	int_flag = lo | ((u16)hi << 8);
	chip->int_flag = int_flag;
	mca_log_info("int_flag=0x%04x (lo=0x%02x, hi=0x%02x)\n",
		     int_flag, lo, hi);

	nu1677_clear_interrupt(chip, lo, hi);

	if (int_flag == 0 || int_flag == 0xffff)
		goto out;

	if (lo & BIT(1))
		mca_strategy_func_process(STRATEGY_FUNC_TYPE_REV_WIRELESS,
					  MCA_EVENT_WIRELESS_INT_CHANGE,
					  RTX_INT_PING);
	if (lo & BIT(4))
		mca_strategy_func_process(STRATEGY_FUNC_TYPE_REV_WIRELESS,
					  MCA_EVENT_WIRELESS_INT_CHANGE,
					  RTX_INT_GET_RX);
	if (lo & BIT(0))
		mca_strategy_func_process(STRATEGY_FUNC_TYPE_REV_WIRELESS,
					  MCA_EVENT_WIRELESS_INT_CHANGE,
					  RTX_INT_EPT);
	if (lo & BIT(2))
		mca_strategy_func_process(STRATEGY_FUNC_TYPE_REV_WIRELESS,
					  MCA_EVENT_WIRELESS_INT_CHANGE,
					  RTX_INT_TX_DET_RX);
	if (lo & BIT(3))
		mca_strategy_func_process(STRATEGY_FUNC_TYPE_REV_WIRELESS,
					  MCA_EVENT_WIRELESS_INT_CHANGE,
					  RTX_INT_TX_CONFIG);
	if (hi & BIT(1)) {
		chip->soc_updated = true;
		mca_strategy_func_process(STRATEGY_FUNC_TYPE_REV_WIRELESS,
					  MCA_EVENT_WIRELESS_INT_CHANGE,
					  RTX_INT_TX_CHS_UPDATE);
	}
	if (hi & BIT(0))
		mca_strategy_func_process(STRATEGY_FUNC_TYPE_REV_WIRELESS,
					  MCA_EVENT_WIRELESS_INT_CHANGE,
					  RTX_INT_TX_BLE_CONNECT);

	chip->int_flag = 0;

out:
	mutex_unlock(&chip->wireless_chg_int_lock);
}

static void nu1677_hall_interrupt_work(struct work_struct *work)
{
	struct nu1677_device_info *chip = container_of(work,
						       struct nu1677_device_info,
						       hall_interrupt_work.work);
	int up, down;

	if (!chip->power_on_check)
		return;

	if (!gpio_is_valid(chip->up_hall_n_gpio)) {
		mca_log_err("up_hall_n irq gpio not provided\n");
		return;
	}
	up = gpio_get_value(chip->up_hall_n_gpio);
	mca_log_info("up_hall_n gpio is %d\n", up);

	if (!gpio_is_valid(chip->down_hall_n_gpio)) {
		mca_log_err("down_hall_n irq gpio not provided\n");
		return;
	}
	down = gpio_get_value(chip->down_hall_n_gpio);
	mca_log_info("down_hall_n gpio is %d\n", down);

	/* Hall N GPIOs are active-low when the stylus is attached */
	if (up == 0 || down == 0) {
		if (chip->up_hall_n_online || chip->down_hall_n_online)
			return;
		chip->up_hall_n_online = (up == 0);
		chip->down_hall_n_online = (down == 0);
		mca_strategy_func_process(STRATEGY_FUNC_TYPE_REV_WIRELESS,
					  MCA_EVENT_PEN_HALL_CHANGE,
					  (chip->down_hall_n_online << 4) |
					  (chip->up_hall_n_online << 3));
	} else {
		if (!chip->up_hall_n_online && !chip->down_hall_n_online)
			return;
		chip->up_hall_n_online = 0;
		chip->down_hall_n_online = 0;
		chip->soc_updated = false;
		mca_strategy_func_process(STRATEGY_FUNC_TYPE_REV_WIRELESS,
					  MCA_EVENT_PEN_HALL_CHANGE, 0);
	}
}

static void nu1677_ppe_hall_interrupt_work(struct work_struct *work)
{
	struct nu1677_device_info *chip = container_of(work,
						       struct nu1677_device_info,
						       ppe_hall_interrupt_work.work);
	int up_s, down_s, ppe_n, ppe_s;
	int place_err;

	if (!gpio_is_valid(chip->up_hall_s_gpio)) {
		mca_log_err("up_hall_s irq gpio not provided\n");
		return;
	}
	up_s = gpio_get_value(chip->up_hall_s_gpio);
	chip->up_hall_s_online = up_s;
	mca_log_info("up_hall_s gpio is %d\n", up_s);

	if (!gpio_is_valid(chip->down_hall_s_gpio)) {
		mca_log_err("down_hall_s irq gpio not provided\n");
		return;
	}
	down_s = gpio_get_value(chip->down_hall_s_gpio);
	chip->down_hall_s_online = down_s;
	mca_log_info("down_hall_s gpio is %d\n", down_s);

	if (!gpio_is_valid(chip->hall_ppe_n_gpio)) {
		mca_log_err("hall_ppe_n irq gpio not provided\n");
		return;
	}
	ppe_n = gpio_get_value(chip->hall_ppe_n_gpio);
	mca_log_info("hall_ppe_n gpio is %d\n", ppe_n);

	if (!gpio_is_valid(chip->hall_ppe_s_gpio)) {
		mca_log_err("hall_ppe_s irq gpio not provided\n");
		return;
	}
	ppe_s = gpio_get_value(chip->hall_ppe_s_gpio);
	mca_log_info("hall_ppe_s gpio is %d\n", ppe_s);

	if (!up_s || !down_s || !ppe_n || !ppe_s) {
		mca_log_info("ppe hall triger, pen place error\n");
		place_err = NU1677_PEN_PLACE_ERR_MISALIGNED;
	} else {
		place_err = 0;
	}

	chip->pen_place_err = place_err;
	mca_strategy_func_process(STRATEGY_FUNC_TYPE_REV_WIRELESS,
				  MCA_EVENT_PEN_PPE_HALL_CHANGE, place_err);
}

static void nu1677_power_on_check_work(struct work_struct *work)
{
	struct nu1677_device_info *chip = container_of(work,
						       struct nu1677_device_info,
						       power_on_check_work.work);

	mca_log_info("check pen attachment after 14s\n");
	chip->power_on_check = true;
	schedule_delayed_work(&chip->hall_interrupt_work,
			      msecs_to_jiffies(1000));
}

static irqreturn_t nu1677_interrupt_handler(int irq, void *data)
{
	struct nu1677_device_info *chip = data;

	schedule_delayed_work(&chip->interrupt_work, 0);
	return IRQ_HANDLED;
}

static irqreturn_t nu1677_up_hall_n_interrupt_handler(int irq, void *data)
{
	struct nu1677_device_info *chip = data;

	schedule_delayed_work(&chip->hall_interrupt_work, 0);
	return IRQ_HANDLED;
}

static irqreturn_t nu1677_down_hall_n_interrupt_handler(int irq, void *data)
{
	struct nu1677_device_info *chip = data;

	schedule_delayed_work(&chip->hall_interrupt_work, 0);
	return IRQ_HANDLED;
}

static irqreturn_t nu1677_up_hall_s_interrupt_handler(int irq, void *data)
{
	struct nu1677_device_info *chip = data;

	schedule_delayed_work(&chip->ppe_hall_interrupt_work, 0);
	return IRQ_HANDLED;
}

static irqreturn_t nu1677_down_hall_s_interrupt_handler(int irq, void *data)
{
	struct nu1677_device_info *chip = data;

	schedule_delayed_work(&chip->ppe_hall_interrupt_work, 0);
	return IRQ_HANDLED;
}

static irqreturn_t nu1677_hall_ppe_n_interrupt_handler(int irq, void *data)
{
	struct nu1677_device_info *chip = data;

	schedule_delayed_work(&chip->ppe_hall_interrupt_work, 0);
	return IRQ_HANDLED;
}

static irqreturn_t nu1677_hall_ppe_s_interrupt_handler(int irq, void *data)
{
	struct nu1677_device_info *chip = data;

	schedule_delayed_work(&chip->ppe_hall_interrupt_work, 0);
	return IRQ_HANDLED;
}

static void nu1677_select_pinctrl(struct nu1677_device_info *chip,
				  const char *name,
				  struct pinctrl_state **state)
{
	int ret;

	*state = pinctrl_lookup_state(chip->pinctrl, name);
	if (IS_ERR_OR_NULL(*state)) {
		mca_log_err("failed to parse pinctrl state %s\n", name);
		return;
	}

	ret = pinctrl_select_state(chip->pinctrl, *state);
	if (ret)
		mca_log_err("failed to select pinctrl state %s: %d\n", name, ret);
}

static int nu1677_parse_dt(struct nu1677_device_info *chip)
{
	struct device_node *np = chip->dev->of_node;

	if (!np) {
		mca_log_err("No DT data Failing Probe\n");
		return -ENODEV;
	}

	mca_parse_dts_u32(np, "project_vendor", &chip->project_vendor, 0);
	mca_parse_dts_u32(np, "rx_role", &chip->rx_role, 0);
	mca_parse_dts_u32(np, "fw_version_index", &chip->fw_version_index, 0);
	mca_log_err("project_vendor=%d, rx_role=%d, fw_version_index=%d\n",
		    chip->project_vendor, chip->rx_role,
		    chip->fw_version_index);

	chip->fw_data = fw_data_1677;
	chip->fw_data_size = NU1677_FW_SIZE;
	mca_log_info("cur fw_data is:[0]:%02x; [1]:%02x; [2]:%02x\n",
		     chip->fw_data[0], chip->fw_data[1], chip->fw_data[2]);

	chip->pinctrl = devm_pinctrl_get(chip->dev);
	if (IS_ERR_OR_NULL(chip->pinctrl)) {
		mca_log_err("failed to get nu1677_pinctrl\n");
	} else {
		nu1677_select_pinctrl(chip, "wls_int_pull_up",
				      &chip->wls_int_pull_up);
		nu1677_select_pinctrl(chip, "up_hall_n_int_pull_up",
				      &chip->up_hall_n_int_pull_up);
		nu1677_select_pinctrl(chip, "up_hall_s_int_pull_up",
				      &chip->up_hall_s_int_pull_up);
		nu1677_select_pinctrl(chip, "down_hall_n_int_pull_up",
				      &chip->down_hall_n_int_pull_up);
		nu1677_select_pinctrl(chip, "down_hall_s_int_pull_up",
				      &chip->down_hall_s_int_pull_up);
		nu1677_select_pinctrl(chip, "lp_nen_pull_up",
				      &chip->lp_nen_pull_up);
		nu1677_select_pinctrl(chip, "hall_ppe_n_int_pull_up",
				      &chip->hall_ppe_n_int_pull_up);
		nu1677_select_pinctrl(chip, "hall_ppe_s_int_pull_up",
				      &chip->hall_ppe_s_int_pull_up);
	}

	chip->irq_gpio = of_get_named_gpio(np, "wl-int", 0);
	chip->up_hall_n_gpio = of_get_named_gpio(np, "up-hall-n-int", 0);
	chip->down_hall_n_gpio = of_get_named_gpio(np, "down-hall-n-int", 0);
	chip->up_hall_s_gpio = of_get_named_gpio(np, "up-hall-s-int", 0);
	chip->down_hall_s_gpio = of_get_named_gpio(np, "down-hall-s-int", 0);
	chip->hall_ppe_n_gpio = of_get_named_gpio(np, "hall-ppe-n-int", 0);
	chip->hall_ppe_s_gpio = of_get_named_gpio(np, "hall-ppe-s-int", 0);
	chip->lp_nen_gpio = of_get_named_gpio(np, "lp-nen-gpio", 0);
	chip->reverse_txon_gpio = of_get_named_gpio(np, "reverse-txon-gpio", 0);
	chip->reverse_boost_gpio = of_get_named_gpio(np, "reverse-boost-gpio", 0);

	if (gpio_is_valid(chip->reverse_txon_gpio)) {
		if (devm_gpio_request(chip->dev, chip->reverse_txon_gpio,
				      "reverse-txon-gpio"))
			mca_log_err("failed to request reverse-txon-gpio\n");
	}
	if (gpio_is_valid(chip->reverse_boost_gpio)) {
		if (devm_gpio_request(chip->dev, chip->reverse_boost_gpio,
				      "reverse-boost-gpio"))
			mca_log_err("failed to request reverse-boost-gpio\n");
	}

	return 0;
}

static void nu1677_request_hall_irq(struct nu1677_device_info *chip, int gpio,
				    int *irq, irq_handler_t handler,
				    const char *irq_name)
{
	int ret;

	if (!gpio_is_valid(gpio)) {
		mca_log_err("%s gpio not provided\n", irq_name);
		return;
	}

	*irq = gpio_to_irq(gpio);
	if (*irq < 0) {
		mca_log_err("%s gpio_to_irq Fail!\n", irq_name);
		return;
	}

	if (!*irq)
		return;

	ret = devm_request_threaded_irq(chip->dev, *irq, NULL, handler,
					IRQF_TRIGGER_RISING |
					IRQF_TRIGGER_FALLING |
					IRQF_ONESHOT,
					irq_name, chip);
	if (ret) {
		mca_log_err("Failed %s irq = %d ret = %d\n", irq_name, *irq, ret);
		return;
	}

	enable_irq_wake(*irq);
}

static int nu1677_irq_init(struct nu1677_device_info *chip)
{
	int ret = 0;

	if (gpio_is_valid(chip->irq_gpio)) {
		chip->irq = gpio_to_irq(chip->irq_gpio);
		if (chip->irq < 0) {
			mca_log_err("wl-int gpio_to_irq Fail!\n");
		} else if (chip->irq > 0) {
			ret = devm_request_threaded_irq(chip->dev, chip->irq,
							NULL,
							nu1677_interrupt_handler,
							IRQF_TRIGGER_FALLING |
							IRQF_ONESHOT,
							"nu1677_irq", chip);
			if (ret)
				mca_log_err("Failed irq = %d ret = %d\n",
					    chip->irq, ret);
			else
				enable_irq_wake(chip->irq);
		}
	} else {
		mca_log_err("wl-int irq gpio not provided\n");
	}

	nu1677_request_hall_irq(chip, chip->up_hall_n_gpio,
				&chip->up_hall_n_irq,
				nu1677_up_hall_n_interrupt_handler,
				"nu1677_up_hall_n_irq");
	nu1677_request_hall_irq(chip, chip->down_hall_n_gpio,
				&chip->down_hall_n_irq,
				nu1677_down_hall_n_interrupt_handler,
				"nu1677_down_hall_n_irq");
	nu1677_request_hall_irq(chip, chip->up_hall_s_gpio,
				&chip->up_hall_s_irq,
				nu1677_up_hall_s_interrupt_handler,
				"nu1677_up_hall_s_irq");
	nu1677_request_hall_irq(chip, chip->down_hall_s_gpio,
				&chip->down_hall_s_irq,
				nu1677_down_hall_s_interrupt_handler,
				"nu1677_down_hall_s_irq");
	nu1677_request_hall_irq(chip, chip->hall_ppe_n_gpio,
				&chip->hall_ppe_n_irq,
				nu1677_hall_ppe_n_interrupt_handler,
				"nu1677_hall_ppe_n_irq");
	nu1677_request_hall_irq(chip, chip->hall_ppe_s_gpio,
				&chip->hall_ppe_s_irq,
				nu1677_hall_ppe_s_interrupt_handler,
				"nu1677_hall_ppe_s_irq");

	return 0;
}

static int nu1677_probe(struct i2c_client *client)
{
	struct nu1677_device_info *chip;
	int ret;

	mca_log_info("nu1677 probe start!\n");

	chip = devm_kzalloc(&client->dev, sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;

	chip->regmap = devm_regmap_init_i2c(client, &nu1677_regmap_config);
	if (IS_ERR(chip->regmap)) {
		mca_log_err("failed to allocate register map\n");
		return PTR_ERR(chip->regmap);
	}

	chip->dev = &client->dev;
	chip->client = client;
	chip->resume_completed = true;
	chip->present = 1;
	i2c_set_clientdata(client, chip);

	device_init_wakeup(&client->dev, true);
	mutex_init(&chip->i2c_rw_lock);
	mutex_init(&chip->wireless_chg_int_lock);

	INIT_DELAYED_WORK(&chip->interrupt_work, nu1677_interrupt_work);
	INIT_DELAYED_WORK(&chip->hall_interrupt_work, nu1677_hall_interrupt_work);
	INIT_DELAYED_WORK(&chip->ppe_hall_interrupt_work,
			  nu1677_ppe_hall_interrupt_work);
	INIT_DELAYED_WORK(&chip->power_on_check_work, nu1677_power_on_check_work);

	ret = nu1677_parse_dt(chip);
	if (ret < 0)
		return ret;

	ret = nu1677_irq_init(chip);
	if (ret < 0)
		return ret;

	ret = platform_class_wireless_register_ops(WIRELESS_ROLE_MASTER, chip,
						   &nu1677_wls_ops);
	if (ret) {
		mca_log_err("register wireless ops fail\n");
		return ret;
	}

	schedule_delayed_work(&chip->power_on_check_work,
			      msecs_to_jiffies(NU1677_POWER_ON_CHECK_DELAY_MS));
	schedule_delayed_work(&chip->ppe_hall_interrupt_work, 0);

	mca_log_info("nu1677 probe success\n");
	return 0;
}

static void nu1677_remove(struct i2c_client *client)
{
	struct nu1677_device_info *chip = i2c_get_clientdata(client);

	if (!chip)
		return;

	cancel_delayed_work_sync(&chip->interrupt_work);
	cancel_delayed_work_sync(&chip->hall_interrupt_work);
	cancel_delayed_work_sync(&chip->ppe_hall_interrupt_work);
	cancel_delayed_work_sync(&chip->power_on_check_work);
	mutex_destroy(&chip->i2c_rw_lock);
	mutex_destroy(&chip->wireless_chg_int_lock);
}

static void nu1677_shutdown(struct i2c_client *client)
{
}

static int nu1677_suspend(struct device *dev)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct nu1677_device_info *chip = i2c_get_clientdata(client);

	mca_log_info("Suspend successfully!\n");
	if (chip && device_may_wakeup(dev) && chip->irq > 0)
		enable_irq_wake(chip->irq);

	return 0;
}

static int nu1677_resume(struct device *dev)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct nu1677_device_info *chip = i2c_get_clientdata(client);

	mca_log_info("Resume successfully!\n");
	if (chip && device_may_wakeup(dev) && chip->irq > 0)
		disable_irq_wake(chip->irq);

	return 0;
}

static const struct dev_pm_ops nu1677_pm_ops = {
	.suspend = nu1677_suspend,
	.resume = nu1677_resume,
};

static const struct of_device_id nu1677_match_table[] = {
	{ .compatible = "fuda,nu1677" },
	{ },
};
MODULE_DEVICE_TABLE(of, nu1677_match_table);

static const struct i2c_device_id nu1677_id[] = {
	{ "nu1677", 0 },
	{ },
};
MODULE_DEVICE_TABLE(i2c, nu1677_id);

static struct i2c_driver nu1677_driver = {
	.driver = {
		.name = "nuvolta_1677",
		.owner = THIS_MODULE,
		.of_match_table = nu1677_match_table,
		.pm = &nu1677_pm_ops,
	},
	.probe = nu1677_probe,
	.remove = nu1677_remove,
	.shutdown = nu1677_shutdown,
	.id_table = nu1677_id,
};

module_i2c_driver(nu1677_driver);

MODULE_AUTHOR("like27@xiaomi.com");
MODULE_DESCRIPTION("Nuvolta 1677 Wireless Power Charge driver");
MODULE_LICENSE("GPL v2");
