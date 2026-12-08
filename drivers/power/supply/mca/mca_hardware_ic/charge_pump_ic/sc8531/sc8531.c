#include <linux/module.h>
#include <linux/i2c.h>
#include <linux/gpio.h>
#include <linux/of_gpio.h>
#include <linux/interrupt.h>
#include <linux/delay.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <linux/slab.h>
#include <linux/err.h>
#include <linux/ratelimit.h>
#include <linux/pm_wakeup.h>

#include <mca/platform/platform_cp_class.h>
#include <mca/common/mca_log.h>
#include <mca/common/mca_event.h>
#include <mca/common/mca_parse_dts.h>
#include <mca/common/mca_sysfs.h>
#include <mca/common/mca_charge_mievent.h>
#include "inc/sc8531_reg.h"

#ifndef MCA_LOG_TAG
#define MCA_LOG_TAG "cp_sc8531"
#endif

#define SC8531_MAX_REG			0x42
#define MAX_LENGTH_BYTE			600
#define SC8531_DUMP_BUF_LEN		0x1000
#define SC8531_SET_OVPGATE_COUNT	10
#define SC8531_INIT_RETRY		5

enum sc8531_role {
	SC8531_ROLE_MASTER = 0,
	SC8531_ROLE_SLAVE = 1,
};

struct sc8531_device {
	struct device *dev;
	struct i2c_client *client;
	struct mutex i2c_rw_lock;
	struct mutex data_lock;
	struct mutex irq_complete;
	struct delayed_work irq_work;

	int cp_role;
	char log_tag[8];
	int irq_gpio;
	int irq;
	int chip_vendor;

	bool present;
	bool support_wls;
	bool resume_completed;
	bool irq_waiting;
	bool adc_scaled;
	bool ovpgate_enable;
	int charging_active;
	int acdrv_init_done;
	int ovpgate_auto_pending;
	int probe_done;
	int i2c_disabled;
	int write_disabled;

	int bat_ovp;
	int bus_ovp[2];
	int bus_ocp[2];
	int usb_ovp[2];
	int vbus2out_ovp;
	int work_mode;
	struct wakeup_source *quick_revchg_ws;
};

static const u8 sc8531_reg_list[] = {
	SC8531_REG_00, SC8531_REG_01, SC8531_REG_02, SC8531_REG_03,
	SC8531_REG_04, SC8531_REG_05, SC8531_REG_06, SC8531_REG_08,
	SC8531_REG_09, SC8531_REG_0A, SC8531_REG_0B, SC8531_REG_0C,
	SC8531_REG_0D, SC8531_REG_0E, SC8531_REG_0F, SC8531_REG_10,
	SC8531_REG_11, SC8531_REG_12, SC8531_REG_13, SC8531_REG_14,
	SC8531_REG_15, SC8531_REG_16, SC8531_REG_17, SC8531_REG_18,
	SC8531_REG_19, SC8531_REG_1A, SC8531_REG_1B, SC8531_REG_1C,
	SC8531_REG_1D, SC8531_REG_1E, SC8531_REG_ADC_IBUS_H,
	SC8531_REG_ADC_IBUS_L, SC8531_REG_ADC_VBUS_H, SC8531_REG_ADC_VBUS_L,
	SC8531_REG_ADC_VUSB_H, SC8531_REG_ADC_VUSB_L, SC8531_REG_ADC_VOUT_H,
	SC8531_REG_ADC_VOUT_L, SC8531_REG_ADC_VBAT_H, SC8531_REG_ADC_VBAT_L,
	SC8531_REG_ADC_IBAT_H, SC8531_REG_ADC_IBAT_L, SC8531_REG_ADC_TBAT_H,
	SC8531_REG_ADC_TBAT_L, SC8531_REG_ADC_TDIE_H, SC8531_REG_ADC_TDIE_L,
};

static int __sc8531_read_byte(struct sc8531_device *sc, u8 reg, u8 *val)
{
	s32 ret;

	if (!sc->resume_completed) {
		mca_log_err("device is suspended ARCH-TF-CHARGER\n");
		*val = 0;
		return 0;
	}

	ret = i2c_smbus_read_byte_data(sc->client, reg);
	if (ret < 0) {
		mca_log_err("i2c read fail: can't read from reg 0x%02X\n", reg);
		return ret;
	}
	*val = (u8)ret;
	return 0;
}

static int __sc8531_write_byte(struct sc8531_device *sc, u8 reg, u8 val)
{
	s32 ret;

	if (!sc->resume_completed) {
		mca_log_err("device is suspended ARCH-TF-CHARGER\n");
		return 0;
	}

	ret = i2c_smbus_write_byte_data(sc->client, reg, val);
	if (ret < 0) {
		mca_log_err("i2c write fail: can't write 0x%02X to reg 0x%02X: %d\n",
			    val, reg, ret);
		return ret;
	}
	return 0;
}

static int sc8531_update_bits(struct sc8531_device *sc, u8 reg, u8 mask, u8 val)
{
	u8 tmp = 0;
	int ret;

	if (sc->i2c_disabled || sc->write_disabled)
		return 0;

	mutex_lock(&sc->i2c_rw_lock);
	ret = __sc8531_read_byte(sc, reg, &tmp);
	if (ret) {
		mca_log_err("Failed: reg=%02X, ret=%d\n", mask, ret);
		goto out;
	}

	tmp = (tmp & ~mask) | (val & mask);
	ret = __sc8531_write_byte(sc, reg, tmp);
	if (ret)
		mca_log_err("Failed: reg=%02X, ret=%d\n", tmp, ret);

out:
	mutex_unlock(&sc->i2c_rw_lock);
	return ret;
}

static int sc8531_read_reg_locked(struct sc8531_device *sc, u8 reg, u8 *val)
{
	int ret;

	if (sc->i2c_disabled) {
		*val = 0;
		return 0;
	}

	mutex_lock(&sc->i2c_rw_lock);
	ret = __sc8531_read_byte(sc, reg, val);
	mutex_unlock(&sc->i2c_rw_lock);
	return ret;
}

