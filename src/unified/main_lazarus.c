/* Lazarus unified frontend (private preview, LAZR00007).
 *
 * PS button / XMB: the in-game XMB is composited at flip time. Earlier Lazarus apps
 * flipped only on change and suppressed drawing while the overlay was up, so with the
 * XMB open no frames were presented. This loop presents a frame at a steady ~30 Hz in
 * every state (overlay included) and only ignores controller input while the system
 * menu is open. Exit requests cancel the worker, which checkpoints its journal. */
#include "lzu.h"
#include "../app/ui.h"
#include <io/pad.h>
#include <lv2/systime.h>
#include <sys/mutex.h>
#include <sys/thread.h>
#include <sys/systime.h>
#include <sysutil/sysutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Main menu: the one thing most owners need, then a sub-menu for the rest. */
enum item { I_RECOVER, I_ADVANCED, I_DEST, I_EXIT, ITEMS };
static const char *const items[ITEMS] = {"Create a playable backup", "Advanced", "Destination", "Exit"};
enum sitem { S_VERIFY, S_INSPECT, S_PRESERVE, S_RAWISO, S_BACK, SITEMS };
static const char *const sitems[SITEMS] = {
    "Verify Backup", "Inspect Disc Headers", "Preserve RAW (No Key Required)", "Create ISO from RAW", "Back"
};
static const char *const sdesc[SITEMS] = {
    "Check a finished backup again, file by file.",
    "Read the disc's headers and say what the PS3 returns. Writes only a small report.",
    "Keep every readable sector of the disc, no key needed. Can be resumed and completed later.",
    "Turn a complete RAW preservation into a playable ISO, without the disc. Needs your key.",
    "Back to the main menu."
};
static const uint32_t palette[] = {0x00606060u,0x003687ceu,0x004bbd58u,0x00f24949u,0x00efc647u,0x00a85ce0u};
static sys_mutex_t lock;
static sys_ppu_thread_t worker;
static struct lzu_status shown, work_status;
static unsigned menu, smenu, sub, dest, action;   /* sub: 1 = the Advanced sub-menu is open */
static int busy, have, cancel_flag, finished, closing, overlay, confirm_read, ask_answer;
static int eject_on = 1;   /* D-042: owner's choice, default on (D-037's original behavior) */
static char note[128];

