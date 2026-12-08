// SPDX-License-Identifier: GPL-2.0-only
#include <linux/debugfs.h>
#include <linux/err.h>
#include <linux/input/xiaomi_qmi_client.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/net.h>
#include <linux/platform_device.h>
#include <linux/qrtr.h>
#include <linux/semaphore.h>
#include <linux/slab.h>
#include <linux/soc/qcom/qmi.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#define XIAOMI_KB_QMI_SERVICE_ID	0xffe5
#define XIAOMI_KB_QMI_SERVICE_VERS	0
#define XIAOMI_KB_QMI_SERVICE_INS	0
#define XIAOMI_KB_QMI_MSG_ID		7
#define XIAOMI_KB_QMI_MAX_MSG_LEN	0x2000
#define XIAOMI_KB_QMI_REQ_MAX_LEN	0x8a
#define XIAOMI_KB_QMI_RESP_MAX_LEN	0x91
#define XIAOMI_KB_QMI_IND_MAX_LEN	0x8a
#define XIAOMI_KB_QMI_TIMEOUT		(5 * HZ)

struct xiaomi_keyboard_req_msg_v01 {
	u32 req_id;
	u8 data_valid;
	u8 data[XIAOMI_QMI_DATA_MAX_LEN];
};

struct xiaomi_keyboard_resp_msg_v01 {
	u32 resp_id;
	u32 resp_err;
	u8 data_valid;
	u8 data[XIAOMI_QMI_DATA_MAX_LEN];
};

struct xiaomi_keyboard_ind_msg_v01 {
	u32 ind_id;
	u8 data_valid;
	u8 data[XIAOMI_QMI_DATA_MAX_LEN];
};

static const struct qmi_elem_info xiaomi_keyboard_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= sizeof(u32),
		.array_type	= NO_ARRAY,
		.tlv_type	= 0x01,
		.offset		= offsetof(struct xiaomi_keyboard_req_msg_v01, req_id),
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= sizeof(u8),
		.array_type	= NO_ARRAY,
		.tlv_type	= 0x10,
		.offset		= offsetof(struct xiaomi_keyboard_req_msg_v01, data_valid),
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= XIAOMI_QMI_DATA_MAX_LEN,
		.elem_size	= sizeof(u8),
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 0x10,
		.offset		= offsetof(struct xiaomi_keyboard_req_msg_v01, data),
	},
	{
		.data_type	= QMI_EOTI,
		.array_type	= NO_ARRAY,
		.tlv_type	= QMI_COMMON_TLV_TYPE,
	},
};

static const struct qmi_elem_info xiaomi_keyboard_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= sizeof(u32),
		.array_type	= NO_ARRAY,
		.tlv_type	= 0x01,
		.offset		= offsetof(struct xiaomi_keyboard_resp_msg_v01, resp_id),
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= sizeof(u32),
		.array_type	= NO_ARRAY,
		.tlv_type	= 0x02,
		.offset		= offsetof(struct xiaomi_keyboard_resp_msg_v01, resp_err),
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= sizeof(u8),
		.array_type	= NO_ARRAY,
		.tlv_type	= 0x10,
		.offset		= offsetof(struct xiaomi_keyboard_resp_msg_v01, data_valid),
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= XIAOMI_QMI_DATA_MAX_LEN,
		.elem_size	= sizeof(u8),
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 0x10,
		.offset		= offsetof(struct xiaomi_keyboard_resp_msg_v01, data),
	},
	{
		.data_type	= QMI_EOTI,
		.array_type	= NO_ARRAY,
		.tlv_type	= QMI_COMMON_TLV_TYPE,
	},
};

static const struct qmi_elem_info xiaomi_keyboard_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= sizeof(u32),
		.array_type	= NO_ARRAY,
		.tlv_type	= 0x01,
		.offset		= offsetof(struct xiaomi_keyboard_ind_msg_v01, ind_id),
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= sizeof(u8),
		.array_type	= NO_ARRAY,
		.tlv_type	= 0x10,
		.offset		= offsetof(struct xiaomi_keyboard_ind_msg_v01, data_valid),
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= XIAOMI_QMI_DATA_MAX_LEN,
		.elem_size	= sizeof(u8),
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 0x10,
		.offset		= offsetof(struct xiaomi_keyboard_ind_msg_v01, data),
	},
	{
		.data_type	= QMI_EOTI,
		.array_type	= NO_ARRAY,
		.tlv_type	= QMI_COMMON_TLV_TYPE,
	},
};