static int sc8531_get_adc_regs(enum sc8531_adc_channel channel,
			       u8 *hi_reg, u8 *lo_reg)
{
	switch (channel) {
	case SC8531_ADC_IBUS:
		*hi_reg = SC8531_REG_ADC_IBUS_H;
		*lo_reg = SC8531_REG_ADC_IBUS_L;
		return 0;
	case SC8531_ADC_VBUS:
		*hi_reg = SC8531_REG_ADC_VBUS_H;
		*lo_reg = SC8531_REG_ADC_VBUS_L;
		return 0;
	case SC8531_ADC_VUSB:
		*hi_reg = SC8531_REG_ADC_VUSB_H;
		*lo_reg = SC8531_REG_ADC_VUSB_L;
		return 0;
	case SC8531_ADC_VOUT:
		*hi_reg = SC8531_REG_ADC_VOUT_H;
		*lo_reg = SC8531_REG_ADC_VOUT_L;
		return 0;
	case SC8531_ADC_VBAT:
		*hi_reg = SC8531_REG_ADC_VBAT_H;
		*lo_reg = SC8531_REG_ADC_VBAT_L;
		return 0;
	case SC8531_ADC_IBAT:
		*hi_reg = SC8531_REG_ADC_IBAT_H;
		*lo_reg = SC8531_REG_ADC_IBAT_L;
		return 0;
	case SC8531_ADC_TBAT:
		*hi_reg = SC8531_REG_ADC_TBAT_H;
		*lo_reg = SC8531_REG_ADC_TBAT_L;
		return 0;
	case SC8531_ADC_TDIE:
		*hi_reg = SC8531_REG_ADC_TDIE_H;
		*lo_reg = SC8531_REG_ADC_TDIE_L;
		return 0;
	default:
		return -EINVAL;
	}
}

static int sc8531_get_adc_data(struct sc8531_device *sc,
			       enum sc8531_adc_channel channel, u32 *result)
{
	u8 hi_reg, lo_reg;
	u8 val_h = 0, val_l = 0;
	u32 raw;
	int ret;

	ret = sc8531_get_adc_regs(channel, &hi_reg, &lo_reg);
	if (ret)
		return ret;

	ret = sc8531_read_reg_locked(sc, hi_reg, &val_h);
	if (ret)
		return ret;

	ret = sc8531_read_reg_locked(sc, lo_reg, &val_l);
	if (ret)
		return ret;

	raw = ((u32)val_h << 8) | val_l;
	if (sc->adc_scaled) {
		switch (channel) {
		case SC8531_ADC_IBUS:
			raw = (raw * 25) / 10;
			break;
		case SC8531_ADC_VBUS:
			raw = (raw * 375) / 100;
			break;
		case SC8531_ADC_VUSB:
			raw = raw * 5;
			break;
		case SC8531_ADC_VBAT:
			raw = (raw * 125) / 100;
			break;
		case SC8531_ADC_IBAT:
			raw = (raw * 3125) / 1000;
			break;
		case SC8531_ADC_TBAT:
			raw = (raw * 44) / 100;
			break;
		case SC8531_ADC_TDIE:
			raw = raw >> 1;
			break;
		default:
			break;
		}
	}

	*result = raw & 0xffff;
	return 0;
}

static int sc8531_enable_ovpgate(struct sc8531_device *sc, bool enable)
{
	u8 reg = 0;
	int retry;
	int ret;

	sc->ovpgate_enable = enable;
	if (!sc->acdrv_init_done)
		msleep(30);

	ret = sc8531_update_bits(sc, SC8531_REG_0D, SC8531_OVPGATE_EN_MASK,
				 enable ? SC8531_OVPGATE_EN_MASK : 0);
	mca_log_info("%s enable %d, ret %d\n", sc->log_tag, enable, ret);

	for (retry = 0; retry < SC8531_SET_OVPGATE_COUNT; retry++) {
		reg = 0;
		sc8531_read_reg_locked(sc, SC8531_REG_0D, &reg);
		if (((reg >> SC8531_OVPGATE_EN_SHIFT) & 1) ==
		    sc->ovpgate_enable) {
			mca_log_info("ovpgate enable success, value %d\n",
				     enable);
			return 0;
		}

		mca_log_info("%s count %d, ovpgate_en %d, penable %d\n",
			     sc->log_tag, retry,
			     (reg >> SC8531_OVPGATE_EN_SHIFT) & 1,
			     sc->ovpgate_enable);
		ret = sc8531_update_bits(sc, SC8531_REG_0D,
					 SC8531_OVPGATE_EN_MASK,
					 enable ? SC8531_OVPGATE_EN_MASK : 0);
		msleep(10);
	}

	return ret;
}

