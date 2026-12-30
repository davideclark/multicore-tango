/*
 * telnetd — remote shell/console mirror on TCP port 23.
 */
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "lwip/sockets.h"
#include "lwip/netif.h"
#include "debug.h"
#include "telnetd.h"

#if defined(PICO_RP2040) || defined(PICO_RP2350)
#include "pico/stdio.h"
#include "pico/stdio/driver.h"
#include "sdc.h"
#include "disks.h"
#include "padmap.h"
#include "favs.h"
#include "lib.h"
#include "whdlaunch.h"
#include "hid.h"
#include "sysctrl.h"
#include "mcu_hw.h"
#include "menu.h"
#include "inifile.h"
#include "sysname.h"
#ifdef ACORN_TANGO
#include "acorn.h"
#include "rescue.h"
#include "picohalf.h"
#endif
#if (defined(PICO_RP2040) || defined(PICO_RP2350)) && defined(ENABLE_WIFI)
#include "wifi_ctl.h"
#endif
#include "fw_version.h"
#if defined(ENABLE_PPP_SERVER)
#include "ppp_port.h"
#endif
#if defined(ENABLE_BLUETOOTH)
#include "bluetooth.h"
#endif
#endif

#ifdef ENABLE_BLE_LINK
#include "ble_link.h"
/* "file descriptor" of the BLE session: tn_send() routes it to the GATT link, not a socket */
#define TN_FD_BLE       (-2)
#endif

#define TELNET_PORT     23
#define TEE_BUF_LEN     1024
#define SHELL_COMMAND_LEN 256
#if defined(PICO_RP2040) || defined(PICO_RP2350)
/* mount/save run FatFS in this task. save holds a FIL (with its 512 byte
 * sector buffer) while ini_selection_read() opens a second one plus a line
 * buffer; 768 words overflowed and crashed the Pico right after a save.
 * The OSD runs the same actions from menu_task with 4096 words. */
#define TELNETD_STACK_WORDS 2048
#else
#define TELNETD_STACK_WORDS 768
#endif

#if !defined(PICO_RP2040) && !defined(PICO_RP2350)
extern void shell_exe_cmd(unsigned char *cmd, int len);
extern int shell_set_echo(bool enabled);
#endif

#if defined(PICO_RP2040) || defined(PICO_RP2350)
#define TELNETD_IN_ISR() false
#else
#define TELNETD_IN_ISR() xPortIsInsideInterrupt()
#endif

/* ---- console tee ring (written from any thread that prints) ------------- */
static char     s_tee[TEE_BUF_LEN];
static volatile uint32_t s_tee_wr;        /* total bytes ever written  */
static uint32_t s_tee_rd;                 /* telnet thread's position  */
static SemaphoreHandle_t s_tee_lock;
static volatile bool s_client_up;

static void tee_write(const void *data, size_t size)
{
    const char *p = data;

    if (s_client_up && s_tee_lock && data && !TELNETD_IN_ISR()) {
        static char prev;
        xSemaphoreTake(s_tee_lock, portMAX_DELAY);
        for (size_t i = 0; i < size; i++) {
            if (p[i] == '\n' && prev != '\r')
                s_tee[s_tee_wr++ % TEE_BUF_LEN] = '\r';
            s_tee[s_tee_wr++ % TEE_BUF_LEN] = p[i];
            prev = p[i];
        }
        xSemaphoreGive(s_tee_lock);
    }
}

#if !defined(PICO_RP2040) && !defined(PICO_RP2350)
/* BL616 routes libc output through bflb_console_write(). */
extern ssize_t __real_bflb_console_write(const void *data, size_t size);

ssize_t __wrap_bflb_console_write(const void *data, size_t size)
{
    tee_write(data, size);
    return __real_bflb_console_write(data, size);
}
#else
static void pico_tee_out_chars(const char *data, int size)
{
    tee_write(data, (size_t)size);
}

static stdio_driver_t pico_tee_driver = {
    .out_chars = pico_tee_out_chars,
};
#endif

/* ---- helpers ------------------------------------------------------------- */
/* Set when a send errors or times out (SO_SNDTIMEO): the peer vanished
 * without closing (crashed client, port scanner) and its window filled.
 * tn_send goes no-op and session() bails, so the next client can connect. */
static bool s_peer_dead;

static int tn_send(int fd, const void *buf, int len)
{
    const char *p = buf;
#ifdef ENABLE_BLE_LINK
    if (fd == TN_FD_BLE)
        return ble_link_write(buf, len);
#endif
    while (len > 0 && !s_peer_dead) {
        int n = lwip_send(fd, p, len, 0);
        if (n <= 0) {
            s_peer_dead = true;
            return -1;
        }
        p += n;
        len -= n;
    }
    return s_peer_dead ? -1 : 0;
}

static void tn_puts(int fd, const char *s)
{
    tn_send(fd, s, (int)strlen(s));
}

#if (defined(PICO_RP2040) || defined(PICO_RP2350)) && defined(ENABLE_WIFI)
/* output callback for the 'wifi' command, which does not know about sockets */
static void tn_wifi_out(void *ctx, const char *s)
{
    tn_puts((int)(intptr_t)ctx, s);
}
#endif

#if defined(PICO_RP2040) || defined(PICO_RP2350)
SemaphoreHandle_t telnetd_tee_lock_handle(void) { return s_tee_lock; }  /* rp2040/hangwatch.c */

/* the same for the My disks commands (disks.c) */
static void tn_disks_out(void *ctx, const char *s)
{
    tn_puts((int)(intptr_t)ctx, s);
}
#endif

