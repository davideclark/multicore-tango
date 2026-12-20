// acorn.h: acorn-tango's additions (see acorn.c)
#ifndef ACORN_H
#define ACORN_H

// the core in the FPGA is one of acorn-tango's (its config is named "Acorn")
int acorn_core(void);
// an acorn-tango core answers (can be asked before its config has been read)
int acorn_present(void);
// go through the multiboot chain to the saved machine, first thing after the start
void acorn_hop(void);
// tell the core which machine is wanted, before it leaves its reset
void acorn_boot(void);
// keep this machine for the next starts (the menu's Machine entries)
void acorn_choose(int machine);
// keep the menu's settings, 0 = saved
int acorn_save_settings(void);
// the telnet/Bluetooth command "machine [beeb|master|electron|atom]": the answer goes to out
void acorn_machine_cmd(const char *arg, char *out, int size);

// then, if another machine was chosen: start the hand-over
void acorn_machine_switch(void);

#endif
