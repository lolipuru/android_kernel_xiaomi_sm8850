/* SPDX-License-Identifier: GPL-2.0 */

#ifndef __NUVOLTA_1677_H__
#define __NUVOLTA_1677_H__

#include <linux/gpio.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/mutex.h>
#include <linux/pinctrl/consumer.h>
#include <linux/regmap.h>
#include <linux/types.h>
#include <linux/workqueue.h>

/* Core / command / interrupt registers */
#define NU1677_REG_CMD			0x0000
#define NU1677_REG_CMD_LEN		0x0001
#define NU1677_REG_CMD_DATA0		0x0002
#define NU1677_REG_CMD_DATA1		0x0003
#define NU1677_REG_INT_FLAG_L		0x0020
#define NU1677_REG_INT_FLAG_H		0x0021
#define NU1677_REG_FW_CHECK		0x0028
#define NU1677_REG_TRIGGER		0x0060
#define NU1677_REG_TRX_CTRL		0x0063

#define NU1677_I2C_CHECK_MAGIC		0x88
#define NU1677_CMD_CLEAR_INT		0x68
#define NU1677_CLEAR_INT_LEN		0x02
#define NU1677_CLEAR_INT_TRIGGER	0x04

#define NU1677_TRX_CTRL_DISABLE		0x00
#define NU1677_TRX_CTRL_ENABLE		0x01
#define NU1677_TRX_CTRL_FW_CHECK	0x02

#define NU1677_FW_CHECK_LEN		7
#define NU1677_FW_CHECK_CRC_OK		0x66
#define NU1677_FW_VERSION_INVALID	0xfe

/* TX SRAM info buffer (0x28c0, length 0x3c) */
#define NU1677_REG_TX_INFO_BASE		0x28c0
#define NU1677_TX_INFO_LEN		0x3c
#define NU1677_REG_CHARGE_TYPE		0x28c1
#define NU1677_REG_TX_SS		0x28c4
#define NU1677_REG_TX_TDIE		0x28ce
#define NU1677_REG_TX_IOUT		0x28d0
#define NU1677_REG_TX_VOUT		0x28d2

#define NU1677_SRAM_OFF_PEN_MAC		0x24
#define NU1677_SRAM_OFF_PEN_SOC		0x32
#define NU1677_SRAM_OFF_PEN_FULL	0x33

/* MTP firmware programming registers */
#define NU1677_REG_MTP_START_ADDR_L	0x0010
#define NU1677_REG_MTP_START_ADDR_H	0x0011
#define NU1677_REG_MTP_SECTOR		0x0012
#define NU1677_REG_MTP_CTRL0		0x0017
#define NU1677_REG_MTP_CTRL_MODE	0x0018
#define NU1677_REG_MTP_CTRL1		0x0019
#define NU1677_REG_MTP_CTRL2		0x001a
#define NU1677_REG_MTP_STATUS		0x001b
#define NU1677_REG_MTP_DATA(n)		(0x001c + (n))
#define NU1677_REG_MTP_CFG		0x008c
#define NU1677_REG_MTP_SLEEP		0x0090
#define NU1677_REG_MTP_BUSY		0x00a4
#define NU1677_REG_MCU_CTRL		0x1002
#define NU1677_REG_DTM_UNLOCK0		0x1f23
#define NU1677_REG_DTM_UNLOCK1		0x1f26
#define NU1677_REG_MTP_BUF0		0x2800
#define NU1677_REG_MTP_BUF1		0x3000
#define NU1677_REG_ANA_4918		0x4918
#define NU1677_REG_ANA_4A28		0x4a28
#define NU1677_REG_ANA_4A30		0x4a30
#define NU1677_REG_ANA_4A32		0x4a32
#define NU1677_REG_ANA_4A33		0x4a33
#define NU1677_REG_ANA_4A43		0x4a43
#define NU1677_REG_RST_5000		0x5000
#define NU1677_REG_RST_5008		0x5008

