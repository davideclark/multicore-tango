/*
  main.c - MiSTeryNano FPGA Companion Pi Pico variant
*/

#include "../mcu_hw.h"

#include "../config.h"
#include "../sysctrl.h"
#include "../sdc.h"
#include "../osd.h"
#include "../menu.h"
#include "../inifile.h"
#include "../debug.h"
#include "padmap.h"
#include "lib.h"
#include "../ftpd.h"
#include "../telnetd.h"
#include "../xml.h"
#include "../at_wifi.h"
#ifdef ACORN_TANGO
#include "acorn.h"
#include "rescue.h"
#include "picohalf.h"
#endif

const char *companion_version = "Companion v1.4.33";

/*-----------------------------------------------------------*/
/*---            main FPGA communication task            ----*/
/*-----------------------------------------------------------*/

TaskHandle_t com_task_handle = NULL;

static void com_task(__attribute__((unused)) void *p ) {
  debugf("Starting main communication task");
  
  // startup FPGA, this will also put the core into reset
  if(sys_wait4fpga()) {
    // FPGA is ready and can be talked to
#ifdef ACORN_TANGO
    acorn_trace("fpga ok");
    acorn_status_settle();
#endif

#ifdef ACORN_TANGO
    acorn_hop();                      // the machine that was chosen, before anything slow
    acorn_remember_core();
    if(rescue_here()) {               // no machine, no card, no menu: only the commands, over Bluetooth
      sdc_init();                     // finds no card; the commands that ask for it then say so
      at_wifi_init();
      acorn_trace("in the rescue core");
      xTaskCreate(update_run, "update", 2048, NULL, 2, NULL);        // low: Bluetooth and USB go first
      for(;;) vTaskDelay(portMAX_DELAY);
    }
#endif

#ifdef ACORN_TANGO
    acorn_card_hold();                // the card is the Pico's only while the machine is held in reset
#endif
    // initialitze SD card
    sdc_init();
#ifdef ACORN_TANGO
    acorn_trace("sd done, core %d", acorn_machine());
    acorn_card_read();                // what the menu needs from the card, while it is ours
    acorn_trace("card read");
#endif

    // try to load the global config
    inifile_config_read();
    
    // try to load a config .xml from sd card. If the core has identified itself,
    // then e.g. atarist.xml will be read. otherwise config.xml
    FIL fil;
#ifdef ACORN_TANGO
    // the card may be an Amiga's too: its config.xml is not for these cores, which bring their own menu
    if(!acorn_present() && !acorn_c64() && f_open(&fil, sys_get_config_name(), FA_OPEN_EXISTING | FA_READ) == FR_OK) {
#else
    if(f_open(&fil, sys_get_config_name(), FA_OPEN_EXISTING | FA_READ) == FR_OK) {
#endif
      config_init();

      UINT br; char c;
      debugf("Loading XML config from file");

      // read byte by byte. Slow but that doesn't hurt ...
      FRESULT r = f_read(&fil, &c, 1, &br);
      while(r == FR_OK && br) {
	xml_parse(c);      
	r = f_read(&fil, &c, 1, &br);
      }    
      f_close(&fil);

      config_dump();
    } else {
      // no XML on SD card, try to load from core itself
      char *cfg_str = sys_get_config();
      if(cfg_str) {
	debugf("Loading XML config from core");
	config_init();
	char *c = cfg_str;
	while(*c) xml_parse(*c++); 
	config_dump();
      } else
	debugf("No valid config found, neither on sd card nor in core");
    }

#ifdef ACORN_TANGO
    acorn_trace("config %s", cfg ? (cfg->name ? cfg->name : "?") : "none");
    acorn_menu_add();                 // the Machine page: every machine, on the Amiga too
#endif
    // process any pending interrupt. Filter out irq 1 which is the
    // FPGA cold boot event which we ignore since we just booted outselves
    sys_handle_interrupts(sys_irq_ctrl(0xff), true);
    
    // by default, DB9 interrupts are disabled. Reading
    // the DB9 state enables them. This is what hid_handle_event
    // does.
    hid_handle_event();

    // initialize on-screen-display and menu system
    osd_init();    
    menu_init();

    // open disk images, either defaults set in sdc_init or
    // user configure ones from the ini file. This will also
    // start rom image transfers if specified in the ini file
#ifdef ACORN_TANGO
    if(!acorn_present()) {            // the Amiga's: title list, disk images, WHDLoad pad mapping
    bool c64 = acorn_c64();           // it has disk images too, but neither the title list nor WHDLoad
    if(!c64)
#endif
    lib_boot();                       // the title list: finish a change a power cut interrupted (amiga-tango)
    sdc_mount_defaults();
#ifdef ACORN_TANGO
    if(!c64)
#endif
    padmap_boot();                    // a WHDLoad game's pad mapping again (amiga-tango)
#ifdef ACORN_TANGO
    }
#endif

#ifdef ACORN_TANGO
    lib_boot_acorn();                 // the Acorns' title list; changed from the launchers whatever machine runs
    acorn_boot();                     // which machine is wanted, before the core leaves its reset
#endif

    // finally run the ready action. This will usually get the core out of reset
    // On setups not using core configs, just release FPGA from reset
    // But this should actually never be the case nowadays.
    // TODO: An image upload may still be in progress ...
    if(!sdc_image_upload_in_progress()) {
      if(!cfg) sys_set_val('R', 0);
      else     sys_run_action_by_name("ready");
#ifdef ACORN_TANGO
      acorn_card_started();
#endif
    } else
      debugf("Image upload in progress, delaying ready action");

    ftpd_init();
    
    // finally prepare for wifi communication
    at_wifi_init();

    debugf("Entering main loop");
#ifdef ACORN_TANGO
    acorn_trace("main loop");
#endif
  
    for(;;) {
      mcu_hw_irq_ack();  // (re-)enable interrupt
      ulTaskNotifyTake( pdTRUE, portMAX_DELAY);    
      sys_handle_interrupts(sys_irq_ctrl(0xff), false);
    }
  }

  /* This will only be reached if the FPGA is not ready */
  /* So loop foreever while e.g. USB is still being handled */
  /* e.g. for debugging */
  for(;;) {
    // frequently check for an FPGA to show up and reboot to
    // startup normally if one is detected
    if(sys_status_is_valid()) {
      debugf("FPGA detected!");
      // This may be due to a USB download. So give USB
      // some time to finish. The same happens in sysconfig.c
      vTaskDelay(pdMS_TO_TICKS(2000));
      mcu_hw_reset();
    }
      
    vTaskDelay(pdMS_TO_TICKS(250));
  }
}

#ifdef ESP_PLATFORM
void app_main( void )
#else
int main( void )
#endif
{
#ifdef ACORN_TANGO
  if(pico_half_fault() == 1) for(;;);                         // broken on purpose, for tests (picohalf.h)
  if(pico_half_fault() == 2) *(volatile int *)0xf0000000 = 1;
  acorn_store_tidy();
#endif
  mcu_hw_init();
  telnetd_init();
  
  // run FPGA com thread
  xTaskCreate( com_task, "FPGA Com", 4096, NULL, CONFIG_MAX_PRIORITY-1, &com_task_handle );

  mcu_hw_main_loop();

#ifndef ESP_PLATFORM
  return 0;
#endif
}
/*-----------------------------------------------------------*/