#if !defined(PICO_RP2040) && !defined(PICO_RP2350)
static void telnetd_execute_command(uint8_t *command, size_t *length)
{
    /* an empty line still goes to the shell: that is what redraws the prompt */
    command[(*length)++] = '\r';
    command[(*length)++] = '\n';
    command[*length] = '\0';
    /* the shell would echo the whole line again; we already echoed it live */
    shell_set_echo(false);
    shell_exe_cmd(command, *length);
    shell_set_echo(true);
    *length = 0;
}
#else
/* Minimal remote-control command set for the Pico/Pico-W builds, which have
 * no onboard shell. Drives follow the same index the core's own XML config
 * uses for its Fileselector entries (for NanoMig: 0-3 = DF0:-DF3:, 4 = DH0:,
 * 5 = DH1:) so these line up with what the OSD already shows.
 * mount/eject reuse sdc_set_default()+sdc_image_open(), the same pair the
 * ini-file loader uses for "driveN="/"imageN=" entries at boot; reset reuses
 * sys_run_action_by_name(), the same path the OSD's own menu actions use. */
/* true if the core's menu offers value for option id (list entry, toggle
 * state or range), so 'set' can't leave the OSD on a value it can't draw */
static bool option_value_valid(const config_menu_t *menu, unsigned char id, int value)
{
    for (const config_menu_entry_t *e = menu ? menu->entries : NULL; e; e = e->next) {
        switch (e->type) {
        case CONFIG_MENU_ENTRY_MENU:
            if (option_value_valid(e->menu, id, value))
                return true;
            break;
        case CONFIG_MENU_ENTRY_LIST:
            if (e->list->id == id)
                for (const config_listentry_t *le = e->list->listentries; le; le = le->next)
                    if (le->value == value)
                        return true;
            break;
        case CONFIG_MENU_ENTRY_TOGGLE:
            if (e->toggle->id == id && (value == 0 || value == 1))
                return true;
            break;
        case CONFIG_MENU_ENTRY_RANGE:
            if (e->range->id == id && value >= e->range->min && value <= e->range->max)
                return true;
            break;
        }
    }
    return false;
}

/* 'menu': every core option the launchers may set, one line each, tab separated:
 *   <id> <tab> <submenu> <tab> <label> <tab> <reset: 1 if the OSD resets on a change> <tab> <value>=<label>|...
 * A toggle is listed as 0=Off|1=On, a range as min..max. From the core's own menu (the flashed core), so a
 * launcher's machine editor always offers what this core has. Ends with "end". */
static void menu_print(int fd, const config_menu_t *menu, const char *where)
{
    char line[64];
    for (const config_menu_entry_t *e = menu ? menu->entries : NULL; e; e = e->next) {
        unsigned char id = 0;
        const char *label = NULL;
        const config_action_t *action = NULL;
        switch (e->type) {
        case CONFIG_MENU_ENTRY_MENU:
            menu_print(fd, e->menu, e->menu->label ? e->menu->label : "");
            continue;
        case CONFIG_MENU_ENTRY_LIST:
            id = e->list->id; label = e->list->label; action = e->list->action;
            break;
        case CONFIG_MENU_ENTRY_TOGGLE:
            id = e->toggle->id; label = e->toggle->label; action = e->toggle->action;
            break;
        case CONFIG_MENU_ENTRY_RANGE:
            id = e->range->id; label = e->range->label;
            break;
        default:
            continue;
        }
        if (!id || id == 'R')
            continue;
        snprintf(line, sizeof(line), "%c\t", id);
        tn_puts(fd, line);
        tn_puts(fd, where);
        tn_puts(fd, "\t");
        tn_puts(fd, label ? label : "");
        tn_puts(fd, action && action->name && !strcasecmp(action->name, "reset") ? "\t1\t" : "\t0\t");
        if (e->type == CONFIG_MENU_ENTRY_LIST) {
            for (const config_listentry_t *le = e->list->listentries; le; le = le->next) {
                snprintf(line, sizeof(line), "%d=", le->value);
                tn_puts(fd, line);
                tn_puts(fd, le->label ? le->label : "");
                if (le->next)
                    tn_puts(fd, "|");
            }
        } else if (e->type == CONFIG_MENU_ENTRY_TOGGLE) {
            tn_puts(fd, "0=Off|1=On");
        } else {
            snprintf(line, sizeof(line), "%d..%d", e->range->min, e->range->max);
            tn_puts(fd, line);
        }
        tn_puts(fd, "\r\n");
    }
}

