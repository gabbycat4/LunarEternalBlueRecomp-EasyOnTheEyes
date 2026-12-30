#include <sys/stat.h>
#include "lunar_compat.h"
#include <recomp_input.h>
/* Small original-program consumer for the reusable Sega CD machine.
 * Window/audio delivery never drives emulated clocks. */
#include "machine.h"
#include "audio_native.h"
#include "backup.h"
#include "debug.h"
#include "disc_image.h"
#include "standalone_services.h"
#include "bios_services.h"
#include "presentation.h"
#include "lunar_widescreen.h"
#include "lunar_motion.h"
#include "lunar_video.h"
#include "cdd.h"
#include "lunar_mods.h"
#include "lunar_ff.h"
#include "lunar_state.h"
#include "lunar_slots.h"
#include "lunar_limits.h"
#include "audio.h"
#include "engine_worker.h"
#include "lunar_pad.h"
#include "host_wait.h"
#include "video/genesis_hd_gpu.h"
#include "persist_writer.h"
#include <SDL2/SDL.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Phase 5.3b: the game frame runs on the engine worker thread while the main
 * thread shows the previous frame's pictures (240 Hz needs ~16 ms of
 * presentation per frame; the game step takes ~8-9 ms). */
static M68kStepResult lunar_job_result;
extern FILE *lunar_timing_log;                 /* presentation.c */
extern int lunar_fast_read;                    /* presentation.c: Fast disc loading = Fast seek + read */
/* FAST READ ONLY WHILE THE PICTURE IS FROZEN (Dec 6, town1 vs town2): with 4x reads during
 * play the game takes in several streamed sectors at once and pauses its camera 3 frames
 * at a time (entering a town: move 14 / stop 3) - a stutter; at drive speed the same
 * streaming costs only rare 1-frame pauses. Every big wait measured (into/out of battle,
 * doors) is a frozen-screen load, so: boost (75 + 3x75 sectors/s) only after the game's
 * picture has stayed identical for 4 frames; any change -> original speed next frame. */
static uint64_t still_hash; static unsigned still_frames;
/* LUNAR BATTLE SIGNATURE (Dec 6, look4.mot, 12 min: town, map, menus, 4 battles): video regs
 * are identical in battles and fields; only battles keep plane A at 0,0 with plane B 16 px
 * up (VSRAM A - B = -16). Matched exactly the 4 battles (100-206, 221-287, 308-358,
 * 661-701 s), never anything else. 30 frames in a row start a battle (no transition frame
 * can trigger fast-forward); one frame without it ends the battle at once. */
static unsigned battle_run;
/* LUNAR_SUBRAMLOG=file (Dec 6, reduced-battles study): per frame "LSR1" record = frame (u32),
 * battle signature run (u32), plane A h/v scroll (u16 x2), then Sub PRG RAM $2E000-$2FFFF
 * (8 KB: the game's variables - EXP $2E7FE, money $2EFFC live there). */
static FILE *subram_log;
/* LUNAR_RAMDIFF=file (Dec 6): every frame, the bytes that changed in Sub PRG RAM (512 KB) and
 * Word RAM (256 KB), only in 64-byte blocks with <= 8 changed bytes (variables; bulk graphics,
 * sound and code loads are skipped). Record: "LRD1" u32 frame u32 battle_run u16 h u16 v
 * u32 count, then count x (u32 address | u8 value); address: PRG = 0x000000+, Word = 0x800000+. */
static FILE *ramdiff_log;
static uint8_t *rd_prev_prg, *rd_prev_word;
static void ramdiff_frame(const SegaCDMachine *m)
{
    if (!ramdiff_log) return;
    static uint32_t buf[2][65536]; static uint8_t vals[65536];
    const uint8_t *cur[2] = { m->devices.prg, m->devices.word };
    uint8_t *prev[2] = { rd_prev_prg, rd_prev_word };
    size_t len[2] = { sizeof m->devices.prg, sizeof m->devices.word };
    uint32_t n = 0;
    for (int r = 0; r < 2; ++r)
        for (size_t b = 0; b < len[r]; b += 64) {
            if (!memcmp(cur[r] + b, prev[r] + b, 64)) continue;
            int c = 0;
            for (int k = 0; k < 64; ++k) c += cur[r][b + k] != prev[r][b + k];
            if (c <= 8)
                for (int k = 0; k < 64 && n < 65536; ++k)
                    if (cur[r][b + k] != prev[r][b + k]) { buf[0][n] = (uint32_t)(b + k) | (r ? 0x800000u : 0); vals[n++] = cur[r][b + k]; }
            memcpy(prev[r] + b, cur[r] + b, 64);
        }
    const GVDP *v = &m->vdp;
    unsigned hs = ((unsigned)v->reg[13] & 0x3Fu) << 10;
    uint32_t hdr[3] = { (uint32_t)m->frames, battle_run, 0 };
    uint16_t sc[2] = { (uint16_t)((((unsigned)v->vram[hs & 0xFFFFu] << 8) | v->vram[(hs + 1) & 0xFFFFu]) & 0x3FFu),
                       (uint16_t)(v->vsram[0] & 0x3FFu) };
    hdr[2] = n;
    fwrite("LRD1", 1, 4, ramdiff_log); fwrite(hdr, 4, 2, ramdiff_log); fwrite(sc, 2, 2, ramdiff_log); fwrite(&hdr[2], 4, 1, ramdiff_log);
    for (uint32_t i = 0; i < n; ++i) { fwrite(&buf[0][i], 4, 1, ramdiff_log); fwrite(&vals[i], 1, 1, ramdiff_log); }
}
static void subram_log_frame(const SegaCDMachine *m)
{
    if (!subram_log) return;
    const GVDP *v = &m->vdp;
    unsigned hs = ((unsigned)v->reg[13] & 0x3Fu) << 10;
    uint32_t hdr[2] = { (uint32_t)m->frames, battle_run };
    uint16_t sc[2] = { (uint16_t)((((unsigned)v->vram[hs & 0xFFFFu] << 8) | v->vram[(hs + 1) & 0xFFFFu]) & 0x3FFu),
                       (uint16_t)(v->vsram[0] & 0x3FFu) };
    fwrite("LSR1", 1, 4, subram_log); fwrite(hdr, 4, 2, subram_log); fwrite(sc, 2, 2, subram_log);
    fwrite(&m->devices.prg[0x2E000], 1, 0x2000, subram_log);
}
static int lunar_battle_frame(const SegaCDMachine *m)
{
    const GVDP *v = &m->vdp;
    unsigned hs = ((unsigned)v->reg[13] & 0x3Fu) << 10;
    unsigned ah = (((unsigned)v->vram[hs & 0xFFFFu] << 8) | v->vram[(hs + 1) & 0xFFFFu]) & 0x3FFu;
    unsigned av = v->vsram[0] & 0x3FFu, bv = v->vsram[1] & 0x3FFu;
    int sig = m->width == 256 && ah == 0 && av == 0 && ((av - bv) & 0x3FFu) == 1008u;
    battle_run = sig ? battle_run + 1 : 0;
    return battle_run >= 30;
}
static void fast_read_frame(const SegaCDMachine *m)
{
    uint64_t h = 1469598103934665603ull;
    for (unsigned y = 0; y < m->height && y < GVDP_MAX_HEIGHT; y += 2)
        for (unsigned x = 0; x < m->width && x < GVDP_MAX_WIDTH; x += 4) { h ^= m->pixels[y][x]; h *= 1099511628211ull; }
    still_frames = h == still_hash ? still_frames + 1 : 0;
    still_hash = h;
    segacd_cdd_read_boost = lunar_fast_read && still_frames >= 4 ? 3u : 1u;
}
static uint64_t tl_now(void){return SDL_GetPerformanceCounter()*1000000ull/SDL_GetPerformanceFrequency();}
static uint64_t tl_job_us, tl_game_us;         /* worker: game frame + layer build / game frame only, us */
/* LUNAR_CD_LOG=file.csv (Dec 5, load-time study): one row per frame with what the CD drive
 * did - status (0 stop 1 play 2 seek 3 scan 4 pause ...), LBA, data/audio sectors delivered
 * this frame - plus whether the picture changed (to tell loading from the game's own effects). */
