/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <zephyr/types.h>
#include <zephyr/sys/byteorder.h>

#include <zephyr/bluetooth/l2cap.h>
#include <zephyr/net_buf.h>
#include <bluetooth/fast_pair/fast_pair.h>

#include <zephyr/logging/log.h>
LOG_MODULE_DECLARE(fast_pair, CONFIG_BT_FAST_PAIR_LOG_LEVEL);

#include "fp_registration_data.h"
#include "fp_activation.h"
#include "fp_message_stream.h"
#include "fp_battery.h"

NET_BUF_POOL_FIXED_DEFINE(fp_pool, 6,
			  BT_L2CAP_SDU_BUF_SIZE(256),
			  CONFIG_BT_CONN_TX_USER_DATA_SIZE, NULL);

#define DATA_SIZE 500
#define USER_DATA_SIZE 10
NET_BUF_POOL_DEFINE(buf_pool, 1, BT_L2CAP_SDU_BUF_SIZE(DATA_SIZE), USER_DATA_SIZE, NULL);

struct bt_l2cap_le_chan le_chan;
// static struct bt_l2cap_chan fixed_chan[CONFIG_BT_MAX_CONN];

static bool is_enabled;
static bool chan_connected;
static struct message_stream_psm message_stream_psm;

struct message_stream_psm fp_message_stream_psm_get(void)
{
	__ASSERT_NO_MSG(bt_fast_pair_is_ready());

	return message_stream_psm;
}

static int parse_message_stream(const uint8_t *data, uint16_t len)
{
	struct message_stream msg_stream;
	msg_stream.msg_group = data[0];
	msg_stream.msg_code = data[1];
	msg_stream.additional_data_len = sys_get_be16(data + 2);
	// msg_stream.additional_data = data + 4;

	switch (msg_stream.msg_group)
	{
	case FP_DEVICE_INFORMATION_EVENT:
		switch (msg_stream.msg_code)
		{
		case FP_DEVICE_INFO_MODEL_ID:
			LOG_DBG("FP_DEVICE_INFO_MODEL_ID");
			break;

		case FP_DEVICE_INFO_PLATFORM_TYPE:
			LOG_DBG("FP_DEVICE_INFO_PLATFORM_TYPE");
			break;
		
		default:
			LOG_DBG("msg_code unhandled");
			break;
		}
		break;
	
	default:
		LOG_DBG("msg_group unhandled");
		break;
	}

	return false;
}

static int message_stream_model_id(struct bt_l2cap_chan *chan)
{
	struct message_stream msg_stream = {
		.msg_group = FP_DEVICE_INFORMATION_EVENT,
		.msg_code = FP_DEVICE_INFO_MODEL_ID,
		.additional_data_len = FP_REG_DATA_MODEL_ID_LEN,
		// .additional_data = {0xe4},
	};

	uint8_t model_id[FP_REG_DATA_MODEL_ID_LEN];
	fp_reg_data_get_model_id(model_id, sizeof(model_id));

	struct net_buf *buf;
	// size_t len;

	buf = net_buf_alloc(&fp_pool, K_FOREVER);
	net_buf_reserve(buf, BT_L2CAP_SDU_CHAN_SEND_RESERVE);

	net_buf_add_u8(buf, msg_stream.msg_group);
	net_buf_add_u8(buf, msg_stream.msg_code);
	net_buf_add_be16(buf, msg_stream.additional_data_len);
	// net_buf_add_u8(buf, msg_stream.additional_data[0]);
	net_buf_add_mem(buf, model_id, FP_REG_DATA_MODEL_ID_LEN);

	LOG_DBG("");
	int err = bt_l2cap_chan_send(chan, buf);
	if (err) {
		LOG_ERR("Message Stream Model ID failed: err=%d", err);
		return err;
	}

	return false;
}