static void pico_execute_command(int fd, uint8_t *command, size_t *length)
{
    command[*length] = '\0';
    tn_puts(fd, "\r\n");      /* end the echoed line, as a terminal does on Enter */

    char verb[16] = { 0 };
    int drive = -1;
    char name[160] = { 0 };
    int n = sscanf((char *)command, "%15s %d %159s", verb, &drive, name);

    if (n < 1) {
        /* blank line: just redraw the prompt */
    } else if (!strcasecmp(verb, "mount")) {
        /* the filename is the rest of the line: most game names contain
         * spaces, which the %159s above stops at */
        int off = 0;
        sscanf((char *)command, "%*s %*d %n", &off);
        size_t len = off ? strlen((char *)command + off) : 0;
        while (len && command[off + len - 1] == ' ')
            len--;
        if (n < 3 || len == 0) {
            tn_puts(fd, "usage: mount <drive> <filename>\r\n");
        } else if (drive < 0 || drive >= MAX_DRIVES) {
            tn_puts(fd, "ERROR: no such drive (try 'help')\r\n");
        } else if (len >= sizeof(name)) {
            tn_puts(fd, "ERROR: filename too long\r\n");
        } else {
            memcpy(name, command + off, len);
            name[len] = '\0';
            char path[sizeof(CARD_MOUNTPOINT) + sizeof(name)];
            snprintf(path, sizeof(path), CARD_MOUNTPOINT "/%s", name);
            sdc_set_default(drive, path);
            /* sdc_image_open() frees the drive's stored name before it uses
             * its argument, so it must be given a copy (as sdc_mount_defaults
             * does), or it reads freed memory and keeps a garbage name */
            const char *stored = sdc_get_image_name(drive);
            char local_name[sizeof(name)];
            snprintf(local_name, sizeof(local_name), "%s", stored ? stored : "");
            if (local_name[0] && sdc_image_open(drive, local_name) == 0)
                tn_puts(fd, "OK\r\n");
            else
                tn_puts(fd, "ERROR: mount failed\r\n");
        }
    } else if (!strcasecmp(verb, "eject")) {
        if (n < 2) {
            tn_puts(fd, "usage: eject <drive>\r\n");
        } else if (drive < 0 || drive >= MAX_DRIVES) {
            tn_puts(fd, "ERROR: no such drive (try 'help')\r\n");
        } else {
            sdc_image_open(drive, NULL);
            /* C64: drive 1 is the cartridge slot. The core has copied the cartridge into its memory, so it only goes
             * with the menu's "Detach Cartridge + Reset". No other core has an action of this name. */
            if (drive == 1 && config_get_action("detach_reset"))
                sys_run_action_by_name("detach_reset");
            tn_puts(fd, "OK\r\n");
        }
    } else if (!strcasecmp(verb, "reset")) {
        /* 'reset hold' keeps the Amiga in reset while options change (a
         * running program crashes when its CPU, memory or Kickstart change
         * under it), 'reset release' lets it boot. Same R line the core's
         * reset action pulses. */
        char arg[16] = { 0 };
        sscanf((char *)command, "%*s %15s", arg);
        if (!arg[0]) {
            sys_run_action_by_name("reset");
            tn_puts(fd, "OK\r\n");
        } else if (!strcasecmp(arg, "hold")) {
            sys_set_val('R', 1);
            sdc_amiga_held = 1;   /* disks swapped now need no empty gap (sdc.c) */
            padmap_clear_all();   /* Play starts here: no game keeps the last one's pad mapping */
            tn_puts(fd, "OK\r\n");
        } else if (!strcasecmp(arg, "release")) {
            sys_set_val('R', 0);
            sdc_amiga_held = 0;
            tn_puts(fd, "OK\r\n");
        } else {
            tn_puts(fd, "usage: reset [hold|release]\r\n");
        }
    } else if (!strcasecmp(verb, "save")) {
        /* the OSD's "Save settings" button runs this same core action.
         * 'save quiet' (amiga-tango, 2026-12-19): the same file written without the OSD's "Settings saved" box,
         * which would cover the picture and take the pad's input for 2 s; every Play ends with it, while the
         * Amiga is still held in reset, so a power-on starts the last game played. */
        char arg[16] = { 0 };
        sscanf((char *)command, "%*s %15s", arg);
        config_action_t *save = config_get_action("save");
        const char *file = NULL;
        for (config_action_command_t *c = save ? save->commands : NULL; c && !file; c = c->next)
            if (c->code == CONFIG_ACTION_COMMAND_SAVE) file = c->filename;
        if (!save) {
            tn_puts(fd, "ERROR: this core has no save action\r\n");
        } else if (!strcasecmp(arg, "quiet")) {
            if (file && inifile_write((char *)menu_cfgsel_save_name(file)) == 0)
                tn_puts(fd, "OK\r\n");
            else
                tn_puts(fd, "ERROR: settings not saved\r\n");
        } else if (arg[0]) {
            tn_puts(fd, "usage: save [quiet]\r\n");
        } else {
            sys_run_action_by_name("save");
            tn_puts(fd, "OK\r\n");
        }
    } else if (!strcasecmp(verb, "set")) {
        /* core options by their menu id, e.g. 'set C 3' (NanoMig: AGA) or
         * 'set D 1' (2 drives). menu_set_value() is what the ini loader
         * uses, so the OSD and 'save' see the change. Runs no action, so
         * send 'reset' afterwards where the OSD would reset. */
        char id = 0;
        int value = 0;
        int m = sscanf((char *)command, "%*s %c %d", &id, &value);
        if (m <= 0) {
            char line[8];
            for (menu_variable_t *v = menu_get_variables(); v; v = v->next) {
                if (v->id == 'R')
                    continue;
                snprintf(line, sizeof(line), "%c=%d ", v->id, v->value);
                tn_puts(fd, line);
            }
            tn_puts(fd, "\r\n");
        } else if (m == 1) {
            tn_puts(fd, "usage: set [<option> <value>]\r\n");
        } else if ((id == 'T' || id == 'Z') && value == 0 && cfg && !option_value_valid(cfg->menu, (unsigned char)id, 0) && acorn_a500()) {
            /* multicore-tango: the Amiga 500 core is always a 68000 without turbo and has no such options; the launchers' Play sends them */
            tn_puts(fd, "OK\r\n");
        } else if (!cfg || !option_value_valid(cfg->menu, (unsigned char)id, value)) {
            tn_puts(fd, "ERROR: no such option or value\r\n");
        } else {
            menu_set_value((unsigned char)id, (int8_t)value);
            tn_puts(fd, "OK\r\n");
        }
    } else if (!strcasecmp(verb, "menu")) {
        if (cfg)
            menu_print(fd, cfg->menu, "");
        tn_puts(fd, "end\r\n");
    } else if (!strcasecmp(verb, "version")) {
        char line[96];
        snprintf(line, sizeof(line), "firmware: %s (built %s)\r\n",
                 FW_GIT_VERSION, FW_BUILD_TIME);
        tn_puts(fd, line);
#ifdef ACORN_TANGO
        pico_half_report(line, sizeof(line));
        tn_puts(fd, line);
#endif
        if (cfg && cfg->name) {
            snprintf(line, sizeof(line), "core: %s (config version %d)\r\n",
                     cfg->name, cfg->version);
            tn_puts(fd, line);
        }
        /* the live FreeRTOS heap (a fixed array; the linker's RAM figure says nothing about
         * how much of it is free) and the saved WiFi networks, for before/after comparisons */
        snprintf(line, sizeof(line), "heap: %u free, %u lowest ever, of %u bytes\r\n",
                 (unsigned)xPortGetFreeHeapSize(), (unsigned)xPortGetMinimumEverFreeHeapSize(),
                 (unsigned)configTOTAL_HEAP_SIZE);
        tn_puts(fd, line);
        snprintf(line, sizeof(line), "wifi networks in config.ini: %d\r\n",
                 inifile_config_num_entries("wifi", "ssid"));
        tn_puts(fd, line);
#if defined(ENABLE_PPP_SERVER)
        ppp_port_status(line, sizeof(line) - 2);
        strcat(line, "\r\n");
        tn_puts(fd, line);
#endif
#if defined(ENABLE_WIFI)
    } else if (!strcasecmp(verb, "wifi")) {
        /* the rest of the line after the word "wifi" */
        const char *args = (const char *)command;
        while (*args == ' ')
            args++;
        args += strlen(verb);
        wifi_ctl_command(args, tn_wifi_out, (void *)(intptr_t)fd);
#endif
#if defined(ENABLE_BLUETOOTH) && defined(ENABLE_WIFI)
    } else if (!strcasecmp(verb, "bt")) {
        /* controllers: bt [list|scan|disconnect <id>] (bluetooth.c) */
        const char *args = (const char *)command;
        while (*args == ' ')
            args++;
        args += strlen(verb);
        bluetooth_command(args, tn_wifi_out, (void *)(intptr_t)fd);
#endif
    } else if (!strcasecmp(verb, "ls") || !strcasecmp(verb, "newdisk")) {
        /* My disks (disks.c): the rest of the line is a folder or a disk name, spaces and all */
        const char *args = (const char *)command;
        while (*args == ' ')
            args++;
        args += strlen(verb);
        if (!strcasecmp(verb, "ls"))
            disks_ls(args, tn_disks_out, (void *)(intptr_t)fd);
        else
            disks_new(args, tn_disks_out, (void *)(intptr_t)fd);
    } else if (!strcasecmp(verb, "key")) {
        /* the screens' on-screen Amiga keyboard (hid.c): key <usage hex> down|up|tap, key release */
        unsigned int usage = 0;
        char act[8] = "";
        int m = sscanf((char *)command, "%*s %x %7s", &usage, act);
        if (m == 0 && strstr((char *)command, "release")) {
            char line[24];
            snprintf(line, sizeof(line), "OK %d released\r\n", hid_key_release_all());
            tn_puts(fd, line);
        } else {
            int a = !strcasecmp(act, "down") ? HID_KEY_DOWN : !strcasecmp(act, "up") ? HID_KEY_UP
                    : !strcasecmp(act, "tap") ? HID_KEY_TAP : -1;
            if (m != 2 || a < 0 || usage > 0xff)
                tn_puts(fd, "usage: key <usage hex> down|up|tap, key release\r\n");
            else if (hid_key((uint8_t)usage, a) < 0)
                tn_puts(fd, "ERROR: not a key\r\n");
            else
                tn_puts(fd, "OK\r\n");
        }
#ifdef ACORN_TANGO
    } else if (!strcasecmp(verb, "keyboard")) {
        char arg[16] = { 0 }, line[120];
        sscanf((char *)command, "%*s %15s", arg);
        acorn_keys_cmd(arg, line, sizeof(line));
        tn_puts(fd, line);
    } else if (!strcasecmp(verb, "machine")) {
        char arg[16] = { 0 };
        static char line[600];   /* with the start's trace (acorn.c); one shell task only */
        sscanf((char *)command, "%*s %15s", arg);
        acorn_machine_cmd(arg, line, sizeof(line));
        tn_puts(fd, line);
        if (arg[0] && !strncmp(line, "OK", 2))
            acorn_machine_switch();
    } else if (!strcasecmp(verb, "rescue")) {
        char arg[16] = { 0 }, line[100];
        sscanf((char *)command, "%*s %15s", arg);
        bool go = acorn_rescue_cmd(arg, line, sizeof(line));
        tn_puts(fd, line);
        if (go) acorn_machine_switch();
    } else if (!strcasecmp(verb, "flash")) {
        static char line[300];
        const char *a = strchr((char *)command, ' ');
        rescue_flash_cmd(a ? a + 1 : "", line, sizeof(line));
        tn_puts(fd, line);
    } else if (!strcasecmp(verb, "update")) {
        static char line[700];
        const char *a = strchr((char *)command, ' ');
        bool go = update_cmd(a ? a + 1 : "", line, sizeof(line));
        tn_puts(fd, line);
        if (go) acorn_machine_switch();
    } else if (!strcasecmp(verb, "usb")) {
        static char line[600];
        const char *a = strchr((char *)command, ' ');
        usbstick_cmd(a ? a + 1 : "", line, sizeof(line));
        tn_puts(fd, line);
#endif
    } else if (!strcasecmp(verb, "name")) {
        /* the system's name (sysname.c): 'name' shows it, 'name "Lounge Amiga"' (quotes optional) sets it,
         * saved in config.ini as [NETWORK] NAME and HOSTNAME (lounge-amiga) and applied to mDNS and
         * Bluetooth at once. The screens' first-run page sends this. */
        const char *a = (const char *)command;
        while (*a == ' ')
            a++;
        a += strlen(verb);
        while (*a == ' ')
            a++;
        char want[48];
        size_t len = strlen(a);
        while (len && a[len - 1] == ' ')
            len--;
        if (len >= 2 && a[0] == '"' && a[len - 1] == '"') {
            a++;
            len -= 2;
        }
        char line[128];
        if (!len) {
            char d[SYSNAME_MAX + 1], h[SYSNAME_HOST_MAX + 1];
            sysname_get(d, h);
            snprintf(line, sizeof(line), "name: %s\r\nhost: %s\r\n", d[0] ? d : "(none)", h);
            tn_puts(fd, line);
        } else if (len >= sizeof(want)) {
            tn_puts(fd, "ERROR: name too long\r\n");
        } else {
            memcpy(want, a, len);
            want[len] = '\0';
            char err[64];
            if (sysname_set(want, err, sizeof(err)) == 0) {
                char h[SYSNAME_HOST_MAX + 1];
                sysname_get(NULL, h);
                snprintf(line, sizeof(line), "OK host %s\r\n", h);
                tn_puts(fd, line);
            } else {
                snprintf(line, sizeof(line), "ERROR: %s\r\n", err);
                tn_puts(fd, line);
            }
        }
    } else if (!strcasecmp(verb, "padmap")) {
        /* pad buttons mapped to keys or joystick actions, per game and Amiga port (padmap.c) */
        const char *args = (const char *)command;
        while (*args == ' ')
            args++;
        args += strlen(verb);
        padmap_command(args, tn_disks_out, (void *)(intptr_t)fd);
    } else if (!strcasecmp(verb, "fav")) {
        /* favourite titles, shared by every client (favs.c): fav [add|remove <section>/<number>] */
        const char *args = (const char *)command;
        while (*args == ' ')
            args++;
        args += strlen(verb);
        favs_command(args, tn_disks_out, (void *)(intptr_t)fd);
    } else if (!strcasecmp(verb, "lib")) {
        /* the master title list on the card, written only here (lib.c) */
        const char *args = (const char *)command;
        while (*args == ' ')
            args++;
        args += strlen(verb);
        lib_command(args, tn_disks_out, (void *)(intptr_t)fd);
    } else if (!strcasecmp(verb, "whd")) {
        /* the WHDLoad launch floppy (whdlaunch.c): whd <drawer> <slave> [<arg>...] */
        const char *args = (const char *)command;
        while (*args == ' ')
            args++;
        args += strlen(verb);
        whdlaunch_command(args, tn_disks_out, (void *)(intptr_t)fd);
    } else if (!strcasecmp(verb, "whddone")) {
        /* a slave update floppy's done marker (whdlaunch.c): whddone <floppy> */
        const char *args = (const char *)command;
        while (*args == ' ')
            args++;
        args += strlen(verb);
        whdlaunch_done_command(args, tn_disks_out, (void *)(intptr_t)fd);
    } else if (!strcasecmp(verb, "drives")) {
        disks_drives(tn_disks_out, (void *)(intptr_t)fd);
    } else if (!strcasecmp(verb, "reboot")) {
        /* same as holding S1 for 2s: mcu_hw_reset() also leaves the access
         * point first, so the reconnect after the restart isn't refused */
        tn_puts(fd, "OK, rebooting\r\n");
        vTaskDelay(pdMS_TO_TICKS(100));   /* let the reply go out */
#ifdef ENABLE_BLE_LINK
        if (fd == TN_FD_BLE) {
            ble_link_flush(1000);         /* the reply must reach the radio before we restart */
            vTaskDelay(pdMS_TO_TICKS(300));
        } else
#endif
        lwip_close(fd);
        mcu_hw_reset();
    } else if (!strcasecmp(verb, "help") || !strcmp(verb, "?")) {
        tn_puts(fd, "commands: mount <drive> <file>, eject <drive>, reset [hold|release],\r\n"
                    "          save [quiet], set [<option> <value>], version, reboot,\r\n"
                    "          name [\"<system name>\"],\r\n"
                    "          wifi [status|list|scan|add|forget|connect|join],\r\n"
                    "          bt [list|scan|disconnect <id>],\r\n"
                    "          ls [<folder>], drives, newdisk <name>,\r\n"
                    "          key <usage hex> down|up|tap, key release,\r\n"
                    "          padmap [set|clear|load|save ...],\r\n"
                    "          fav [add|remove <section>/<number>],\r\n"
                    "          whd <drawer> <slave> [<arg>...], whddone <floppy>\r\n");
        tn_puts(fd, "  reset = reset the Amiga, reboot = restart the companion\r\n");
        tn_puts(fd, "drives (NanoMig): 0-3 = DF0:-DF3:  4 = DH0:  5 = DH1:\r\n");
    } else {
        tn_puts(fd, "ERROR: unknown command (try 'help')\r\n");
    }

    tn_puts(fd, "> ");
    *length = 0;
}
#endif

