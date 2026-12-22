/*
  inifile.c  
 */

#include "inifile.h"
#include "ff.h"
#include <ctype.h>
#include <string.h>
#include <stdlib.h>
#include "sdc.h"      // for CARD_MOUNTPOINT
#include "menu.h"     // to access menu variables
#ifdef ACORN_TANGO
#include "acorn.h"
#endif
#include "config.h"
#include "hidkeys.h"
#include "debug.h"

#ifdef ESP_PLATFORM
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#else
#include <FreeRTOS.h>
#include <task.h>
#endif

static int iswhite(char c) {
  return c == ' ' || c == '\r' || c == '\n' || c == '\t';
}

// ------------ the config selected through a <cfgselector> ------------
//
// The default ini (e.g. amiga.ini) stores the ini the user selected last in a
// line "config=<file>". Reading is done by the cfgselector code, the settings
// themselves are not parsed from that line.

#define INIFILE_SELECTION_KEY  "config"
#define INIFILE_MAX_SIZE       8192   // bigger files are not rewritten (and thus never truncated)

// is the line (len bytes, not 0 terminated) a "config=<file>" line?
static bool ini_is_selection(const char *l, size_t len, const char **val, size_t *vlen) {
  size_t klen = strlen(INIFILE_SELECTION_KEY), i = klen;
  if(len < klen || strncasecmp(l, INIFILE_SELECTION_KEY, klen)) return false;
  while(i < len && (l[i] == ' ' || l[i] == '\t')) i++;
  if(i >= len || l[i] != '=') return false;
  i++;
  while(i < len && (l[i] == ' ' || l[i] == '\t')) i++;

  // the value ends at a comment or the end of the line, like everywhere else in the ini
  size_t e = i;
  while(e < len && l[e] != ';' && l[e] != '\r' && l[e] != '\n') e++;
  while(e > i && iswhite(l[e-1])) e--;

  *val = l+i;
  *vlen = e-i;
  return true;
}

static char *ini_filename(const char *name) {
  char *filename = pvPortMalloc(strlen(CARD_MOUNTPOINT) + strlen(name) + 2);  // MP+'/'+name+'\0'
  strcpy(filename, CARD_MOUNTPOINT);
  strcat(filename, "/");
  strcat(filename, name);
  return filename;
}

// reads the selection from a file. The caller has the file system locked.
static int ini_selection_read(const char *filename, char *buf, size_t size) {
  FIL fil;
  buf[0] = '\0';
  if(f_open(&fil, filename, FA_OPEN_EXISTING | FA_READ) != FR_OK) return -1;

  char line[FF_LFN_BUF+10];
  while(f_gets(line, sizeof(line), &fil) != NULL) {
    const char *val; size_t vlen;
    if(ini_is_selection(line, strlen(line), &val, &vlen)) {
      if(vlen < size) { memcpy(buf, val, vlen); buf[vlen] = '\0'; }
      else            buf[0] = '\0';
    }
  }
  f_close(&fil);
  return 0;
}

// true if the ini file can be opened
int inifile_exists(const char *name) {
  char *filename = ini_filename(name);
  FIL fil;

  sdc_lock();
  int ok = (f_open(&fil, filename, FA_OPEN_EXISTING | FA_READ) == FR_OK);
  if(ok) f_close(&fil);
  sdc_unlock();
  vPortFree(filename);
  return ok;
}

// Deletes an ini file. 0 = deleted, -1 = failed
int inifile_remove(const char *name) {
  char *filename = ini_filename(name);
  sdc_lock();
  FRESULT r = f_unlink(filename);
  sdc_unlock();
  vPortFree(filename);
  return (r == FR_OK) ? 0 : -1;
}

// Creates a new, empty ini. An existing file is never overwritten.
// 0 = created, 1 = exists already, -1 = failed
int inifile_create(const char *name) {
  char *filename = ini_filename(name);
  FIL fil;

  sdc_lock();
  FRESULT r = f_open(&fil, filename, FA_WRITE | FA_CREATE_NEW);
  if(r == FR_OK) r = f_close(&fil);
  sdc_unlock();
  vPortFree(filename);

  if(r == FR_EXIST) return 1;
  return (r == FR_OK) ? 0 : -1;
}

// 0 = ini could be read (buf is empty if no selection is stored in it), -1 = it couldn't
int inifile_selection_get(const char *def, char *buf, size_t size) {
  char *filename = ini_filename(def);
  sdc_lock();
  int ret = ini_selection_read(filename, buf, size);
  sdc_unlock();
  vPortFree(filename);
  return ret;
}