static int message_stream_ble_address_updated(struct bt_l2cap_chan *chan)
{
	struct message_stream msg_stream = {
		.msg_group = FP_DEVICE_INFORMATION_EVENT,
		.msg_code = FP_DEVICE_INFO_BLE_ADDRESS_UPDATED,
		.additional_data_len = BT_ADDR_SIZE,
		// .additional_data = {0xe4},
	};

	struct bt_conn_info conn_info;
	int err;
	err = bt_conn_get_info(chan->conn, &conn_info);

	struct net_buf *buf;
	// size_t len;

	buf = net_buf_alloc(&fp_pool, K_FOREVER);
	net_buf_reserve(buf, BT_L2CAP_SDU_CHAN_SEND_RESERVE);

	net_buf_add_u8(buf, msg_stream.msg_group);
	net_buf_add_u8(buf, msg_stream.msg_code);
	net_buf_add_be16(buf, msg_stream.additional_data_len);
	uint8_t *local_addr = net_buf_add_mem(buf, &conn_info.le.local->a.val, BT_ADDR_SIZE);
	sys_mem_swap(local_addr, BT_ADDR_SIZE);

	LOG_HEXDUMP_DBG(conn_info.le.local->a.val, BT_ADDR_SIZE, "conn local (RPA)");
	LOG_HEXDUMP_DBG(conn_info.le.src->a.val, BT_ADDR_SIZE, "conn src (identity)");

	LOG_DBG("");
	err = bt_l2cap_chan_send(chan, buf);
	if (err) {
		LOG_ERR("Message Stream Model ID failed: err=%d", err);
		return err;
	}

	return false;
}

static int message_stream_battery_updated(struct bt_l2cap_chan *chan)
{
	struct {
		struct message_stream base;
		uint8_t additional_data[BT_FAST_PAIR_BATTERY_COMP_COUNT];
	} msg_stream_buf = {
		.base = {
			.msg_group = FP_DEVICE_INFORMATION_EVENT,
			.msg_code = FP_DEVICE_INFO_BATTERY_UPDATED,
			.additional_data_len = 1,
		},
	};

	struct message_stream *msg_stream = &msg_stream_buf.base;

	struct bt_fast_pair_battery_data battery_data = fp_battery_get_battery_data();
	for (size_t i = 0; i < BT_FAST_PAIR_BATTERY_COMP_COUNT; i++) {
		__ASSERT_NO_MSG(battery_data.batteries[i].level <= BIT_MASK(BATTERY_LEVEL_BITS));
		msg_stream->additional_data[i] = ENCODE_FIELD_BATTERY_STATUS_LEVEL(
							battery_data.batteries[i].charging,
							battery_data.batteries[i].level);
	}

	struct net_buf *buf;

	buf = net_buf_alloc(&fp_pool, K_FOREVER);
	net_buf_reserve(buf, BT_L2CAP_SDU_CHAN_SEND_RESERVE);

	net_buf_add_u8(buf, msg_stream->msg_group);
	net_buf_add_u8(buf, msg_stream->msg_code);
	net_buf_add_be16(buf, msg_stream->additional_data_len);
	net_buf_add_u8(buf, msg_stream->additional_data[0]);

	LOG_DBG("");
	int err = bt_l2cap_chan_send(chan, buf);
	if (err) {
		LOG_ERR("Battery updated notify failed: err=%d", err);
		return err;
	}

	return false;
}

int message_stream_notify_battery_updated()
{
	if (chan_connected)
	{
		message_stream_battery_updated(&le_chan.chan);
	}
	
	return false;
}

