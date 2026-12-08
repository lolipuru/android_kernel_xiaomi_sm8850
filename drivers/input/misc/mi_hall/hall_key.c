// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/irq.h>
#include <linux/platform_device.h>
#include <linux/input.h>
#include <linux/gpio/consumer.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/cdev.h>
#include <linux/delay.h>
#include <linux/timer.h>
#include <linux/timex.h>
#include <linux/rtc.h>
#include <linux/property.h>
#include <linux/uaccess.h>

enum {
	HALL_LOG_INFO_LEVEL = 0,
	HALL_LOG_ERROR_LEVEL = 1,
};

#define HALL_LOG(level, format, args...)                                                        \
	do {                                                                                    \
		struct timespec64 ts;                                                           \
		unsigned long local_time;                                                       \
		struct rtc_time tm;                                                             \
		ktime_get_real_ts64(&ts);                                                       \
		local_time = (u32)(ts.tv_sec - (sys_tz.tz_minuteswest * 60));                   \
		rtc_time64_to_tm(local_time, &tm);                                              \
		switch (level) {                                                                \
		case HALL_LOG_INFO_LEVEL:                                                       \
			pr_info("[%02d:%02d:%02d.%03zu] [xiaomi-hall]: " format,                \
				tm.tm_hour, tm.tm_min, tm.tm_sec,                               \
				ts.tv_nsec / 1000000, ##args);                                  \
			break;                                                                  \
		case HALL_LOG_ERROR_LEVEL:                                                      \
			pr_err("[%02d:%02d:%02d.%03zu] [xiaomi-hall]: " format,                 \
			       tm.tm_hour, tm.tm_min, tm.tm_sec,                                \
			       ts.tv_nsec / 1000000, ##args);                                   \
			break;                                                                  \
		}                                                                               \
	} while (0)

#define XIAOMI_HALL_NAME "xiaomi-hall"

struct xiaomi_hall_data {
	const char *desc;
	struct gpio_desc *gpio;
	bool is_gpio_active_low;
	int open_irq;
	int close_irq;
	int gpio_irq;
	unsigned int code; /* linux,code */
	unsigned int type; /* linux,input-type */
	struct input_dev *input;
};

struct xiaomi_hall_drv_data {
	struct device *dev;
	int hall_algo_disable;
	int hall_count;
	struct xiaomi_hall_data *data;
	struct input_dev *input;
};

struct xiaomi_hall_cdev {
	struct cdev chrdev;
	struct device *dev;
	struct class *class;
	dev_t devid;
};

static struct xiaomi_hall_cdev xiaomi_hall_dev;

static int xiaomi_hall_fops_open(struct inode *inode, struct file *file)
{
	file->private_data = (void *)(&xiaomi_hall_dev);
	HALL_LOG(HALL_LOG_INFO_LEVEL, "xiaomi_hall_fops_open.\n");
	return 0;
}

static int xiaomi_hall_fops_release(struct inode *inode, struct file *file)
{
	file->private_data = NULL;
	HALL_LOG(HALL_LOG_INFO_LEVEL, "xiaomi_hall_fops_release.\n");
	return 0;
}

static ssize_t xiaomi_hall_fops_read(struct file *file, char __user *buf,
				     size_t count, loff_t *pos)
{
	int i;
	int len = -ENODEV;
	int gpio_value;
	struct input_event event = { 0 };
	struct xiaomi_hall_cdev *cdev = file->private_data;
	struct xiaomi_hall_drv_data *drvdata = dev_get_drvdata(cdev->dev);

	for (i = 0; i < drvdata->hall_count; ++i) {
		if (!strcmp("lid_hall", drvdata->data[i].desc)) {
			if (!drvdata->data[i].gpio) {
				HALL_LOG(HALL_LOG_ERROR_LEVEL,
					 "xiaomi_hall_fops_read, gpio desc is NULL\n");
				return -ENODEV;
			}
			gpio_value = gpiod_get_value(drvdata->data[i].gpio);
			event.type = drvdata->data[i].type;
			event.code = drvdata->data[i].code;
			event.value = gpio_value;
			HALL_LOG(HALL_LOG_INFO_LEVEL,
				 "xiaomi_hall_fops_read, type=%d, code=%d, value=%d\n",
				 event.type, event.code, event.value);
			if (count < sizeof(event)) {
				HALL_LOG(HALL_LOG_ERROR_LEVEL,
					 "xiaomi_hall_fops_read, buf size < sizeof(input event)\n");
				return -EINVAL;
			}
			if (copy_to_user(buf, &event, sizeof(event))) {
				HALL_LOG(HALL_LOG_ERROR_LEVEL,
					 "xiaomi_hall_fops_read, copy_to_user fail.\n");
				return -EFAULT;
			}
			len = sizeof(event);
			break;
		}
	}

	if (len < 0)
		HALL_LOG(HALL_LOG_INFO_LEVEL, "xiaomi_hall_fops_read, not find lid hall gpio\n");

	return len;
}

static ssize_t xiaomi_hall_fops_write(struct file *file,
				      const char __user *buf, size_t count, loff_t *pos)
{
	return -ENOSYS;
}

static const struct file_operations xiaomi_hall_fops = {
	.owner = THIS_MODULE,
	.open = xiaomi_hall_fops_open,
	.read = xiaomi_hall_fops_read,
	.write = xiaomi_hall_fops_write,
	.release = xiaomi_hall_fops_release,
};

static irqreturn_t xiaomi_hall_irq_handler(int irq, void *dev_id)
{
	int val;
	struct xiaomi_hall_data *data = dev_id;

	if (irq == data->open_irq)
		val = !data->is_gpio_active_low;
	else if (irq == data->close_irq)
		val = !!data->is_gpio_active_low;
	else
		return IRQ_NONE;

	HALL_LOG(HALL_LOG_INFO_LEVEL,
		 "xiaomi_hall_irq_handler, %s irq=%d input type=%u, code=%u, val=%d\n",
		 data->desc, irq, data->type, data->code, val);
	input_event(data->input, data->type, data->code, val);
	input_sync(data->input);

	return IRQ_HANDLED;
}

static irqreturn_t lid_hall_gpio_irq_handler(int irq, void *dev_id)
{
	int gpio_value;
	struct xiaomi_hall_data *data = dev_id;

	gpio_value = gpiod_get_value(data->gpio);
	input_event(data->input, data->type, data->code, gpio_value);
	HALL_LOG(HALL_LOG_INFO_LEVEL,
		 "lid_hall_gpio_irq_handler, input type=%u, code=%u, val=%d\n",
		 data->type, data->code, gpio_value);
	input_sync(data->input);

	return IRQ_HANDLED;
}

static ssize_t disable_algo_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct xiaomi_hall_drv_data *drvdata = dev_get_drvdata(dev);

	return sysfs_emit(buf, drvdata->hall_algo_disable ?
			  "hall algo is disable.\n" : "hall algo is enable.\n");
}

static ssize_t disable_algo_store(struct device *dev, struct device_attribute *attr,
				  const char *buf, size_t count)
{
	int err = 0;
	int found = 0;
	int val;
	int i;
	struct xiaomi_hall_drv_data *drvdata = dev_get_drvdata(dev);

	err = kstrtoint(buf, 16, &val);
	if (err) {
		HALL_LOG(HALL_LOG_ERROR_LEVEL, "disable_algo_store, kstrtoint fail, err=%d.\n", err);
		return err;
	}

	for (i = 0; i < drvdata->hall_count; ++i) {
		if (!strcmp("lid_hall", drvdata->data[i].desc)) {
			found = 1;
			if (val == 1) {
				if (drvdata->hall_algo_disable)
					return count;

				/* Register irq for lid hall gpio (without algo). */
				if (drvdata->data[i].gpio) {
					drvdata->data[i].gpio_irq =
						gpiod_to_irq(drvdata->data[i].gpio);
					if (drvdata->data[i].gpio_irq < 0) {
						HALL_LOG(HALL_LOG_ERROR_LEVEL,
							 "disable_algo_store, gpiod_to_irq fail, err=%d.\n",
							 drvdata->data[i].gpio_irq);
						drvdata->data[i].gpio_irq = 0;
						return -EINVAL;
					}
					err = devm_request_threaded_irq(drvdata->dev,
									drvdata->data[i].gpio_irq,
									NULL,
									lid_hall_gpio_irq_handler,
									IRQF_TRIGGER_RISING |
									IRQF_TRIGGER_FALLING |
									IRQF_ONESHOT,
									"lid_hall_gpio_irq",
									&drvdata->data[i]);
					if (err < 0) {
						HALL_LOG(HALL_LOG_ERROR_LEVEL,
							 "disable_algo_store, devm_request_threaded_irq fail, err=%d.\n",
							 err);
						drvdata->data[i].gpio_irq = 0;
						return err;
					}
					enable_irq_wake(drvdata->data[i].gpio_irq);
				}

				/* Disable lid hall open_irq and close_irq (with hall algo). */
				if (drvdata->data[i].open_irq > 0 &&
				    drvdata->data[i].close_irq > 0) {
					disable_irq(drvdata->data[i].open_irq);
					disable_irq(drvdata->data[i].close_irq);
				} else {
					HALL_LOG(HALL_LOG_ERROR_LEVEL,
						 "disable_algo_store, invalid open irq or close irq.\n");
				}
				drvdata->hall_algo_disable = 1;
				HALL_LOG(HALL_LOG_INFO_LEVEL,
					 "disable_algo_store, xiaomi_hall changes to gpio mode.\n");
			} else if (val == 0) {
				if (!drvdata->hall_algo_disable)
					return count;

				/* Enable lid hall open_irq and close_irq (with hall algo). */
				if (drvdata->data[i].open_irq > 0 &&
				    drvdata->data[i].close_irq > 0) {
					enable_irq(drvdata->data[i].open_irq);
					enable_irq(drvdata->data[i].close_irq);
				}

				/* Unregister irq for lid hall gpio (without algo). */
				if (drvdata->data[i].gpio && drvdata->data[i].gpio_irq > 0) {
					disable_irq_wake(drvdata->data[i].gpio_irq);
					devm_free_irq(drvdata->dev,
						      drvdata->data[i].gpio_irq,
						      &drvdata->data[i]);
					drvdata->data[i].gpio_irq = 0;
				}
				drvdata->hall_algo_disable = 0;
				HALL_LOG(HALL_LOG_INFO_LEVEL,
					 "disable_algo_store, xiaomi_hall changes to hall algo mode.\n");
			} else {
				HALL_LOG(HALL_LOG_ERROR_LEVEL,
					 "disable_algo_store, unknown command.\n");
				return -EINVAL;
			}
		}
	}

	if (!found) {
		HALL_LOG(HALL_LOG_ERROR_LEVEL, "disable_algo_store, lid hall not found.\n");
		return -ENODEV;
	}

	return count;
}

static DEVICE_ATTR(disable_algo, 0664, disable_algo_show, disable_algo_store);

static struct attribute *xiaomi_hall_attrs[] = {
	&dev_attr_disable_algo.attr,
	NULL,
};

static struct attribute_group xiaomi_hall_attrs_group = {
	.attrs = xiaomi_hall_attrs,
};

static int xiaomi_hall_chardev_init(struct xiaomi_hall_drv_data *drvdata)
{
	int ret;

	ret = alloc_chrdev_region(&xiaomi_hall_dev.devid, 0, 1, "hall");
	if (ret < 0) {
		HALL_LOG(HALL_LOG_ERROR_LEVEL, "alloc_chrdev_region fail, err=%d.\n", ret);
		return ret;
	}

	cdev_init(&xiaomi_hall_dev.chrdev, &xiaomi_hall_fops);

	ret = cdev_add(&xiaomi_hall_dev.chrdev, xiaomi_hall_dev.devid, 1);
	if (ret < 0) {
		HALL_LOG(HALL_LOG_ERROR_LEVEL, "cdev add fail, err=%d.\n", ret);
		goto err_cdev_add;
	}

	xiaomi_hall_dev.class = class_create("hall");
	if (IS_ERR(xiaomi_hall_dev.class)) {
		ret = PTR_ERR(xiaomi_hall_dev.class);
		HALL_LOG(HALL_LOG_ERROR_LEVEL, "class_create fail, err=%d.\n", ret);
		goto err_class_create;
	}

	xiaomi_hall_dev.dev = device_create(xiaomi_hall_dev.class,
					    NULL,
					    MKDEV(MAJOR(xiaomi_hall_dev.devid), 0),
					    drvdata,
					    "xiaomi_hall");
	if (IS_ERR(xiaomi_hall_dev.dev)) {
		ret = PTR_ERR(xiaomi_hall_dev.dev);
		HALL_LOG(HALL_LOG_ERROR_LEVEL, "device_create fail, err=%d.\n", ret);
		goto err_device_create;
	}

	ret = sysfs_create_group(&xiaomi_hall_dev.dev->kobj, &xiaomi_hall_attrs_group);
	if (ret < 0) {
		HALL_LOG(HALL_LOG_ERROR_LEVEL, "sysfs_create_group fail, err=%d.\n", ret);
		goto err_sysfs_create;
	}

	return 0;

err_sysfs_create:
	device_destroy(xiaomi_hall_dev.class, MKDEV(MAJOR(xiaomi_hall_dev.devid), 0));
err_device_create:
	class_destroy(xiaomi_hall_dev.class);
err_class_create:
	cdev_del(&xiaomi_hall_dev.chrdev);
err_cdev_add:
	unregister_chrdev_region(xiaomi_hall_dev.devid, 1);
	return ret;
}

static void xiaomi_hall_chardev_exit(void)
{
	sysfs_remove_group(&xiaomi_hall_dev.dev->kobj, &xiaomi_hall_attrs_group);
	device_destroy(xiaomi_hall_dev.class, MKDEV(MAJOR(xiaomi_hall_dev.devid), 0));
	class_destroy(xiaomi_hall_dev.class);
	cdev_del(&xiaomi_hall_dev.chrdev);
	unregister_chrdev_region(xiaomi_hall_dev.devid, 1);
}

static int xiaomi_hall_open(struct input_dev *input)
{
	int i;
	int value;
	struct xiaomi_hall_data data;
	struct xiaomi_hall_drv_data *drvdata = input_get_drvdata(input);

	for (i = 0; i < drvdata->hall_count; ++i) {
		data = drvdata->data[i];
		value = gpiod_get_value(data.gpio);
		HALL_LOG(HALL_LOG_INFO_LEVEL, "xiaomi_hall_open, %s active_low=%d value=%d\n",
			 data.desc, data.is_gpio_active_low, value);
		input_event(input, data.type, data.code, value);
		input_sync(input);
	}

	return 0;
}

static void xiaomi_hall_close(struct input_dev *input)
{
	struct xiaomi_hall_drv_data *drvdata = input_get_drvdata(input);

	HALL_LOG(HALL_LOG_INFO_LEVEL, "xiaomi_hall_close, hall_count=%d\n", drvdata->hall_count);
}

static int xiaomi_hall_get_devicetree(struct device *dev)
{
	int child_count = 0;
	int i = 1;
	int ret;
	struct fwnode_handle *child;
	struct xiaomi_hall_drv_data *drvdata;
	struct xiaomi_hall_data *hall_data;

	drvdata = devm_kzalloc(dev, sizeof(struct xiaomi_hall_drv_data), GFP_KERNEL);
	if (!drvdata) {
		HALL_LOG(HALL_LOG_ERROR_LEVEL, "No memory for xiaomi_hall_drv_data.\n");
		return -ENOMEM;
	}
	drvdata->dev = dev;

	child_count = device_get_child_node_count(dev);
	HALL_LOG(HALL_LOG_INFO_LEVEL, "devicetree has %d child %s.\n",
		 child_count, child_count > 1 ? "nodes" : "node");
	if (child_count <= 0) {
		HALL_LOG(HALL_LOG_ERROR_LEVEL, "No hall child nodes found.\n");
		return -ENODEV;
	}

	hall_data = devm_kzalloc(dev, sizeof(struct xiaomi_hall_data) * child_count, GFP_KERNEL);
	if (!hall_data) {
		HALL_LOG(HALL_LOG_ERROR_LEVEL, "No memory for xiaomi_hall_data.\n");
		ret = -ENOMEM;
		goto err_hall_data;
	}

	drvdata->data = hall_data;
	drvdata->hall_count = child_count;

	device_for_each_child_node(dev, child) {
		ret = fwnode_property_read_string(child, "label", &hall_data->desc);
		if (ret == 0) {
			HALL_LOG(HALL_LOG_INFO_LEVEL, "node%d label = %s.\n", i, hall_data->desc);
		} else {
			HALL_LOG(HALL_LOG_ERROR_LEVEL, "cant read node%d label, err = %d.\n",
				 i, ret);
			fwnode_handle_put(child);
			goto err_parse_tree;
		}

		ret = fwnode_property_read_u32(child, "linux,code", &hall_data->code);
		if (ret == 0) {
			HALL_LOG(HALL_LOG_INFO_LEVEL, "node%d linux,code = %u.\n",
				 i, hall_data->code);
		} else {
			HALL_LOG(HALL_LOG_ERROR_LEVEL, "cant read node%d code, err = %d.\n",
				 i, ret);
			fwnode_handle_put(child);
			goto err_parse_tree;
		}

		ret = fwnode_property_read_u32(child, "linux,input-type", &hall_data->type);
		if (ret == 0) {
			HALL_LOG(HALL_LOG_INFO_LEVEL, "node%d linux,type = %u.\n",
				 i, hall_data->type);
		} else {
			HALL_LOG(HALL_LOG_ERROR_LEVEL, "cant read node%d type, err = %d.\n",
				 i, ret);
			fwnode_handle_put(child);
			goto err_parse_tree;
		}

		hall_data->gpio = devm_fwnode_gpiod_get_index(dev, child, NULL, 0,
							      GPIOD_IN, hall_data->desc);
		if (IS_ERR(hall_data->gpio)) {
			ret = PTR_ERR(hall_data->gpio);
			HALL_LOG(HALL_LOG_ERROR_LEVEL, "node%d failed to get gpiod, err = %d.\n",
				 i, ret);
			fwnode_handle_put(child);
			goto err_parse_tree;
		}
		hall_data->is_gpio_active_low = gpiod_is_active_low(hall_data->gpio);
		HALL_LOG(HALL_LOG_INFO_LEVEL, "node%d is_gpio_active_low = %d.\n",
			 i, hall_data->is_gpio_active_low);

		if (is_of_node(child)) {
			struct device_node *np = to_of_node(child);

			hall_data->open_irq = of_irq_get_byname(np, "open_irq");
			hall_data->close_irq = of_irq_get_byname(np, "close_irq");
			if (hall_data->open_irq == -EPROBE_DEFER ||
			    hall_data->close_irq == -EPROBE_DEFER) {
				ret = -EPROBE_DEFER;
				fwnode_handle_put(child);
				goto err_parse_tree;
			}
			if (hall_data->open_irq <= 0 || hall_data->close_irq <= 0) {
				HALL_LOG(HALL_LOG_ERROR_LEVEL,
					 "node%d invalid open_irq=%d close_irq=%d.\n",
					 i, hall_data->open_irq, hall_data->close_irq);
				ret = -EINVAL;
				fwnode_handle_put(child);
				goto err_parse_tree;
			}
			HALL_LOG(HALL_LOG_INFO_LEVEL, "node%d open_irq = %d, close_irq = %d.\n",
				 i, hall_data->open_irq, hall_data->close_irq);
		}

		hall_data++;
		i++;
	}

	drvdata->hall_algo_disable = 0;
	dev_set_drvdata(dev, drvdata);
	return 0;

err_parse_tree:
	devm_kfree(dev, drvdata->data);
err_hall_data:
	devm_kfree(dev, drvdata);

	return ret;
}

static int xiaomi_hall_input_init(struct device *dev)
{
	int i;
	int ret;
	unsigned int *keycode;
	struct input_dev *input;
	struct xiaomi_hall_drv_data *drvdata = dev_get_drvdata(dev);

	input = devm_input_allocate_device(dev);
	if (!input) {
		HALL_LOG(HALL_LOG_ERROR_LEVEL, "alloc input memory fail.\n");
		return -ENOMEM;
	}

	input->name = XIAOMI_HALL_NAME;
	input->phys = "xiaomi-hall/input0";
	input->dev.parent = dev;
	input->open = xiaomi_hall_open;
	input->close = xiaomi_hall_close;

	input->id.bustype = BUS_HOST;
	input->id.vendor = 0x0EFA;
	input->id.product = 0x0001;
	input->id.version = 0x0100;

	keycode = devm_kcalloc(dev, drvdata->hall_count, sizeof(unsigned int), GFP_KERNEL);
	if (!keycode)
		return -ENOMEM;

	for (i = 0; i < drvdata->hall_count; ++i) {
		input_set_capability(input, drvdata->data[i].type, drvdata->data[i].code);
		keycode[i] = drvdata->data[i].code;
	}

	input->keycode = keycode;
	input->keycodesize = sizeof(keycode[0]);
	input->keycodemax = drvdata->hall_count;

	drvdata->input = input;
	input_set_drvdata(input, drvdata);
	for (i = 0; i < drvdata->hall_count; ++i)
		drvdata->data[i].input = input;

	ret = input_register_device(input);
	if (ret) {
		HALL_LOG(HALL_LOG_ERROR_LEVEL, "register input device fail, err=%d.\n", ret);
		return ret;
	}
	HALL_LOG(HALL_LOG_INFO_LEVEL, "register input device done.\n");

	return 0;
}

static int xiaomi_hall_irq_init(struct device *dev)
{
	int i;
	int ret;
	struct xiaomi_hall_drv_data *drvdata = dev_get_drvdata(dev);

	for (i = 0; i < drvdata->hall_count; ++i) {
		ret = devm_request_threaded_irq(dev, drvdata->data[i].open_irq, NULL,
						xiaomi_hall_irq_handler,
						IRQF_TRIGGER_RISING | IRQF_ONESHOT,
						drvdata->data[i].desc, &drvdata->data[i]);
		if (ret < 0) {
			HALL_LOG(HALL_LOG_ERROR_LEVEL,
				 "request open_irq %d for %s fail, err=%d.\n",
				 drvdata->data[i].open_irq, drvdata->data[i].desc, ret);
			return ret;
		}
		enable_irq_wake(drvdata->data[i].open_irq);

		ret = devm_request_threaded_irq(dev, drvdata->data[i].close_irq, NULL,
						xiaomi_hall_irq_handler,
						IRQF_TRIGGER_RISING | IRQF_ONESHOT,
						drvdata->data[i].desc, &drvdata->data[i]);
		if (ret < 0) {
			HALL_LOG(HALL_LOG_ERROR_LEVEL,
				 "request close_irq %d for %s fail, err=%d.\n",
				 drvdata->data[i].close_irq, drvdata->data[i].desc, ret);
			return ret;
		}
		enable_irq_wake(drvdata->data[i].close_irq);
	}

	return 0;
}

static int xiaomi_hall_probe(struct platform_device *pdev)
{
	int ret = 0;
	struct device *dev = &pdev->dev;

	HALL_LOG(HALL_LOG_INFO_LEVEL, "xiaomi_hall_probe start.\n");

	ret = xiaomi_hall_get_devicetree(dev);
	if (ret < 0)
		return ret;

	ret = xiaomi_hall_input_init(dev);
	if (ret < 0)
		return ret;

	ret = xiaomi_hall_chardev_init(dev_get_drvdata(dev));
	if (ret < 0)
		return ret;

	ret = xiaomi_hall_irq_init(dev);
	if (ret < 0) {
		xiaomi_hall_chardev_exit();
		return ret;
	}

	HALL_LOG(HALL_LOG_INFO_LEVEL, "xiaomi_hall_probe done.\n");

	return 0;
}

static void xiaomi_hall_remove(struct platform_device *pdev)
{
	int i;
	struct device *dev = &pdev->dev;
	struct xiaomi_hall_drv_data *drvdata = dev_get_drvdata(dev);

	HALL_LOG(HALL_LOG_INFO_LEVEL, "xiaomi_hall_remove start.\n");

	if (drvdata) {
		for (i = 0; i < drvdata->hall_count; ++i) {
			if (drvdata->data[i].gpio_irq > 0) {
				disable_irq_wake(drvdata->data[i].gpio_irq);
				devm_free_irq(dev, drvdata->data[i].gpio_irq, &drvdata->data[i]);
				drvdata->data[i].gpio_irq = 0;
			}
			if (drvdata->data[i].open_irq > 0)
				disable_irq_wake(drvdata->data[i].open_irq);
			if (drvdata->data[i].close_irq > 0)
				disable_irq_wake(drvdata->data[i].close_irq);
		}
	}

	xiaomi_hall_chardev_exit();
}

static const struct of_device_id xiaomi_hall_of_match[] = {
	{
		.compatible = XIAOMI_HALL_NAME,
	},
	{},
};
MODULE_DEVICE_TABLE(of, xiaomi_hall_of_match);

static struct platform_driver xiaomi_hall_driver = {
	.probe = xiaomi_hall_probe,
	.remove = xiaomi_hall_remove,
	.driver = {
		.name = XIAOMI_HALL_NAME,
		.of_match_table = xiaomi_hall_of_match,
	},
};

static int __init xiaomi_hall_init(void)
{
	return platform_driver_register(&xiaomi_hall_driver);
}

static void __exit xiaomi_hall_exit(void)
{
	platform_driver_unregister(&xiaomi_hall_driver);
}

MODULE_AUTHOR("Xiaomi");
MODULE_DESCRIPTION("Xiaomi Hall Key Driver");
MODULE_LICENSE("GPL");

module_init(xiaomi_hall_init);
module_exit(xiaomi_hall_exit);
