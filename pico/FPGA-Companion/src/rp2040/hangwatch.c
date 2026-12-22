/* Hang watch (diagnostic, 2026-11-07): the Pico 2 W froze within minutes of playing with a controller (Bluetooth and
 * on the cable), with nothing on the debug UART. This finds out what it is stuck on.
 *
 * A task just above idle priority counts a heartbeat every 100 ms. Every second a check looks at it; when it has not
 * moved for 3 s, every second (at most 20 times per hang) the check writes straight to the UART:
 *   - the tick count (does the scheduler still run?),
 *   - what was running when the check came, and where (PC, LR, PSR from its stack frame: look them up with addr2line
 *     in the .elf; PSR & 0x1ff is the exception that was interrupted, 0 = a task), and BASEPRI/PRIMASK there
 *     (interrupts masked?),
 *   - who holds the SPI bus, the SD card lock and the telnet mirror lock (a deadlock shows as holders waiting).
 * The check runs as an NMI (TIMER1 alarm 0 routed through the RP2350's NMI mask), because an ordinary timer interrupt
 * never got to run in two of the freezes: something spun with interrupts masked. Stack overflow, out-of-heap and hard
 * fault hooks print the same way. Raw UART writes, never printf: printf takes locks that a hung task may hold. */
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "hardware/uart.h"
#include "hardware/structs/timer.h"
#include "hardware/structs/m33_eppb.h"
#include "hardware/regs/intctrl.h"

SemaphoreHandle_t mcu_hw_spi_lock_handle(void);   /* mcu_hw.c */
SemaphoreHandle_t sdc_lock_handle(void);          /* sdc.c */
SemaphoreHandle_t telnetd_tee_lock_handle(void);  /* telnetd.c */

#define START_AFTER_MS 20000   /* boot (FPGA, card, WiFi) keeps tasks busy for a while */
#define STUCK_S        3
#define REPORTS_MAX    20
#define NMI_ALARM      0

static volatile uint32_t beat;
static uint32_t last_beat, stuck_s, reports;

static void raw(const char *s) {
  uart_puts(uart_get_instance(PICO_DEFAULT_UART), s);
}

static const char *holder(SemaphoreHandle_t m) {
  if(!m) return "?";
  TaskHandle_t t = xSemaphoreGetMutexHolderFromISR(m);
  return t ? pcTaskGetName(t) : "-";
}

static void nmi_arm(void) { timer1_hw->alarm[NMI_ALARM] = timer1_hw->timerawl + 1000000; }

static void check(uint32_t *frame) {
  uint32_t b = beat;
  if(b != last_beat) {
    if(stuck_s >= STUCK_S) raw("\r\nHANGWATCH: running again\r\n");
    last_beat = b;
    stuck_s = 0;
    reports = 0;
    return;
  }
  if(++stuck_s < STUCK_S || reports >= REPORTS_MAX) return;
  reports++;

  uint32_t basepri, primask;
  __asm volatile("mrs %0, basepri" : "=r"(basepri));
  __asm volatile("mrs %0, primask" : "=r"(primask));
  TaskHandle_t cur = xTaskGetCurrentTaskHandle();
  char line[240];
  snprintf(line, sizeof line,
           "\r\nHANGWATCH %lus: tick %lu, running '%s' pc %08lx lr %08lx psr %08lx basepri %02lx primask %lu, "
           "spi held by '%s', sd by '%s', tee by '%s'\r\n",
           (unsigned long)stuck_s, (unsigned long)xTaskGetTickCountFromISR(), cur ? pcTaskGetName(cur) : "?",
           (unsigned long)frame[6], (unsigned long)frame[5], (unsigned long)frame[7], (unsigned long)basepri,
           (unsigned long)primask, holder(mcu_hw_spi_lock_handle()), holder(sdc_lock_handle()),
           holder(telnetd_tee_lock_handle()));
  raw(line);
}

void __attribute__((used)) hangwatch_nmi(uint32_t *frame) {
  timer1_hw->intr = 1u << NMI_ALARM;  /* acknowledge, and come back in a second */
  nmi_arm();
  check(frame);
}

void __attribute__((naked)) isr_nmi(void) {
  __asm volatile(
      "mov r1, lr        \n"  /* EXC_RETURN bit 2: the frame is on the process (task) or the main stack */
      "movs r0, #4       \n"
      "tst r0, r1        \n"
      "beq 1f            \n"
      "mrs r0, psp       \n"
      "b hangwatch_nmi   \n"
      "1:                \n"
      "mrs r0, msp       \n"
      "b hangwatch_nmi   \n");
}