static int stop_cb(void *v) { int x; (void)v; sysMutexLock(lock,0); x = cancel_flag || closing; sysMutexUnlock(lock); return x; }
static int ask_cb(void *v)
{
    int x; (void)v;
#ifdef LZ_UNIFIED_HOST
    if (!getenv("LZ_SIM_ASK")) return 1;   /* simulator: answer yes unless a test wants the real prompt */
#endif
    sysMutexLock(lock,0); x = ask_answer; sysMutexUnlock(lock); return x;
}
static void sink_cb(void *v, const struct lzu_status *s) { (void)v; sysMutexLock(lock,0); shown = *s; sysMutexUnlock(lock); }
static void run(void *v)
{
    struct lzu_host host = {stop_cb,sink_cb,NULL,0,ask_cb,0};
    (void)v;
    host.raw_confirm = confirm_read;
    host.no_eject = !eject_on;
    lzu_run((enum lzu_action)action,dest,&host,&work_status);
    sysMutexLock(lock,0); shown = work_status; finished = 1; sysMutexUnlock(lock);
    sysThreadExit(0);
}
static void event(u64 id, u64 arg, void *v)
{
    (void)arg; (void)v;
    if (id == SYSUTIL_EXIT_GAME) { sysMutexLock(lock,0); closing = 1; cancel_flag = 1; sysMutexUnlock(lock); }
    else if (id == SYSUTIL_MENU_OPEN || id == SYSUTIL_DRAW_BEGIN) overlay = 1;
    else if (id == SYSUTIL_MENU_CLOSE || id == SYSUTIL_DRAW_END) overlay = 0;
}
static unsigned buttons(void)
{
    padData d; memset(&d,0,sizeof(d));
    if (ioPadGetData(0,&d) || !d.len) return 0;
    return (d.BTN_UP?1u:0u)|(d.BTN_DOWN?2u:0u)|(d.BTN_LEFT?4u:0u)|(d.BTN_RIGHT?8u:0u)|
           (d.BTN_TRIANGLE?16u:0u)|(d.BTN_CROSS?32u:0u)|(d.BTN_CIRCLE?64u:0u)|(d.BTN_SQUARE?128u:0u);
}
static double mib(uint64_t b) { return b / 1048576.0; }
#define LZB_SECTOR_UI 2048u
static void clock_text(char *o, size_t n, uint64_t us)
{ uint64_t s = us / 1000000; snprintf(o,n,"%02u:%02u:%02u",(unsigned)(s/3600),(unsigned)(s/60%60),(unsigned)(s%60)); }
#define ROOM (*r < lim)
static void progress_lines(int *r, const struct lzu_status *p, int running, int lim)
{
    int c = ui_cols(), x;
    char el[16], eta[24] = "";
    uint64_t speed = 0;
    clock_text(el,sizeof(el),p->elapsed_us);
    if (p->source_us && p->session_verified) speed = p->session_verified * 1000000 / p->source_us;
    if (running && (p->phase == LZU_P_ACQUIRE) && speed && p->session_verified > (UINT64_C(64) << 20) &&
        p->total > p->verified) {
        char t[16]; clock_text(t,sizeof(t),(p->total - p->verified) / speed * 1000000);
        snprintf(eta,sizeof(eta)," | ETA ~%s",t);
    }
    if (ROOM && running) ui_textf(0,(*r)++,COL_ACCENT,"Phase: %s",
                                  p->dec_checked && p->phase == LZU_P_BACKUP ? "Checking the decrypted image" :
                                  p->dec_checked && p->phase == LZU_P_VERIFY ? "Comparing with your earlier backup" :
                                  p->phase == LZU_P_VERIFY && p->key == LZU_K_MATCHED ? "Reading back the written image" :
                                  p->phase == LZU_P_PUBLISH && p->key == LZU_K_MATCHED ? "Placing the image in PS3ISO" :
                                  lzu_phase_name(p->phase));
    if (running && p->action == LZU_A_PRESERVE_RAW && p->phase != LZU_P_RAW_READ && p->phase != LZU_P_RAW_VERIFY) {
        if (ROOM && p->raw_id[0]) ui_textf(0,(*r)++,COL_DIM,"Raw image %.*s",c > 14 ? c - 12 : 2,p->raw_id);
        if (ROOM) ui_text(0,(*r)++,COL_DIM,"O cancels; progress is kept and Preserve RAW resumes.");
        return;
    }
    if (running && (p->phase == LZU_P_RAW_READ || p->phase == LZU_P_RAW_VERIFY)) {
        uint64_t sp = p->raw_us ? p->raw_session * 1000000 / p->raw_us : 0, left = p->raw_sectors - p->raw_read;
        uint64_t warm = p->total / 64 < (UINT64_C(64) << 20) ? p->total / 64 : UINT64_C(64) << 20;
        if (ROOM) ui_textf(0,(*r)++,COL_DIM,"Raw image %.*s",c > 14 ? c - 12 : 2,p->raw_id);
        if (ROOM) ui_textf(0,(*r)++,COL_TEXT,"%s %.1f / %.1f MiB (%.1f%%)",p->phase == LZU_P_RAW_READ ? "Preserved" : "Read back",
                           mib(p->verified),mib(p->total),p->total ? 100.0 * (double)p->verified / (double)p->total : 0.0);
        if (ROOM) ui_bar(0,(*r)++,c,(uint32_t)(p->total ? p->verified * 1000 / p->total : 0),1000,COL_PASS);
        if (ROOM && p->phase == LZU_P_RAW_READ) {
            if (sp && p->raw_session >= warm && left) clock_text(eta,sizeof(eta),left * LZB_SECTOR_UI / sp * 1000000);
            ui_textf(0,(*r)++,COL_DIM,"Read %.1f MiB/s | elapsed %s%s%s",sp / 1048576.0,el,eta[0] ? " | ETA ~" : "",eta);
            if (ROOM) ui_textf(0,(*r)++,p->raw_failed || p->raw_uncertain ? COL_WARN : COL_DIM,
                               "Failed %llu | uncertain %llu | unread %llu sectors",(unsigned long long)p->raw_failed,
                               (unsigned long long)p->raw_uncertain,(unsigned long long)p->raw_unread);
            if (ROOM) ui_textf(0,(*r)++,COL_DIM,"Parts complete %u / %u | read errors %llu (retries %llu)",p->raw_parts_done,
                               p->raw_parts,(unsigned long long)p->raw_errors,(unsigned long long)p->raw_retries);
        } else if (ROOM) ui_textf(0,(*r)++,COL_DIM,"Elapsed %s",el);
        if (ROOM) ui_text(0,(*r)++,COL_DIM,"O cancels; progress is kept and Preserve RAW resumes.");
        return;
    }
    if (running && p->phase == LZU_P_WAIT) {
        if (ROOM) ui_text(0,(*r)++,COL_WARN,"Expected game headers not confirmed.");
        if (ROOM) ui_text(0,(*r)++,COL_WARN,"Disc authentication status unknown.");
        if (ROOM) ui_text(0,(*r)++,COL_TEXT,"Eject the disc, clean it, insert it again.");
        if (ROOM) ui_text(0,(*r)++,COL_TEXT,"Lazarus re-checks it automatically and starts when it reads correctly.");
        if (ROOM) ui_textf(0,(*r)++,COL_DIM,"Re-insertions checked: %u   (game data headers ok %u/%u)",p->reinserts,
                           p->rep_data_ok,p->rep_data_checked);
        if (ROOM && p->backup != LZU_B_NONE)
            ui_textf(0,(*r)++,COL_DIM,"Your backup: %s %.*s",lzu_backup_name(p->backup),c > 40 ? c - 30 : 10,p->backup_path);
        return;
    }
    if (running && p->phase == LZU_P_KEY) {
        if (ROOM) ui_text(0,(*r)++,COL_TEXT,"Looking in LAZARUS/KEYS on the HDD and USB drives");
        if (ROOM) ui_textf(0,(*r)++,COL_DIM,"Key files read: %u   keys tested: %u",p->key_files,p->keys_tested);
        return;
    }
    if (running && p->key == LZU_K_MATCHED && p->dec != LZU_D_PLACED &&
        (p->phase == LZU_P_DECRYPT || p->phase == LZU_P_VERIFY || p->phase == LZU_P_BACKUP || p->phase == LZU_P_PUBLISH)) {
        const char *what = p->phase == LZU_P_DECRYPT ? "Decrypted" : p->dec_checked ? "Compared" : "Read back";
        /* speed over this session's decrypt loop only (key search, waits and resumed work excluded);
         * the ETA waits for 64 MiB (or 1/64 of a small disc) so the first reads do not swing it */
        uint64_t sp = p->dec_us ? p->dec_session * 1000000 / p->dec_us : 0;
        uint64_t warm = p->dec_total / 64 < (UINT64_C(64) << 20) ? p->dec_total / 64 : UINT64_C(64) << 20;
        if (ROOM) ui_textf(0,(*r)++,COL_DIM,"Disc key: %.*s",c > 14 ? c - 12 : 2,p->key_label);
        if (p->phase == LZU_P_BACKUP || p->phase == LZU_P_PUBLISH) {
            /* the image check reads every file once: same checks as an owner backup */
            if (ROOM && p->current[0]) ui_textf(0,(*r)++,COL_DIM,"File: %.*s",c > 8 ? c - 6 : 2,p->current);
            if (ROOM) ui_textf(0,(*r)++,COL_TEXT,"Files hashed %u / %u | headers ok %u",p->b_hashed,p->b_files,p->b_hdr_ok);
            if (ROOM) ui_bar(0,(*r)++,c,p->b_files ? p->b_hashed * 1000 / p->b_files : 0,1000,COL_PASS);
        } else {
            if (ROOM) ui_textf(0,(*r)++,COL_TEXT,"%s %.1f / %.1f MiB (%.1f%%)",what,mib(p->verified),mib(p->total),
                               p->total ? 100.0 * (double)p->verified / (double)p->total : 0.0);
            if (ROOM) ui_bar(0,(*r)++,c,(uint32_t)(p->total ? p->verified * 1000 / p->total : 0),1000,COL_PASS);
        }
        if (ROOM && p->phase == LZU_P_DECRYPT) {
            if (sp && p->dec_session >= warm && p->dec_total > p->dec_done)
                clock_text(eta,sizeof(eta),(p->dec_total - p->dec_done) / sp * 1000000);
            ui_textf(0,(*r)++,COL_DIM,"Read %.1f MiB/s | elapsed %s%s%s",sp / 1048576.0,el,eta[0] ? " | ETA ~" : "",eta);
        }
        if (ROOM) ui_textf(0,(*r)++,p->dec_read_errors ? COL_WARN : COL_DIM,"Read errors %llu (retries %llu)",
                           (unsigned long long)p->dec_read_errors,(unsigned long long)p->dec_retries);
        if (ROOM) ui_text(0,(*r)++,COL_DIM,"O cancels; progress is kept and Create a playable backup resumes.");
        return;
    }
    if (ROOM && running && p->current[0]) ui_textf(0,(*r)++,COL_DIM,"File: %.*s",c > 8 ? c - 6 : 2,p->current);
    if (ROOM) ui_textf(0,(*r)++,COL_TEXT,"Verified %.1f / %.1f MiB (%.1f%%)",mib(p->verified),mib(p->total),
             p->total ? 100.0 * (double)p->verified / (double)p->total : 0.0);
    if (ROOM) ui_bar(0,(*r)++,c,(uint32_t)(p->total ? p->verified * 1000 / p->total : 0),1000,COL_PASS);
    if (ROOM) ui_textf(0,(*r)++,p->partial ? COL_WARN : COL_TEXT,"Files %u: %u verified, %u pending, %u need recovery, %u errors",
             p->files,p->complete,p->pending,p->partial,p->errors);
    if (ROOM) ui_textf(0,(*r)++,COL_TEXT,"Reads %llu ok, %llu errors, %llu retries, %.2f MiB recovered after retry",
             (unsigned long long)p->reads_ok,(unsigned long long)p->read_errors,(unsigned long long)p->retries,
             mib(p->retry_recovered));
    if (ROOM) ui_textf(0,(*r)++,p->failed || p->conflict ? COL_WARN : COL_TEXT,"Unread %.1f MiB | failed %.2f MiB | conflicting %.2f MiB",
             mib(p->unread),mib(p->failed),mib(p->conflict));
    if (ROOM) ui_textf(0,(*r)++,COL_DIM,"Verified speed %.1f MiB/s | elapsed %s%s",speed / 1048576.0,el,eta);
    if (ROOM && (p->struct_ok || p->struct_warn))
        ui_textf(0,(*r)++,p->struct_warn ? COL_WARN : COL_DIM,"Header check: %u expected, %u UNEXPECTED",
                 p->struct_ok,p->struct_warn);
    if (ROOM && running && (p->adaptive || p->file.failed || p->file.uncertain || p->phase == LZU_P_RECOVER)) {
        for (x = 0; x < 32 && x < c; ++x) ui_fill_row(*r,x,1,palette[p->file.sectors[x] < 6 ? p->file.sectors[x] : 0]);
        ui_text(34,(*r)++,COL_DIM,"current file map");
    }
}
/* Lines are dropped, least important last, once the screen is full (lim = first footer row). */
static void wrap_room(int *r, int lim, int c, int max, uint32_t col, const char *s)
{ if (*r < lim && s[0]) *r += ui_wrap(0,*r,c,lim - *r < max ? lim - *r : max,col,s); }
static void result_lines(int *r, const struct lzu_status *p, int lim)
{
    int c = ui_cols(), keyed = p->key == LZU_K_MATCHED,
        gated = p->action == LZU_A_RECOVER && p->rep == LZU_R_UNDECRYPTED && !p->verified && !keyed;
    uint32_t col = p->outcome == LZU_O_COMPLETE ? COL_PASS : p->outcome == LZU_O_PARTIAL ? COL_WARN : COL_FAIL;
    {   /* how long this run took (a resumed job shows its last run; the report has the per-phase times) */
        char took[16]; clock_text(took,sizeof(took),p->elapsed_us);
        if (ROOM) ui_textf(0,(*r)++,col,"RESULT: %s | took %s",lzu_outcome_name(p->outcome),took);
    }
    if (p->action == LZU_A_PRESERVE_RAW) {
        static const char *const sn[] = {"-","INCOMPLETE","COMPLETE (not verified)","VERIFIED (readback equal)"};
        if (ROOM) ui_textf(0,(*r)++,p->raw_state == 3 ? COL_PASS : COL_WARN,"RAW %s",sn[p->raw_state < 4 ? p->raw_state : 0]);
        if (ROOM) ui_textf(0,(*r)++,p->raw_failed || p->raw_uncertain || p->raw_unread ? COL_WARN : COL_DIM,
                           "Sectors read %llu / %llu | failed %llu | uncertain %llu | unread %llu",(unsigned long long)p->raw_read,
                           (unsigned long long)p->raw_sectors,(unsigned long long)p->raw_failed,
                           (unsigned long long)p->raw_uncertain,(unsigned long long)p->raw_unread);
        if (ROOM) ui_text(0,(*r)++,COL_DIM,"Not decrypted. Use Create ISO from RAW with your key. REFERENCE NOT TESTED");
        wrap_room(r,lim,c,2,COL_DIM,p->raw_dir);
        wrap_room(r,lim,c,3,COL_WARN,p->note);
        wrap_room(r,lim,c,2,COL_DIM,p->report);
        return;
    }
    if (gated) {
        /* nothing was acquired: say why, and what the owner's backup offers */
        if (ROOM) ui_text(0,(*r)++,COL_WARN,"Game header mismatch. Authentication status unknown.");
        if (ROOM) ui_text(0,(*r)++,COL_DIM,"No disc files copied.");
    } else if (keyed) {
        if (ROOM) ui_textf(0,(*r)++,COL_DIM,"Disc key: %.*s (your LAZARUS/KEYS)",c > 40 ? c - 32 : 8,p->key_label);
        if (ROOM && p->dec == LZU_D_PLACED)
            ui_text(0,(*r)++,COL_PASS,p->action == LZU_A_RAW_TO_ISO ? "Readback matches what was written; checks against the RAW passed."
                                                                       : "Readback matches what was written; checks against the disc passed.");
        else if (ROOM) ui_textf(0,(*r)++,COL_WARN,"Decrypted image: %s (see report)",lzu_dec_name(p->dec));
        if (ROOM && p->cmp_state == 1) ui_textf(0,(*r)++,COL_PASS,"Identical to your earlier backup over %.0f MiB.",mib(p->cmp_bytes));
        else if (ROOM && p->cmp_state == 2) ui_textf(0,(*r)++,COL_WARN,"Differs from your earlier backup in %llu sectors.",
                                                     (unsigned long long)p->cmp_diff_sectors);
        else if (ROOM && p->cmp_state == 3) ui_text(0,(*r)++,COL_WARN,"Comparison with your earlier backup could not be completed.");
        else if (ROOM && p->dec == LZU_D_PLACED) ui_text(0,(*r)++,COL_DIM,"No independent reference was available.");
    } else if (p->action == LZU_A_RECOVER || p->action == LZU_A_VERIFY) {
        if (ROOM) ui_textf(0,(*r)++,p->verified_all ? COL_PASS : COL_WARN,"%s | %s",
                           p->verified_all ? "VERIFIED (full readback)" : "NOT FULLY VERIFIED",
                           p->struct_warn ? "STRUCTURAL WARNING" : "headers as expected");
        if (ROOM) ui_text(0,(*r)++,COL_DIM,"REFERENCE NOT TESTED | PLAYABILITY UNTESTED");
    }
    if (p->published && p->outcome == LZU_O_COMPLETE && (p->action == LZU_A_RECOVER || p->action == LZU_A_PUBLISH)) {
        if (ROOM) ui_text(0,(*r)++,COL_PASS,"Ready in GAMES. Load it with webMAN MOD / multiMAN:");
        wrap_room(r,lim,c,1,COL_PASS,p->games_path);
    }
    if (gated && ROOM && p->key != LZU_K_NOT_TRIED)
        ui_textf(0,(*r)++,COL_WARN,"Disc key: %s (%u keys tested in LAZARUS/KEYS)",lzu_key_name(p->key),p->keys_tested);
    if (p->backup == LZU_B_READY && keyed && p->dec == LZU_D_PLACED) {
        if (ROOM) ui_text(0,(*r)++,COL_PASS,"Mount it with webMAN MOD / multiMAN:");
        wrap_room(r,lim,c,2,COL_PASS,p->backup_path);
        if (ROOM) ui_text(0,(*r)++,COL_DIM,"PLAYABILITY UNTESTED until you launch it.");
    } else if (keyed) {
        /* the image check reuses the backup fields; the note and report carry the details */
    } else if (p->backup == LZU_B_READY) {
        if (ROOM) ui_text(0,(*r)++,COL_PASS,"Readable ISO candidate. Test with webMAN MOD / multiMAN:");
        wrap_room(r,lim,c,2,COL_PASS,p->backup_path);
        if (ROOM) ui_text(0,(*r)++,COL_DIM,"PLAYABILITY UNTESTED until you launch it.");
    } else if (p->backup == LZU_B_INCOMPLETE) {
        if (ROOM) ui_textf(0,(*r)++,COL_WARN,"Your backup is incomplete: %u of %u parts, %u of %u files present",
                           p->b_parts,p->b_parts_expected,p->b_present,p->b_files);
        wrap_room(r,lim,c,1,COL_DIM,p->backup_path);
    } else if (ROOM && p->backup != LZU_B_NONE)
        ui_textf(0,(*r)++,COL_WARN,"Your backup: %s (see report)",lzu_backup_name(p->backup));
    if (ROOM && p->ejected == 1) ui_text(0,(*r)++,COL_DIM,"Disc ejected.");
    else if (ROOM && p->ejected == 2)
        ui_textf(0,(*r)++,COL_WARN,"Could not eject the disc (0x%08x). Use the eject button.",(unsigned)p->eject_rc);
    if (!(keyed && p->dec == LZU_D_PLACED)) wrap_room(r,lim,c,2,COL_WARN,p->note); /* placed: said above */
    wrap_room(r,lim,c,2,COL_DIM,p->report);
}
static void draw(void)
{
    int r = 0, c = ui_cols(), bottom = ui_rows(), i;
    struct lzu_status p;
    sysMutexLock(lock,0); p = shown; sysMutexUnlock(lock);
    ui_begin();
    ui_text(0,r++,COL_TITLE,"LAZARUS DISC RECOVERY");
    /* the output is not a setting: a disc decrypted with the owner's key always becomes a split ISO in
     * PS3ISO (D-036); a disc the PS3 reads itself becomes a JB folder placed in GAMES by Recover */
    ui_textf(0,r++,COL_DIM,"Disc %s %s | dest %s%s",p.title[0] ? p.title : "-",p.revision,lzu_dest_name(dest),
             p.key == LZU_K_MATCHED ? " | ISO in PS3ISO" : "");
    ui_hline(r++,COL_SEL);
    if (busy && p.ask) {
        ui_text(0,r++,COL_FAIL,"THIS COPY WILL NOT BE PLAYABLE");
        r += ui_wrap(0,r,c,5,COL_TEXT,"The console returns this game's launch file undecrypted, and no fitting disc key "
                     "was found in LAZARUS/KEYS (HDD or USB drives).");
        r += 1 + ui_wrap(0,r + 1,c,5,COL_WARN,"Copying anyway takes hours. The result stays in LAZARUS and is never "
                         "published to GAMES. With your key, Lazarus makes a playable ISO instead.");
    } else if (busy) {
        if (stop_cb(NULL)) ui_text(0,r++,COL_WARN,"Cancelling: saving a checkpoint...");
        progress_lines(&r,&p,1,bottom - 1);
    } else {
        if (sub) {
            ui_text(0,r++,COL_DIM,"Advanced");
            for (i = 0; i < SITEMS && r < bottom - 3; ++i, ++r) {
                uint32_t col = (unsigned)i == smenu ? COL_ACCENT : COL_TEXT;
                if ((unsigned)i == smenu) ui_fill_row(r,0,c,COL_SEL);
                if (i == S_PRESERVE) ui_textf(1,r,col,"%s [SQUARE 2nd read: %s]",sitems[i],confirm_read ? "ON" : "off");
                else ui_text(1,r,col,sitems[i]);
            }
            if (r + 2 < bottom - 1) r += 1 + ui_wrap(0,r + 1,c,2,COL_DIM,sdesc[smenu]);
        } else for (i = 0; i < ITEMS && r < bottom - 2; ++i, ++r) {
            uint32_t col = (unsigned)i == menu ? COL_ACCENT : COL_TEXT;
            if ((unsigned)i == menu) ui_fill_row(r,0,c,COL_SEL);
            if (i == I_DEST) ui_textf(1,r,col,"%s: %s  (LEFT/RIGHT)",items[i],lzu_dest_name(dest));
            else if (i == I_ADVANCED) ui_textf(1,r,col,"%s  >",items[i]);
            else if (i == I_RECOVER) ui_textf(1,r,col,"%s [SQUARE eject when done: %s]",items[i],eject_on ? "ON" : "off");
            else ui_text(1,r,col,items[i]);
        }
        if (!have && !sub && r + 4 < bottom - 1)
            r += 1 + ui_wrap(0,r + 1,c,3,COL_DIM,"The method is chosen by the disc, not by you:\n"
                             "the PS3 reads it -> JB Folder in GAMES\n"
                             "it needs your disc key -> ISO in PS3ISO");
        if (have) {
            ui_hline(r++,COL_SEL); result_lines(&r,&p,bottom - 2);
            if (!(p.rep == LZU_R_UNDECRYPTED && (!p.verified || p.key == LZU_K_MATCHED)) &&
                p.action != LZU_A_PRESERVE_RAW && p.action != LZU_A_RAW_TO_ISO) progress_lines(&r,&p,0,bottom - 2);
        }
        if (note[0] && r < bottom - 2) r += ui_wrap(0,r,c,1,COL_WARN,note);
    }
    if (busy && p.ask) ui_text(0,bottom - 1,COL_ACCENT,"X Continue anyway    O Cancel (nothing is written)");
    else if (busy) ui_text(0,bottom - 1,COL_ACCENT,action == LZU_A_PRESERVE_RAW || action == LZU_A_RAW_TO_ISO ?
                      "O Cancel (progress is kept; start the same item again to resume)" :
                      "O Cancel (progress is kept; Create a playable backup resumes)");
    else ui_text(0,bottom - 1,COL_ACCENT,sub ? "UP/DOWN select   X start   O back" : "UP/DOWN select   X start   O exit");
    ui_end();
}
static void start(unsigned a)
{
    action = a; note[0] = 0; ask_answer = 0;
    sysMutexLock(lock,0); finished = cancel_flag = 0; memset(&shown,0,sizeof(shown)); sysMutexUnlock(lock);
    if (!sysThreadCreate(&worker,run,NULL,1500,0x40000,THREAD_JOINABLE,(char *)"lz_unified")) { busy = 1; have = 0; }
    else strcpy(note,"Could not start the worker thread.");
}
int main(void)
{
    sys_mutex_attr_t attr;
    unsigned prev = 0;
    int64_t last = 0;
    sysMutexAttrInitialize(attr);
    if (sysMutexCreate(&lock,&attr) || sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0,event,NULL)) return 1;
    if (ui_init()) { sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0); return 1; }
    if (ioPadInit(7)) { sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0); return 1; }
    for (;;) {
        unsigned now_b, pressed; int64_t t;
        sysUtilCheckCallback();
        now_b = buttons();                 /* keep polling; input is discarded during the XMB */
        pressed = overlay ? 0 : now_b & ~prev; prev = now_b;
        if (busy) {
            int done, asking;
            sysMutexLock(lock,0); asking = shown.ask; sysMutexUnlock(lock);
            if ((pressed & 32) && asking) { sysMutexLock(lock,0); ask_answer = 1; sysMutexUnlock(lock); }
            if (pressed & 64) { sysMutexLock(lock,0); cancel_flag = 1; sysMutexUnlock(lock); }
            sysMutexLock(lock,0); done = finished; sysMutexUnlock(lock);
            if (done) { u64 rv; sysThreadJoin(worker,&rv); busy = 0; have = 1; }
        } else if (closing) break;
        else if (pressed) {
            if (pressed & 64) { if (sub) { sub = 0; note[0] = 0; } else break; }
            else if (sub) {
                if (pressed & 1) smenu = (smenu + SITEMS - 1) % SITEMS;
                else if (pressed & 2) smenu = (smenu + 1) % SITEMS;
                else if ((pressed & 128) && smenu == S_PRESERVE) confirm_read = !confirm_read;
                else if (pressed & 32) {
                    if (smenu == S_BACK) sub = 0;
                    else start(smenu == S_VERIFY ? LZU_A_VERIFY : smenu == S_PRESERVE ? LZU_A_PRESERVE_RAW :
                               smenu == S_RAWISO ? LZU_A_RAW_TO_ISO : LZU_A_INSPECT);
                }
            }
            else if (pressed & 1) menu = (menu + ITEMS - 1) % ITEMS;
            else if (pressed & 2) menu = (menu + 1) % ITEMS;
            else if ((pressed & (4|8)) && menu == I_DEST) dest = (dest + (pressed & 8 ? 1 : LZU_DESTS - 1)) % LZU_DESTS;
            else if ((pressed & 128) && menu == I_RECOVER) eject_on = !eject_on;
            else if (pressed & 32) {
                if (menu == I_EXIT) break;
                else if (menu == I_ADVANCED) { sub = 1; note[0] = 0; }
                else if (menu == I_DEST) dest = (dest + 1) % LZU_DESTS;
                else start(LZU_A_RECOVER);
            }
        }
        /* Present a frame at ~30 Hz in every state, including while the XMB is open. */
        t = sysGetSystemTime();
        if (t < last || t - last >= 33000) {
            if (ui_flip_wait_bounded(100000) == 0) { draw(); last = t; }
        }
        sysUsleep(8000);
    }
    ui_flip_wait_bounded(3000000);
    ui_shutdown();
    ioPadEnd();
    sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
    return 0;
}