/* ---- session ------------------------------------------------------------- */
static void session(int fd)
{
    uint8_t command[SHELL_COMMAND_LEN];
    size_t command_length = 0;
    bool telnet_command = false;
    bool telnet_option = false;
#if defined(PICO_RP2040) || defined(PICO_RP2350)
    bool last_was_cr = false;
#endif

    s_peer_dead = false;
    /* char-at-a-time: WILL ECHO, WILL SGA, DO SGA */
    static const uint8_t nego[] = { 255, 251, 1, 255, 251, 3, 255, 253, 3 };
    tn_send(fd, nego, sizeof(nego));
    tn_puts(fd, "\r\nMiSTle FPGA Companion monitor\r\n");
#if defined(PICO_RP2040) || defined(PICO_RP2350)
    tn_puts(fd, "type 'help' for commands\r\n> ");
#endif

    xSemaphoreTake(s_tee_lock, portMAX_DELAY);
    s_tee_rd = s_tee_wr;               /* drop the backlog, mirror from here on */
    xSemaphoreGive(s_tee_lock);

    for (;;) {
        if (s_peer_dead)
            return;                        /* send timed out/failed */
#if defined(PICO_RP2040) || defined(PICO_RP2350)
        /* Poll input so a receive timeout cannot be confused with a socket error. */
        uint8_t ch;
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(fd, &readfds);
        struct timeval rtv = { .tv_sec = 0, .tv_usec = 50 * 1000 };
        int ready = lwip_select(fd + 1, &readfds, NULL, NULL, &rtv);
        if (ready < 0) {
            debugf("TELNET: select failed (errno=%d)", errno);
            return;
        }

        if (ready > 0) {
            int r = lwip_recv(fd, &ch, 1, 0);
            if (r == 0)
                return;                    /* closed */
            if (r < 0) {
                debugf("TELNET: recv failed (errno=%d)", errno);
                return;                     /* reset/keepalive-reaped */
            }
            if (telnet_option) {
                telnet_option = false;
            } else if (telnet_command) {
                telnet_command = false;
                telnet_option = ch >= 251 && ch <= 254;
            } else if (ch == 255) {
                telnet_command = true;
            } else if (ch == '\r' || ch == '\n') {
#if !defined(PICO_RP2040) && !defined(PICO_RP2350)
                telnetd_execute_command(command, &command_length);
#else
                /* Telnet sends CRLF for Enter: '\r' executes the line, and the
                 * paired '\n' right behind it must be swallowed, not treated
                 * as a second (empty) line - otherwise every Enter runs the
                 * command twice and reprints the prompt an extra time. A
                 * lone '\n' with no preceding '\r' (raw LF-only client) still
                 * executes normally. */
                if (ch == '\n' && last_was_cr) {
                    last_was_cr = false;
                } else {
                    last_was_cr = (ch == '\r');
                    pico_execute_command(fd, command, &command_length);
                }
#endif
            } else if (ch == '\b' || ch == 127) {
                if (command_length > 0) {
                    command_length--;
                    tn_puts(fd, "\b \b");
                }
            } else if (ch >= 32 && ch < 127 && command_length < sizeof(command) - 3) {
                command[command_length++] = ch;
                /* we announced WILL ECHO, so the client shows nothing itself */
                tn_send(fd, &ch, 1);
            }
        }
#else
        uint8_t ch;
        int r = lwip_recv(fd, &ch, 1, 0);
        if (r == 0)
            return;                        /* closed */
        if (r < 0 && errno != EWOULDBLOCK && errno != EAGAIN)
            return;                        /* reset/keepalive-reaped, not the 50 ms poll */
        if (r > 0) {
            if (telnet_option) {
                telnet_option = false;
            } else if (telnet_command) {
                telnet_command = false;
                telnet_option = ch >= 251 && ch <= 254;
            } else if (ch == 255) {
                telnet_command = true;
            } else if (ch == '\r' || ch == '\n') {
                telnetd_execute_command(command, &command_length);
            } else if (ch == '\b' || ch == 127) {
                if (command_length > 0) {
                    command_length--;
                    tn_puts(fd, "\b \b");
                }
            } else if (ch >= 32 && ch < 127 && command_length < sizeof(command) - 3) {
                command[command_length++] = ch;
                tn_send(fd, &ch, 1);
            }
        }
#endif
        {
            /* drain the console tee */
            for (;;) {
                char out[128];
                int len = 0;
                xSemaphoreTake(s_tee_lock, portMAX_DELAY);
                if (s_tee_wr - s_tee_rd > TEE_BUF_LEN)
                    s_tee_rd = s_tee_wr - TEE_BUF_LEN;   /* dropped */
                while (s_tee_rd < s_tee_wr && len < (int)sizeof(out)) {
                    out[len++] = s_tee[s_tee_rd % TEE_BUF_LEN];
                    s_tee_rd++;
                }
                xSemaphoreGive(s_tee_lock);
                if (!len)
                    break;
                tn_send(fd, out, len);
            }
        }
    }
}

