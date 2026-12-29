// Reading files from the Pico's FTP server over WiFi: whole files in one stream, far faster than `lib read`'s 3 KB
// base64 pieces over Bluetooth. The interface is the small screens' (screen/src/ftpget.h); the host is ignored here: the
// address pico.c knows is used.
#pragma once
#include "../../screen/src/ftpget.h"
