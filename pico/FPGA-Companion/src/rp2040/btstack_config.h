#ifndef _BTSTACK_CONFIG_H
#define _BTSTACK_CONFIG_H

// BTstack features that can be enabled
#define ENABLE_LOG_ERROR
// #define ENABLE_LOG_INFO
// #define ENABLE_LOG_DEBUG
#define ENABLE_PRINTF_HEXDUMP

// BTstack configuration. buffers, sizes, ...
#ifdef ENABLE_BLE_LINK
#define HCI_INCOMING_PRE_BUFFER_SIZE 8   // BLE long reads need at least 6, 8 keeps the alignment
#else
#define HCI_INCOMING_PRE_BUFFER_SIZE 4
#endif
#define HCI_OUTGOING_PRE_BUFFER_SIZE 4
#define HCI_ACL_CHUNK_SIZE_ALIGNMENT 4

#define NVM_NUM_LINK_KEYS 16

#define MAX_NR_HCI_CONNECTIONS 4
#define MAX_NR_HID_HOST_CONNECTIONS 4

#define MAX_NR_L2CAP_SERVICES  4
#define MAX_NR_L2CAP_CHANNELS  4

#define HCI_ACL_CHUNK_SIZE_ALIGNMENT 4
#define HCI_ACL_PAYLOAD_SIZE (1691 + 4)

// We don't give btstack a malloc, so use a fixed-size ATT DB.
// #define MAX_ATT_DB_SIZE 512

#ifdef ENABLE_BLE_LINK
// BLE peripheral for the touchscreen (one connection, one bonded peer)
#define ENABLE_LE_PERIPHERAL
#define ENABLE_LE_DATA_LENGTH_EXTENSION
#define MAX_NR_GATT_CLIENTS 1
#define MAX_NR_SM_LOOKUP_ENTRIES 3
#define MAX_NR_WHITELIST_ENTRIES 1
#define MAX_NR_LE_DEVICE_DB_ENTRIES 2
#define NVM_NUM_DEVICE_DB_ENTRIES 2
#define MAX_ATT_DB_SIZE 512
#ifdef ENABLE_BLE_SECURE
#define ENABLE_LE_SECURE_CONNECTIONS
#define ENABLE_MICRO_ECC_FOR_LE_SECURE_CONNECTIONS
#endif
#endif
#endif // _BTSTACK_CONFIG_H
