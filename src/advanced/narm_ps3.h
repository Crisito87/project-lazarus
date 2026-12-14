#ifndef NARM_PS3_H
#define NARM_PS3_H
#include "narm.h"
#define NA_PS3_SLOTS 16u
#define NA_PS3_PRESETS 9u
#define NA_PS3_ROOT "/dev_hdd0/LAZARUS_ARM"

struct na_ps3 {
    char source[NA_PATH + 16], job[64];
    int fd[3], source_fd;
    unsigned preset;
    int (*stop)(void *);
    void (*notify)(void *);
    void *user;
    uint8_t sfo_buf[16384] __attribute__((aligned(128)));
};
const char *na_ps3_preset(unsigned);
void na_ps3_init(struct na_ps3 *, unsigned preset, unsigned slot, int (*stop)(void *),
                 void (*notify)(void *), void *);
int na_ps3_identity(void *, struct na_identity *);
int na_ps3_files(struct na_ps3 *, int create, uint64_t payload, uint64_t reserve);
void na_ps3_ops(struct na_ps3 *, struct na_ops *);
void na_ps3_close(struct na_ps3 *);
int na_ps3_report(struct na_ps3 *, const char *, size_t, char *, size_t);
#endif
