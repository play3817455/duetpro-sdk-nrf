/*
 * Copyright (c) 2021 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/types.h>

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/hci.h>

#include <caf/events/ble_common_event.h>

#define MODULE ble_state_pm
#include <caf/events/module_state_event.h>
#include <caf/events/power_manager_event.h>
#include <caf/events/keep_alive_event.h>
#include <caf/events/power_event.h>

#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(MODULE, CONFIG_CAF_BLE_STATE_LOG_LEVEL);

/* Wait for in-flight GATT work (db hash, CCC store, etc.) after disconnect. */
#define BT_QUIESCE_DELAY K_MSEC(500)

/* Retry disconnect instead of forcing system off with an active link. */
#define DISCONNECT_TIMEOUT K_SECONDS(5)

static atomic_t is_power_down = ATOMIC_INIT(0);
static unsigned int connection_count;

static void disconnect_timeout_fn(struct k_work *work);
static void quiesce_work_fn(struct k_work *work);

static K_WORK_DELAYABLE_DEFINE(disconnect_timeout, disconnect_timeout_fn);
static K_WORK_DELAYABLE_DEFINE(quiesce_work, quiesce_work_fn);

static void allow_system_off(void)
{
	power_manager_restrict(MODULE_IDX(MODULE), POWER_MANAGER_LEVEL_MAX);
}

static void block_system_off(void)
{
	power_manager_restrict(MODULE_IDX(MODULE), POWER_MANAGER_LEVEL_SUSPENDED);
}

static void disconnect_single(struct bt_conn *conn, void *data)
{
	ARG_UNUSED(data);

	int err = bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);

	if (err && (err != -ENOTCONN)) {
		LOG_WRN("Failed to disconnect peer (err=%d)", err);
	} else {
		LOG_INF("Disconnect requested for power down");
	}
}

static void disconnect_all_peers(void)
{
	bt_conn_foreach(BT_CONN_TYPE_ALL, disconnect_single, NULL);
}

static void finish_power_down(void)
{
	if (!atomic_get(&is_power_down)) {
		return;
	}

	allow_system_off();
}

static void quiesce_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);

	if (!atomic_get(&is_power_down) || (connection_count > 0)) {
		return;
	}

	LOG_INF("BT quiesce delay elapsed");
	finish_power_down();
}

static void schedule_finish_power_down(void)
{
	(void)k_work_reschedule(&quiesce_work, BT_QUIESCE_DELAY);
}

static void disconnect_timeout_fn(struct k_work *work)
{
	ARG_UNUSED(work);

	if (!atomic_get(&is_power_down) || (connection_count == 0)) {
		return;
	}

	LOG_WRN("Disconnect timeout, retrying (%u link(s) active)", connection_count);
	disconnect_all_peers();
	(void)k_work_reschedule(&disconnect_timeout, DISCONNECT_TIMEOUT);
}

static void handle_power_down(void)
{
	if (!atomic_cas(&is_power_down, 0, 1)) {
		return;
	}

	LOG_INF("Power down: active connections: %u", connection_count);

	if (connection_count == 0) {
		schedule_finish_power_down();
		return;
	}

	/* Block system off until peers disconnect and the stack is quiesced. */
	block_system_off();
	disconnect_all_peers();
	(void)k_work_reschedule(&disconnect_timeout, DISCONNECT_TIMEOUT);
}

static bool app_event_handler(const struct app_event_header *aeh)
{
	if (is_power_down_event(aeh)) {
		handle_power_down();

		return false;
	}

	if (is_wake_up_event(aeh)) {
		(void)atomic_set(&is_power_down, false);
		(void)k_work_cancel_delayable(&disconnect_timeout);
		(void)k_work_cancel_delayable(&quiesce_work);

		if (connection_count == 0) {
			allow_system_off();
		} else {
			block_system_off();
		}

		return false;
	}

	__ASSERT_NO_MSG(is_ble_peer_event(aeh));

	const struct ble_peer_event *event = cast_ble_peer_event(aeh);

	switch (event->state) {
	case PEER_STATE_CONNECTED:
		connection_count++;
		__ASSERT_NO_MSG(connection_count < UINT_MAX);
		keep_alive();
		block_system_off();

		if (atomic_get(&is_power_down)) {
			LOG_INF("New connection during power down, disconnecting");
			(void)k_work_cancel_delayable(&quiesce_work);
			disconnect_all_peers();
			(void)k_work_reschedule(&disconnect_timeout, DISCONNECT_TIMEOUT);
		}
		break;

	case PEER_STATE_DISCONNECTED:
		__ASSERT_NO_MSG(connection_count > 0);
		connection_count--;

		if (connection_count == 0) {
			(void)k_work_cancel_delayable(&disconnect_timeout);

			if (atomic_get(&is_power_down)) {
				LOG_INF("All peers disconnected, waiting for BT quiesce");
				schedule_finish_power_down();
			} else {
				allow_system_off();
			}
		}
		break;

	case PEER_STATE_SECURED:
	case PEER_STATE_CONN_FAILED:
	case PEER_STATE_DISCONNECTING:
		/* No action */
		break;

	default:
		__ASSERT_NO_MSG(false);
		break;
	}

	return false;
}

APP_EVENT_LISTENER(MODULE, app_event_handler);
APP_EVENT_SUBSCRIBE_EARLY(MODULE, power_down_event);
APP_EVENT_SUBSCRIBE(MODULE, ble_peer_event);
APP_EVENT_SUBSCRIBE(MODULE, wake_up_event);