static int sc8531_set_operation_mode(struct sc8531_device *sc, int mode)
{
	u8 reg_val, vac_val;
	int wm, bat_ovp, bus_ocp, bus_ovp, bus_ovp_min, bus_ovp_max;
	int bus_ovp_step, vbus2out_ovp;
	int ret = 0;

	switch (mode) {
	case CP_MODE_FORWARD_4_1:
	case CP_MODE_FORWARD_2_1:
	case CP_MODE_REVERSE_1_2:
		reg_val = 0;
		break;
	case CP_MODE_FORWARD_1_1:
		reg_val = 1;
		break;
	default:
		mca_log_info("%s operation mode error%d\n", sc->log_tag, mode);
		return -1;
	}

	wm = reg_val & 1;
	sc->work_mode = wm;

	ret |= sc8531_update_bits(sc, SC8531_REG_00, 0x80, 0);
	ret |= sc8531_update_bits(sc, SC8531_REG_09, SC8531_REG09_BIT2_MASK, 0);
	ret |= sc8531_update_bits(sc, SC8531_REG_01, 0x80, 0x80);
	ret |= sc8531_update_bits(sc, SC8531_REG_04, 0x80, 0);
	ret |= sc8531_update_bits(sc, SC8531_REG_0D, SC8531_BUSUCP_DIS_MASK, 0);
	ret |= sc8531_update_bits(sc, SC8531_REG_08, 0x80, 0x80);

	bat_ovp = max(sc->bat_ovp, SC8531_BAT_OVP_MIN_MV);
	ret |= sc8531_update_bits(sc, SC8531_REG_00, 0x7f,
				  (bat_ovp - SC8531_BAT_OVP_MIN_MV) /
				  SC8531_BAT_OVP_STEP_MV);
	ret |= sc8531_update_bits(sc, SC8531_REG_01, 0x7f, 0x50);

	bus_ocp = max(sc->bus_ocp[wm], 0);
	ret |= sc8531_update_bits(sc, SC8531_REG_04, 0x7f,
				  bus_ocp / SC8531_BUS_OCP_STEP_MA);

	if (wm == 0) {
		bus_ovp_min = SC8531_BUS_OVP_2_1_MIN_MV;
		bus_ovp_max = SC8531_BUS_OVP_2_1_MAX_MV;
		bus_ovp_step = SC8531_BUS_OVP_2_1_STEP_MV;
	} else {
		bus_ovp_min = SC8531_BUS_OVP_1_1_MIN_MV;
		bus_ovp_max = SC8531_BUS_OVP_1_1_MAX_MV;
		bus_ovp_step = SC8531_BUS_OVP_1_1_STEP_MV;
	}
	bus_ovp = clamp(sc->bus_ovp[wm], bus_ovp_min, bus_ovp_max);
	ret |= sc8531_update_bits(sc, SC8531_REG_02, 0x07,
				  (bus_ovp - bus_ovp_min) / bus_ovp_step);

	switch (sc->usb_ovp[wm]) {
	case 11000:
		vac_val = 0x08;
		break;
	case 12000:
		vac_val = 0x10;
		break;
	case 14000:
		vac_val = 0x20;
		break;
	case 15000:
		vac_val = 0x28;
		break;
	default:
		vac_val = 0x00;
		break;
	}
	ret |= sc8531_update_bits(sc, SC8531_REG_02, 0x38, vac_val);

	vbus2out_ovp = max(sc->vbus2out_ovp, SC8531_VBUS2OUT_OVP_MIN_MV);
	ret |= sc8531_update_bits(sc, SC8531_REG_05, 0x07,
				  (vbus2out_ovp - SC8531_VBUS2OUT_OVP_MIN_MV) /
				  SC8531_VBUS2OUT_OVP_STEP_MV);

	mca_log_info("%s set operation mode %d reg %d work_mode %d\n",
		     sc->log_tag, mode, reg_val, wm);
	ret |= sc8531_update_bits(sc, SC8531_REG_09, SC8531_WORK_MODE_MASK,
				  reg_val);

	return ret;
}

static int sc8531_init_acdrv1_mode(struct sc8531_device *sc)
{
	u32 vusb = 0, vbus = 0;
	int ret;

	ret = sc8531_update_bits(sc, SC8531_REG_1D, SC8531_ADC_EN_MASK,
				 SC8531_ADC_EN_MASK);
	if (ret)
		return ret;

	ret = sc8531_get_adc_data(sc, SC8531_ADC_VUSB, &vusb);
	if (ret)
		return ret;

	ret = sc8531_get_adc_data(sc, SC8531_ADC_VBUS, &vbus);
	if (ret)
		return ret;

	if (vusb > 4000) {
		mca_log_err("%s not set manual vac1 %d, vbus %d, ret %d\n",
			    sc->log_tag, vusb, vbus, 0);
		sc->ovpgate_auto_pending = 1;
		return 0;
	}

	return -EAGAIN;
}

static int sc8531_init_device(struct sc8531_device *sc)
{
	int retry = SC8531_INIT_RETRY;
	int ret;

	sc8531_update_bits(sc, SC8531_REG_09, SC8531_REG09_RST_MASK, 0);

	do {
		ret = sc8531_update_bits(sc, SC8531_REG_0D,
					 SC8531_WDT_DIS_MASK,
					 SC8531_WDT_DIS_MASK);
		mca_log_err("sc8531_enable_wdt %d\n", 0);

		sc8531_update_bits(sc, SC8531_REG_1D, SC8531_ADC_RATE_MASK, 0);
		sc8531_update_bits(sc, SC8531_REG_1E, 0x00, 0);
		sc8531_update_bits(sc, SC8531_REG_1E, SC8531_ADC_DIS_BIT7, 0);
		sc8531_update_bits(sc, SC8531_REG_1E, SC8531_ADC_DIS_BIT6, 0);
		sc8531_update_bits(sc, SC8531_REG_1E, SC8531_ADC_DIS_BIT5, 0);
		sc8531_update_bits(sc, SC8531_REG_1E, SC8531_ADC_DIS_BIT4, 0);
		sc8531_update_bits(sc, SC8531_REG_1E, SC8531_ADC_DIS_BIT3, 0);
		sc8531_update_bits(sc, SC8531_REG_1E, SC8531_ADC_DIS_BIT2, 0);
		sc8531_update_bits(sc, SC8531_REG_1E, SC8531_ADC_DIS_BIT1, 0);

		if (sc->support_wls && sc->cp_role != SC8531_ROLE_SLAVE) {
			if (sc8531_init_acdrv1_mode(sc)) {
				ret |= sc8531_update_bits(sc, SC8531_REG_0D,
						SC8531_ACDRV_MANUAL_MASK,
						SC8531_ACDRV_MANUAL_MASK);
				ret |= sc8531_enable_ovpgate(sc, true);
			}
		} else {
			ret |= sc8531_update_bits(sc, SC8531_REG_0D,
						  SC8531_ACDRV_MANUAL_MASK,
						  SC8531_ACDRV_MANUAL_MASK);
			ret |= sc8531_enable_ovpgate(sc, true);
		}

		ret |= sc8531_update_bits(sc, SC8531_REG_09,
					  SC8531_REG09_BIT4_MASK, 0);
		ret |= sc8531_update_bits(sc, SC8531_REG_10, 0xc0, 0x80);
		ret |= sc8531_update_bits(sc, SC8531_REG_0A, 0xe0, 0xe0);
		ret |= sc8531_set_operation_mode(sc, CP_MODE_FORWARD_2_1);
		ret |= sc8531_update_bits(sc, SC8531_REG_1D,
					  SC8531_ADC_EN_MASK, 0);
		ret |= sc8531_update_bits(sc, SC8531_REG_1C,
					  SC8531_REG1C_INIT_BIT,
					  SC8531_REG1C_INIT_BIT);

		if (ret >= 0) {
			mca_log_err("%s success to init CP device\n",
				    sc->log_tag);
			break;
		}
	} while (--retry);

	return ret;
}