#define NU1677_MTP_STATUS_BUSY		0x80
#define NU1677_MTP_STATUS_ERR		0x40
#define NU1677_MTP_ERASE_RETRY		120
#define NU1677_MTP_DL_RETRY		250
#define NU1677_MTP_BUSY_RETRY		50
#define NU1677_MTP_BURST		64
#define NU1677_MTP_TOTAL_SECTORS	512

#define NU1677_FW_SIZE			32768
#define NU1677_FW_VERSION_OFFSET	0x7ff7

#define NU1677_RX_MODE			0
#define NU1677_RTX_MODE			1
#define NU1677_POWER_ON_CHECK_DELAY_MS	13000
#define NU1677_PEN_SOC_INVALID		255
#define NU1677_PEN_PLACE_ERR_MISALIGNED	2
#define NU1677_MAC_LEN			6

enum {
	RTX_INT_UNKNOWN = 0,
	RTX_INT_PING,
	RTX_INT_GET_RX,
	RTX_INT_CEP_TIMEOUT,
	RTX_INT_EPT,
	RTX_INT_PROTECTION,
	RTX_INT_GET_TX,
	RTX_INT_REVERSE_TEST_READY,
	RTX_INT_REVERSE_TEST_DONE,
	RTX_INT_FOD,
	RTX_INT_EPT_PKT,
	RTX_INT_ERR_CODE,
	RTX_INT_TX_PT,
	RTX_INT_ENABLE_REV_CP_MODE,
	RTX_INT_DISABLE_REV_CP_MODE,
	RTX_INT_TX_DET_RX,
	RTX_INT_TX_CONFIG,
	RTX_INT_TX_CHS_UPDATE,
	RTX_INT_TX_BLE_CONNECT,
};

struct nu1677_fw_ver {
	u8 rx;
	u8 tx;
	u8 boot;
};

struct nu1677_device_info {
	struct device *dev;
	struct i2c_client *client;
	struct regmap *regmap;

	int irq_gpio;
	int irq;
	int up_hall_n_gpio;
	int up_hall_n_irq;
	int down_hall_n_gpio;
	int down_hall_n_irq;
	int up_hall_s_gpio;
	int up_hall_s_irq;
	int down_hall_s_gpio;
	int down_hall_s_irq;
	int hall_ppe_n_gpio;
	int hall_ppe_n_irq;
	int hall_ppe_s_gpio;
	int hall_ppe_s_irq;
	int lp_nen_gpio;
	int reverse_txon_gpio;
	int reverse_boost_gpio;

	struct pinctrl *pinctrl;
	struct pinctrl_state *wls_int_pull_up;
	struct pinctrl_state *up_hall_n_int_pull_up;
	struct pinctrl_state *up_hall_s_int_pull_up;
	struct pinctrl_state *down_hall_n_int_pull_up;
	struct pinctrl_state *down_hall_s_int_pull_up;
	struct pinctrl_state *lp_nen_pull_up;
	struct pinctrl_state *hall_ppe_n_int_pull_up;
	struct pinctrl_state *hall_ppe_s_int_pull_up;

	const u8 *fw_data;
	int fw_data_size;
	struct nu1677_fw_ver fw_ver;
	u8 fw_bin[NU1677_FW_SIZE];
	int fw_bin_length;

	u8 sram_buffer[NU1677_TX_INFO_LEN];

	struct mutex i2c_rw_lock;
	struct mutex wireless_chg_int_lock;

	struct delayed_work interrupt_work;
	struct delayed_work hall_interrupt_work;
	struct delayed_work ppe_hall_interrupt_work;
	struct delayed_work power_on_check_work;

	int int_flag;
	bool reverse_chg_en;
	u8 ble_mac[NU1677_MAC_LEN];
	int up_hall_n_online;
	int down_hall_n_online;
	int up_hall_s_online;
	int down_hall_s_online;
	int pen_place_err;
	bool soc_updated;
	bool power_on_check;

	u32 project_vendor;
	u32 rx_role;
	u32 fw_version_index;

	int tx_adapter;
	u8 tx_max_power;
	bool car_adapter;
	int present;

	bool resume_completed;
	bool irq_waiting;
	bool irq_disabled;
};

#endif /* __NUVOLTA_1677_H__ */
