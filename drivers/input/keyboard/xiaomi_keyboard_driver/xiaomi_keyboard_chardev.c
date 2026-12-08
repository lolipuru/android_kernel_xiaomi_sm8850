// SPDX-License-Identifier: GPL-2.0-only
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/input/xiaomi_qmi_client.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include "xiaomi_keyboard_chardev.h"
#include "xiaomi_keyboard_input.h"
#include "xiaomi_keyboard_macro.h"

#define KB_CHARDEV_NAME		"xiaomi_keyboard"
#define KB_CHARDEV_NODE_NAME	"nanodev0"
#define KB_CHARDEV_WRITE_MAX	66

struct kb_chardev_slot {
	int datalen;
	u8 data[KB_CHARDEV_DATA_LEN];
};

struct kb_chardev_client {
	struct kb_chardev_slot buffer[KB_CHARDEV_BUF_SLOTS];
	u8 read_pos;
	u8 write_pos;
	bool exit_flag;
	struct mutex read_mutex;
	struct list_head node;
	wait_queue_head_t waitq;
};

static LIST_HEAD(client_registry);
static DEFINE_MUTEX(client_registry_mutex);

int chardev_client_write(void *data, size_t len)
{
	struct kb_chardev_client *client;
	size_t copy_len;

	if (!data || !len)
		return -EINVAL;

	copy_len = min_t(size_t, len, KB_CHARDEV_DATA_LEN);
	rawdata_show("chardev_client_write", data, copy_len);

	mutex_lock(&client_registry_mutex);
	list_for_each_entry(client, &client_registry, node) {
		u8 next_write = (client->write_pos + 1) % KB_CHARDEV_BUF_SLOTS;

		if (next_write == client->read_pos) {
			MI_KB_DEBUG("chardev buffer full, dropping oldest slot\n");
			client->read_pos = (client->read_pos + 1) % KB_CHARDEV_BUF_SLOTS;
		}

		memcpy(client->buffer[client->write_pos].data, data, copy_len);
		client->buffer[client->write_pos].datalen = copy_len;
		client->write_pos = next_write;
		wake_up_interruptible(&client->waitq);
	}
	mutex_unlock(&client_registry_mutex);

	return 0;
}

static int chardev_fops_open(struct inode *inode, struct file *file)
{
	struct kb_chardev_client *client;

	client = kzalloc(sizeof(*client), GFP_KERNEL);
	if (!client)
		return -ENOMEM;

	mutex_init(&client->read_mutex);
	init_waitqueue_head(&client->waitq);
	INIT_LIST_HEAD(&client->node);

	mutex_lock(&client_registry_mutex);
	list_add_tail(&client->node, &client_registry);
	mutex_unlock(&client_registry_mutex);

	file->private_data = client;
	return 0;
}

static int chardev_fops_release(struct inode *inode, struct file *file)
{
	struct kb_chardev_client *client = file->private_data;

	if (!client)
		return 0;

	mutex_lock(&client_registry_mutex);
	list_del(&client->node);
	mutex_unlock(&client_registry_mutex);

	file->private_data = NULL;
	kfree(client);
	return 0;
}

static ssize_t chardev_fops_read(struct file *file, char __user *buf,
				 size_t count, loff_t *ppos)
{
	struct kb_chardev_client *client = file->private_data;
	struct kb_chardev_slot *slot;
	int length;
	int ret;

	if (!client)
		return -EINVAL;

	if (file->f_flags & O_NONBLOCK) {
		if (client->read_pos == client->write_pos)
			return -EAGAIN;
	} else {
		ret = wait_event_interruptible(client->waitq,
					     client->read_pos != client->write_pos ||
					     client->exit_flag);
		if (ret)
			return -ERESTARTSYS;
	}

	if (client->exit_flag)
		return 0;

	mutex_lock(&client->read_mutex);
	if (client->read_pos == client->write_pos) {
		mutex_unlock(&client->read_mutex);
		return 0;
	}

	slot = &client->buffer[client->read_pos];
	length = min_t(int, slot->datalen, (int)count);
	if (copy_to_user(buf, slot->data, length)) {
		mutex_unlock(&client->read_mutex);
		return -EFAULT;
	}

	client->read_pos = (client->read_pos + 1) % KB_CHARDEV_BUF_SLOTS;
	mutex_unlock(&client->read_mutex);

	return length;
}