static FILE *cd_log;
static uint64_t cd_prev_data, cd_prev_cdda, cd_prev_pic;
static void cd_log_frame(const SegaCDMachine *m)
{
    if (!cd_log) return;
    const SegaCD *d = &m->devices;
    uint64_t h = 1469598103934665603ull;
    for (unsigned y = 0; y < m->height && y < GVDP_MAX_HEIGHT; y += 2)
        for (unsigned x = 0; x < m->width && x < GVDP_MAX_WIDTH; x += 4) { h ^= m->pixels[y][x]; h *= 1099511628211ull; }
    fprintf(cd_log, "%llu,%u,%d,%d,%llu,%llu,%d,%u\n", (unsigned long long)m->frames, d->drive.status, d->drive.lba,
            d->drive.seek_deadline != 0, (unsigned long long)(d->media_sectors - cd_prev_data),
            (unsigned long long)(d->cdda_sectors - cd_prev_cdda), h != cd_prev_pic, m->width);
    cd_prev_data = d->media_sectors; cd_prev_cdda = d->cdda_sectors; cd_prev_pic = h;
}
/* The worker also builds the frame's 240 Hz layers (lunar_video.c, hidden bank) so the main
 * thread only hands out pictures; the presenter keeps showing the previous bank meanwhile. */
