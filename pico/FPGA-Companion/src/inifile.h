/*
  inifile.h
 */

#ifndef INIFILE_H
#define INIFILE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

// handle the core specific ini file
int inifile_read(char *);
int inifile_write(char *);   // 0 = written, -1 = failed

// the ini selected through a <cfgselector> is stored in the default ini
int inifile_selection_get(const char *def, char *buf, size_t size);  // 0 = def read, buf empty if none stored
int inifile_selection_set(const char *def, const char *name);        // 0 = stored
int inifile_exists(const char *name);   // 1 = can be opened
int inifile_remove(const char *name);   // 0 = deleted, -1 = failed
int inifile_create(const char *name);   // 0 = created (empty), 1 = exists, -1 = failed

// handle the global ini file (config.ini)
void inifile_config_read(void);
bool inifile_config_is_read(void);  // true once config.ini has been processed
void inifile_config_wait(void);     // blocks until then, one waiting task at a time
bool inifile_config_has(char *section, char *name);
uint32_t inifile_config_get_ip_n(char *section, char *name, uint32_t def, int n);
uint32_t inifile_config_get_ip(char *section, char *name, uint32_t def);
int inifile_config_get_int(char *section, char *name, int def);
char *inifile_config_get_str(char *section, char *name);
int inifile_config_num_values(char *section, char *name);
// lists: a name repeated on several lines (SSID=, PASS=, SSID=, PASS=, ...). The n-th line, from 0.
int inifile_config_num_entries(char *section, char *name);   // how many lines carry this name
char *inifile_config_get_str_n(char *section, char *name, int n);   // NULL if there is no n-th line

// The saved WiFi networks ([WIFI] SSID= / PASS= lines of config.ini, the k-th SSID goes with the k-th
// PASS). These rewrite config.ini (the old file stays as config.bak) and the in-memory list.
// SSID 1 to 32 characters, password 8 to 63; no control characters, no ';', no space at either end.
#define INIFILE_WIFI_MAX 10
enum {
  INIFILE_WIFI_OK = 0,
  INIFILE_WIFI_ERR_IO = -1,            // config.ini could not be read or written
  INIFILE_WIFI_ERR_FULL = -2,          // already INIFILE_WIFI_MAX networks
  INIFILE_WIFI_ERR_NOTFOUND = -3,      // no such saved network
  INIFILE_WIFI_ERR_INCONSISTENT = -4,  // the file has a different number of SSID and PASS lines
  INIFILE_WIFI_ERR_MEM = -5,
  INIFILE_WIFI_ERR_BADCHAR = -6        // length or characters that config.ini cannot hold
};
int inifile_wifi_save(const char *ssid, const char *pass);   // add, or change the password of a saved network
int inifile_wifi_forget(const char *ssid);

// Set string keys of one section of config.ini (and the in-memory list), e.g. [NETWORK] NAME and HOSTNAME.
// Same safe rewrite as the WiFi list (config.bak kept); creates config.ini if the card has none.
// Values 1 to 63 characters, the same characters rule as above; at most 4 keys. Returns INIFILE_WIFI_*.
int inifile_config_set_strs(const char *section, int count, const char *const *keys, const char *const *values);

#endif // INIFILE_H