static void sc8531_dump_important_regs(struct sc8531_device *sc)
{
	char buf[SC8531_DUMP_BUF_LEN];
	u8 vals[ARRAY_SIZE(sc8531_reg_list)] = { 0 };
	int i, len = 0;

	memset(buf, 0, sizeof(buf));
	for (i = 0; i < ARRAY_SIZE(sc8531_reg_list); i++) {
		sc8531_read_reg_locked(sc, sc8531_reg_list[i], &vals[i]);
		len += scnprintf(buf + len, sizeof(buf) - len,
				 "[0x%02X]=0x%02X,", sc8531_reg_list[i],
				 vals[i]);
		if (i == ARRAY_SIZE(sc8531_reg_list) - 1 ||
		    ((i + 1) & 7) == 0) {
			mca_log_info("%s %s\n", sc->log_tag, buf);
			len = 0;
			memset(buf, 0, sizeof(buf));
		}
	}
}

static void sc8531_irq_handler(struct work_struct *work)
{
	struct sc8531_device *sc = container_of(to_delayed_work(work),
						struct sc8531_device, irq_work);
	u8 stat = 0;
	int ret;

	if (!sc->i2c_disabled &&
	    !sc8531_read_reg_locked(sc, SC8531_REG_11, &stat)) {
		if (stat & SC8531_VBUS_OVP_STAT_MASK) {
			mca_event_block_notify(MCA_EVENT_TYPE_CP_INFO,
					       MCA_EVENT_CP_VBUS_OVP, NULL);
			if (sc->ovpgate_auto_pending) {
				ret = sc8531_update_bits(sc, SC8531_REG_0D,
						SC8531_ACDRV_MANUAL_MASK,
						SC8531_ACDRV_MANUAL_MASK);
				sc->ovpgate_auto_pending = 0;
				ret |= sc8531_enable_ovpgate(sc, true);
				mca_log_err("switch ovpgate to manual, ret %d\n",
					    ret);
			}
		}
	}

	mca_log_err("%s hanler %s\n", sc->log_tag, __func__);
	sc8531_dump_important_regs(sc);
}

static irqreturn_t sc8531_int_isr(int irq, void *dev_id)
{
	struct sc8531_device *sc = dev_id;

	mca_log_info("%s %s\n", sc->log_tag, __func__);
	queue_delayed_work(system_wq, &sc->irq_work, 0);
	return IRQ_HANDLED;
}

static int sc8531_enable_vbus2out_ovp(struct sc8531_device *sc, bool en)
{
	int ret;

	ret = sc8531_update_bits(sc, SC8531_REG_1C, SC8531_VBUS2OUT_OVP_MASK,
				 en ? SC8531_VBUS2OUT_OVP_MASK : 0);
	mca_log_err("sc8531 vbus2out ovp flag %s\n",
		    en ? "disable" : "enable");
	return ret;
}

static int sc8531_enable_vbus2out_uvp(struct sc8531_device *sc, bool en)
{
	int ret;

	ret = sc8531_update_bits(sc, SC8531_REG_1C, SC8531_VBUS2OUT_UVP_MASK,
				 en ? SC8531_VBUS2OUT_UVP_MASK : 0);
	mca_log_err("sc8531 vbus2out uvp flag %s\n",
		    en ? "disable" : "enable");
	return ret;
}

static int ops_cp_enable_charge(bool en, void *data)
{
	struct sc8531_device *sc = data;
	int ret;

	mca_log_err("sc8531 charger %s\n", en ? "enable" : "disable");
	ret = sc8531_update_bits(sc, SC8531_REG_0C, SC8531_CHG_EN_MASK,
				 en ? SC8531_CHG_EN_MASK : 0);
	if (ret)
		mca_log_err("%s failed enable cp charge\n", sc->log_tag);
	return ret;
}

static int ops_cp_get_charge_enable(bool *en, void *data)
{
	struct sc8531_device *sc = data;
	u8 val = 0;
	int ret;

	ret = sc8531_read_reg_locked(sc, SC8531_REG_0C, &val);
	mca_log_info(">>>reg [0x0F] = 0x%02x\n", val);
	if (ret) {
		mca_log_err("%s failed get enable cp charge status ret =%d\n",
			    sc->log_tag, ret);
		return ret;
	}
	*en = !!(val & SC8531_CHG_EN_MASK);
	return 0;
}

static int ops_cp_get_present(bool *present, void *data)
{
	struct sc8531_device *sc = data;

	*present = sc->present;
	return 0;
}

static int ops_cp_get_vbatt(u32 *val, void *data)
{
	return sc8531_get_adc_data(data, SC8531_ADC_VBAT, val);
}

static int ops_cp_get_ibatt(u32 *val, void *data)
{
	return sc8531_get_adc_data(data, SC8531_ADC_IBAT, val);
}

static int ops_cp_get_battery_temmperature(u32 *val, void *data)
{
	return sc8531_get_adc_data(data, SC8531_ADC_TBAT, val);
}

static int ops_cp_get_vbus(u32 *val, void *data)
{
	return sc8531_get_adc_data(data, SC8531_ADC_VBUS, val);
}

static int ops_cp_get_ibus(u32 *val, void *data)
{
	return sc8531_get_adc_data(data, SC8531_ADC_IBUS, val);
}

static int ops_cp_get_vusb(u32 *val, void *data)
{
	return sc8531_get_adc_data(data, SC8531_ADC_VUSB, val);
}

static int ops_cp_get_tdie(int *val, void *data)
{
	return sc8531_get_adc_data(data, SC8531_ADC_TDIE, (u32 *)val);
}

