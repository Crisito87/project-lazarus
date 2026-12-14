/* Private NARM experimental frontend. Does not link either existing app. */
#include "narm_ps3.h"
#include "../app/ui.h"
#include <io/pad.h>
#include <lv2/systime.h>
#include <sys/mutex.h>
#include <sys/thread.h>
#include <sys/systime.h>
#include <sysutil/sysutil.h>
#include <stdio.h>
#include <string.h>

enum action { INSPECT, CREATE, RESUME, MAP, VERIFY, AUDIT, REPORT, EXIT, ACTIONS };
static const char *const actions[ACTIONS] = {
    "Inspect Media", "Recover Selected File", "Resume Recovery", "View Recovery Map",
    "Verify Recovered File", "Audit First Verified Block", "Export Report", "Exit"
};
static const uint32_t palette[] = {0x00606060u,0x003687ceu,0x004bbd58u,0x00f24949u,0x00efc647u,0x00a85ce0u};
static struct na_job job;
static struct na_ps3 fs;
static uint8_t scratch[NA_IO_MAX] __attribute__((aligned(128))), check[NA_IO_MAX] __attribute__((aligned(128)));
static sys_mutex_t lock;
static sys_ppu_thread_t worker;
static unsigned selected, slot, menu, task, work_file, work_slot, old_file, old_slot;
static int busy, cancel_flag, finished, closing, overlay, have, complete, raw_io, reportable;
static enum na_status status;
static struct na_progress live;
static struct na_identity old_id;
static uint8_t result_sha[32];
static int64_t start, tick, elapsed;
static uint64_t run_base;
static char note[128];