static ssize_t chardev_fops_write(struct file *file, const char __user *buf,
				  size_t count, loff_t *ppos)
{
	struct kb_chardev_client *client = file->private_data;
	u8 kbuf[KB_CHARDEV_WRITE_MAX] = { 0 };
	size_t copy_len;
	ssize_t ret;

	if (!client)
		return -EINVAL;

	copy_len = min_t(size_t, count, KB_CHARDEV_WRITE_MAX);
	if (copy_from_user(kbuf, buf, copy_len))
		return -EFAULT;

	rawdata_show("chardev_fops_write", kbuf, copy_len);

	if (copy_len >= 9 && kbuf[4] == 0x80 && kbuf[5] == 0x38 &&
	    kbuf[6] == 0x21 && kbuf[7] == 0x01 && kbuf[8] == 0x00) {
		MI_KB_LOG("Disable TouchPad!");
		xiaomi_keyboard_touchpad_packet_recovery();
	}

	ret = xiaomi_keyboard_data_write((const char *)kbuf, copy_len);
	if (ret < 0)
		return ret;

	return copy_len;
}

static __poll_t chardev_fops_poll(struct file *file, poll_table *wait)
{
	struct kb_chardev_client *client = file->private_data;
	__poll_t mask = 0;

	if (!client)
		return EPOLLERR;

	poll_wait(file, &client->waitq, wait);
	if (client->read_pos != client->write_pos)
		mask |= EPOLLIN | EPOLLRDNORM;
	if (client->exit_flag)
		mask |= EPOLLHUP;

	return mask;
}

static const struct file_operations chardev_fops = {
	.owner		= THIS_MODULE,
	.open		= chardev_fops_open,
	.release	= chardev_fops_release,
	.read		= chardev_fops_read,
	.write		= chardev_fops_write,
	.poll		= chardev_fops_poll,
};

int xiaomi_keyboard_chardev_init(struct class *class,
				 struct xiaomi_keyboard_chardev_pdata *pdata)
{
	int major;

	if (IS_ERR_OR_NULL(class) || IS_ERR_OR_NULL(pdata))
		return -EINVAL;

	major = register_chrdev(0, KB_CHARDEV_NAME, &chardev_fops);
	if (major < 0) {
		MI_KB_ERR("register_chrdev failed: %d\n", major);
		return major;
	}

	pdata->class = class;
	pdata->major = major;
	pdata->dev = device_create(class, NULL, MKDEV(major, 0), pdata,
				   KB_CHARDEV_NODE_NAME);
	if (IS_ERR_OR_NULL(pdata->dev)) {
		MI_KB_ERR("device_create nanodev0 failed!\n");
		unregister_chrdev(major, KB_CHARDEV_NAME);
		pdata->major = 0;
		return -ENODEV;
	}

	MI_KB_LOG("xiaomi_keyboard_chardev_init success!");
	return 0;
}

void xiaomi_keyboard_chardev_deinit(struct xiaomi_keyboard_chardev_pdata *pdata)
{
	struct kb_chardev_client *client;

	if (IS_ERR_OR_NULL(pdata))
		return;

	mutex_lock(&client_registry_mutex);
	list_for_each_entry(client, &client_registry, node) {
		client->exit_flag = true;
		wake_up_interruptible(&client->waitq);
	}
	mutex_unlock(&client_registry_mutex);

	if (pdata->class && pdata->major) {
		device_destroy(pdata->class, MKDEV(pdata->major, 0));
		unregister_chrdev(pdata->major, KB_CHARDEV_NAME);
		pdata->major = 0;
		pdata->dev = NULL;
	}

	MI_KB_LOG("xiaomi_keyboard_chardev_deinit success!");
}