static int l2cap_recv(struct bt_l2cap_chan *chan, struct net_buf *buf)
{
	// struct l2ch *l2ch = L2CH_CHAN(chan);

	// if (metrics) {
	// 	return l2cap_recv_metrics(chan, buf);
	// }

	LOG_DBG("Incoming data channel %p len %u",
		       chan, buf->len);

	if (buf->len) {
		LOG_HEXDUMP_DBG(buf->data, buf->len, "");
	}

	parse_message_stream(buf->data, buf->len);

	// if (l2cap_recv_delay_ms > 0) {
	// 	/* Submit work only if queue is empty */
	// 	if (k_fifo_is_empty(&l2cap_recv_fifo)) {
	// 		bt_shell_print("Delaying response in %u ms...",
	// 			       l2cap_recv_delay_ms);
	// 	}

	// 	k_fifo_put(&l2cap_recv_fifo, buf);
	// 	k_work_schedule(&l2ch->recv_work, K_MSEC(l2cap_recv_delay_ms));

	// 	return -EINPROGRESS;
	// }

	return false;
}

static void l2cap_sent(struct bt_l2cap_chan *chan)
{
	LOG_DBG("Outgoing data channel %p transmitted", chan);
}

static void l2cap_connected(struct bt_l2cap_chan *chan)
{
	// struct l2ch *c = L2CH_CHAN(chan);

	// k_work_init_delayable(&c->recv_work, l2cap_recv_cb);

	chan_connected = true;

	LOG_DBG("Channel %p connected", chan);

	message_stream_model_id(chan);
	message_stream_ble_address_updated(chan);

	// struct bt_l2cap_le_chan *l2chan = CONTAINER_OF(chan, struct bt_l2cap_le_chan, chan);

	int err = message_stream_battery_updated(chan);
	if (err) {
		LOG_ERR("Battery updated notify failed: err=%d", err);
	}
}

static void l2cap_disconnected(struct bt_l2cap_chan *chan)
{
	chan_connected = false;
	
	LOG_DBG("Channel %p disconnected", chan);
}

struct net_buf *alloc_buf_cb(struct bt_l2cap_chan *chan)
{
	return net_buf_alloc(&buf_pool, K_NO_WAIT);
}

static struct bt_l2cap_chan_ops ops = {
	.recv = l2cap_recv,
	.sent = l2cap_sent,
	.connected = l2cap_connected,
	.disconnected = l2cap_disconnected,
	// .alloc_buf = alloc_buf_cb,
};

static int l2cap_accept(struct bt_conn *conn, struct bt_l2cap_server *server,
			struct bt_l2cap_chan **chan)
{
	uint8_t conn_index = bt_conn_index(conn);
	LOG_DBG("conn_index: %d", conn_index);

	// *chan = &fixed_chan[conn_index];
	// **chan = (struct bt_l2cap_chan){
	// 	.ops = &ops,
	// };

	le_chan.chan.ops = &ops;
	*chan = &le_chan.chan;

	return false;
}

static struct bt_l2cap_server fp_l2cap_server = {
	.accept		= l2cap_accept,
	.psm		= 0,
	.sec_level = BT_SECURITY_L2,
};

static int fp_message_stream_psm_init(void)
{
	if (is_enabled) {
		LOG_WRN("fp_message_stream module already initialized");
		return 0;
	}

	int err;

	err = bt_l2cap_server_register(&fp_l2cap_server);
	if (unlikely(err)) {
		LOG_ERR("L2CAP Server registration failed (%d)", err);
		return err;
	}

	message_stream_psm.psm = fp_l2cap_server.psm;
	message_stream_psm.state = FP_READY;
	LOG_DBG("allocated Dynamic PSM: 0x%04x", message_stream_psm.psm);

	is_enabled = true;
	
	return false;
}

static int fp_message_stream_uninit(void)
{
	if (!is_enabled) {
		LOG_WRN("fp_message_stream module already uninitialized");
		return 0;
	}

	int err = 0;

	is_enabled = false;

	// err = bt_conn_auth_info_cb_unregister(&conn_auth_info_callbacks);
	if (err) {
		return err;
	}

	// bt_conn_foreach(BT_CONN_TYPE_LE, handled_conn_disconnect, NULL);

	return false;
}

FP_ACTIVATION_MODULE_REGISTER(fp_message_stream, FP_ACTIVATION_INIT_PRIORITY_DEFAULT,
			      fp_message_stream_psm_init, fp_message_stream_uninit);