#ifdef ENABLE_BLE_LINK
/* The BLE session, served from the telnet thread: one shell, so a BLE command and a telnet
 * command can never interleave on the Amiga, and no second task (and stack) is needed. It runs
 * in the gaps between accept() checks, and from the start: BLE works with no WiFi at all. */
static void ble_poll(void)
{
    static uint8_t command[SHELL_COMMAND_LEN];
    static size_t command_length;
    static uint32_t session_seen;
    static bool last_was_cr;

    uint32_t now = ble_link_session();
    if (!now) {
        session_seen = 0;
        vTaskDelay(pdMS_TO_TICKS(30));
        return;
    }
    if (now != session_seen) {              /* a new connection: fresh line, banner and prompt */
        session_seen = now;
        command_length = 0;
        last_was_cr = false;
        tn_puts(TN_FD_BLE, "\r\nMiSTle FPGA Companion monitor\r\n> ");
    }

    uint8_t in[32];
    int n = ble_link_read(in, sizeof(in), 30);
    for (int i = 0; i < n; i++) {
        uint8_t ch = in[i];
        if (ch == '\r' || ch == '\n') {
            if (ch == '\n' && last_was_cr) {      /* the LF of a CRLF pair */
                last_was_cr = false;
            } else {
                last_was_cr = (ch == '\r');
                pico_execute_command(TN_FD_BLE, command, &command_length);
            }
            continue;
        }
        last_was_cr = false;
        if (ch == '\b' || ch == 127) {
            if (command_length > 0)
                command_length--;
        } else if (ch >= 32 && ch < 127 && command_length < sizeof(command) - 3) {
            command[command_length++] = ch;         /* no echo: the client keeps its own line */
        }
    }
}
#define BLE_POLL() ble_poll()
#else
#define BLE_POLL() ((void)0)
#endif

