/*
 * Hill Climb Racing 2 (fan homebrew) - camada PS3 (PSL1GHT).
 * Video: framebuffer RSX 720p (XRGB), renderizado por software em 640x360
 * e ampliado 2x. Controle: ioPad.
 *
 * ATENCAO: escrito contra a API do PSL1GHT mas NAO testado em hardware real.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>

#include <ppu-types.h>
#include <sys/process.h>
#include <sysutil/sysutil.h>
#include <sysutil/video.h>
#include <rsx/rsx.h>
#include <io/pad.h>

#include "game.h"

#define CB_SIZE   0x100000
#define HOST_SIZE (32 * 1024 * 1024)

static gcmContextData *context;
static u32 *buffer[2];
static u32 offset[2];
static u32 pitch;
static u16 scr_w, scr_h;
static int cur = 0, first_flip = 1;
static volatile int running = 1;
static uint32_t frame[SCR_W * SCR_H];
static u16 xmap[2048];

static void sysutil_cb(u64 status, u64 param, void *usrdata)
{
    (void)param; (void)usrdata;
    if (status == SYSUTIL_EXIT_GAME) running = 0;
}

static void init_screen(void)
{
    void *host = memalign(1024 * 1024, HOST_SIZE);
    rsxInit(&context, CB_SIZE, HOST_SIZE, host);

    videoState state;
    videoGetState(0, 0, &state);

    u32 res_id = state.displayMode.resolution;
    if (videoGetResolutionAvailability(VIDEO_PRIMARY, VIDEO_RESOLUTION_720, VIDEO_ASPECT_AUTO, 0) == 1)
        res_id = VIDEO_RESOLUTION_720; /* preferimos 720p: ampliacao 2x exata */

    videoResolution res;
    videoGetResolution(res_id, &res);

    videoConfiguration vc;
    memset(&vc, 0, sizeof vc);
    vc.resolution = res_id;
    vc.format = VIDEO_BUFFER_FORMAT_XRGB;
    vc.pitch = res.width * 4;
    videoConfigure(VIDEO_PRIMARY, &vc, NULL, 0);
    videoGetState(0, 0, &state);

    gcmSetFlipMode(GCM_FLIP_VSYNC);
    scr_w = res.width;
    scr_h = res.height;
    pitch = res.width * 4;

    for (int i = 0; i < 2; i++) {
        buffer[i] = (u32 *)rsxMemalign(64, scr_h * pitch);
        rsxAddressToOffset(buffer[i], &offset[i]);
        gcmSetDisplayBuffer(i, offset[i], pitch, scr_w, scr_h);
    }
    gcmResetFlipStatus();

    for (int x = 0; x < scr_w && x < 2048; x++) xmap[x] = (u16)(x * SCR_W / scr_w);
}

static void wait_flip(void)
{
    while (gcmGetFlipStatus() != 0) usleep(200);
    gcmResetFlipStatus();
}

static void flip(int id)
{
    if (!first_flip) wait_flip();
    else gcmResetFlipStatus();
    gcmSetFlip(context, id);
    rsxFlushBuffer(context);
    gcmSetWaitFlip(context);
    first_flip = 0;
}

/* copia 640x360 -> framebuffer (ampliacao inteira 2x em 720p, nearest generico) */
static void present(u32 *dst)
{
    if (scr_w == 2 * SCR_W && scr_h == 2 * SCR_H) {
        for (int y = 0; y < SCR_H; y++) {
            const uint32_t *src = frame + y * SCR_W;
            u64 *d0 = (u64 *)(dst + (2 * y) * scr_w);
            u64 *d1 = (u64 *)(dst + (2 * y + 1) * scr_w);
            for (int x = 0; x < SCR_W; x++) {
                u64 p = ((u64)src[x] << 32) | src[x];
                d0[x] = p;
                d1[x] = p;
            }
        }
    } else {
        for (int y = 0; y < scr_h; y++) {
            const uint32_t *src = frame + (y * SCR_H / scr_h) * SCR_W;
            u32 *d = dst + y * scr_w;
            for (int x = 0; x < scr_w; x++) d[x] = src[xmap[x]];
        }
    }
}

static int poll_pad(Input *in, int *prev_confirm)
{
    padInfo info;
    padData data;
    int gas = 0, brake = 0, confirm = 0;

    ioPadGetInfo(&info);
    for (int i = 0; i < MAX_PADS; i++) {
        if (!info.status[i]) continue;
        ioPadGetData(i, &data);
        if (data.BTN_RIGHT || data.BTN_R2 || data.BTN_CROSS || data.BTN_R1) gas = 1;
        if (data.BTN_LEFT || data.BTN_L2 || data.BTN_SQUARE || data.BTN_L1) brake = 1;
        if (data.BTN_CROSS || data.BTN_START) confirm = 1;
    }
    in->gas = gas;
    in->brake = brake;
    in->confirm = confirm && !*prev_confirm;
    *prev_confirm = confirm;
    return 0;
}

int main(int argc, const char **argv)
{
    (void)argc; (void)argv;

    init_screen();
    ioPadInit(7);
    sysUtilRegisterCallback(0, sysutil_cb, NULL);
    game_init();

    Input in = { 0, 0, 0 };
    int prev_confirm = 1; /* evita iniciar sem querer se X estiver pressionado */

    while (running) {
        sysUtilCheckCallback();
        poll_pad(&in, &prev_confirm);
        game_update(1.0f / 60.0f, &in);
        game_render(frame);
        present(buffer[cur]);
        flip(cur);
        cur ^= 1;
    }

    gcmSetWaitFlip(context);
    ioPadEnd();
    return 0;
}
