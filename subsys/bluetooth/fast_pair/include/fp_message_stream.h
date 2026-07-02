/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef _FP_MESSAGE_STREAM_H_
#define _FP_MESSAGE_STREAM_H_

#include <bluetooth/fast_pair/fast_pair.h>

/**
 * @defgroup fp_battery Fast Pair battery
 * @brief Internal API for Fast Pair battery module implementation
 *
 * Fast Pair battery module provides API for application to set battery data and for Fast Pair
 * subsystem to get battery data and use it when generating advertising data.
 *
 * @{
 */

#ifdef __cplusplus
extern "C" {
#endif

#define FP_REG_DATA_MESSAGE_STREAM_LEN	   3U
// #define MSG_STREAM_ADDITIONAL_DATA_MAX_LEN UINT8_MAX

enum message_stream_psm_state {
	FP_UNKNOWN,
	FP_READY,
	FP_UNAVAILABLE,
};

struct __attribute__((__packed__)) message_stream_psm {
	uint8_t state;
	uint16_t psm;
};

enum fp_msg_group {
	FP_DEVICE_INFORMATION_EVENT = 3,
	FP_DEVICE_ACTION_EVENT = 4,
	FP_ACKNOWLEDGEMENT = 0xff,
};

enum fp_device_information_code {
	FP_DEVICE_INFO_MODEL_ID = 0x01,
	FP_DEVICE_INFO_BLE_ADDRESS_UPDATED = 0x02,
	FP_DEVICE_INFO_BATTERY_UPDATED = 0x03,
	FP_DEVICE_INFO_PLATFORM_TYPE = 0x08,
};

enum fp_msg_code_acknowledgement {
	FP_MSG_CODE_ACK = 1,
	FP_MSG_CODE_NAK = 2,
};

struct __attribute__((__packed__)) message_stream {
	uint8_t msg_group;
	uint8_t msg_code;
	uint16_t additional_data_len;
	uint8_t additional_data[];
};

struct message_stream_psm fp_message_stream_psm_get(void);

int message_stream_notify_battery_updated();

#ifdef __cplusplus
}
#endif

/**
 * @}
 */

#endif /* _FP_MESSAGE_STREAM_H_ */