struct xiaomi_qmi_dev {
	struct qmi_handle qmi;
	struct dentry *root;
	struct dentry *data_file;
	struct dentry *ping_file;
};

static u8 xiaomi_qmi_fifo_buffer[XIAOMI_QMI_FIFO_DEPTH][XIAOMI_QMI_DATA_MAX_LEN];

struct xiaomi_keyboard_shared_data xiaomi_keyboard_shared_data;
EXPORT_SYMBOL(xiaomi_keyboard_shared_data);

static DEFINE_MUTEX(xiaomi_keyboard_send_lock);
static struct qmi_handle *global_qmi;
static struct qmi_handle lookup_client;
static struct dentry *xiaomi_qmi_debug_root;

static void xiaomi_qmi_resp_cb(struct qmi_handle *qmi, struct sockaddr_qrtr *sq,
			       struct qmi_txn *txn, const void *data)
{
	const struct xiaomi_keyboard_resp_msg_v01 *resp = data;

	pr_debug("%s: received response\n", __func__);
	if (!txn)
		return;

	if (resp->resp_err) {
		pr_err("%s: response error %u\n", __func__, resp->resp_err);
		txn->result = -EINVAL;
	} else {
		if (txn->dest)
			memcpy(txn->dest, resp, sizeof(*resp));
		if (resp->data_valid)
			pr_debug("%s: resp data %02x %02x %02x %02x\n", __func__,
				 resp->data[0], resp->data[1],
				 resp->data[2], resp->data[3]);
	}

	complete(&txn->completion);
}

static void xiaomi_qmi_indication_cb(struct qmi_handle *qmi,
				     struct sockaddr_qrtr *sq,
				     struct qmi_txn *txn, const void *data)
{
	const struct xiaomi_keyboard_ind_msg_v01 *ind = data;

	if (!txn) {
		pr_err("%s: null transaction\n", __func__);
		return;
	}

	if (!ind->data_valid)
		return;

	mutex_lock(&xiaomi_keyboard_shared_data.lock);
	if (xiaomi_keyboard_shared_data.count < xiaomi_keyboard_shared_data.capacity) {
		memcpy(xiaomi_keyboard_shared_data.items[xiaomi_keyboard_shared_data.write_index],
		       ind->data, XIAOMI_QMI_DATA_MAX_LEN);
		xiaomi_keyboard_shared_data.write_index =
			(xiaomi_keyboard_shared_data.write_index + 1) %
			xiaomi_keyboard_shared_data.capacity;
		xiaomi_keyboard_shared_data.count++;
		up(&xiaomi_keyboard_shared_data.sem);
	} else {
		pr_warn("%s: shared fifo full\n", __func__);
	}
	mutex_unlock(&xiaomi_keyboard_shared_data.lock);
}

static const struct qmi_msg_handler xiaomi_qmi_handlers[] = {
	{
		.type		= QMI_RESPONSE,
		.msg_id		= XIAOMI_KB_QMI_MSG_ID,
		.ei		= xiaomi_keyboard_resp_msg_v01_ei,
		.decoded_size	= XIAOMI_KB_QMI_RESP_MAX_LEN,
		.fn		= xiaomi_qmi_resp_cb,
	},
	{
		.type		= QMI_INDICATION,
		.msg_id		= XIAOMI_KB_QMI_MSG_ID,
		.ei		= xiaomi_keyboard_ind_msg_v01_ei,
		.decoded_size	= XIAOMI_KB_QMI_IND_MAX_LEN,
		.fn		= xiaomi_qmi_indication_cb,
	},
	{}
};