static double tv_job_ms;                       /* last game frame's work on the worker (TV late hand-over) */
static void lunar_frame_job(void *machine) {
    uint64_t tv0 = SDL_GetPerformanceCounter();
    uint64_t t0 = lunar_timing_log ? tl_now() : 0;
    lunar_job_result = segacd_machine_run_frame((SegaCDMachine *)machine);
    if (lunar_timing_log) tl_game_us = tl_now() - t0;
    if (lunar_job_result == M68K_STEP_OK) lunar_video_frame((SegaCDMachine *)machine);
    if (lunar_timing_log) tl_job_us = tl_now() - t0;
    tv_job_ms = (double)(SDL_GetPerformanceCounter() - tv0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
}

extern const SegaCDNativeProgram *segacd_standalone_program(void);
extern void segacd_standalone_qualify_regions(SegaCDMachine *);
extern int segacd_standalone_accept_bios(const uint8_t *,size_t);
extern int segacd_standalone_accept_disc(const uint8_t *);
extern uint8_t g_ram[0x10000];
static SegaCDMachine machine;
static SegaCDWidescreen *widescreen;
typedef struct {uint64_t first,duration;uint16_t mask;} PadEvent;
static PadEvent pad_events[128];static size_t pad_count;
static int parse_number(const char *text,uint64_t *out)
{
    if(!text||!*text||*text=='-'||*text=='+')return 0;
    char*end;errno=0;unsigned long long v=strtoull(text,&end,0);
    if(errno||*end)return 0;
    *out=(uint64_t)v;return 1;
}
static int parse_sha256(const char *text,uint8_t out[32])
{
    if(!text||strlen(text)!=64)return 0;
    for(unsigned n=0;n<64;n++) {
        unsigned char c=(unsigned char)text[n];unsigned v;
        if(c>='0'&&c<='9')v=c-'0';
        else if(c>='a'&&c<='f')v=c-'a'+10u;
        else if(c>='A'&&c<='F')v=c-'A'+10u;
        else return 0;
        if(n&1)out[n/2]|=(uint8_t)v;else out[n/2]=(uint8_t)(v<<4);
    }
    return 1;
}
static int parse_pad(const char *text)
{
    char*end;uint64_t frame,duration,mask;
    if(!text||pad_count==128||*text=='-'||*text=='+')return 0;
    errno=0;frame=strtoull(text,&end,10);if(errno||end==text||*end++!=':')return 0;
    const char*next=end;if(*next=='-'||*next=='+')return 0;
    duration=strtoull(next,&end,10);if(errno||end==next||*end++!=':')return 0;
    next=end;if(*next=='-'||*next=='+')return 0;
    mask=strtoull(next,&end,0);
    if(errno||end==next||*end||!duration||mask>0xfffu||frame>UINT64_MAX-duration)return 0;
    pad_events[pad_count++]=(PadEvent){frame,duration,(uint16_t)mask};return 1;
}
static uint16_t scripted_pad(uint64_t frame)
{
    uint16_t buttons=0;
    for(size_t i=0;i<pad_count;++i)if(frame>=pad_events[i].first&&frame-pad_events[i].first<pad_events[i].duration)buttons|=pad_events[i].mask;
    return buttons;
}
static int read_bios(const char *path,uint8_t *bytes)
{
    SDL_RWops*f=SDL_RWFromFile(path,"rb");if(!f)return 0;
    int ok=SDL_RWsize(f)==SEGACD_BIOS_BYTES&&SDL_RWread(f,bytes,SEGACD_BIOS_BYTES,1)==1;
    if(SDL_RWclose(f))ok=0;
    return ok;
}
static int media_read(void*image,int32_t lba,uint8_t raw[2352])
{return segacd_image_read(image,lba,raw);}
static void media_cancel(void *image){segacd_image_prefetch_cancel(image);}
static void *media_worker_create(void){return genesis_worker_create();}
static int media_worker_start(void*w,void(*task)(void*),void*user)
{return genesis_worker_try_start((GenesisWorker*)w,task,user);}
static int media_worker_busy(void*w){return genesis_worker_busy((GenesisWorker*)w);}
static void media_worker_destroy(void*w){genesis_worker_destroy((GenesisWorker*)w);}
static uint16_t keyboard_pad(void)
{
    const Uint8*k=SDL_GetKeyboardState(NULL);uint16_t mask=0;
    if(k[SDL_SCANCODE_UP])mask|=GPAD_UP;
    if(k[SDL_SCANCODE_DOWN])mask|=GPAD_DOWN;
    if(k[SDL_SCANCODE_LEFT])mask|=GPAD_LEFT;
    if(k[SDL_SCANCODE_RIGHT])mask|=GPAD_RIGHT;
    if(k[SDL_SCANCODE_Z])mask|=GPAD_A;
    if(k[SDL_SCANCODE_X])mask|=GPAD_B;
    if(k[SDL_SCANCODE_C])mask|=GPAD_C;
    if(k[SDL_SCANCODE_RETURN])mask|=GPAD_START;
    return mask;
}
static uint16_t controller_pad(SDL_GameController *pad)
{
    if(!pad)return 0;
    uint16_t mask=0;
ri_device snapshot={0};
#define BUTTON(sdl,gen) do { if(SDL_GameControllerGetButton(pad,sdl))snapshot.buttons|=1u<<(sdl); if(ri_binding_held(&snapshot,RI_BUTTON(sdl),16000))mask|=gen; } while(0)
    BUTTON(SDL_CONTROLLER_BUTTON_DPAD_UP,GPAD_UP);BUTTON(SDL_CONTROLLER_BUTTON_DPAD_DOWN,GPAD_DOWN);
    BUTTON(SDL_CONTROLLER_BUTTON_DPAD_LEFT,GPAD_LEFT);BUTTON(SDL_CONTROLLER_BUTTON_DPAD_RIGHT,GPAD_RIGHT);
    BUTTON(SDL_CONTROLLER_BUTTON_X,GPAD_A);BUTTON(SDL_CONTROLLER_BUTTON_A,GPAD_B);
    BUTTON(SDL_CONTROLLER_BUTTON_B,GPAD_C);BUTTON(SDL_CONTROLLER_BUTTON_START,GPAD_START);
#undef BUTTON
    Sint16 x=SDL_GameControllerGetAxis(pad,SDL_CONTROLLER_AXIS_LEFTX),y=SDL_GameControllerGetAxis(pad,SDL_CONTROLLER_AXIS_LEFTY);
    if(x<-16000)mask|=GPAD_LEFT;
    if(x>16000)mask|=GPAD_RIGHT;
    if(y<-16000)mask|=GPAD_UP;
    if(y>16000)mask|=GPAD_DOWN;
    return mask;
}
static int dump_file(const char *directory,const char *name,const void *data,size_t bytes)
{
    char path[4096];int n=snprintf(path,sizeof path,"%s/%s",directory,name);
    if(n<0||(size_t)n>=sizeof path)return 0;
    FILE*f=fopen(path,"wb");if(!f)return 0;
    int ok=fwrite(data,1,bytes,f)==bytes;if(fclose(f))ok=0;return ok;
}
static int dump_state(const char *directory)
{
    if(lunar_mkdir(directory,0777)!=0&&errno!=EEXIST){fprintf(stderr,"Cannot create dump folder %s\n",directory);return 0;}
    uint8_t cram_bytes[sizeof machine.vdp.cram];
    uint8_t vsram_bytes[sizeof machine.vdp.vsram];
    for(size_t i=0;i<sizeof machine.vdp.cram/sizeof machine.vdp.cram[0];++i) {
        cram_bytes[i*2u]=(uint8_t)(machine.vdp.cram[i]>>8);
        cram_bytes[i*2u+1u]=(uint8_t)machine.vdp.cram[i];
    }
    for(size_t i=0;i<sizeof machine.vdp.vsram/sizeof machine.vdp.vsram[0];++i) {
        vsram_bytes[i*2u]=(uint8_t)(machine.vdp.vsram[i]>>8);
        vsram_bytes[i*2u+1u]=(uint8_t)machine.vdp.vsram[i];
    }
    int ok=dump_file(directory,"main-ram.bin",g_ram,65536);
    ok&=dump_file(directory,"sub-prg.bin",machine.devices.prg,sizeof machine.devices.prg);
    ok&=dump_file(directory,"word-ram.bin",machine.devices.word,sizeof machine.devices.word);
    ok&=dump_file(directory,"backup-ram.bin",machine.devices.backup,sizeof machine.devices.backup);
    ok&=dump_file(directory,"z80-ram.bin",machine.bus.z80_ram,sizeof machine.bus.z80_ram);
    ok&=dump_file(directory,"vram.bin",machine.vdp.vram,sizeof machine.vdp.vram);
    ok&=dump_file(directory,"vdp-registers.bin",machine.vdp.reg,sizeof machine.vdp.reg);
    /* CRAM uses the renderer's packed 9-bit BGR representation. All word
     * snapshots are explicitly big-endian, independent of the host. */
    ok&=dump_file(directory,"cram9.be16",cram_bytes,sizeof cram_bytes);
    ok&=dump_file(directory,"vsram.be16",vsram_bytes,sizeof vsram_bytes);
    ok&=dump_file(directory,"frame.argb",segacd_machine_pixels(&machine),sizeof machine.pixels);
    return ok;
}
static void debug_write_log(void *user,const char *space,uint32_t offset,const uint8_t *bytes,size_t size)
{
    const SegaCDMachine*m=user;
    printf("QA write frame=%llu space=%s offset=%X bytes=",(unsigned long long)m->frames,space,offset);
    for(size_t i=0;i<size;++i)printf("%02X",bytes[i]);
    putchar('\n');fflush(stdout);
}
static int debug_capture(void *user,const char *path,const SegaCDMachine *m)
{
    (void)user;
    unsigned width=m->width,height=m->height,pitch=GVDP_MAX_WIDTH*sizeof(uint32_t);
    const uint32_t *pixels=widescreen ?
        segacd_widescreen_frame(widescreen,&width,&height,&pitch) : segacd_machine_pixels(m);
    if(!pixels)return 0;
    FILE*f=fopen(path,"wb");if(!f)return 0;
    int ok=fprintf(f,"P6\n%u %u\n255\n",width,height)>0;
    for(unsigned y=0;ok&&y<height;++y)for(unsigned x=0;x<width;++x) {
        uint32_t p=*(const uint32_t *)((const uint8_t *)pixels+(size_t)y*pitch+x*sizeof(uint32_t));
        uint8_t rgb[3]={(uint8_t)(p>>16),(uint8_t)(p>>8),(uint8_t)p};
        if(fwrite(rgb,1,3,f)!=3){ok=0;break;}
    }
    if(fclose(f))ok=0;
    return ok;
}
int main(int argc,char **argv)
{
    const char *bios_path=NULL,*disc_path=NULL,*backup_path=NULL,*dump_dir=NULL,*wav_path=NULL,*settings_path=NULL;
    const char *disc_identity=NULL;uint8_t expected_disc[32];
    const char *motion_path=NULL;int motion_ram=0;   /* Vay motion log (measurement) */
    uint64_t frame_limit=0,debug_port=0,view_width=0;int headless=0,mute=0,debug_requested=0,start_paused=0,scripted_input_only=0;
    for(int i=1;i<argc;++i) {
        if(!strcmp(argv[i],"--headless"))headless=1;
        else if(!strcmp(argv[i],"--scripted-input-only"))scripted_input_only=1;
        else if(!strcmp(argv[i],"--mute"))mute=1;
        else if(!strcmp(argv[i],"--start-paused"))start_paused=1;
        else if(i+1<argc&&!strcmp(argv[i],"--debug-port")){if(!parse_number(argv[++i],&debug_port)||debug_port>65535)return 2;debug_requested=1;}
        else if(i+1<argc&&!strcmp(argv[i],"--bios"))bios_path=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--disc"))disc_path=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--disc-image-sha256"))disc_identity=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--backup"))backup_path=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--settings"))settings_path=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--dump"))dump_dir=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--wav"))wav_path=argv[++i];
        else if(i+1<argc&&!strcmp(argv[i],"--frames")){if(!parse_number(argv[++i],&frame_limit))return 2;}
        else if(i+1<argc&&!strcmp(argv[i],"--view-width")){if(!parse_number(argv[++i],&view_width)||view_width<320||view_width>LUNAR_MAX_VIEW_WIDTH)return 2;}
        else if(i+1<argc&&!strcmp(argv[i],"--pad")){if(!parse_pad(argv[++i]))return 2;}
        else if(i+1<argc&&!strcmp(argv[i],"--motion-log"))motion_path=argv[++i];
        else if(!strcmp(argv[i],"--motion-ram"))motion_ram=1;
        else {fprintf(stderr,"Unknown/incomplete option: %s\n",argv[i]);return 2;}
    }
    if(!bios_path||!disc_path||(headless&&!frame_limit)||(start_paused&&!debug_requested)) {
        fprintf(stderr,"LunarRecomp --bios <owned BIOS> --disc <verified SGCD> [--disc-image-sha256 <expected complete image>] [--backup file] [--settings file] [--headless --frames N --mute] [--pad frame:duration:mask] [--dump directory] [--wav file] [--debug-port N [--start-paused]]\n");return 2;
    }
    if(disc_identity&&!parse_sha256(disc_identity,expected_disc)) {
        fprintf(stderr,"Expected disc image SHA-256 must be exactly 64 hex digits\n");return 2;
    }
    if(!headless&&view_width) {
        fprintf(stderr,"--view-width is a headless QA override; use the Graphics menu in a window.\n");
        return 2;
    }
    if(headless){SDL_setenv("SDL_AUDIODRIVER","dummy",1);mute=1;}
    if(!headless)lunar_pad_pre_init();
    if(SDL_Init(SDL_INIT_AUDIO|SDL_INIT_TIMER|(headless?0:SDL_INIT_VIDEO|SDL_INIT_GAMECONTROLLER))){fprintf(stderr,"SDL: %s\n",SDL_GetError());return 2;}
    char default_backup[4096],default_settings[4096];
    if(!backup_path) {
        /* Portable saves stay beside the executable. In particular, an
         * explicit --backup must never create an unused AppData directory. */
        char *base=SDL_GetBasePath();
        if(!base){SDL_Quit();return 2;}
        int n=snprintf(default_backup,sizeof default_backup,"%slunar.brm",base);
        SDL_free(base);
        if(n<0||(size_t)n>=sizeof default_backup){SDL_Quit();return 2;}
        backup_path=default_backup;
    }
    if(!headless&&!settings_path) {
        char *base=SDL_GetBasePath();
        if(!base){SDL_Quit();return 2;}
        int n=snprintf(default_settings,sizeof default_settings,"%slunar-settings.ini",base);
        SDL_free(base);
        if(n<0||(size_t)n>=sizeof default_settings){SDL_Quit();return 2;}
        settings_path=default_settings;
    }
    static uint8_t bios[SEGACD_BIOS_BYTES];char error[512];
    if(!read_bios(bios_path,bios)){fprintf(stderr,"BIOS must be exactly %u readable bytes\n",SEGACD_BIOS_BYTES);SDL_Quit();return 2;}
    if(!segacd_standalone_accept_bios(bios,sizeof bios)){fprintf(stderr,"This build requires the qualified US Model 1 v1.10 BIOS (CRC32 C6D10268).\n");SDL_Quit();return 2;}
    SegaCDImage*image=segacd_image_open_expected(disc_path,disc_identity?expected_disc:NULL,error,sizeof error);
    if(!image){fprintf(stderr,"Disc: %s\n",error);SDL_Quit();return 2;}
    if(!segacd_standalone_accept_disc(segacd_image_sha256(image))){fprintf(stderr,"This build requires the qualified Lunar: Eternal Blue (USA) disc image.\n");segacd_image_close(image);SDL_Quit();return 2;}
    if(!segacd_machine_init(&machine,bios,sizeof bios,segacd_standalone_program())){fprintf(stderr,"Native program initialization failed\n");segacd_image_close(image);SDL_Quit();return 2;}
    SegaCDBackupResult loaded=segacd_backup_load(backup_path,machine.devices.backup);
    if(loaded==SEGACD_BACKUP_ERROR){fprintf(stderr,"Backup RAM cannot be read as exactly %u bytes; existing file retained\n",SEGACD_BACKUP_BYTES);segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
    uint8_t persisted[SEGACD_BACKUP_BYTES];memcpy(persisted,machine.devices.backup,sizeof persisted);
    if(!segacd_cdd_mount(&machine.devices.drive,segacd_image_toc(image))){segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
    segacd_coordinator_media(&machine.coordinator,media_read,image,NULL,NULL);
    const char *prefetch=getenv("GENESIS_CD_MEDIA_PREFETCH");
    if(!prefetch||strcmp(prefetch,"0")) {
        const SegaCDImageAsyncHost host={media_worker_create,media_worker_start,
                                       media_worker_busy,media_worker_destroy};
        segacd_image_set_async_host(image,&host);
        segacd_coordinator_media_cancel(&machine.coordinator,media_cancel);
    }
    segacd_bios_services_install(&machine.coordinator,bios,sizeof bios);
    segacd_standalone_services_install(&machine,image);
    segacd_standalone_qualify_regions(&machine);
    SegaCDNativeAudio*audio=segacd_native_audio_create(1);
    if(!audio){fprintf(stderr,"Audio initialization failed\n");segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
    segacd_native_audio_attach_io(audio,&machine.coordinator.io);
    machine.audio_write=segacd_native_audio_write;machine.audio_user=audio;
    lunar_state_set_audio(audio);    /* save states carry the CD audio pipeline */
    if(!lunar_slots_init(backup_path))fprintf(stderr,"[LUNAR-SLOTS] no folder for save states (backup path %s)\n",backup_path);
    int state_selftest=lunar_state_selftest_init(headless,frame_limit);   /* LUNAR_STATE_SELFTEST */
    int slot_test=state_selftest?0:lunar_slots_test_init(headless);       /* LUNAR_STATE_RESTART_TEST */
    if(state_selftest<0||slot_test<0){segacd_native_audio_destroy(audio);segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
    audio_set_master_volume(mute?0:100);
    if(wav_path&&audio_wav_start(wav_path)!=0){fprintf(stderr,"Cannot create WAV capture\n");segacd_native_audio_destroy(audio);segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
    SegaCDDebugServer*debug=NULL;
    if(debug_requested) {
        debug=segacd_debug_start(&machine,(uint16_t)debug_port,debug_write_log,debug_capture,&machine,error,sizeof error);
        if(!debug){fprintf(stderr,"QA control: %s\n",error);audio_wav_stop();segacd_native_audio_destroy(audio);segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
        segacd_debug_pause(debug,start_paused);
        printf("QA control listening on 127.0.0.1:%u\n",segacd_debug_port(debug));fflush(stdout);
    }
    SDL_Window*window=NULL;SDL_Renderer*renderer=NULL;SDL_GameController*pad=NULL;
    SegaCDPresentation *presentation=NULL;
    if(!headless) {
        Uint32 window_flags=SDL_WINDOW_RESIZABLE|SDL_WINDOW_ALLOW_HIGHDPI;
        const char *hidden=getenv("LNG_TEST_HIDDEN");
        if(hidden&&!strcmp(hidden,"1"))window_flags|=SDL_WINDOW_HIDDEN;
        window=SDL_CreateWindow("Lunar: Eternal Blue",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,960,672,window_flags);
        const char *render_driver=SDL_GetHint(SDL_HINT_RENDER_DRIVER);
        Uint32 renderer_flags=render_driver&&!SDL_strcasecmp(render_driver,"software")?SDL_RENDERER_SOFTWARE:SDL_RENDERER_ACCELERATED;
        if(window)renderer=genesis_hd_create_renderer(window,renderer_flags,segacd_presentation_startup_scale(settings_path));
        if(window&&!renderer)renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);
        if(renderer)presentation=segacd_presentation_create(window,renderer,settings_path,mute);
        if(!presentation){fprintf(stderr,"Window/settings: %s\n",SDL_GetError());if(renderer)SDL_DestroyRenderer(renderer);if(window)SDL_DestroyWindow(window);segacd_debug_stop(debug);audio_wav_stop();segacd_native_audio_destroy(audio);segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return 2;}
        lunar_pad_init();       /* every controller; the last one pressed plays (Dec 6) */
    }
    /* Vay: no widescreen presentation; the original 320/256-pixel picture is shown. */
    GenesisPersistWriter *backup_writer=genesis_persist_create(backup_path,persisted,
        sizeof persisted,segacd_atomic_file_store);
#ifndef SEGACD_IMMUTABLE_CODE
#define SEGACD_IMMUTABLE_CODE 1
#endif
    /* Verified media worker, audio queue and read-only presentation/debug
     * callbacks never mutate the BIOS; debugger commands run between frames. */
    (void)segacd_machine_immutable_bios(&machine,SEGACD_IMMUTABLE_CODE);
    int quit=0,paused=0,exit_code=0;
    if(motion_path&&!lunar_motion_open(motion_path,motion_ram)){fprintf(stderr,"Cannot open motion log %s\n",motion_path);exit_code=2;quit=1;}
    if(!lunar_video_install(&machine,!headless)   /* the menu switch decides whether layers are built */){fprintf(stderr,"Cannot start the Lunar video self-check (LUNAR_VIDEO_CHECK)\n");exit_code=2;quit=1;}
    /* Threaded presentation: windowed, no QA debugger, no HD internal scale. LUNAR_GAME_THREAD=0 = off. */
    const char *thread_env=getenv("LUNAR_GAME_THREAD");
    GenesisWorker *game_worker=(!headless&&!debug&&!segacd_presentation_hd_requested(presentation)&&
        !(thread_env&&*thread_env=='0'))?genesis_worker_create():NULL;
    uint32_t *shown=NULL;unsigned shown_w=0,shown_h=0;int have_shown=0;
    /* Battle fast-forward (wishlist 2): in a battle with Battle speed > Normal, one shown
     * frame starts a GROUP; more frames run back to back (no picture) until the chosen speed
     * is reached or one more frame would not fit before the next display deadline. Sound of
     * a group is squeezed into one frame (lunar_ff.c). Battle = lunar_battle_frame() (Lunar's
     * own signature, see there). Worker-thread mode only. */
    int ff_in=0,ff_count=0,ff_group_done=1;uint64_t ff_frame_ticks=0;
    if(game_worker) {
        shown=(uint32_t*)malloc(sizeof machine.pixels);
        if(!shown){genesis_worker_destroy(game_worker);game_worker=NULL;}
        else fprintf(stderr,"[LUNAR-PRESENT] game frames run on a worker thread\n");
    }
    lunar_mods_init();
    {   const char *cl=getenv("LUNAR_CD_LOG");
        const char *rdl=getenv("LUNAR_RAMDIFF");
        if(rdl&&*rdl&&(ramdiff_log=fopen(rdl,"wb"))){
            rd_prev_prg=malloc(sizeof machine.devices.prg);rd_prev_word=malloc(sizeof machine.devices.word);
            memcpy(rd_prev_prg,machine.devices.prg,sizeof machine.devices.prg);memcpy(rd_prev_word,machine.devices.word,sizeof machine.devices.word);
            fprintf(stderr,"[LUNAR] RAM diff log -> %s\n",rdl);}
        const char *srl=getenv("LUNAR_SUBRAMLOG");
        if(srl&&*srl){subram_log=fopen(srl,"wb");if(subram_log)fprintf(stderr,"[LUNAR] Sub RAM log -> %s\n",srl);}
        const char *tlp=getenv("LUNAR_TIMING_LOG");
        if(tlp&&*tlp){lunar_timing_log=fopen(tlp,"w");if(lunar_timing_log)fprintf(stderr,"[LUNAR-PRESENT] timing log -> %s\n",tlp);}
        if(cl&&*cl){cd_log=fopen(cl,"w");if(cd_log){fprintf(cd_log,"frame,status,lba,seeking,data_sectors,cdda_sectors,pic_changed,width\n");
            fprintf(stderr,"[LUNAR-CD] disc log -> %s\n",cl);}}
    }
    while(!quit&&(!frame_limit||machine.frames<frame_limit)) {
        {   /* a finished save-state write (lunar_slots.c): "State N saved" / "Could not save" */
            char note[160];
            if(lunar_slots_poll(note,sizeof note)) {
                fprintf(stderr,"[LUNAR-SLOTS] %s\n",note);
                segacd_presentation_state_message(presentation,note,0);
            }
        }
        if(backup_writer&&!genesis_persist_poll(backup_writer)) {
            fprintf(stderr,"Backup write failed; previous save retained\n");exit_code=4;break;
        }
        uint64_t tl_top = lunar_timing_log ? tl_now() : 0;
        SDL_Event event;
        while(SDL_PollEvent(&event)) {
            if(event.type==SDL_QUIT)quit=1;
            if(!headless)lunar_pad_event(&event);
            if(segacd_presentation_handle_event(presentation,&event))continue;
            if(event.type==SDL_KEYDOWN&&!event.key.repeat&&event.key.keysym.scancode==SDL_SCANCODE_P){if(debug)segacd_debug_pause(debug,!segacd_debug_is_paused(debug));else paused=!paused;}
        }
        segacd_debug_poll(debug);
        if(quit||segacd_debug_quit_requested(debug))break;
        {   /* F1 Save State / Load State. Safe point: the previous frame (and its sound)
             * is finished and the worker is joined; nothing runs until the next frame. */
            int slot=0,req=segacd_presentation_take_state_request(presentation,&slot);
            if(req) {
                char note[160];
                if(req==1) {
                    LunarSlotResult r=lunar_slots_save(&machine,slot);
                    lunar_slots_message(r,slot,1,note,sizeof note);
                    segacd_presentation_state_message(presentation,note,0);
                } else {
                    if(ff_in){lunar_ff_audio_accumulate(0);ff_in=0;ff_count=0;lunar_video_set_fast(0);}   /* end a fast-forward group */
                    /* Dec 30: without set_fast(0) a load in the middle of a 4x battle left the map without layers: no sides,
                     * no 240 Hz, until the next battle ended (LunarEternalBluefullscreenglitch.mp4). */
                    ff_group_done=1;
                    LunarSlotResult r=lunar_slots_load(&machine,slot);
                    lunar_slots_message(r,slot,0,note,sizeof note);
                    if(r==LUNAR_SLOT_OK)have_shown=0;     /* no picture from before the load */
                    lunar_mods_statue_look();
                    segacd_presentation_state_message(presentation,note,r==LUNAR_SLOT_OK);
                }
                fprintf(stderr,"[LUNAR-SLOTS] %s\n",note);
            }
        }
        int run=!segacd_presentation_is_open(presentation)&&
            (debug?segacd_debug_should_run_frame(debug):!paused);
        segacd_presentation_set_running(presentation,run);
        audio_set_playback_enabled(run);
        if(run) {
            unsigned desired_width=headless ? (view_width ? (unsigned)view_width : 320u) :
                segacd_presentation_view_width(presentation);
            if(widescreen&&!segacd_widescreen_prepare(widescreen,desired_width)) {
                fprintf(stderr,"Cannot configure Lunar widescreen presentation\n");exit_code=2;break;
            }
            int block_input=headless||scripted_input_only||segacd_presentation_blocks_game_input(presentation);
            uint16_t pad_now=scripted_pad(machine.frames)|segacd_debug_pad(debug,0)|(block_input?0:keyboard_pad()|controller_pad(pad=lunar_pad_active()));
            pad_now=(uint16_t)lunar_mods_tap(pad_now,battle_run>0);
            segacd_machine_pad(&machine,0,pad_now);
            lunar_mods_dash_frame(machine.devices.prg,(unsigned)sizeof machine.devices.prg,machine.devices.word,(unsigned)sizeof machine.devices.word,(pad_now&GPAD_B)!=0,battle_run>0);
            lunar_mods_busy_frame(machine.devices.prg,(unsigned)sizeof machine.devices.prg,pad_now,battle_run>0);
            lunar_mods_statue_frame(machine.devices.prg,(unsigned)sizeof machine.devices.prg,machine.devices.word,(unsigned)sizeof machine.devices.word,battle_run>0);
            segacd_machine_pad(&machine,1,segacd_debug_pad(debug,1));
            M68kStepResult result;
            if(!headless)segacd_presentation_tv_handover(presentation,game_worker?tv_job_ms:0.0);
            if(game_worker) {
                /* Frame N runs on the worker; meanwhile the pictures of frame N-1 are shown. */
                uint64_t tl_start = lunar_timing_log ? tl_now() : 0;
                /* fast-forward: is the frame about to run the last of its group (= shown)? */
                lunar_video_set_shown_hint(!ff_in || ff_count+1>=segacd_presentation_battle_speed(presentation));
                genesis_worker_start(game_worker,lunar_frame_job,&machine);
                int shown_ok=1;
                uint64_t ff_t0=SDL_GetPerformanceCounter();
                if(have_shown&&ff_group_done) {
                    segacd_presentation_set_fast(presentation,ff_in);
                    segacd_presentation_native_jobs(presentation,0);
                    shown_ok=segacd_presentation_present(presentation,shown,(int)shown_w,(int)shown_h,
                        (int)(GVDP_MAX_WIDTH*sizeof(uint32_t)));
                }
                uint64_t tl_presented = lunar_timing_log ? tl_now() : 0;
                genesis_worker_join(game_worker);
                if(lunar_timing_log) {
                    uint64_t tl_joined=tl_now();
                    fprintf(lunar_timing_log,"F %llu %llu pre %llu present %llu joinwait %llu job %llu game %llu\n",
                        (unsigned long long)machine.frames,(unsigned long long)tl_start,(unsigned long long)(tl_start-tl_top),
                        (unsigned long long)(tl_presented-tl_start),(unsigned long long)(tl_joined-tl_presented),(unsigned long long)tl_job_us,
                        (unsigned long long)tl_game_us);
                }
                result=lunar_job_result;
                if(ff_in&&!ff_group_done) {                 /* a frame with no picture: learn its cost */
                    uint64_t dt=SDL_GetPerformanceCounter()-ff_t0;
                    ff_frame_ticks=ff_frame_ticks?(ff_frame_ticks*7+dt)/8:dt;
                }
                if(!shown_ok){fprintf(stderr,"Presentation: %s\n",SDL_GetError());exit_code=2;break;}
            } else result=segacd_machine_run_frame(&machine);
            if(result!=M68K_STEP_OK){fprintf(stderr,"Native execution stopped result=%u cpu=%u main=%06X sub=%06X Z80=%04X miss=%04X at Subclock=%llu\n",result,machine.coordinator.last_cpu,machine.coordinator.cpu[0].state.regs.PC,machine.coordinator.cpu[1].state.regs.PC,machine.z80.state.pc,machine.z80.miss_pc,(unsigned long long)machine.coordinator.device_time);exit_code=3;break;}
            lunar_motion_frame(&machine);
            fast_read_frame(&machine);      /* between frames: the worker is joined */
            cd_log_frame(&machine);
            subram_log_frame(&machine);
            ramdiff_frame(&machine);
            lunar_ramlog_frame(&machine);
            if(!game_worker)lunar_video_frame(&machine);
            lunar_video_publish();          /* worker joined: its layers become the shown ones */
            lunar_mods_frame(machine.devices.word,(unsigned)sizeof machine.devices.word,battle_run>0);   /* between frames: the worker is joined */
            uint64_t tl_a0 = lunar_timing_log ? tl_now() : 0;
            SegaCDNativeAudioResult ar=segacd_native_audio_finish_frame(audio,machine.frames*896040u,(uint32_t)machine.frames,!headless);
            if(lunar_timing_log)fprintf(lunar_timing_log,"A %llu %llu\n",(unsigned long long)machine.frames,(unsigned long long)(tl_now()-tl_a0));
            if(ar!=SEGACD_NATIVE_AUDIO_OK){fprintf(stderr,"Audio stopped result=%u at frame=%llu\n",ar,(unsigned long long)machine.frames);exit_code=3;break;}
            if(state_selftest) {       /* safe point, audio included: capture / record / restore (lunar_state.c) */
                int st=lunar_state_selftest_frame(&machine);
                if(st){exit_code=st>0?0:5;break;}
            }
            if(slot_test) {
                int st=lunar_slots_test_frame(&machine);
                if(st){exit_code=st>0?0:5;break;}
            }
            if(machine.frames%60==0) {
                if(backup_writer) {
                    if(genesis_persist_submit(backup_writer,machine.devices.backup)<0) {
                        fprintf(stderr,"Backup write failed; previous save retained\n");exit_code=4;break;
                    }
                } else if(memcmp(persisted,machine.devices.backup,sizeof persisted)) {
                    if(segacd_backup_store(backup_path,machine.devices.backup)!=SEGACD_BACKUP_OK){fprintf(stderr,"Backup write failed; previous save retained\n");exit_code=4;break;}
                    memcpy(persisted,machine.devices.backup,sizeof persisted);
                }
            }
        }
        if(game_worker&&run) {
            int battle=lunar_battle_frame(&machine);
            int want=battle&&segacd_presentation_battle_speed(presentation)>1;
            if(want!=ff_in){
                lunar_ff_audio_accumulate(want);ff_in=want;ff_count=0;
                lunar_video_set_fast(want);   /* soft picture for every frame while fast (same look) */
                fprintf(stderr,"[LUNAR-FF] battle fast-forward %s (x%d)\n",want?"on":"off",segacd_presentation_battle_speed(presentation));
            }
            if(ff_in) {
                int speed=segacd_presentation_battle_speed(presentation);
                uint64_t deadline=segacd_presentation_next_deadline(presentation);
                uint64_t now=SDL_GetPerformanceCounter();
                ++ff_count;
                ff_group_done=ff_count>=speed||(deadline&&now+ff_frame_ticks+ff_frame_ticks/4>=deadline);
                if(ff_group_done){lunar_ff_audio_commit();ff_count=0;}
            } else ff_group_done=1;
        }
        if(game_worker&&run) {
            /* Keep frame N for the next iteration's pictures (the worker overwrites the machine). */
            const uint32_t *px=lunar_video_soft_picture(machine.width,machine.height);   /* Soften busy floors */
            if(!px)px=segacd_machine_pixels(&machine);
            if(px) {
                shown_w=machine.width;shown_h=machine.height;
                if(shown_h>GVDP_MAX_HEIGHT)shown_h=GVDP_MAX_HEIGHT;
                memcpy(shown,px,(size_t)shown_h*GVDP_MAX_WIDTH*sizeof(uint32_t));
                have_shown=1;
            }
        }
        if(!headless&&!(game_worker&&run)) {
            have_shown=0;     /* menu/pause: the ordinary path shows the live picture */
            unsigned width=machine.width,height=machine.height,pitch=GVDP_MAX_WIDTH*sizeof(uint32_t);
            const uint32_t *soft=widescreen?NULL:lunar_video_soft_picture(width,height);   /* Soften busy floors */
            const uint32_t *pixels=widescreen ?
                segacd_widescreen_frame(widescreen,&width,&height,&pitch) : soft ? soft : segacd_machine_pixels(&machine);
            segacd_presentation_native_jobs(presentation,pixels==&machine.pixels[0][0]);
            if(!pixels||!segacd_presentation_present(presentation,pixels,
                (int)width,(int)height,(int)pitch)) {
                fprintf(stderr,"Presentation: %s\n",SDL_GetError());exit_code=2;break;
            }
        }
        if(!run){SDL_Delay(5);continue;}
    }
    lunar_ff_audio_accumulate(0);
    lunar_slots_shutdown();          /* finish a save-state write before exit */
    {char note[160];if(lunar_slots_poll(note,sizeof note))fprintf(stderr,"[LUNAR-SLOTS] %s\n",note);}
    if(game_worker)genesis_worker_destroy(game_worker);
    free(shown);
    if(backup_writer) {
        if(!exit_code&&!genesis_persist_flush(backup_writer,machine.devices.backup))exit_code=4;
        if(!genesis_persist_destroy(backup_writer)&&!exit_code)exit_code=4;
    } else if(!exit_code&&memcmp(persisted,machine.devices.backup,sizeof persisted)&&segacd_backup_store(backup_path,machine.devices.backup)!=SEGACD_BACKUP_OK)exit_code=4;
    if(dump_dir&&!dump_state(dump_dir))exit_code=4;
    SegaCDNativeAudioStats stats;segacd_native_audio_get_stats(audio,&stats);
    uint64_t bios_completed=0,bios_declined=0;
    segacd_bios_services_stats(&bios_completed,&bios_declined);
    printf("BIOS table services completed=%llu declined=%llu\n",
        (unsigned long long)bios_completed,(unsigned long long)bios_declined);
    SegaCDImageHostStats image_stats;
    if(segacd_image_host_stats(image,&image_stats))
        printf("Media rawReads=%llu residentReads=%llu hostSeeks=%llu mappedBytes=%zu privateResidentBytes=%zu\n",
            (unsigned long long)image_stats.raw_reads,(unsigned long long)image_stats.resident_reads,
            (unsigned long long)image_stats.host_seeks,image_stats.mapped_view_bytes,image_stats.private_resident_bytes);
    if(segacd_image_host_stats(image,&image_stats))
        printf("Media prefetchJobs=%llu prefetchHits=%llu prefetchFailures=%llu prefetchCancels=%llu prefetchBytes=%zu syncReadNs=%llu maxSyncReadNs=%llu\n",
            (unsigned long long)image_stats.prefetch_jobs,(unsigned long long)image_stats.prefetch_hits,
            (unsigned long long)image_stats.prefetch_failures,(unsigned long long)image_stats.prefetch_cancels,
            image_stats.prefetch_bytes,(unsigned long long)image_stats.sync_read_ns,
            (unsigned long long)image_stats.max_sync_read_ns);
    if(segacd_image_host_stats(image,&image_stats))
        printf("Media wholeIdentityChecked=%d privateSnapshotBytes=%zu\n",
            image_stats.whole_identity_checked,image_stats.private_snapshot_bytes);
    SegaCDMachineVideoStats video_stats;
    if(segacd_machine_video_stats(&machine,&video_stats))
        printf("Raster captured=%llu composed=%llu eager=%llu retainedBytes=%zu deferred=%d\n",
            (unsigned long long)video_stats.captured_rows,(unsigned long long)video_stats.composed_rows,
            (unsigned long long)video_stats.eager_rows,video_stats.retained_bytes,video_stats.deferred);
    printf("Catalog lookup hits=%llu/%llu descriptorSearches=%llu/%llu bytes=%zu\n",
        (unsigned long long)machine.coordinator.catalog_lookup[0].hits,
        (unsigned long long)machine.coordinator.catalog_lookup[1].hits,
        (unsigned long long)machine.coordinator.catalog_lookup[0].descriptor_searches,
        (unsigned long long)machine.coordinator.catalog_lookup[1].descriptor_searches,
        sizeof machine.coordinator.catalog_lookup);
    printf("Event service regionAdvances=%llu\n",(unsigned long long)machine.coordinator.region_device_advances);
    printf("Immutable code lease reuses=%llu\n",(unsigned long long)(machine.coordinator.code_reuses_retired+machine.coordinator.catalog_lookup[0].code_reuses+machine.coordinator.catalog_lookup[1].code_reuses));
    printf("Native regions runs=%llu Main=%llu Sub=%llu\n",
        (unsigned long long)machine.coordinator.region_runs,
        (unsigned long long)machine.coordinator.region_instructions[0],
        (unsigned long long)machine.coordinator.region_instructions[1]);
    printf("Register spans Main=%llu/%llu Sub=%llu/%llu\n",
        (unsigned long long)machine.coordinator.span_runs[0],(unsigned long long)machine.coordinator.span_instructions[0],
        (unsigned long long)machine.coordinator.span_runs[1],(unsigned long long)machine.coordinator.span_instructions[1]);
    printf("Owned RMW Main=%llu Sub=%llu\n",
        (unsigned long long)machine.coordinator.cpu[0].owned_rmw_grants,
        (unsigned long long)machine.coordinator.cpu[1].owned_rmw_grants);
    printf("Flow spans Main=%llu/%llu Sub=%llu/%llu\n",
        (unsigned long long)machine.coordinator.flow_runs[0],(unsigned long long)machine.coordinator.flow_instructions[0],
        (unsigned long long)machine.coordinator.flow_runs[1],(unsigned long long)machine.coordinator.flow_instructions[1]);
    printf("Owned data regions Main=%llu Sub=%llu\n",
        (unsigned long long)machine.coordinator.data_resolutions[0],
        (unsigned long long)machine.coordinator.data_resolutions[1]);
    printf("Catalog PC index visited=%zu/%zu bytes=%zu/%zu\n",
        machine.coordinator.catalog_index[0]?machine.coordinator.catalog_index[0]->visited:0,
        machine.coordinator.catalog_index[1]?machine.coordinator.catalog_index[1]->visited:0,
        machine.coordinator.catalog_index[0]?machine.coordinator.catalog_index[0]->bytes:0,
        machine.coordinator.catalog_index[1]?machine.coordinator.catalog_index[1]->bytes:0);
    if(!lunar_motion_close())fprintf(stderr,"Motion log write failed\n");
    lunar_video_close();
    if(cd_log)fclose(cd_log);
    if(subram_log)fclose(subram_log);
    if(ramdiff_log)fclose(ramdiff_log);
    if(lunar_timing_log){fclose(lunar_timing_log);lunar_timing_log=NULL;}
    lunar_ramlog_close();
    lunar_mods_report();
    lunar_ff_report();
    printf("Lunar frames=%llu Subclock=%llu nativeMain=%llu nativeSub=%llu nativeZ80=%llu floor=%llu/%llu audioFaults=%u audioOutput=%llu\n",
        (unsigned long long)machine.frames,(unsigned long long)machine.coordinator.device_time,
        (unsigned long long)machine.coordinator.native_steps[0],(unsigned long long)machine.coordinator.native_steps[1],
        (unsigned long long)machine.z80.retired,(unsigned long long)machine.coordinator.floor_steps[0],(unsigned long long)machine.coordinator.floor_steps[1],stats.faults,(unsigned long long)stats.output_frames);
    printf("Audio events=%llu applied=%llu deferred=%llu underflows=%llu overflows=%llu backwards=%llu FM=%llu PSG=%llu\n",
        (unsigned long long)stats.queued_events,(unsigned long long)stats.applied_events,
        (unsigned long long)stats.deferred_events,(unsigned long long)stats.mix_underflows,
        (unsigned long long)stats.event_overflows,(unsigned long long)stats.backwards_writes,
        (unsigned long long)stats.rendered_fm_frames,(unsigned long long)stats.rendered_psg_frames);
    if(window&&exit_code)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Lunar: Eternal Blue","The game stopped. See the execution log for details.",window);
    (void)pad;lunar_pad_close_all();
    if(widescreen) {
        uint64_t expanded=0,original=0,rejected=0;
        segacd_widescreen_stats(widescreen,&expanded,&original,&rejected);
        printf("Lunar widescreen expanded=%llu original=%llu rejectedScenes=%llu\n",
            (unsigned long long)expanded,(unsigned long long)original,(unsigned long long)rejected);
        if(!segacd_widescreen_destroy(widescreen)) {
            fprintf(stderr,"Cannot detach Lunar presentation at shutdown\n");exit_code=2;
        } else widescreen=NULL;
    }
    segacd_presentation_destroy(presentation);
    genesis_host_wait_shutdown();
    if(renderer)SDL_DestroyRenderer(renderer);
    if(window)SDL_DestroyWindow(window);
    /* Delivery has one emulated frame of lookahead latency. Stopping does
     * not run another guest frame to manufacture future interpolation input.
     * The capture contains the explicitly counted flushed output intervals. */
    printf("Audio intervals delivered=%llu; final lookahead interval ends at stop.\n",(unsigned long long)stats.flushed_frames);
    segacd_debug_stop(debug);audio_wav_stop();segacd_native_audio_destroy(audio);segacd_machine_close(&machine);segacd_image_close(image);SDL_Quit();return exit_code;
}
