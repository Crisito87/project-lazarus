/* Read-only raw sector access to the PS3 Blu-ray drive (syscalls 600 open, 601 close,
 * 602 read, 609 device info; never 603, 604 or 864). Used by the D-036 path. The one other drive
 * command is lzb_eject (D-037): a fixed, non-data START STOP UNIT eject packet through 616. */
#ifndef LZU_BD_H
#define LZU_BD_H
#include <stdint.h>

#define LZB_SECTOR 2048u
#define LZB_MAX 32u      /* sectors per read (64 KiB) */

/* 0 on success; *sectors = device sector count. */
int lzb_open(uint64_t *sectors);
/* Reads n (1..LZB_MAX) sectors at lba into buf. 0 on success, else the lv2 return code. */
int lzb_read(uint64_t lba, uint32_t n, void *buf);
void lzb_close(void);
/* D-037: releases the disc (ATAPI START STOP UNIT, IMMED=1, LoEj=1, Start=0; no data phase).
 * Closes the raw handle first. 0 on success, else the lv2 return code. */
int lzb_eject(void);
#endif