static int stopped(void *v)
{
    int x; (void)v;
    sysMutexLock(lock,0); x = cancel_flag; sysMutexUnlock(lock);
    return x;
}
static void cancel(void)
{ sysMutexLock(lock,0); cancel_flag=1; sysMutexUnlock(lock); }
static void progress(void *v)
{
    int64_t now = sysGetSystemTime();
    struct na_progress p; (void)v;
    if (tick >= 0 && now >= tick && now - tick < 250000) return;
    tick = now;
    na_snapshot(&job,&p,1);
    sysMutexLock(lock,0); live=p; sysMutexUnlock(lock);
}
static void run(void *v)
{
    struct na_ops ops; struct na_progress p;
    const uint64_t reserve = UINT64_C(64) << 20;
    struct na_identity id;
    struct na_policy policy = {65536,1,16384,7,7,160000,0,reserve,0,0};
    enum na_status st = NA_IDENTITY;
    u64 sec = 0, ns = 0, token;
    int ok = 0, original = 0, opened = 0;
    unsigned i;
    (void)v;
    memset(&id,0,sizeof(id)); memset(&p,0,sizeof(p)); memset(&job,0,sizeof(job));
    memset(result_sha,0,sizeof(result_sha));
    na_ps3_init(&fs,work_file,work_slot,stopped,progress,NULL);
    if (stopped(NULL)) { st=NA_CANCEL; goto done; }
    if (na_ps3_identity(&fs,&id)) goto done;
    p.expected=id.size;
    if (task==INSPECT) { st=stopped(NULL) ? NA_CANCEL : NA_OK; goto done; }
    if (stopped(NULL)) { st=NA_CANCEL; goto done; }
    original=na_ps3_files(&fs,task==CREATE,id.size,reserve);
    if (original) { st=(uint32_t)original==0x80010023u ? NA_SPACE : NA_STORAGE; goto done; }
    na_ps3_ops(&fs,&ops);
    policy.pack_limit=id.size*3+NA_IO_MAX;
    sysGetCurrentTime(&sec,&ns);
    token=(sec<<32) ^ ns ^ (u64)sysGetSystemTime() ^ ((u64)work_slot<<16);
    if (!token) token=1;
    tick=-1;
    st=na_open(&job,&ops,&policy,token,token,task==CREATE,scratch,check,sizeof(scratch));
    if (st!=NA_OK) goto capture;
    opened=1;
    sysMutexLock(lock,0); run_base=job.verified; sysMutexUnlock(lock);
    if (task==AUDIT) {
        for (i=0;i<job.count && job.cells[i].state!=NA_VERIFIED;++i) {}
        st=i==job.count ? NA_PARTIAL : na_audit(&job,i);
        if (st==NA_OK && job.conflict) st=NA_PARTIAL;
    } else if (task==VERIFY) {
        st=na_verify_output(&job); ok=st==NA_OK;
    } else if (task==CREATE || task==RESUME) {
        if (!job.exporting) st=na_recover(&job,24000);
        if (st==NA_OK) { st=na_export(&job); ok=st==NA_OK; }
    }
capture:
    if (job.cells && !job.poisoned) na_snapshot(&job,&p,1);
    if (job.cells && job.poisoned) {
        memset(&p,0,sizeof(p));
        p.expected=id.size; /* an in-memory applied record might not be durable */
    }
    if (!original) original=job.raw_io;
    if (ok && job.sealed) memcpy(result_sha,job.final_sha,32);
    na_close(&job);
done:
    na_ps3_close(&fs);
    raw_io=original; old_id=id; reportable=opened;
    old_file=work_file; old_slot=work_slot; complete=ok; status=st;
    {
        int64_t end=sysGetSystemTime(); elapsed=start<0 || end<start ? -1 : end-start;
    }
    sysMutexLock(lock,0); live=p; finished=1; sysMutexUnlock(lock);
    sysThreadExit(0);
}
static void report(void)
{
    char text[1536], path[128], hex[65];
    static const char d[]="0123456789abcdef";
    int n; unsigned i;
    if (!have || !reportable) { strcpy(note,"Open the matching job before exporting."); return; }
    for (i=0;i<32;++i) { hex[2*i]=d[result_sha[i]>>4]; hex[2*i+1]=d[result_sha[i]&15]; }
    hex[64]=0;
    n=snprintf(text,sizeof(text),
       "LAZARUS NARM REPORT/1\njob=" NA_PS3_ROOT "/slot-%02u\nfile=%s\n"
       "media=%s revision=%s representation=mounted_logical_file_bytes\n"
       "acquisition=%s result=%s output=%s\nreadback=%s reference=NOT_TESTED structure=NOT_TESTED\n"
       "sha256=%s expected=%llu verified=%llu conflicting=%llu\n"
       "pass=%u attempts=%llu offset=%llu pack=%llu journal=%llu staged_output=%llu source_io=%llu dest_read=%llu dest_write=%llu\n"
       "elapsed_us=%lld raw_dest=0x%08X last_read=%s last_native_rc=0x%08X\nEND\n",
       old_slot+1,na_ps3_preset(old_file),old_id.title,old_id.revision,
       live.expected && live.expected==live.verified ? "COVERED" : "PARTIAL",na_status_name(status),
       complete ? "result.candidate" : "NOT_AUTHORIZED",
       complete ? "FULL_MATCH" : "NO_COMPLETE_READBACK_THIS_RUN",complete ? hex : "NA",
       (unsigned long long)live.expected,(unsigned long long)live.verified,(unsigned long long)live.conflict,
       live.pass,(unsigned long long)live.attempts,(unsigned long long)live.current,
       (unsigned long long)live.pack,(unsigned long long)live.map,(unsigned long long)live.output,
       (unsigned long long)live.source_io,
       (unsigned long long)live.dest_read,(unsigned long long)live.dest_write,(long long)elapsed,
       (unsigned)raw_io,live.attempts ? na_read_name(job.last_status) : "NA",(unsigned)job.last_raw);
    na_ps3_init(&fs,old_file,old_slot,NULL,NULL,NULL);
    if (n>0 && (size_t)n<sizeof(text) && !na_ps3_report(&fs,text,(size_t)n,path,sizeof(path)))
        snprintf(note,sizeof(note),"Report saved: %.96s",path);
    else strcpy(note,"Report not confirmed (storage, job or partial write).");
}
static void event(u64 id,u64 arg,void *v)
{
    (void)arg; (void)v;
    if (id==SYSUTIL_EXIT_GAME) { closing=1; if (busy) cancel(); }
    else if (id==SYSUTIL_DRAW_BEGIN || id==SYSUTIL_MENU_OPEN) overlay=1;
    else if (id==SYSUTIL_DRAW_END || id==SYSUTIL_MENU_CLOSE) overlay=0;
}
static unsigned buttons(void)
{
    padData d;
    memset(&d,0,sizeof(d));
    if (ioPadGetData(0,&d) || !d.len) return 0;
    return (d.BTN_UP?1u:0u)|(d.BTN_DOWN?2u:0u)|(d.BTN_LEFT?4u:0u)|(d.BTN_RIGHT?8u:0u)|
           (d.BTN_SQUARE?16u:0u)|(d.BTN_CROSS?32u:0u)|(d.BTN_CIRCLE?64u:0u);
}
static void draw(void)
{
    int r=0, c=ui_cols(), bottom=ui_rows(), x;
    int64_t now=sysGetSystemTime(), duration=busy && start>=0 && now>=start ? now-start : elapsed;
    struct na_progress p;
    uint64_t unresolved, baseline;
    sysMutexLock(lock,0); p=live; baseline=run_base; sysMutexUnlock(lock);
    unresolved=p.verified<=p.expected ? p.expected-p.verified : p.expected;
    ui_begin();
    ui_text(0,r++,COL_TITLE,"LAZARUS | NATIVE ADVANCED RECOVERY (EXPERIMENTAL)");
    ui_textf(0,r++,COL_WARN,"HDD slot %02u/%u | no publishing to GAMES",slot+1,NA_PS3_SLOTS);
    r+=ui_wrap(0,r,c,2,COL_TEXT,na_ps3_preset(busy?work_file:selected));
    ui_hline(r++,COL_SEL);
    ui_textf(0,r++,COL_ACCENT,"%s%s",busy?"Running: ":"Action: ",actions[busy?task:menu]);
    if (busy || have) {
        if (busy && stopped(NULL)) ui_text(0,r++,COL_WARN,"Cancelling between filesystem calls...");
        if (!busy) {
            ui_textf(0,r++,complete?COL_PASS:COL_WARN,"%s | %s | slot %02u",
                     complete ? "COMPLETE / FULL READBACK" : task==INSPECT?"INSPECTION":"NOT COMMITTED THIS RUN",
                     na_status_name(status),old_slot+1);
            ui_textf(0,r++,COL_DIM,"%s %s | %s",old_id.title,old_id.revision,na_ps3_preset(old_file));
        }
        ui_textf(0,r++,COL_TEXT,"Pass %u | offset %llu | %llu tries",p.pass,
                 (unsigned long long)p.current,(unsigned long long)p.attempts);
        ui_textf(0,r++,COL_TEXT,"Verified %llu / %llu B",(unsigned long long)p.verified,(unsigned long long)p.expected);
        ui_textf(0,r++,COL_TEXT,"Unresolved %llu B | conflicting %llu B",
                 (unsigned long long)unresolved,(unsigned long long)p.conflict);
        for (x=0;x<32 && x<c;++x) ui_fill_row(r,x,1,palette[p.sectors[x]<6?p.sectors[x]:0]);
        ++r;
        ui_text(0,r++,COL_DIM,"Gray unread / blue acquired / green verified");
        ui_text(0,r++,COL_DIM,"Red failed / yellow uncertain / purple conflict");
        ui_textf(0,r++,COL_TEXT,"Job data %llu KiB | I/O %llu KiB",
                 (unsigned long long)((p.pack+p.map+p.output)/1024),
                 (unsigned long long)((p.source_io+p.dest_read+p.dest_write)/1024));
        if (duration>0) ui_textf(0,r++,COL_DIM,"%.2f s | newly verified %.2f MiB/s",
                     duration/1000000.0,((p.verified>baseline?p.verified-baseline:0)/1048576.0)
                     *1000000.0/duration);
        if (!busy && complete) ui_textf(0,r++,COL_PASS,"Output: slot-%02u/result.candidate",old_slot+1);
    }
    if (note[0] && r<bottom-2) ui_wrap(0,r,c,1,COL_WARN,note);
    if (busy) ui_text(0,bottom-1,COL_ACCENT,"O Cancel (cannot interrupt blocked syscalls)");
    else {
        ui_text(0,bottom-2,COL_ACCENT,"UP/DOWN Action   LEFT/RIGHT File   SQUARE Next slot");
        ui_text(0,bottom-1,COL_ACCENT,"X Select   O Exit   Reports: /dev_hdd0/LAZARUS_ARM/");
    }
    ui_end();
}
int main(void)
{
    sys_mutex_attr_t attr;
    unsigned prev=0;
    int dirty=1, last_overlay=0;
    int64_t last=0;
    sysMutexAttrInitialize(attr);
    if (sysMutexCreate(&lock,&attr) || sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0,event,NULL)) return 1;
    if (ui_init()) { sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0); return 1; }
    draw();
    if (ui_flip_wait_bounded(3000000) || ioPadInit(7)) {
        sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0); return 1;
    }
    while (!closing || busy) {
        unsigned now, pressed; int64_t clock;
        sysUtilCheckCallback();
        now=buttons(); pressed=now & ~prev; prev=now;
        if (overlay!=last_overlay) { dirty=1; last_overlay=overlay; }
        if (busy) {
            int done;
            if (pressed&64) { cancel(); dirty=1; }
            sysMutexLock(lock,0); done=finished; sysMutexUnlock(lock);
            if (done) { u64 result; sysThreadJoin(worker,&result); busy=0; have=1; dirty=1; }
        } else if (!closing && !overlay && pressed) {
            dirty=1;
            if (pressed&64) closing=1;
            else if (pressed&1) menu=(menu+ACTIONS-1)%ACTIONS;
            else if (pressed&2) menu=(menu+1)%ACTIONS;
            else if (pressed&4) selected=(selected+NA_PS3_PRESETS-1)%NA_PS3_PRESETS;
            else if (pressed&8) selected=(selected+1)%NA_PS3_PRESETS;
            else if (pressed&16) slot=(slot+1)%NA_PS3_SLOTS;
            else if (pressed&32) {
                if (menu==EXIT) closing=1;
                else if (menu==REPORT) report();
                else {
                    task=menu; work_file=selected; work_slot=slot; note[0]=0;
                    start=sysGetSystemTime();
                    sysMutexLock(lock,0); finished=cancel_flag=0; run_base=0; memset(&live,0,sizeof(live)); sysMutexUnlock(lock);
                    if (!sysThreadCreate(&worker,run,NULL,1500,0x20000,THREAD_JOINABLE,(char *)"lz_narm")) {
                        busy=1; have=0;
                    } else { have=0; strcpy(note,"Could not start worker."); }
                }
            }
        }
        clock=sysGetSystemTime();
        if (!closing && !overlay && (dirty || (busy && clock>=last && clock-last>=250000))) {
            if (ui_flip_wait_bounded(3000000)) { closing=1; if (busy) cancel(); }
            else { draw(); last=clock; dirty=0; }
        }
        sysUsleep(16000);
    }
    if (!ui_flip_wait_bounded(3000000)) ui_shutdown();
    ioPadEnd();
    sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
    return 0;
}