// Stores the selection in the default ini. Everything else in that file is kept
// as it is. 0 = stored, -1 = failed (and the file was not touched, unless
// writing itself failed)
int inifile_selection_set(const char *def, const char *name) {
  char *filename = ini_filename(def);
  size_t nlen = strlen(name);
  char *buf = NULL;
  FSIZE_t size = 0;
  FIL fil;
  int ret = -1;

  sdc_lock();

  // read the whole ini ...
  FRESULT r = f_open(&fil, filename, FA_OPEN_EXISTING | FA_READ);
  if(r == FR_OK) {
    size = f_size(&fil);
    UINT n = 0;
    // room for "config=" + name + '\n' and a '\n' if the last line has none
    if(size <= INIFILE_MAX_SIZE && (buf = pvPortMalloc(size + nlen + 16)) != NULL) {
      if(f_read(&fil, buf, size, &n) != FR_OK || n != size) {
	vPortFree(buf);
	buf = NULL;
      }
    }
    f_close(&fil);
  } else if(r == FR_NO_FILE)
    buf = pvPortMalloc(nlen + 16);    // no default ini, yet. Create one
  // Anything else (card problem, file too big): buf stays NULL and the file is
  // not touched.

  if(buf) {
    // ... drop the old selection ...
    char *w = buf;
    const char *l = buf, *end = buf + size;
    while(l < end) {
      const char *e = memchr(l, '\n', end - l);
      size_t len = e ? (size_t)(e - l) + 1 : (size_t)(end - l);
      const char *v; size_t vl;
      if(!ini_is_selection(l, len, &v, &vl)) {
	memmove(w, l, len);
	w += len;
      }
      l += len;
    }
    if(w > buf && w[-1] != '\n') *w++ = '\n';
    
    // ... add the new one (the buffer has room for it, see above) ...
    w += snprintf(w, (size_t)((buf + size + nlen + 16) - w), "%s=%s\n", INIFILE_SELECTION_KEY, name);

    // ... and write it back
    if(f_open(&fil, filename, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
      UINT bw = 0;
      FRESULT wr = f_write(&fil, buf, w - buf, &bw);
      if(f_close(&fil) == FR_OK && wr == FR_OK && bw == (UINT)(w - buf)) ret = 0;
    }
    vPortFree(buf);
  }

  sdc_unlock();
  vPortFree(filename);
  return ret;
}

int inifile_read(char *name) {
  if(!name) {
    ini_debugf("Unable to load core specific setting as no core has been identified");
    return -1;
  }

  char *filename = pvPortMalloc(strlen(CARD_MOUNTPOINT) + strlen(name) + 2);  // MP+'/'+name+'\0'
  strcpy(filename, CARD_MOUNTPOINT);
  strcat(filename, "/");
  strcat(filename, name);
  
  ini_debugf("Reading settings from '%s'", filename);

  sdc_lock();  // get exclusive access to the file system

  FIL fil;
  if(f_open(&fil, filename, FA_OPEN_EXISTING | FA_READ) == FR_OK) {
    char buffer[FF_LFN_BUF+10];

    ini_debugf("Settings file opened");
    // read file line by line
    while(f_gets(buffer, sizeof(buffer), &fil) != NULL) {
      // ignore everything after semicolon
      char *pos = strchr(buffer, ';');
      if(pos) *pos = '\0';

      // also skip all trailing white space
      while(strlen(buffer) > 0 && iswhite(buffer[strlen(buffer)-1]))
	buffer[strlen(buffer)-1] = 0;

      // ini_debugf("Line = '%s'\n", buffer);
      // check for drives or images
      if((strncasecmp(buffer, "drive", 5) == 0) ||
	 (strncasecmp(buffer, "image", 5) == 0) ) {
	char is_drive = buffer[0] == 'd' || buffer[0] == 'D';
	char * p = buffer+5;  // skip 'drive'/'image'
	while(*p && iswhite(*p)) p++;
	if(*p) {
	  int drive = *p-'0';
	  // skip after '='
	  while(*p && *p != '=') p++;
	  p++;
	  if(*p) {
	    // skip to begin of filename
	    while(*p && iswhite(*p)) p++;

#ifdef INIFILE_PREFIX
	    // skip an extra file name prefix that may have been added for
	    // compatibility between the different MCUs. See sdc.h for more details.
	    if(strncasecmp(p, INIFILE_PREFIX, strlen(INIFILE_PREFIX)) == 0)
	      p += strlen(INIFILE_PREFIX);
#endif
	    
	    if(*p) {
	      // tell SDC layer what images to use as default
	      ini_debugf("%s %d = %s", is_drive?"drive":"image",drive, p);
	      sdc_set_default(is_drive?drive:(drive+MAX_DRIVES), p);
	    }
	  }
	}
      }
      
      // check for variables 
      if(strncasecmp(buffer, "var ", 4) == 0) {
	
	// --- parse 'var x=0` style lines ---
	// skip "var"
	char *p = buffer+4;
	// skip to first char
	while(*p && iswhite(*p)) p++;
	if(*p) {	  
	  char id = *p++;
	  // skip until '='
	  while(*p && *p != '=') p++;
	  p++;  // skip =
	  if(*p) {
	    // skip all whites
	    while(*p && iswhite(*p)) p++;
	    if(*p) {
	      int value = atoi(p);
	      ini_debugf("var %c = %d", id, value);
	      
	      // save values
	      menu_set_value(id, value);
	    }
	  }
	}
      }
    }
    f_close(&fil);
  } else {
    ini_debugf("Error opening file %s", filename);
    vPortFree(filename);
    sdc_unlock();
    return -1;
  }
  vPortFree(filename);
  sdc_unlock();
  return 0;
}

// returns 0 when the file was written, -1 otherwise, so the OSD can report it
int inifile_write(char *name) {
#ifdef ACORN_TANGO
  if(acorn_core()) return acorn_save_settings();   // the Pico's flash, there is no SD card access yet
#endif
  if(!name) {
    ini_debugf("Unable to write core specific setting as no core has been identified");
    return -1;
  }
    
  char *filename = pvPortMalloc(strlen(CARD_MOUNTPOINT) + strlen(name) + 2);  // MP+'/'+name+'\0'
  strcpy(filename, CARD_MOUNTPOINT);
  strcat(filename, "/");
  strcat(filename, name);

  ini_debugf("Write settings to %s", filename);
  
  sdc_lock();  // get exclusive access to the file system

  // the file is rewritten from scratch. Keep the config the user selected
  // through a <cfgselector> if this is the default ini storing it
  char selection[FF_LFN_BUF+1];
  ini_selection_read(filename, selection, sizeof(selection));
  
  int ok = 0;
  FIL file;
  if(f_open(&file, filename, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
    f_puts("; FPGA Companion settings\n", &file);

    // write variable values
    f_puts("\n; variables\n", &file);

    menu_variable_t *vars = menu_get_variables();
    while(vars) {
      char str[16];   // "var X=-128\n" needs 12 bytes, 10 were not enough (stack overflow)
      snprintf(str, sizeof(str), "var %c=%d\n", vars->id, vars->value);
      f_puts(str, &file);
      vars = vars->next;
    }

    // write disk and ROM image file names
    f_puts("\n; image files\n", &file);

    // disk images
    for(int drive=0;drive<MAX_DRIVES+MAX_IMAGES;drive++) {
      char *cwd = sdc_get_cwd(drive);
      char *image = sdc_get_image_name(drive);

      if(cwd && image) {
	char str[strlen(cwd) + strlen(image) + 12];
#ifdef INIFILE_PREFIX
	// add prefix for compatibility, see sdc.h for details
	sprintf(str, "%s%d=%s%s/%s\n", (drive<MAX_DRIVES)?"drive":"image",
		(drive<MAX_DRIVES)?drive:(drive-MAX_DRIVES), INIFILE_PREFIX, cwd, image);
#else
	sprintf(str, "%s%d=%s/%s\n", (drive<MAX_DRIVES)?"drive":"image",
		(drive<MAX_DRIVES)?drive:(drive-MAX_DRIVES), cwd, image);
#endif
	f_puts(str, &file);
      }      
    }

    if(selection[0]) {
      f_puts("\n; config selected with the config selector\n", &file);
      f_puts(INIFILE_SELECTION_KEY "=", &file);
      f_puts(selection, &file);
      f_puts("\n", &file);
    }

    f_puts("\n", &file);

    ok = (f_error(&file) == 0);             // a line could not be written
    if(f_close(&file) != FR_OK) ok = 0;     // the data only reaches the card here
  } else
    ini_debugf("Error opening file");
  
  vPortFree(filename);
  sdc_unlock();
  return ok ? 0 : -1;
}

// --------------------------------------------------------------------
// ------------ parse the global (not core specific) config -----------
// --------------------------------------------------------------------

#define CONFIG_INI  "config.ini"

enum {
  CONFIG_TYPE_UNKNOWN = 0,
  CONFIG_TYPE_STRING,
  CONFIG_TYPE_IP,
  CONFIG_TYPE_INT,
  CONFIG_TYPE_HIDKEY,
  CONFIG_TYPE_CHOICE
};

struct config_value_s {
  union {
    char *str;
    uint32_t ip;
    int val;
  } data;

  struct config_value_s *next;
};

struct config_s {
  char *name;
  int type;
  struct config_value_s *value;  
  struct config_s *next;
};

struct config_section_s {
  char *name;
  struct config_s *cfg;
  struct config_section_s *next;
};

static struct config_section_s *config_sections = NULL;

static const struct {
  char *section;
  char *name;
  int type;
  char *choices;
} keys[] = {
  // IP/internet settings
  { "NETWORK", "MODE", CONFIG_TYPE_CHOICE, "manual,dhcp" },
  { "NETWORK", "IP", CONFIG_TYPE_IP, NULL },
  { "NETWORK", "MASK", CONFIG_TYPE_IP, NULL },
  { "NETWORK", "GW", CONFIG_TYPE_IP, NULL },
  { "NETWORK", "DNS", CONFIG_TYPE_IP, NULL },
  { "NETWORK", "NAME", CONFIG_TYPE_STRING, NULL },      // the system's name, set by the 'name' command
  { "NETWORK", "HOSTNAME", CONFIG_TYPE_STRING, NULL },  // <hostname>.local (mDNS); was read by mcu_hw.c but never parsed

  // wifi settings
  { "WIFI", "SSID", CONFIG_TYPE_STRING, NULL },
  { "WIFI", "PASS", CONFIG_TYPE_STRING, NULL },

  // (S)NTP
  { "NTP", "IP", CONFIG_TYPE_IP, NULL },
  { "NTP", "TIMEZONE", CONFIG_TYPE_INT, NULL },
  { "NTP", "DST", CONFIG_TYPE_INT, NULL },          // 1 = European/UK summer time

  // PPP server on the serial port (peer: address of the Amiga, see ppp_port.c)
  { "PPP", "IP", CONFIG_TYPE_IP, NULL },
  { "PPP", "PEER", CONFIG_TYPE_IP, NULL },

  // MENU/OSD
  { "MENU", "GAMEPAD_TRIGGER", CONFIG_TYPE_INT, NULL },  
  { "MENU", "HOTKEY", CONFIG_TYPE_HIDKEY, NULL },

  // System
  { "SYSTEM", "LED", CONFIG_TYPE_CHOICE, "blink,on,off" },
  
  { NULL, NULL, 0, NULL }
};

static bool inifile_config_parse_ip(char *value, uint32_t *addr) {	
  // parse ip address
  *addr = 0;
  int dots = 0;
  while(strchr(value, '.')) {
    *addr = (*addr << 8) | atoi(value);
    value = strchr(value, '.')+1;
    dots++;
  }
  *addr = (*addr << 8) | atoi(value);

  return dots == 3;
}	

static void inifile_config_dump(void) {
  ini_debugf("Config:");

  struct config_section_s *sec = config_sections;
  while(sec) {
    struct config_s *cfg = sec->cfg;
    while(cfg) {
      ini_debugf("  %s/%s", sec->name, cfg->name);
      
      struct config_value_s *val = cfg->value;
      
      while(val) {    
	switch(cfg->type) {
	case CONFIG_TYPE_STRING:
	  ini_debugf("    %s", val->data.str);	
	  break;

	case CONFIG_TYPE_CHOICE:
	  ini_debugf("    %d", val->data.val);	
	  break;
	  
	case CONFIG_TYPE_INT:
	  ini_debugf("    %d", val->data.val);	
	  break;
	  
	case CONFIG_TYPE_HIDKEY: {
	  const char *name = hidkeys_get_name(val->data.val);
	  if(name) ini_debugf("    %s (%d)", name, val->data.val);
	  else     ini_debugf("    %d", val->data.val);	
	} break;
	  
	case CONFIG_TYPE_IP:
	  ini_debugf("    %lu.%lu.%lu.%lu",
		     (val->data.ip>>24)&0xff, (val->data.ip>>16)&0xff,
		     (val->data.ip>>8)&0xff,  (val->data.ip>>0)&0xff);	
	  break;
	  
	default:
	  ini_debugf("    <?>");
	  break;
	}
	val = val->next;
      }      
      cfg = cfg->next;
    }
    sec = sec->next;
  }
}

// a FreeRTOS'd version of strdup
static inline char *StrDup(const char *s) {
  char *res = pvPortMalloc(strlen(s)+1);
  strcpy(res, s);
  return res;
}

static struct config_s *inifile_config_get(char *section, char *name) {
  struct config_section_s *sec = config_sections;
  while(sec) {
    struct config_s *cfg = sec->cfg;
    while(cfg) {
      if(!strcasecmp(section, sec->name) &&
	 !strcasecmp(name, cfg->name))
	return cfg;

      cfg = cfg->next;
    }
    sec = sec->next;
  }
  return NULL;
}

bool inifile_config_has(char *section, char *name) {
  return inifile_config_get(section, name) != NULL;
}

// The n-th *line* with this name in this section (counting in file order, from 0). A name
// that is repeated is stored as separate entries, one per line, and inifile_config_get()
// only reaches the first of them. Used for lists, e.g. several SSID= / PASS= pairs.
static struct config_s *inifile_config_get_nth(char *section, char *name, int n) {
  for(struct config_section_s *sec = config_sections; sec; sec = sec->next) {
    if(strcasecmp(section, sec->name)) continue;
    for(struct config_s *cfg = sec->cfg; cfg; cfg = cfg->next)
      if(!strcasecmp(name, cfg->name) && !n--)
	return cfg;
  }
  return NULL;
}

int inifile_config_num_entries(char *section, char *name) {
  int num = 0;
  while(inifile_config_get_nth(section, name, num)) num++;
  return num;
}

char *inifile_config_get_str_n(char *section, char *name, int n) {
  struct config_s *cfg = inifile_config_get_nth(section, name, n);
  if(!cfg || !cfg->value) return NULL;

  return cfg->value->data.str;
}

int inifile_config_num_values(char *section, char *name) {
  struct config_s *cfg = inifile_config_get(section, name);
  if(!cfg) return 0;

  int num = 0;
  struct config_value_s *val = cfg->value;
  while(val) {
    num++;
    val = val->next;
  }

  return num;
}

static struct config_value_s *inifile_config_get_value_n(char *section, char *name, int n) {
  struct config_s *cfg = inifile_config_get(section, name);
  if(!cfg) return NULL;

  struct config_value_s *val = cfg->value;
  if(!val) return NULL;

  while(n--) {
    val = val->next;
    if(!val) return NULL;
  }

  return val;
}

uint32_t inifile_config_get_ip_n(char *section, char *name, uint32_t def, int n) {
  struct config_value_s *val = inifile_config_get_value_n(section, name, n);
  if(!val) return def;

  return val->data.ip;
}

uint32_t inifile_config_get_ip(char *section, char *name, uint32_t def) {
  return inifile_config_get_ip_n(section, name, def, 0);
}

int inifile_config_get_int(char *section, char *name, int def) {
  struct config_value_s *val = inifile_config_get_value_n(section, name, 0);
  if(!val) return def;

  return val->data.val;
}

char *inifile_config_get_str(char *section, char *name) {
  struct config_value_s *val = inifile_config_get_value_n(section, name, 0);
  if(!val) return NULL;

  return val->data.str;
}

static struct config_value_s *inifile_config_append_value(struct config_s **cfg) {
  // get pointer to end of value chain
  struct config_value_s **val = &((*cfg)->value);
  while(*val) val = &((*val)->next);
  
  // create a new value entry
  *val = pvPortMalloc(sizeof(struct config_value_s));
  (*val)->next = NULL;

  return *val;
}	

static void inifile_config_parse_line(char *line) {
  // check if this is a section marker
  if(strlen(line) > 2 && line[0] == '[' && line[strlen(line)-1] == ']') {
    line++;                        // skip [
    line[strlen(line)-1] = '\0';   // skip ]
    
    // search end of section list ...
    struct config_section_s **sec = &config_sections;
    while(*sec) sec = &((*sec)->next);

    // create a new section
    *sec = pvPortMalloc(sizeof(struct config_section_s));
    (*sec)->name = StrDup(line);
    (*sec)->cfg = NULL;
    (*sec)->next = NULL;
    
    return;
  }
    
  // cut at '=', return if none present
  if(!strchr(line, '=')) return;

  char *value = strchr(line, '=');
  *value++ = '\0';

  // cut trailing and leading whitespace from name ...
  while(iswhite(*line)) line++;
  while(strlen(line) > 0 && iswhite(line[strlen(line)-1])) line[strlen(line)-1] = 0;

  // ... and from value
  while(iswhite(*value)) value++;
  while(strlen(value) > 0 && iswhite(value[strlen(value)-1])) value[strlen(value)-1] = 0;

  for(int i=0;keys[i].name;i++) {
    if(!strcasecmp(keys[i].name, line)) {
      // search end of section list ...
      struct config_section_s *sec = config_sections;
      if(!sec) return;  // don't allow entries outside section      
      while(sec->next) sec = sec->next;

      // ... and there end of entry list ...
      struct config_s **cfg = &(sec->cfg);
      while(*cfg) cfg = &((*cfg)->next);
      
      // ... and create a new entry
      *cfg = pvPortMalloc(sizeof(struct config_s));
      (*cfg)->name = StrDup(line);
      (*cfg)->type = keys[i].type;
      (*cfg)->value = NULL;
      (*cfg)->next = NULL;
      
      switch(keys[i].type) {
      case CONFIG_TYPE_STRING:
	// just copy the string	
	inifile_config_append_value(cfg)->data.str = StrDup(value);
	break;

      case CONFIG_TYPE_INT:
	// parse integer	
	inifile_config_append_value(cfg)->data.val = atoi(value);
	break;
	
      case CONFIG_TYPE_HIDKEY: {
	// try to get key code, if not a valid key code, then parse as
	// integer
	int8_t code = hidkeys_get_code(value);
	if(code < 0) 	
	  inifile_config_append_value(cfg)->data.val = atoi(value);
	else
	  inifile_config_append_value(cfg)->data.val = code;
      } break;
	
      case CONFIG_TYPE_CHOICE:
	// check if the choice is actually a valid one
	if(!keys[i].choices) return;

	// choices are comma seperated
	char *choice = keys[i].choices;
	int j=0;
	while(strchr(choice, ',')) {
	  if(!strncasecmp(choice, value, strchr(choice, ',')-choice)) {
	    inifile_config_append_value(cfg)->data.val = j;
	    return;
	  }	  
	  choice = strchr(choice, ',')+1;
	  j++;
	}

	if(!strcasecmp(choice, value)) {
	  inifile_config_append_value(cfg)->data.val = j;
	  return;
	}

	ini_debugf("Ignoring unexpected choice %s '%s'", line, value);
	break;	

      case CONFIG_TYPE_IP: {
	// IP may actually be a comma seperated list of IPs
	uint32_t addr;
	while(strchr(value, ',')) {
	  *strchr(value, ',') = '\0';   // terminate first address string
	  if(inifile_config_parse_ip(value, &addr)) {
	    (*cfg)->type = keys[i].type;
	    inifile_config_append_value(cfg)->data.ip = addr;	    
	  }
	  
	  // we can just skip ahead since we known that there once was a comma
	  value += strlen(value)+1;
	}

	if(inifile_config_parse_ip(value, &addr))
	  inifile_config_append_value(cfg)->data.ip = addr;
      } break;	
      }
      
      return;
    }
  }

  ini_debugf("Ignoring unknown config entry '%s'", line);
}
  
// read the system config.ini
static bool config_read_done = false;
static TaskHandle_t config_waiter = NULL;  // task blocked in inifile_config_wait()

void inifile_config_read(void) {
  ini_debugf("inifile_config_read()");

  char *filename = pvPortMalloc(strlen(CARD_MOUNTPOINT) + strlen(CONFIG_INI) + 2);  // MP+'/'+name+'\0'
  strcpy(filename, CARD_MOUNTPOINT);
  strcat(filename, "/");
  strcat(filename, CONFIG_INI);
  
  ini_debugf("Reading settings from '%s'", filename);

  sdc_lock();  // get exclusive access to the file system

  FIL fil;

  // A WiFi list change swaps config.ini for config.tmp via config.bak. If the power went
  // exactly between those two renames, config.ini is missing and config.bak is the good file.
  if(f_stat(filename, NULL) == FR_NO_FILE) {
    char bak[40];
    snprintf(bak, sizeof(bak), "%s/config.bak", CARD_MOUNTPOINT);
    if(f_stat(bak, NULL) == FR_OK && f_rename(bak, filename) == FR_OK)
      ini_debugf("config.ini was missing, restored it from config.bak");
  }

  if(f_open(&fil, filename, FA_OPEN_EXISTING | FA_READ) == FR_OK) {
    // a WPA key has up to 63 characters, PASS= and the key must fit,
    // with room for spaces and a short comment
    char buffer[128];

    ini_debugf("Settings file %s opened", filename);
    bool no_eol = false;
    // read file line by line
    while(f_gets(buffer, sizeof(buffer), &fil) != NULL) {
      // check if last line was incomplete and if yes, ignore
      // this continuation of that line
      if(no_eol) {
	// this continuation may still not be the end of the
	// line.
	if(!strlen(buffer) || buffer[strlen(buffer)-1] == '\n') 
	  no_eol = false;
	
      } else {      
	// check if line ends with newline. If not, then it's
	// been truncated, unless it's the last line of the file
	if(strlen(buffer) && buffer[strlen(buffer)-1] != '\n' && !f_eof(&fil))
	  no_eol = true;
	
	// a truncated line may still be valid/usable if the truncated
	// part is only a comment. So process the line if its either
	// not truncated or if contains a semicolon
	if(!no_eol || strchr(buffer, ';')) {
	  
	  // ignore everything after semicolon
	  char *pos = strchr(buffer, ';');
	  if(pos) *pos = '\0';

	  // also skip all trailing white space
	  while(strlen(buffer) > 0 && iswhite(buffer[strlen(buffer)-1]))
	    buffer[strlen(buffer)-1] = 0;

	  // skip all leading whitespace
	  char *p = buffer;
	  while(iswhite(p[0])) p++;
	  
	  if(strlen(p))
	    inifile_config_parse_line(p);
	} else
	  ini_debugf("Warning, skipping incomplete line '%s'", buffer);
      }
    }
    f_close(&fil);
  } else
    ini_debugf("Error opening file %s", filename);

  vPortFree(filename);
  sdc_unlock();

  inifile_config_dump();

  // also set when there was no config.ini. The scheduler is suspended around
  // flag and waiter, so inifile_config_wait() cannot miss the wakeup
  vTaskSuspendAll();
  config_read_done = true;
  TaskHandle_t waiter = config_waiter;
  xTaskResumeAll();
  if(waiter) xTaskNotifyGive(waiter);
}

bool inifile_config_is_read(void) {
  return config_read_done;
}

// --------------------------------------------------------------------
// ------ saved WiFi networks: change the [WIFI] list in config.ini -----
// --------------------------------------------------------------------
//
// The list is the SSID= / PASS= lines of the [WIFI] section; the k-th SSID goes with the k-th
// PASS. Changing it rewrites config.ini as a stream (two passes over the file, a small line
// buffer, no copy of the whole file in RAM) into config.tmp and then swaps the files; every
// other line of the file is copied unchanged. The old file stays as config.bak.

#define WIFI_LINE_LEN 128

enum { WE_ADD, WE_SETPASS, WE_DELETE };

// A string we can store in config.ini: no control characters, no ';' (it starts a comment),
// no space or tab at either end (the parser trims them).
static bool wifi_text_ok(const char *s, size_t min, size_t max) {
  size_t n = strlen(s);
  if(n < min || n > max) return false;
  if(iswhite(s[0]) || iswhite(s[n-1])) return false;
  for(size_t i = 0; i < n; i++)
    if((unsigned char)s[i] < 32 || s[i] == 127 || s[i] == ';') return false;
  return true;
}

// Is this (first chunk of a) line "SSID=" (returns 1) or "PASS=" (returns 2)? Else 0.
static int wifi_line_key(const char *l) {
  int key;
  while(*l == ' ' || *l == '\t') l++;
  if(!strncasecmp(l, "SSID", 4))      key = 1;
  else if(!strncasecmp(l, "PASS", 4)) key = 2;
  else return 0;
  l += 4;
  while(*l == ' ' || *l == '\t') l++;
  return *l == '=' ? key : 0;
}

// Is this a "[section]" line? Sets *is_wifi if it is [WIFI].
static bool wifi_line_is_section(const char *l, bool *is_wifi) {
  while(*l == ' ' || *l == '\t') l++;
  if(*l != '[') return false;
  *is_wifi = !strncasecmp(l, "[WIFI]", 6);
  return true;
}

static bool wifi_put(FIL *f, const char *s, size_t n) {
  UINT bw;
  return f_write(f, s, n, &bw) == FR_OK && bw == n;
}

static bool wifi_put_pair(FIL *f, const char *ssid, const char *pass, const char *eol) {
  char buf[96];
  int n = snprintf(buf, sizeof(buf), "SSID=%s%s", ssid, eol);
  if(!wifi_put(f, buf, n)) return false;
  n = snprintf(buf, sizeof(buf), "PASS=%s%s", pass, eol);
  return wifi_put(f, buf, n);
}

static int wifi_file_edit(int op, int k, const char *ssid, const char *pass) {
  int ret = INIFILE_WIFI_ERR_MEM;
  FIL *in = pvPortMalloc(sizeof(FIL));             // each carries a 512 byte sector buffer: heap, not stack
  FIL *out = pvPortMalloc(sizeof(FIL));
  char *line = pvPortMalloc(WIFI_LINE_LEN);
  bool in_open = false, out_open = false;
  char p_ini[40], p_tmp[40], p_bak[40];

  if(!in || !out || !line) goto freemem;
  snprintf(p_ini, sizeof(p_ini), "%s/%s", CARD_MOUNTPOINT, CONFIG_INI);
  snprintf(p_tmp, sizeof(p_tmp), "%s/config.tmp", CARD_MOUNTPOINT);
  snprintf(p_bak, sizeof(p_bak), "%s/config.bak", CARD_MOUNTPOINT);

  sdc_lock();
  ret = INIFILE_WIFI_ERR_IO;
  if(f_open(in, p_ini, FA_OPEN_EXISTING | FA_READ) != FR_OK) goto unlock;
  in_open = true;

  // pass 1: how many SSID / PASS lines does the [WIFI] section hold?
  int ssids = 0, passes = 0;
  bool in_wifi = false, at_start = true;
  while(f_gets(line, WIFI_LINE_LEN, in)) {
    size_t n = strlen(line);
    if(at_start) {
      bool w;
      if(wifi_line_is_section(line, &w)) in_wifi = w;
      else if(in_wifi) {
	int key = wifi_line_key(line);
	if(key == 1) ssids++;
	else if(key == 2) passes++;
      }
    }
    at_start = n && line[n-1] == '\n';
  }
  if(ssids != passes)                       { ret = INIFILE_WIFI_ERR_INCONSISTENT; goto unlock; }
  if(op == WE_ADD && ssids >= INIFILE_WIFI_MAX) { ret = INIFILE_WIFI_ERR_FULL; goto unlock; }
  if(op != WE_ADD && (k < 0 || k >= ssids)) { ret = INIFILE_WIFI_ERR_NOTFOUND; goto unlock; }

  // pass 2: copy to config.tmp, changing only the wanted lines
  if(f_lseek(in, 0) != FR_OK) goto unlock;
  if(f_open(out, p_tmp, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) goto unlock;
  out_open = true;

  const char *eol = "\n";
  bool eol_known = false, appended = false, skipping = false, saw_wifi = false, last_nl = true;
  int si = 0, pi = 0, pending = 0;   // pending: blank lines inside [WIFI] not written yet, so a new network goes before them
  in_wifi = false;
  at_start = true;
  while(f_gets(line, WIFI_LINE_LEN, in)) {
    size_t n = strlen(line);
    bool blank = false;
    if(at_start) {
      skipping = false;
      if(!eol_known && n && line[n-1] == '\n') {          // keep the file's own line ending
	if(n >= 2 && line[n-2] == '\r') eol = "\r\n";
	eol_known = true;
      }
      bool w;
      if(wifi_line_is_section(line, &w)) {
	if(in_wifi && op == WE_ADD && !appended) {         // the end of [WIFI]: the new network goes here,
	  if(!wifi_put_pair(out, ssid, pass, eol)) goto unlock;   // before any blank lines that end the section
	  appended = true;
	}
	in_wifi = w;
	if(w) saw_wifi = true;
      } else if(in_wifi) {
	blank = n < WIFI_LINE_LEN - 1 && line[n-1] == '\n';
	for(size_t i = 0; blank && i < n; i++)
	  if(!iswhite(line[i])) blank = false;
	int key = wifi_line_key(line);
	if(key == 1) {
	  if(op == WE_DELETE && si == k) skipping = true;
	  si++;
	} else if(key == 2) {
	  if(pi == k && op == WE_SETPASS) {                // new password in place of the old line
	    char buf[96];
	    int m = snprintf(buf, sizeof(buf), "PASS=%s%s", pass, eol);
	    if(!wifi_put(out, buf, m)) goto unlock;
	    skipping = true;
	  } else if(pi == k && op == WE_DELETE)
	    skipping = true;
	  pi++;
	}
      }
    }
    if(blank) {
      pending++;                                       // written later, before the next real line
    } else if(!skipping) {
      for(; pending; pending--)
	if(!wifi_put(out, eol, strlen(eol))) goto unlock;
      if(!wifi_put(out, line, n)) goto unlock;
    }
    at_start = n && line[n-1] == '\n';
    last_nl = at_start;
  }

  if(op == WE_ADD && !appended) {                      // [WIFI] was the last section, or is missing
    if(!last_nl && !wifi_put(out, eol, strlen(eol))) goto unlock;
    if(!saw_wifi && (!wifi_put(out, "[WIFI]", 6) || !wifi_put(out, eol, strlen(eol)))) goto unlock;
    if(!wifi_put_pair(out, ssid, pass, eol)) goto unlock;
  }
  for(; pending; pending--)                            // blank lines that ended the file
    if(!wifi_put(out, eol, strlen(eol))) goto unlock;

  f_close(in);  in_open = false;
  if(f_close(out) != FR_OK) { out_open = false; goto unlock; }
  out_open = false;

  // swap: the old file is kept as config.bak; if the second rename fails the first is undone
  f_unlink(p_bak);
  if(f_rename(p_ini, p_bak) != FR_OK) goto unlock;
  if(f_rename(p_tmp, p_ini) != FR_OK) { f_rename(p_bak, p_ini); goto unlock; }
  ret = INIFILE_WIFI_OK;

unlock:
  if(in_open) f_close(in);
  if(out_open) f_close(out);
  if(ret != INIFILE_WIFI_OK) f_unlink(p_tmp);
  sdc_unlock();
freemem:
  vPortFree(line);
  vPortFree(out);
  vPortFree(in);
  return ret;
}

// the in-memory list, kept in step with the file so no reboot is needed

static void config_add_string(struct config_section_s *sec, const char *name, const char *value) {
  struct config_s **cfg = &(sec->cfg);
  while(*cfg) cfg = &((*cfg)->next);
  *cfg = pvPortMalloc(sizeof(struct config_s));
  (*cfg)->name = StrDup(name);
  (*cfg)->type = CONFIG_TYPE_STRING;
  (*cfg)->value = NULL;
  (*cfg)->next = NULL;
  inifile_config_append_value(cfg)->data.str = StrDup(value);
}

static void config_wifi_append(const char *ssid, const char *pass) {
  struct config_section_s *sec = NULL;
  for(struct config_section_s *s = config_sections; s; s = s->next)
    if(!strcasecmp(s->name, "WIFI")) sec = s;
  if(!sec) {
    char marker[] = "[WIFI]";
    inifile_config_parse_line(marker);                // creates the section
    for(struct config_section_s *s = config_sections; s; s = s->next)
      if(!strcasecmp(s->name, "WIFI")) sec = s;
    if(!sec) return;
  }
  config_add_string(sec, "SSID", ssid);
  config_add_string(sec, "PASS", pass);
}

static void config_wifi_set_pass(int k, const char *pass) {
  struct config_s *cfg = inifile_config_get_nth("WIFI", "PASS", k);
  if(!cfg || !cfg->value) return;
  vPortFree(cfg->value->data.str);
  cfg->value->data.str = StrDup(pass);
}

static void config_remove_nth(const char *section, const char *name, int n) {
  for(struct config_section_s *sec = config_sections; sec; sec = sec->next) {
    if(strcasecmp(section, sec->name)) continue;
    for(struct config_s **p = &(sec->cfg); *p; p = &((*p)->next))
      if(!strcasecmp(name, (*p)->name) && !n--) {
	struct config_s *dead = *p;
	*p = dead->next;
	while(dead->value) {
	  struct config_value_s *v = dead->value;
	  dead->value = v->next;
	  if(dead->type == CONFIG_TYPE_STRING) vPortFree(v->data.str);
	  vPortFree(v);
	}
	vPortFree(dead->name);
	vPortFree(dead);
	return;
      }
  }
}

// position (0-based) of this SSID in the saved list, or -1
static int wifi_find(const char *ssid) {
  const char *s;
  for(int i = 0; (s = inifile_config_get_str_n("WIFI", "SSID", i)) != NULL; i++)
    if(!strcmp(s, ssid)) return i;
  return -1;
}

int inifile_wifi_save(const char *ssid, const char *pass) {
  if(!wifi_text_ok(ssid, 1, 32) || !wifi_text_ok(pass, 8, 63)) return INIFILE_WIFI_ERR_BADCHAR;
  int k = wifi_find(ssid);
  int r = wifi_file_edit(k < 0 ? WE_ADD : WE_SETPASS, k, ssid, pass);
  if(r != INIFILE_WIFI_OK) return r;
  if(k < 0) config_wifi_append(ssid, pass);
  else      config_wifi_set_pass(k, pass);
  return INIFILE_WIFI_OK;
}

int inifile_wifi_forget(const char *ssid) {
  int k = wifi_find(ssid);
  if(k < 0) return INIFILE_WIFI_ERR_NOTFOUND;
  int r = wifi_file_edit(WE_DELETE, k, NULL, NULL);
  if(r != INIFILE_WIFI_OK) return r;
  config_remove_nth("WIFI", "SSID", k);
  config_remove_nth("WIFI", "PASS", k);
  return INIFILE_WIFI_OK;
}

// ------ set single keys of one section (e.g. [NETWORK] NAME / HOSTNAME) -----
//
// The same stream-and-swap as the WiFi list: config.ini is copied to config.tmp with the first line of each key
// replaced (later duplicates dropped), keys the section does not have yet go at its end (before the blank lines
// that close it), a missing section goes at the end of the file. With no config.ini at all, a new one is made
// holding just this section. The old file stays as config.bak.

static bool set_line_is_key(const char *l, const char *key) {
  size_t n = strlen(key);
  while(*l == ' ' || *l == '\t') l++;
  if(strncasecmp(l, key, n)) return false;
  l += n;
  while(*l == ' ' || *l == '\t') l++;
  return *l == '=';
}

static bool set_line_section(const char *l, const char *section, bool *is_it) {
  while(*l == ' ' || *l == '\t') l++;
  if(*l != '[') return false;
  size_t n = strlen(section);
  *is_it = !strncasecmp(l + 1, section, n) && l[1 + n] == ']';
  return true;
}

static bool set_put_missing(FIL *out, int count, const char *const *keys, const char *const *values,
			    const bool *done, const char *eol) {
  char buf[96];
  for(int i = 0; i < count; i++) {
    if(done[i]) continue;
    int m = snprintf(buf, sizeof(buf), "%s=%s%s", keys[i], values[i], eol);
    if(m >= (int)sizeof(buf) || !wifi_put(out, buf, m)) return false;
  }
  return true;
}

#define SET_MAX_KEYS 4

static int set_file_edit(const char *section, int count, const char *const *keys, const char *const *values) {
  int ret = INIFILE_WIFI_ERR_MEM;
  FIL *in = pvPortMalloc(sizeof(FIL));
  FIL *out = pvPortMalloc(sizeof(FIL));
  char *line = pvPortMalloc(WIFI_LINE_LEN);
  bool in_open = false, out_open = false, had_ini = false;
  char p_ini[40], p_tmp[40], p_bak[40], buf[96];
  bool done[SET_MAX_KEYS] = { false };

  if(!in || !out || !line) goto freemem;
  snprintf(p_ini, sizeof(p_ini), "%s/%s", CARD_MOUNTPOINT, CONFIG_INI);
  snprintf(p_tmp, sizeof(p_tmp), "%s/config.tmp", CARD_MOUNTPOINT);
  snprintf(p_bak, sizeof(p_bak), "%s/config.bak", CARD_MOUNTPOINT);

  sdc_lock();
  ret = INIFILE_WIFI_ERR_IO;
  FRESULT fr = f_open(in, p_ini, FA_OPEN_EXISTING | FA_READ);
  if(fr == FR_OK) { in_open = true; had_ini = true; }
  else if(fr != FR_NO_FILE) goto unlock;
  if(f_open(out, p_tmp, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) goto unlock;
  out_open = true;

  const char *eol = "\r\n";                 // a new file gets DOS line ends, like the cards' own config.ini
  bool eol_known = false, in_sec = false, saw_sec = false, closed = false, skipping = false;
  bool at_start = true, last_nl = true;
  int pending = 0;
  while(in_open && f_gets(line, WIFI_LINE_LEN, in)) {
    size_t n = strlen(line);
    bool blank = false;
    if(at_start) {
      skipping = false;
      if(!eol_known && n && line[n-1] == '\n') {
	eol = (n >= 2 && line[n-2] == '\r') ? "\r\n" : "\n";
	eol_known = true;
      }
      bool it;
      if(set_line_section(line, section, &it)) {
	if(in_sec && !closed) {                        // the end of our section: missing keys go here
	  if(!set_put_missing(out, count, keys, values, done, eol)) goto unlock;
	  closed = true;
	}
	in_sec = it;
	if(it) saw_sec = true;
      } else if(in_sec) {
	blank = n < WIFI_LINE_LEN - 1 && line[n-1] == '\n';
	for(size_t i = 0; blank && i < n; i++)
	  if(!iswhite(line[i])) blank = false;
	for(int k = 0; k < count; k++)
	  if(set_line_is_key(line, keys[k])) {
	    skipping = true;                           // the old line goes ...
	    if(!done[k]) {                             // ... the first one is replaced, the rest dropped
	      for(; pending; pending--)
		if(!wifi_put(out, eol, strlen(eol))) goto unlock;
	      int m = snprintf(buf, sizeof(buf), "%s=%s%s", keys[k], values[k], eol);
	      if(m >= (int)sizeof(buf) || !wifi_put(out, buf, m)) goto unlock;
	      done[k] = true;
	    }
	    break;
	  }
      }
    }
    if(blank && !closed) {
      pending++;
    } else if(!skipping) {
      for(; pending; pending--)
	if(!wifi_put(out, eol, strlen(eol))) goto unlock;
      if(!wifi_put(out, line, n)) goto unlock;
    }
    at_start = n && line[n-1] == '\n';
    last_nl = at_start;
  }

  if(saw_sec && !closed) {                           // our section was the last one
    if(!last_nl && !wifi_put(out, eol, strlen(eol))) goto unlock;
    last_nl = true;
    if(!set_put_missing(out, count, keys, values, done, eol)) goto unlock;
  } else if(!saw_sec) {                              // no such section: append it
    if(!last_nl && !wifi_put(out, eol, strlen(eol))) goto unlock;
    if(had_ini && !wifi_put(out, eol, strlen(eol))) goto unlock;   // a blank line before it
    int m = snprintf(buf, sizeof(buf), "[%s]%s", section, eol);
    if(!wifi_put(out, buf, m)) goto unlock;
    if(!set_put_missing(out, count, keys, values, done, eol)) goto unlock;
  }
  for(; pending; pending--)
    if(!wifi_put(out, eol, strlen(eol))) goto unlock;

  if(in_open) { f_close(in); in_open = false; }
  if(f_close(out) != FR_OK) { out_open = false; goto unlock; }
  out_open = false;

  if(had_ini) {
    f_unlink(p_bak);
    if(f_rename(p_ini, p_bak) != FR_OK) goto unlock;
    if(f_rename(p_tmp, p_ini) != FR_OK) { f_rename(p_bak, p_ini); goto unlock; }
  } else if(f_rename(p_tmp, p_ini) != FR_OK)
    goto unlock;
  ret = INIFILE_WIFI_OK;

unlock:
  if(in_open) f_close(in);
  if(out_open) f_close(out);
  if(ret != INIFILE_WIFI_OK) f_unlink(p_tmp);
  sdc_unlock();
freemem:
  vPortFree(line);
  vPortFree(out);
  vPortFree(in);
  return ret;
}

// the in-memory list: replace the first entry of this name in the section, or add one
static void config_set_string(const char *section, const char *name, const char *value) {
  struct config_section_s *sec = NULL;
  for(struct config_section_s *s = config_sections; s; s = s->next)
    if(!strcasecmp(s->name, section)) { sec = s; break; }
  if(!sec) {
    char marker[24];
    snprintf(marker, sizeof(marker), "[%s]", section);
    inifile_config_parse_line(marker);                // creates the section (at the end)
    for(struct config_section_s *s = config_sections; s; s = s->next)
      if(!strcasecmp(s->name, section)) sec = s;
    if(!sec) return;
  }
  for(struct config_s *cfg = sec->cfg; cfg; cfg = cfg->next)
    if(!strcasecmp(cfg->name, name) && cfg->type == CONFIG_TYPE_STRING && cfg->value) {
      char *old = cfg->value->data.str;
      cfg->value->data.str = StrDup(value);
      vPortFree(old);
      return;
    }
  config_add_string(sec, name, value);
}

int inifile_config_set_strs(const char *section, int count, const char *const *keys, const char *const *values) {
  if(count < 1 || count > SET_MAX_KEYS || strlen(section) > 20) return INIFILE_WIFI_ERR_BADCHAR;
  for(int i = 0; i < count; i++)
    if(!wifi_text_ok(values[i], 1, 63)) return INIFILE_WIFI_ERR_BADCHAR;
  int r = set_file_edit(section, count, keys, values);
  if(r != INIFILE_WIFI_OK) return r;
  for(int i = 0; i < count; i++)
    config_set_string(section, keys[i], values[i]);
  return INIFILE_WIFI_OK;
}

void inifile_config_wait(void) {
  for(;;) {
    vTaskSuspendAll();
    bool done = config_read_done;
    if(!done) config_waiter = xTaskGetCurrentTaskHandle();
    xTaskResumeAll();
    if(done) return;

    // any other notification just leads to another check
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  }
}