ssize_t xiaomi_keyboard_data_write(const char *buf, size_t count)
{
	struct xiaomi_keyboard_req_msg_v01 *req;
	struct xiaomi_keyboard_resp_msg_v01 *resp;
	struct qmi_txn txn;
	size_t data_len;
	int ret;

	if (!buf || !count)
		return -EINVAL;

	req = kzalloc(sizeof(*req), GFP_KERNEL);
	if (!req)
		return -ENOMEM;

	resp = kzalloc(sizeof(*resp), GFP_KERNEL);
	if (!resp) {
		kfree(req);
		return -ENOMEM;
	}

	data_len = min_t(size_t, count, XIAOMI_QMI_DATA_MAX_LEN);
	memcpy(req->data, buf, data_len);
	req->req_id = 0x2bf;
	req->data_valid = 1;

	mutex_lock(&xiaomi_keyboard_send_lock);
	if (!global_qmi) {
		mutex_unlock(&xiaomi_keyboard_send_lock);
		pr_err("%s: global_qmi is null\n", __func__);
		ret = -ENODEV;
		goto out_free;
	}

	ret = qmi_txn_init(global_qmi, &txn, xiaomi_keyboard_resp_msg_v01_ei, resp);
	if (ret < 0) {
		mutex_unlock(&xiaomi_keyboard_send_lock);
		goto out_free;
	}

	ret = qmi_send_request(global_qmi, NULL, &txn, XIAOMI_KB_QMI_MSG_ID,
			       XIAOMI_KB_QMI_REQ_MAX_LEN,
			       xiaomi_keyboard_req_msg_v01_ei, req);
	mutex_unlock(&xiaomi_keyboard_send_lock);
	if (ret < 0) {
		qmi_txn_cancel(&txn);
		goto out_free;
	}

	ret = qmi_txn_wait(&txn, XIAOMI_KB_QMI_TIMEOUT);
	if (ret < 0)
		goto out_free;

	if (resp->resp_err) {
		pr_err("%s: resp_err=%u\n", __func__, resp->resp_err);
		ret = -EINVAL;
		goto out_free;
	}

	if (resp->data_valid)
		pr_debug("%s: resp %02x %02x\n", __func__,
			 resp->data[0], resp->data[1]);

	ret = count;

out_free:
	kfree(resp);
	kfree(req);
	return ret;
}
EXPORT_SYMBOL(xiaomi_keyboard_data_write);

static ssize_t xiaomi_qmi_data_write_dbg(struct file *file, const char __user *user_buf,
					 size_t count, loff_t *ppos)
{
	struct qmi_handle *qmi = file->private_data;
	struct xiaomi_keyboard_req_msg_v01 *req;
	struct xiaomi_keyboard_resp_msg_v01 *resp;
	struct qmi_txn txn;
	size_t data_len;
	int ret;

	if (!qmi || !count)
		return -EINVAL;

	req = kzalloc(sizeof(*req), GFP_KERNEL);
	if (!req)
		return -ENOMEM;

	resp = kzalloc(sizeof(*resp), GFP_KERNEL);
	if (!resp) {
		kfree(req);
		return -ENOMEM;
	}

	data_len = min_t(size_t, count, XIAOMI_QMI_DATA_MAX_LEN);
	if (copy_from_user(req->data, user_buf, data_len)) {
		ret = -EFAULT;
		goto out_free;
	}

	req->req_id = 0x2bf;
	req->data_valid = 1;

	ret = qmi_txn_init(qmi, &txn, xiaomi_keyboard_resp_msg_v01_ei, resp);
	if (ret < 0)
		goto out_free;

	ret = qmi_send_request(qmi, NULL, &txn, XIAOMI_KB_QMI_MSG_ID,
			       XIAOMI_KB_QMI_REQ_MAX_LEN,
			       xiaomi_keyboard_req_msg_v01_ei, req);
	if (ret < 0) {
		qmi_txn_cancel(&txn);
		goto out_free;
	}

	ret = qmi_txn_wait(&txn, XIAOMI_KB_QMI_TIMEOUT);
	if (ret < 0)
		goto out_free;

	if (resp->resp_err) {
		ret = -EINVAL;
		goto out_free;
	}

	*ppos += data_len;
	ret = data_len;

out_free:
	kfree(resp);
	kfree(req);
	return ret;
}

static const struct file_operations xiaomi_qmi_data_fops = {
	.open	= simple_open,
	.write	= xiaomi_qmi_data_write_dbg,
};

static int xiaomi_qmi_send_ping(struct qmi_handle *qmi, u32 req_id)
{
	struct xiaomi_keyboard_req_msg_v01 *req;
	struct qmi_txn txn;
	int ret;

	req = kzalloc(sizeof(*req), GFP_KERNEL);
	if (!req)
		return -ENOMEM;

	req->req_id = req_id;
	req->data_valid = 1;
	memcpy(req->data, "ping", 4);

	ret = qmi_txn_init(qmi, &txn, NULL, NULL);
	if (ret < 0)
		goto out_free;

	ret = qmi_send_request(qmi, NULL, &txn, XIAOMI_KB_QMI_MSG_ID,
			       XIAOMI_KB_QMI_REQ_MAX_LEN,
			       xiaomi_keyboard_req_msg_v01_ei, req);
	if (ret < 0) {
		qmi_txn_cancel(&txn);
		goto out_free;
	}

	ret = qmi_txn_wait(&txn, XIAOMI_KB_QMI_TIMEOUT);

out_free:
	kfree(req);
	return ret;
}