static int ops_cp_enable_ovpgate(bool en, void *data)
{
	struct sc8531_device *sc = data;
	int ret;

	sc8531_update_bits(sc, SC8531_REG_0D, SC8531_ACDRV_MANUAL_MASK,
			   SC8531_ACDRV_MANUAL_MASK);
	ret = sc8531_enable_ovpgate(sc, en);
	if (ret)
		mca_log_info("%s failed enable cp acdrv manual\n", sc->log_tag);
	return ret;
}

static int ops_cp_enable_ovpgate_with_check(int type, bool en, void *data)
{
	struct sc8531_device *sc = data;
	static u32 ovp_type;
	static bool ovp_enable_flag = true;
	u32 bit = 1u << (type & 0x1f);
	int ret;

	if (en) {
		ovp_type &= ~bit;
		if (ovp_type != 0 || ovp_enable_flag)
			return 0;
	} else {
		ovp_type |= bit;
		if (!ovp_enable_flag)
			return 0;
	}

	ovp_enable_flag = en;
	ret = sc8531_update_bits(sc, SC8531_REG_0D, SC8531_ACDRV_MANUAL_MASK,
				 SC8531_ACDRV_MANUAL_MASK);
	ret |= sc8531_enable_ovpgate(sc, en);
	if (ret)
		mca_log_info("%s failed enable cp ovpgate with check\n",
			     sc->log_tag);
	return ret;
}

static int sc8531_get_ovpgate_status(struct sc8531_device *sc, bool *en)
{
	u8 val = 0;
	int ret;

	ret = sc8531_read_reg_locked(sc, SC8531_REG_0D, &val);
	mca_log_info("%s ovpgate_status SC8531_REG_0D=0x%x\n", sc->log_tag,
		     val);
	if (ret) {
		mca_log_info("%s get ovpgate status fail\n", sc->log_tag);
		return ret;
	}
	*en = !!(val & SC8531_OVPGATE_EN_MASK);
	return 0;
}

static int ops_cp_get_ovpgate_status(bool *en, void *data)
{
	struct sc8531_device *sc = data;
	int ret;

	ret = sc8531_get_ovpgate_status(sc, en);
	if (ret)
		mca_log_info("%s failed enable cp acdrv manual\n", sc->log_tag);
	return ret;
}

static int ops_cp_set_mode(int mode, void *data)
{
	struct sc8531_device *sc = data;
	int ret = sc8531_set_operation_mode(sc, mode);

	if (ret)
		mca_log_err("%s failed set cp charge mode\n", sc->log_tag);
	return ret;
}

static int ops_cp_get_mode(int *mode, void *data)
{
	struct sc8531_device *sc = data;
	u8 val = 0;
	int ret;

	ret = sc8531_read_reg_locked(sc, SC8531_REG_0F, &val);
	if (ret) {
		*mode = 0;
		mca_log_err("%s failed to get div_mode\n", sc->log_tag);
		return ret;
	}
	*mode = !!(val & SC8531_CP_MODE_MASK);
	return 0;
}

static int ops_cp_device_init(int val, void *data)
{
	struct sc8531_device *sc = data;
	int ret = sc8531_init_device(sc);

	if (ret)
		mca_log_err("%s failed init cp init device\n", sc->log_tag);
	return ret;
}

static int ops_cp_enable_adc(bool en, void *data)
{
	return sc8531_update_bits(data, SC8531_REG_1D, SC8531_ADC_EN_MASK,
				  en ? SC8531_ADC_EN_MASK : 0);
}

static int ops_cp_get_bypass_support(bool *support, void *data)
{
	*support = true;
	mca_log_info("%s %d\n", __func__, 1);
	return 0;
}

static int ops_cp_dump_register(void *data)
{
	sc8531_dump_important_regs(data);
	return 0;
}

static int ops_cp_get_chip_vendor(int *vendor, void *data)
{
	struct sc8531_device *sc = data;

	*vendor = sc->chip_vendor;
	mca_log_info("%s %d\n", sc->log_tag, *vendor);
	return 0;
}

static int ops_cp_get_probe_status(void *data)
{
	struct sc8531_device *sc = data;

	return sc->probe_done == 0;
}

static int ops_enable_acdrv_manual(bool en, void *data)
{
	struct sc8531_device *sc = data;
	int ret;

	ret = sc8531_update_bits(sc, SC8531_REG_0D, SC8531_ACDRV_MANUAL_MASK,
				 en ? SC8531_ACDRV_MANUAL_MASK : 0);
	if (ret)
		mca_log_info("%s failed enable cp acdrv manual\n", sc->log_tag);
	return ret;
}

static int ops_cp_get_int_stat(int type, bool *result, void *data)
{
	struct sc8531_device *sc = data;
	u8 val = 0;
	int ret;

	ret = sc8531_read_reg_locked(sc, SC8531_REG_11, &val);
	switch (type) {
	case 5:
		*result = (val >> SC8531_VBUS_OVP_STAT_BIT) & 1;
		break;
	case 3:
		*result = (val >> SC8531_VBUS_PRESENT_STAT_BIT) & 1;
		break;
	default:
		*result = false;
		break;
	}
	if (ret)
		mca_log_info("failed get int stat %d\n", type);
	return ret;
}

static int ops_cp_get_errorhl_stat(int *stat, void *data)
{
	*stat = 0;
	return 0;
}

static int ops_cp_enable_busucp(bool en, void *data)
{
	struct sc8531_device *sc = data;
	int ret;

	ret = sc8531_update_bits(sc, SC8531_REG_0D, SC8531_BUSUCP_DIS_MASK,
				 en ? 0 : SC8531_BUSUCP_DIS_MASK);
	if (ret)
		mca_log_err("%s failed to [%d] busucp ret=%d\n", sc->log_tag,
			    en, ret);
	return ret;
}