static void beat_task(void *p) {
  (void)p;
  vTaskDelay(pdMS_TO_TICKS(START_AFTER_MS));
  last_beat = beat;
  timer1_hw->inte |= 1u << NMI_ALARM;
  nmi_arm();
  eppb_hw->nmi_mask[0] |= 1u << TIMER1_IRQ_0;  /* not enabled in the NVIC: it only ever arrives as the NMI */
  raw("HANGWATCH: watching (NMI)\r\n");
  /* tools/patches/pio-usb-rx-bound.patch: the causes of the freezes, now cut short */
  extern volatile uint32_t pio_usb_rx_runaway, pio_usb_tx_stuck;
  uint32_t runaway = pio_usb_rx_runaway, stuck = pio_usb_tx_stuck;
  for(int n = 0;; n++) {
    beat++;
    if(pio_usb_rx_runaway != runaway && n % 10 == 0) {  /* at most once a second */
      runaway = pio_usb_rx_runaway;
      char line[80];
      snprintf(line, sizeof line, "HANGWATCH: PIO-USB receive ran away (cut short), %lu so far\r\n", (unsigned long)runaway);
      raw(line);
    }
    if(pio_usb_tx_stuck != stuck && n % 10 == 0) {
      stuck = pio_usb_tx_stuck;
      char line[80];
      snprintf(line, sizeof line, "HANGWATCH: PIO-USB send stuck (cut short), %lu so far\r\n", (unsigned long)stuck);
      raw(line);
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

void hangwatch_start(void) {
  xTaskCreate(beat_task, "hangwatch", 256, NULL, tskIDLE_PRIORITY + 1, NULL);
}

void vApplicationStackOverflowHook(TaskHandle_t t, char *name) {
  (void)t;
  char line[96];
  snprintf(line, sizeof line, "\r\nHANGWATCH: STACK OVERFLOW in task '%s'\r\n", name ? name : "?");
  raw(line);
  for(;;) tight_loop_contents();
}

/* A hard fault (bad pointer, corrupted stack, ...): the SDK's own handler just stops, silently. Print the stacked
 * registers and the fault status, then stop. Look up pc and lr in the .elf with addr2line. */
void __attribute__((used)) hangwatch_fault(uint32_t *f, uint32_t exc_return) {
  volatile uint32_t *scb = (volatile uint32_t *)0xE000ED28;  /* CFSR, HFSR, DFSR, MMFAR, BFAR */
  char line[220];
  snprintf(line, sizeof line,
           "\r\nHANGWATCH: HARD FAULT pc %08lx lr %08lx psr %08lx  r0 %08lx r1 %08lx r2 %08lx r3 %08lx r12 %08lx\r\n"
           "HANGWATCH: cfsr %08lx hfsr %08lx mmfar %08lx bfar %08lx exc_return %08lx sp %08lx\r\n",
           (unsigned long)f[6], (unsigned long)f[5], (unsigned long)f[7], (unsigned long)f[0], (unsigned long)f[1],
           (unsigned long)f[2], (unsigned long)f[3], (unsigned long)f[4], (unsigned long)scb[0], (unsigned long)scb[1],
           (unsigned long)scb[3], (unsigned long)scb[4], (unsigned long)exc_return, (unsigned long)f);
  raw(line);
  TaskHandle_t cur = xTaskGetCurrentTaskHandle();
  snprintf(line, sizeof line, "HANGWATCH: in task '%s'\r\n", cur ? pcTaskGetName(cur) : "?");
  raw(line);
  for(;;) tight_loop_contents();
}

void __attribute__((naked)) isr_hardfault(void) {
  __asm volatile(
      "mov r1, lr        \n"  /* EXC_RETURN: bit 2 says which stack the frame is on */
      "movs r0, #4       \n"
      "tst r0, r1        \n"
      "beq 1f            \n"
      "mrs r0, psp       \n"
      "b hangwatch_fault \n"
      "1:                \n"
      "mrs r0, msp       \n"
      "b hangwatch_fault \n");
}

void vApplicationMallocFailedHook(void) {
  TaskHandle_t cur = xTaskGetCurrentTaskHandle();
  char line[96];
  snprintf(line, sizeof line, "\r\nHANGWATCH: out of heap in task '%s'\r\n", cur ? pcTaskGetName(cur) : "?");
  raw(line);
}