static ssize_t xiaomi_qmi_cb_test_write(struct file *file, const char __user *user_buf,
					size_t count, loff_t *ppos)
{
	struct qmi_handle *qmi = file->private_data;
	int ret;

	if (!qmi)
		return -EINVAL;

	ret = xiaomi_qmi_send_ping(qmi, 0x2c0);
	if (ret < 0)
		return ret;

	return count;
}

static const struct file_operations xiaomi_qmi_ping_fops = {
	.open	= simple_open,
	.write	= xiaomi_qmi_cb_test_write,
};

static int xiaomi_qmi_probe(struct platform_device *pdev)
{
	struct sockaddr_qrtr *sq = dev_get_platdata(&pdev->dev);
	struct xiaomi_qmi_dev *qdev;
	char dir_name[32];
	int ret;

	if (!sq)
		return -EINVAL;

	qdev = devm_kzalloc(&pdev->dev, sizeof(*qdev), GFP_KERNEL);
	if (!qdev)
		return -ENOMEM;

	ret = qmi_handle_init(&qdev->qmi, XIAOMI_KB_QMI_MAX_MSG_LEN,
			      NULL, xiaomi_qmi_handlers);
	if (ret < 0)
		return ret;

	ret = kernel_connect(qdev->qmi.sock, (struct sockaddr *)sq, sizeof(*sq), 0);
	if (ret < 0) {
		pr_err("%s: kernel_connect failed: %d\n", __func__, ret);
		goto err_release_qmi;
	}

	snprintf(dir_name, sizeof(dir_name), "%d:%d", sq->sq_node, sq->sq_port);
	qdev->root = debugfs_create_dir(dir_name, xiaomi_qmi_debug_root);
	if (!IS_ERR_OR_NULL(qdev->root)) {
		qdev->data_file = debugfs_create_file("data", 0200, qdev->root,
						      &qdev->qmi, &xiaomi_qmi_data_fops);
		qdev->ping_file = debugfs_create_file("resp_cb", 0200, qdev->root,
						      &qdev->qmi, &xiaomi_qmi_ping_fops);
	}

	platform_set_drvdata(pdev, qdev);

	mutex_lock(&xiaomi_keyboard_send_lock);
	global_qmi = &qdev->qmi;
	mutex_unlock(&xiaomi_keyboard_send_lock);

	ret = xiaomi_qmi_send_ping(&qdev->qmi, 0x2d3);
	if (ret < 0)
		pr_warn("%s: initial ping failed: %d\n", __func__, ret);

	return 0;

err_release_qmi:
	qmi_handle_release(&qdev->qmi);
	return ret;
}

static void xiaomi_qmi_remove(struct platform_device *pdev)
{
	struct xiaomi_qmi_dev *qdev = platform_get_drvdata(pdev);

	if (!qdev)
		return;

	mutex_lock(&xiaomi_keyboard_send_lock);
	if (global_qmi == &qdev->qmi)
		global_qmi = NULL;
	mutex_unlock(&xiaomi_keyboard_send_lock);

	debugfs_remove(qdev->ping_file);
	debugfs_remove(qdev->data_file);
	debugfs_remove(qdev->root);
	qmi_handle_release(&qdev->qmi);
}

static struct platform_driver xiaomi_qmi_driver = {
	.probe	= xiaomi_qmi_probe,
	.remove	= xiaomi_qmi_remove,
	.driver	= {
		.name	= "xiaomi_qmi_client",
	},
};

static int xiaomi_qmi_new_server(struct qmi_handle *qmi, struct qmi_service *svc)
{
	struct platform_device *pdev;
	struct sockaddr_qrtr sq = {
		.sq_family	= AF_QIPCRTR,
		.sq_node	= svc->node,
		.sq_port	= svc->port,
	};
	int ret;

	pr_info("%s: new server node=%u port=%u\n", __func__, svc->node, svc->port);

	pdev = platform_device_alloc("xiaomi_qmi_client", PLATFORM_DEVID_AUTO);
	if (!pdev)
		return -ENOMEM;

	ret = platform_device_add_data(pdev, &sq, sizeof(sq));
	if (ret < 0)
		goto err_put_dev;

	ret = platform_device_add(pdev);
	if (ret < 0)
		goto err_put_dev;

	svc->priv = pdev;
	return 0;

err_put_dev:
	platform_device_put(pdev);
	return ret;
}