static int ops_cp_set_revchg(bool en, void *data)
{
	struct sc8531_device *sc = data;
	bool ovpgate_en = false;
	u8 reg0f = 0, reg0c = 0;
	int cp_mode, chg_en, retry;

	for (retry = 0; retry < SC8531_SET_OVPGATE_COUNT; retry++) {
		if (en) {
			sc8531_update_bits(sc, SC8531_REG_0D,
					   SC8531_ACDRV_MANUAL_MASK,
					   SC8531_ACDRV_MANUAL_MASK);
			sc8531_update_bits(sc, SC8531_REG_0D,
					   SC8531_REVCHG_EN_MASK,
					   SC8531_REVCHG_EN_MASK);
			sc8531_enable_ovpgate(sc, true);

			ovpgate_en = false;
			sc8531_get_ovpgate_status(sc, &ovpgate_en);
			mca_log_info("ovpgate_enable status: %d", ovpgate_en);
			if (ovpgate_en)
				return 0;
		} else {
			mca_log_err("sc8531 charger %s\n", "disable");
			sc8531_update_bits(sc, SC8531_REG_0C,
					   SC8531_CHG_EN_MASK, 0);
			sc8531_set_operation_mode(sc, CP_MODE_FORWARD_2_1);
			sc8531_update_bits(sc, SC8531_REG_0D,
					   SC8531_REVCHG_EN_MASK, 0);
			sc8531_get_ovpgate_status(sc, &ovpgate_en);

			reg0f = 0;
			sc8531_read_reg_locked(sc, SC8531_REG_0F, &reg0f);
			cp_mode = !!(reg0f & SC8531_CP_MODE_MASK);

			reg0c = 0;
			sc8531_read_reg_locked(sc, SC8531_REG_0C, &reg0c);
			mca_log_info(">>>reg [0x0F] = 0x%02x\n", reg0c);
			chg_en = !!(reg0c & SC8531_CHG_EN_MASK);

			mca_log_info("cp mode: %d, charging_enable: %d",
				     cp_mode, chg_en);
			if (!cp_mode && !chg_en)
				return 0;
		}

		mca_log_info("%s failed set revchg, retry: %d\n", sc->log_tag,
			     retry);
		mdelay(20);
	}

	return -1;
}

static int ops_cp_set_manual_revchg_mode(bool en, void *data)
{
	struct sc8531_device *sc = data;
	int ret;

	ret  = sc8531_update_bits(sc, SC8531_REG_0D, SC8531_BUSUCP_DIS_MASK,
				  en ? SC8531_BUSUCP_DIS_MASK : 0);
	ret |= sc8531_update_bits(sc, SC8531_REG_0A, 0xe0, en ? 0 : 0xe0);
	ret |= sc8531_update_bits(sc, SC8531_REG_06, 0x80, en ? 0x80 : 0);
	if (ret)
		mca_log_err("%s set revchg fail %d, ret %d\n", sc->log_tag, en,
			    ret);

	if (sc->quick_revchg_ws) {
		if (en) {
			if (!sc->quick_revchg_ws->active) {
				mca_log_info("awake quick revchg lock \n");
				__pm_stay_awake(sc->quick_revchg_ws);
			} else {
				mca_log_info("quick revchg Locked, ignore...\n");
			}
		} else {
			if (sc->quick_revchg_ws->active) {
				mca_log_info("Release quick revchg lock \n");
				__pm_relax(sc->quick_revchg_ws);
			} else {
				mca_log_info("quick revchg released, ignore...\n");
			}
		}
	}

	return ret;
}

static struct platform_class_cp_ops sc8531_chg_ops = {
	.cp_set_enable = ops_cp_enable_charge,
	.cp_get_enabled = ops_cp_get_charge_enable,
	.cp_get_present = ops_cp_get_present,
	.cp_get_battery_voltage = ops_cp_get_vbatt,
	.cp_get_battery_current = ops_cp_get_ibatt,
	.cp_get_battery_temperature = ops_cp_get_battery_temmperature,
	.cp_get_bus_voltage = ops_cp_get_vbus,
	.cp_get_bus_current = ops_cp_get_ibus,
	.cp_enable_ovpgate = ops_cp_enable_ovpgate,
	.cp_enable_ovpgate_with_check = ops_cp_enable_ovpgate_with_check,
	.cp_get_ovpgate_status = ops_cp_get_ovpgate_status,
	.cp_get_usb_voltage = ops_cp_get_vusb,
	.cp_set_mode = ops_cp_set_mode,
	.cp_get_mode = ops_cp_get_mode,
	.cp_device_init = ops_cp_device_init,
	.cp_enable_adc = ops_cp_enable_adc,
	.cp_get_bypass_support = ops_cp_get_bypass_support,
	.cp_dump_register = ops_cp_dump_register,
	.cp_get_chip_vendor = ops_cp_get_chip_vendor,
	.cp_enable_acdrv_manual = ops_enable_acdrv_manual,
	.cp_get_int_stat = ops_cp_get_int_stat,
	.cp_get_errorhl_stat = ops_cp_get_errorhl_stat,
	.cp_enable_busucp = ops_cp_enable_busucp,
	.cp_get_tdie = ops_cp_get_tdie,
	.cp_set_revchg = ops_cp_set_revchg,
	.cp_get_probe_ok = ops_cp_get_probe_status,
	.cp_set_manual_revchg_mode = ops_cp_set_manual_revchg_mode,
};

#ifdef CONFIG_DEBUG_FS
enum cp_attr_list {
	CP_DEBUG_PROP_ADDRESS,
	CP_DEBUG_PROP_COUNT,
	CP_DEBUG_PROP_DATA,
};

static struct reg_context {
	int address;
	int count;
	int data;
} reg_info;

static ssize_t cp_debugfs_show(void *priv_data, char *buf)
{
	struct mca_debugfs_attr_data *attr_data = priv_data;
	struct mca_debugfs_attr_info *attr_info;
	struct sc8531_device *sc;
	ssize_t count = 0;
	u8 val = 0;
	int i;

	if (!attr_data || !attr_data->private || !attr_data->attr_info) {
		mca_log_err("null pointer show\n");
		return count;
	}

	attr_info = attr_data->attr_info;
	sc = attr_data->private;

	switch (attr_info->debugfs_attr_name) {
	case CP_DEBUG_PROP_ADDRESS:
		count = scnprintf(buf, PAGE_SIZE, "%02x\n", reg_info.address);
		break;
	case CP_DEBUG_PROP_COUNT:
		count = scnprintf(buf, PAGE_SIZE, "%x\n", reg_info.count);
		break;
	case CP_DEBUG_PROP_DATA:
		for (i = 0; i < reg_info.count; i++) {
			sc8531_read_reg_locked(sc, reg_info.address + i, &val);
			count += scnprintf(buf + count, PAGE_SIZE - count,
					   "%02x: %02x\n", reg_info.address + i,
					   val);
		}
		break;
	default:
		break;
	}
	return count;
}