#if defined(PICO_RP2040) || defined(PICO_RP2350)
/* ---- several telnet sessions, one shell (amiga-tango, 2026-12-07) ---------
 * Up to TN_MAX_SESSIONS clients at once (the web launcher, screens over WiFi, a person), all served from this one
 * task: a command still runs to its end before the next, from whichever session, so two launches can never interleave
 * on the Amiga. The BLE link is served on every pass too (it used to wait until no telnet client was connected, so an
 * open web launcher starved the screens' Bluetooth). A session that sends "quiet" gets no console messages mirrored
 * into it (the clients' replies were spoilt by them); a person's session mirrors the console as before. */
#define TN_MAX_SESSIONS 4

typedef struct {
    int fd;                             /* -1: free */
    uint8_t command[SHELL_COMMAND_LEN];
    size_t len;
    bool tcmd, topt, last_cr, quiet;
    uint32_t tee_rd;                    /* this session's place in the console tee */
} tn_session_t;

static tn_session_t s_sess[TN_MAX_SESSIONS];

static void tn_tee_state(void)
{
    bool up = false;
    for (int i = 0; i < TN_MAX_SESSIONS; i++)
        if (s_sess[i].fd >= 0 && !s_sess[i].quiet)
            up = true;
    s_client_up = up;
}