static void xiaomi_qmi_del_server(struct qmi_handle *qmi, struct qmi_service *svc)
{
	struct platform_device *pdev = svc->priv;

	pr_info("%s: del server\n", __func__);

	mutex_lock(&xiaomi_keyboard_send_lock);
	global_qmi = NULL;
	mutex_unlock(&xiaomi_keyboard_send_lock);

	/*
	 * Inject a 30-byte 0x0a sentinel into the IPC FIFO so keyboard_ipc_loop
	 * resets any held keys/touchpad slots if ADSP resets or disconnects.
	 */
	mutex_lock(&xiaomi_keyboard_shared_data.lock);
	if (xiaomi_keyboard_shared_data.count < xiaomi_keyboard_shared_data.capacity) {
		u8 *slot = xiaomi_keyboard_shared_data.items[xiaomi_keyboard_shared_data.write_index];

		memset(slot, 0x0a, 30);
		memset(slot + 30, 0x00, XIAOMI_QMI_DATA_MAX_LEN - 30);
		xiaomi_keyboard_shared_data.write_index =
			(xiaomi_keyboard_shared_data.write_index + 1) %
			xiaomi_keyboard_shared_data.capacity;
		xiaomi_keyboard_shared_data.count++;
		pr_info("%s: pushed disconnect sentinel, count=%u write_index=%u\n",
			__func__, xiaomi_keyboard_shared_data.count,
			xiaomi_keyboard_shared_data.write_index);
		up(&xiaomi_keyboard_shared_data.sem);
	}
	mutex_unlock(&xiaomi_keyboard_shared_data.lock);

	if (pdev)
		platform_device_unregister(pdev);
}

static const struct qmi_ops xiaomi_qmi_lookup_ops = {
	.new_server	= xiaomi_qmi_new_server,
	.del_server	= xiaomi_qmi_del_server,
};

static int __init xiaomi_qmi_client_init(void)
{
	int ret;

	xiaomi_keyboard_shared_data.items = xiaomi_qmi_fifo_buffer;
	xiaomi_keyboard_shared_data.read_index = 0;
	xiaomi_keyboard_shared_data.write_index = 0;
	xiaomi_keyboard_shared_data.capacity = XIAOMI_QMI_FIFO_DEPTH;
	xiaomi_keyboard_shared_data.count = 0;
	mutex_init(&xiaomi_keyboard_shared_data.lock);
	sema_init(&xiaomi_keyboard_shared_data.sem, 0);

	xiaomi_qmi_debug_root = debugfs_create_dir("xiaomi_qmi", NULL);
	if (IS_ERR(xiaomi_qmi_debug_root)) {
		ret = PTR_ERR(xiaomi_qmi_debug_root);
		xiaomi_qmi_debug_root = NULL;
		return ret;
	}

	ret = platform_driver_register(&xiaomi_qmi_driver);
	if (ret < 0)
		goto err_rm_debugfs;

	ret = qmi_handle_init(&lookup_client, 0, &xiaomi_qmi_lookup_ops, NULL);
	if (ret < 0)
		goto err_unreg_driver;

	ret = qmi_add_lookup(&lookup_client, XIAOMI_KB_QMI_SERVICE_ID,
			     XIAOMI_KB_QMI_SERVICE_VERS, XIAOMI_KB_QMI_SERVICE_INS);
	if (ret < 0)
		goto err_release_lookup;

	return 0;

err_release_lookup:
	qmi_handle_release(&lookup_client);
err_unreg_driver:
	platform_driver_unregister(&xiaomi_qmi_driver);
err_rm_debugfs:
	debugfs_remove_recursive(xiaomi_qmi_debug_root);
	return ret;
}

static void __exit xiaomi_qmi_client_exit(void)
{
	qmi_handle_release(&lookup_client);
	platform_driver_unregister(&xiaomi_qmi_driver);
	debugfs_remove_recursive(xiaomi_qmi_debug_root);
}

module_init(xiaomi_qmi_client_init);
module_exit(xiaomi_qmi_client_exit);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Xiaomi QMI client driver");