static ssize_t cp_debugfs_store(void *priv_data, const char *buf, size_t count)
{
	struct mca_debugfs_attr_data *attr_data = priv_data;
	struct mca_debugfs_attr_info *attr_info;
	struct sc8531_device *sc;
	int val = 0;

	if (!attr_data || !attr_data->private || !attr_data->attr_info) {
		mca_log_err("null pointer store\n");
		return count;
	}

	attr_info = attr_data->attr_info;
	sc = attr_data->private;

	if (kstrtoint(buf, 16, &val))
		return -EINVAL;

	switch (attr_info->debugfs_attr_name) {
	case CP_DEBUG_PROP_ADDRESS:
		reg_info.address = val;
		break;
	case CP_DEBUG_PROP_COUNT:
		if (val > SC8531_MAX_REG)
			reg_info.count = SC8531_MAX_REG;
		else if (reg_info.count < 1)
			reg_info.count = 1;
		else
			reg_info.count = val;
		break;
	case CP_DEBUG_PROP_DATA:
		if (!sc->i2c_disabled) {
			mutex_lock(&sc->i2c_rw_lock);
			__sc8531_write_byte(sc, reg_info.address, val);
			mutex_unlock(&sc->i2c_rw_lock);
		}
		break;
	default:
		break;
	}
	return count;
}

static struct mca_debugfs_attr_info cp_debugfs_field_tbl[] = {
	mca_debugfs_attr(cp_debugfs, 0664, CP_DEBUG_PROP_ADDRESS, address),
	mca_debugfs_attr(cp_debugfs, 0664, CP_DEBUG_PROP_COUNT, count),
	mca_debugfs_attr(cp_debugfs, 0600, CP_DEBUG_PROP_DATA, data),
};
#define CP_DEBUGFS_ATTRS_SIZE ARRAY_SIZE(cp_debugfs_field_tbl)
#endif /* CONFIG_DEBUG_FS */

static int sc8531_parse_dt(struct sc8531_device *sc)
{
	struct device_node *node = sc->dev->of_node;

	if (!node) {
		mca_log_err("device tree info missing\n");
		return -ENODEV;
	}

	mca_parse_dts_u32(node, "ic_role", &sc->cp_role, 0);
	scnprintf(sc->log_tag, sizeof(sc->log_tag), "[%d]",
		  sc->cp_role == SC8531_ROLE_SLAVE ? 1 : 0);

	sc->irq_gpio = of_get_named_gpio(node, "cp-int", 0);
	if (sc->irq_gpio < 0) {
		mca_log_err(" %s failed to parse irq_gpio\n", sc->log_tag);
		return -1;
	}

	mca_parse_dts_u32(node, "bat-ovp-threshold", &sc->bat_ovp, 4500);
	mca_parse_dts_u32_array(node, "bus-ovp-threshold", sc->bus_ovp, 2);
	mca_log_info("%s bus_ovp [%d,%d,%d]\n", sc->log_tag, sc->bus_ovp[0],
		     sc->bus_ovp[1], 0);
	mca_parse_dts_u32_array(node, "bus-ocp-threshold", sc->bus_ocp, 2);
	mca_log_info("%s bus_ocp [%d,%d,%d]\n", sc->log_tag, sc->bus_ocp[0],
		     sc->bus_ocp[1], 0);
	mca_parse_dts_u32_array(node, "usb-ovp-threshold", sc->usb_ovp, 2);
	mca_log_info("%s bus_ocp [%d,%d,%d]\n", sc->log_tag, sc->usb_ovp[0],
		     sc->usb_ovp[1], 0);
	mca_parse_dts_u32(node, "vbus2out-ovp-threshold", &sc->vbus2out_ovp,
			  500);
	mca_log_info("%s vbus2out_ovp [%d]\n", sc->log_tag, sc->vbus2out_ovp);

	sc->support_wls = of_find_property(node, "support-wls", NULL);
	mca_log_info("%s support-wls %d\n", sc->log_tag, sc->support_wls);

	return 0;
}

static int sc8531_detect_device(struct sc8531_device *sc)
{
	u8 val = 0;
	int ret;

	ret = sc8531_read_reg_locked(sc, SC8531_REG_DEVICE_ID, &val);
	if (ret)
		val = 0;
	val &= SC8531_DEVICE_ID_MASK;
	mca_log_err("%s sucess read device id = %x\n", sc->log_tag, val);
	if (val != SC8531_DEVICE_ID_VAL) {
		mca_log_info("%s device_id is invalid\n", sc->log_tag);
		return -ENODEV;
	}
	return 0;
}

static int sc8531_register_irq(struct sc8531_device *sc)
{
	const char *name = dev_name(sc->dev);
	int ret;

	ret = devm_gpio_request(sc->dev, sc->irq_gpio, name);
	if (ret < 0) {
		mca_log_info(" %s failed to master request gpio\n",
			     sc->log_tag);
		return ret;
	}

	sc->irq = gpiod_to_irq(gpio_to_desc(sc->irq_gpio));
	if (sc->irq < 0) {
		mca_log_info("%s failed to master get gpio_irq\n", sc->log_tag);
		return sc->irq;
	}

	ret = request_threaded_irq(sc->irq, sc8531_int_isr, NULL,
				   IRQF_TRIGGER_FALLING | IRQF_ONESHOT,
				   name, sc);
	if (ret < 0) {
		mca_log_info("%s failed to master request irq\n", sc->log_tag);
		return ret;
	}

	irq_set_irq_wake(sc->irq, 1);
	return 0;
}

static void sc8531_register_platform(struct sc8531_device *sc)
{
	sc8531_update_bits(sc, SC8531_REG_09, SC8531_REG09_RST_MASK, 0);
	platform_class_cp_register_ops(sc->cp_role, &sc8531_chg_ops, sc);
}

