/* Project Lazarus - PS3 (PSL1GHT, CFW) backend. Read-only. See docs/DIAGNOSTIC_INTERFACE.md. */
#ifndef LZ_PS3_H
#define LZ_PS3_H

#include "../../core/lz_backend.h"

void lz_ps3_init(lz_backend *be);
void lz_ps3_set_cancel(int on);
/* Which ATAPI transport answered: "616", "604", "none" or "untried". */
const char *lz_ps3_atapi_transport(void);
/* Cheap, drive-free check used by the main screen: is something mounted at /dev_bdvd? */
int lz_ps3_bdvd_mounted(void);

#endif