static void tn_close(tn_session_t *s)
{
    lwip_close(s->fd);
    s->fd = -1;
    tn_tee_state();
    debugf("TELNET: CLIENT DISCONNECTED");
}

static void tn_open(int fd)
{
    tn_session_t *s = NULL;
    for (int i = 0; i < TN_MAX_SESSIONS; i++)
        if (s_sess[i].fd < 0) { s = &s_sess[i]; break; }
    if (!s) {
        s_peer_dead = false;
        tn_puts(fd, "\r\nERROR: busy, too many telnet sessions\r\n");
        lwip_close(fd);
        return;
    }
    memset(s, 0, sizeof(*s));
    s->fd = fd;
    s_peer_dead = false;
    static const uint8_t nego[] = { 255, 251, 1, 255, 251, 3, 255, 253, 3 };   /* WILL ECHO, WILL SGA, DO SGA */
    tn_send(fd, nego, sizeof(nego));
    tn_puts(fd, "\r\nMiSTle FPGA Companion monitor\r\ntype 'help' for commands\r\n> ");
    xSemaphoreTake(s_tee_lock, portMAX_DELAY);
    s->tee_rd = s_tee_wr;               /* mirror from here on */
    xSemaphoreGive(s_tee_lock);
    tn_tee_state();
    debugf("TELNET: CLIENT CONNECTED");
    if (s_peer_dead)
        tn_close(s);
}

/* a whole line from this session */
static void tn_line(tn_session_t *s)
{
    s->command[s->len] = '\0';
    if (!strcasecmp((char *)s->command, "quiet")) {   /* no console messages in this session's replies */
        s->quiet = true;
        s->len = 0;
        tn_tee_state();
        tn_puts(s->fd, "\r\nOK quiet\r\n> ");
        return;
    }
    pico_execute_command(s->fd, s->command, &s->len);
}

static void tn_input(tn_session_t *s)
{
    uint8_t in[64];
    int r = lwip_recv(s->fd, in, sizeof(in), 0);
    if (r <= 0) {                       /* closed, reset or keepalive-reaped */
        tn_close(s);
        return;
    }
    s_peer_dead = false;
    for (int i = 0; i < r && !s_peer_dead; i++) {
        uint8_t ch = in[i];
        if (s->topt) {
            s->topt = false;
        } else if (s->tcmd) {
            s->tcmd = false;
            s->topt = ch >= 251 && ch <= 254;
        } else if (ch == 255) {
            s->tcmd = true;
        } else if (ch == '\r' || ch == '\n') {
            /* Telnet sends CRLF for Enter: the '\n' behind a '\r' is swallowed; a lone '\n' runs the line */
            if (ch == '\n' && s->last_cr) {
                s->last_cr = false;
            } else {
                s->last_cr = (ch == '\r');
                tn_line(s);
            }
        } else if (ch == '\b' || ch == 127) {
            if (s->len > 0) {
                s->len--;
                tn_puts(s->fd, "\b \b");
            }
        } else if (ch >= 32 && ch < 127 && s->len < sizeof(s->command) - 3) {
            s->command[s->len++] = ch;
            tn_send(s->fd, &ch, 1);     /* we announced WILL ECHO */
        }
    }
    if (s_peer_dead)
        tn_close(s);
}

static void tn_tee(tn_session_t *s)
{
    if (s->quiet)
        return;
    s_peer_dead = false;
    for (;;) {
        char out[128];
        int len = 0;
        xSemaphoreTake(s_tee_lock, portMAX_DELAY);
        if (s_tee_wr - s->tee_rd > TEE_BUF_LEN)
            s->tee_rd = s_tee_wr - TEE_BUF_LEN;          /* dropped */
        while (s->tee_rd < s_tee_wr && len < (int)sizeof(out)) {
            out[len++] = s_tee[s->tee_rd % TEE_BUF_LEN];
            s->tee_rd++;
        }
        xSemaphoreGive(s_tee_lock);
        if (!len)
            break;
        tn_send(s->fd, out, len);
        if (s_peer_dead) {
            tn_close(s);
            return;
        }
    }
}