static int sc8531_probe(struct i2c_client *client)
{
	struct sc8531_device *sc;
	int data = 0;
	int ret;

	sc = devm_kzalloc(&client->dev, sizeof(*sc), GFP_KERNEL);
	if (!sc)
		return -ENOMEM;

	sc->dev = &client->dev;
	sc->client = client;
	i2c_set_clientdata(client, sc);
	mutex_init(&sc->i2c_rw_lock);
	mutex_init(&sc->data_lock);
	mutex_init(&sc->irq_complete);
	sc->irq_waiting = false;
	sc->resume_completed = true;
	sc->adc_scaled = true;
	sc->ovpgate_enable = true;

	ret = sc8531_parse_dt(sc);
	if (ret) {
		mca_log_err(" %s failed to parse DTS\n", sc->log_tag);
		return -1;
	}

	ret = sc8531_detect_device(sc);
	if (ret) {
		if (sc->cp_role == SC8531_ROLE_MASTER)
			mca_log_err("role = %d, chip_vendor = %d\n",
				    sc->cp_role, sc->chip_vendor);
		return -ENODEV;
	}

	sc->chip_vendor = 0;
	sc->acdrv_init_done = 1;
	INIT_DELAYED_WORK(&sc->irq_work, sc8531_irq_handler);

	ret = sc8531_init_device(sc);
	if (ret) {
		mca_log_err("Failed to init device\n");
		if (ret != -EPROBE_DEFER)
			mca_charge_mievent_report(CHARGE_DFX_CP_ABSENT, &data,
						  2);
		return ret;
	}

	ret = sc8531_register_irq(sc);
	if (ret) {
		mca_log_err("%s failed to int irq\n", sc->log_tag);
		return -1;
	}

	sc8531_register_platform(sc);

	sc->quick_revchg_ws =
		wakeup_source_register(sc->dev, "quick_revchg_wakelock");
	if (!sc->quick_revchg_ws)
		mca_log_err("Failed to register quick_revchg wake lock\n");

#ifdef CONFIG_DEBUG_FS
	reg_info.address = 0;
	reg_info.count = 1;
	mca_debugfs_create_group(sc->cp_role == SC8531_ROLE_SLAVE ?
				 "SC85xx_01" : "SC85xx_00",
				 cp_debugfs_field_tbl, CP_DEBUGFS_ATTRS_SIZE,
				 sc);
#endif

	sc->present = true;
	sc->probe_done = 1;
	sc8531_enable_vbus2out_ovp(sc, true);
	sc8531_enable_vbus2out_uvp(sc, true);
	mca_log_err("%s probe success, role = %d\n", sc->log_tag, sc->cp_role);
	return 0;
}

static void sc8531_remove(struct i2c_client *client)
{
	struct sc8531_device *sc = i2c_get_clientdata(client);

	sc8531_update_bits(sc, SC8531_REG_1D, SC8531_ADC_EN_MASK, 0);
	sc->charging_active = 0;
}

static void sc8531_shutdown(struct i2c_client *client)
{
	struct sc8531_device *sc = i2c_get_clientdata(client);

	sc8531_update_bits(sc, SC8531_REG_1D, SC8531_ADC_EN_MASK, 0);
	if (sc->support_wls) {
		sc8531_update_bits(sc, SC8531_REG_0A, 0x03, 0x02);
		sc8531_update_bits(sc, SC8531_REG_0D, SC8531_WDT_DIS_MASK, 0);
		mca_log_err("sc8531_enable_wdt %d\n", 1);
	}
	mca_log_err("sc8531_shutdown!");
	sc->charging_active = 0;
}

static int sc8531_suspend(struct device *dev)
{
	struct sc8531_device *sc = dev_get_drvdata(dev);

	mutex_lock(&sc->irq_complete);
	sc->resume_completed = false;
	mutex_unlock(&sc->irq_complete);

	sc8531_update_bits(sc, SC8531_REG_1D, SC8531_ADC_EN_MASK, 0);
	sc->charging_active = 0;
	sc->acdrv_init_done = 0;
	mca_log_err("Suspend successfully!");
	return 0;
}

static int sc8531_resume(struct device *dev)
{
	struct sc8531_device *sc = dev_get_drvdata(dev);

	if (!sc) {
		mca_log_err("SC get_i2c_client fail!");
		return -1;
	}

	mutex_lock(&sc->irq_complete);
	sc->resume_completed = true;
	mutex_unlock(&sc->irq_complete);

	sc->acdrv_init_done = 1;
	mca_log_err("Resume successfully!");
	return 0;
}

static int sc8531_suspend_noirq(struct device *dev)
{
	struct sc8531_device *sc = dev_get_drvdata(dev);

	if (sc->irq_waiting) {
		pr_err_ratelimited(
			"[SC8531] %s: Aborting suspend, an interrupt was detected while suspending\n",
			__func__);
		return -EBUSY;
	}

	return 0;
}

static const struct dev_pm_ops sc8531_pm_ops = {
	.suspend = sc8531_suspend,
	.resume = sc8531_resume,
	.suspend_noirq = sc8531_suspend_noirq,
};

static const struct of_device_id sc8531_of_match[] = {
	{ .compatible = "sc8531" },
	{ .compatible = "sc8531_master" },
	{ .compatible = "sc8531_slave" },
	{},
};
MODULE_DEVICE_TABLE(of, sc8531_of_match);

static const struct i2c_device_id sc8531_i2c_id[] = {
	{ "sc8531", 0 },
	{},
};

static struct i2c_driver sc8531_driver = {
	.driver = {
		.name = "sc8531_charger_pump",
		.of_match_table = sc8531_of_match,
		.pm = &sc8531_pm_ops,
	},
	.probe = sc8531_probe,
	.remove = sc8531_remove,
	.shutdown = sc8531_shutdown,
	.id_table = sc8531_i2c_id,
};
module_i2c_driver(sc8531_driver);

MODULE_DESCRIPTION("SC sc8531 Charge Pump Driver");
MODULE_LICENSE("GPL v2");
