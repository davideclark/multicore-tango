#ifndef BLE_LINK_H
#define BLE_LINK_H

#include <stdbool.h>
#include <stdint.h>

// BLE peripheral for the touchscreen: one serial-style GATT service (Nordic UART layout).
// The command shell (telnetd.c) reads and writes it like a socket. ble_link_init() runs from
// bluetooth_init(), after the other BTstack init and before hci_power_control(). The other
// calls are for the shell's thread; they never touch BTstack directly.

void ble_link_init(void);

// The name to advertise (scan response and GAP device name), at most 29 characters, and whether the system has been
// named (a flag in the advertisement). NULL or "" = "Amiga Tango Pico", unnamed. Any thread; applied on BTstack's.
void ble_link_set_name(const char *name, bool named);

// 0 while no client has subscribed; otherwise a number that changes with every new connection
uint32_t ble_link_session(void);

// Bytes the client wrote. Waits up to timeout_ms for the first byte; returns the count (0 on
// timeout, or when the connection ended meanwhile).
int ble_link_read(uint8_t *buf, int max, uint32_t timeout_ms);

// Queue bytes for the client (chunked to the negotiated MTU). Waits while the queue is full.
// Returns 0, or -1 if the connection is gone.
int ble_link_write(const void *buf, int len);

// Wait until everything queued has been handed to the radio (or timeout_ms passes).
void ble_link_flush(uint32_t timeout_ms);

#endif // BLE_LINK_H