static void tn_serve(int lfd)
{
    for (int i = 0; i < TN_MAX_SESSIONS; i++)
        s_sess[i].fd = -1;
    for (;;) {
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(lfd, &rs);
        int maxfd = lfd;
        for (int i = 0; i < TN_MAX_SESSIONS; i++)
            if (s_sess[i].fd >= 0) {
                FD_SET(s_sess[i].fd, &rs);
                if (s_sess[i].fd > maxfd)
                    maxfd = s_sess[i].fd;
            }
        struct timeval tv = { .tv_sec = 0, .tv_usec = 20 * 1000 };
        int n = lwip_select(maxfd + 1, &rs, NULL, NULL, &tv);
        if (n > 0) {
            if (FD_ISSET(lfd, &rs)) {
                int fd = lwip_accept(lfd, NULL, NULL);
                if (fd >= 0) {
                    /* a peer that vanishes without closing stops ACKing: sends time out instead of blocking */
                    struct timeval stv = { .tv_sec = 3, .tv_usec = 0 };
                    lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
                    int one = 1, idle = 10, intvl = 5, cnt = 3;  /* keepalive reaps half-open idle sessions */
                    lwip_setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
                    lwip_setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
                    lwip_setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
                    lwip_setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
                    tn_open(fd);
                }
            }
            for (int i = 0; i < TN_MAX_SESSIONS; i++)
                if (s_sess[i].fd >= 0 && FD_ISSET(s_sess[i].fd, &rs))
                    tn_input(&s_sess[i]);
        }
        for (int i = 0; i < TN_MAX_SESSIONS; i++)
            if (s_sess[i].fd >= 0)
                tn_tee(&s_sess[i]);
        BLE_POLL();                     /* every pass: Bluetooth is never kept waiting by a telnet client */
    }
}
#endif

static void telnetd_thread(void *arg)
{
    (void)arg;
    /* tcpip_init() returns before the tcpip thread has run lwip_init();
     * touching the socket API before that wins a race into uninitialized
     * memp pools and corrupts the stack (manifested as boot hangs around
     * DHCP time). netif_default appearing means core init long finished. */
    while (netif_default == NULL) {
#ifdef ENABLE_BLE_LINK
        BLE_POLL();                       /* BLE needs no WiFi */
#else
        vTaskDelay(pdMS_TO_TICKS(200));
#endif
    }

    int lfd = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) {
#ifdef ENABLE_BLE_LINK
        for (;;) BLE_POLL();
#endif
        return;
    }
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = PP_HTONS(TELNET_PORT);
    sa.sin_addr.s_addr = PP_HTONL(INADDR_ANY);
    int one = 1;
    lwip_setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (lwip_bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
#ifdef ENABLE_BLE_LINK
        for (;;) BLE_POLL();
#endif
        return;
    }
#if defined(PICO_RP2040) || defined(PICO_RP2350)
    lwip_listen(lfd, TN_MAX_SESSIONS);
    debugf("TELNET: LISTENING ON PORT 23 (%d sessions)", TN_MAX_SESSIONS);
    tn_serve(lfd);                      /* never returns */
#else
    lwip_listen(lfd, 1);
    debugf("TELNET: LISTENING ON PORT 23");
#endif

    for (;;) {
#ifdef ENABLE_BLE_LINK
        {   /* wait for a telnet client in short slices, serving the BLE link in between */
            fd_set rs;
            FD_ZERO(&rs);
            FD_SET(lfd, &rs);
            struct timeval tv = { .tv_sec = 0, .tv_usec = 20 * 1000 };
            if (lwip_select(lfd + 1, &rs, NULL, NULL, &tv) <= 0) {
                BLE_POLL();
                continue;
            }
        }
#endif
        int fd = lwip_accept(lfd, NULL, NULL);
        if (fd < 0) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        #if !defined(PICO_RP2040) && !defined(PICO_RP2350)
            struct timeval rtv = { .tv_sec = 0, .tv_usec = 50 * 1000 };
            lwip_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
        #endif
        /* A peer that vanishes without closing (port scan, killed nc) stops
         * ACKing; once its window fills an untimed send blocks this thread
         * forever and the single-session server is wedged until reboot. */
        struct timeval stv = { .tv_sec = 3, .tv_usec = 0 };
        lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
        /* Keepalive reaps half-open sessions that go idle (console mode
         * with no log traffic never sends, so SO_SNDTIMEO alone can't). */
        int idle = 10, intvl = 5, cnt = 3;
        lwip_setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
        lwip_setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
        lwip_setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
        lwip_setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
        s_client_up = true;
        debugf("TELNET: CLIENT CONNECTED");
        session(fd);
        s_client_up = false;
        lwip_close(fd);
        debugf("TELNET: CLIENT DISCONNECTED");
    }
}

void telnetd_init(void)
{
    s_tee_lock = xSemaphoreCreateMutex();
    if (!s_tee_lock) {
        debugf("TELNET: failed to create tee mutex");
        return;
    }

#if defined(PICO_RP2040) || defined(PICO_RP2350)
    stdio_set_driver_enabled(&pico_tee_driver, true);
#endif

    BaseType_t created = xTaskCreate(telnetd_thread, "telnetd", TELNETD_STACK_WORDS,
                NULL, configMAX_PRIORITIES - 3, NULL);
    if (created != pdPASS)
        debugf("TELNET: failed to create server task");
}
