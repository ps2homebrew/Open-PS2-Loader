/*
  Copyright 2010, Volca
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.
*/

#include <stdio.h>
#include <malloc.h>
#include <math.h>
#include <kernel.h>

#include "include/opl.h"
#include "include/renderman.h"
#include "include/ioman.h"

// Allocateable space in vram, as indicated in GsKit's code
#define __VRAM_SIZE 4194304

GSGLOBAL *gsGlobal;
s32 guiThreadID;

static int order;
static short int vmode = -1;
static u8 hires = 0;
static u8 guiWakeupCount;
static int vsync_id = -1;

#define NUM_RM_VMODES 14
#define RM_VMODE_AUTO 0

// RM Vmode -> GS Vmode conversion table
struct rm_mode
{
    char mode;
    char hsync; // In KHz
    short int width;
    short int height;
    short int passes;
    short int VCK;
    short int interlace;
    short int field;
    short int aratio;
    short int PAR1; // Pixel Aspect Ratio 1 (For video modes with non-square pixels, like PAL/NTSC)
    short int PAR2; // Pixel Aspect Ratio 2 (For video modes with non-square pixels, like PAL/NTSC)
};

// clang-format off
static struct rm_mode rm_mode_table[NUM_RM_VMODES] = {
    // 24 bit color mode with black borders
    {-1,                 16,  640,   -1,  1, 4, GS_INTERLACED,    GS_FIELD, RM_ARATIO_4_3, -1, 15}, // AUTO
    {GS_MODE_PAL,        16,  640,  512,  1, 4, GS_INTERLACED,    GS_FIELD, RM_ARATIO_4_3, 16, 15}, // PAL@50Hz
    {GS_MODE_NTSC,       16,  640,  448,  1, 4, GS_INTERLACED,    GS_FIELD, RM_ARATIO_4_3, 14, 15}, // NTSC@60Hz
    {GS_MODE_DTV_480P,   31,  640,  448,  1, 2, GS_NONINTERLACED, GS_FRAME, RM_ARATIO_4_3, 14, 15}, // DTV480P@60Hz
    {GS_MODE_DTV_576P,   31,  640,  512,  1, 2, GS_NONINTERLACED, GS_FRAME, RM_ARATIO_4_3, 16, 15}, // DTV576P@50Hz
    {GS_MODE_VGA_640_60, 31,  640,  480,  1, 2, GS_NONINTERLACED, GS_FRAME, RM_ARATIO_4_3,  1,  1}, // VGA640x480@60Hz
    // 24 bit color mode full screen, multi-pass (2 passes, HIRES)
    {GS_MODE_PAL,        16,  704,  576,  2, 4, GS_INTERLACED,    GS_FIELD, RM_ARATIO_4_3, 12, 11}, // PAL@50Hz
    {GS_MODE_NTSC,       16,  704,  480,  2, 4, GS_INTERLACED,    GS_FIELD, RM_ARATIO_4_3, 10, 11}, // NTSC@60Hz
    {GS_MODE_DTV_480P,   31,  704,  480,  2, 2, GS_NONINTERLACED, GS_FRAME, RM_ARATIO_4_3, 10, 11}, // DTV480P@60Hz
    {GS_MODE_DTV_576P,   31,  704,  576,  2, 2, GS_NONINTERLACED, GS_FRAME, RM_ARATIO_4_3, 12, 11}, // DTV576P@50Hz
    // 16 bit color mode full screen, multi-pass (3 passes, HIRES)
    {GS_MODE_DTV_720P,   31, 1280,  720,  3, 1, GS_NONINTERLACED, GS_FRAME, RM_ARATIO_16_9, 1,  1}, // HDTV720P@60Hz
    {GS_MODE_DTV_1080I,  31, 1920, 1080,  3, 1, GS_INTERLACED,    GS_FRAME, RM_ARATIO_16_9, 1,  1}, // HDTV1080I@60Hz
    // 24 bit color mode for older systems (non-interlaced, low resolution)
    {GS_MODE_PAL,        16,  640,  256,  1, 4, GS_NONINTERLACED, GS_FRAME, RM_ARATIO_4_3,  8, 15}, // PAL@50Hz
    {GS_MODE_NTSC,       16,  640,  224,  1, 4, GS_NONINTERLACED, GS_FRAME, RM_ARATIO_4_3,  7, 15}, // NTSC@60Hz
};
// clang-format on

// Display Aspect Ratio
static int iAspectWidth = 4;
static enum rm_aratio DAR = RM_ARATIO_4_3;

// Display dimensions after overscan compensation
static int iDisplayWidth;
static int iDisplayHeight;
static int iDisplayXOff;
static int iDisplayYOff;

// Transposition values including overscan compensation
static float fRenderXOff = 0.0f;
static float fRenderYOff = 0.0f;

const u64 gColWhite = GS_SETREG_RGBA(0xFF, 0xFF, 0xFF, 0x80);  // Alpha 0x80 -> solid white
const u64 gColBlack = GS_SETREG_RGBA(0x00, 0x00, 0x00, 0x80);  // Alpha 0x80 -> solid black
const u64 gColDarker = GS_SETREG_RGBA(0x00, 0x00, 0x00, 0x60); // Alpha 0x60 -> transparent overlay color
const u64 gColFocus = GS_SETREG_RGBA(0xFF, 0xFF, 0xFF, 0x50);  // Alpha 0x50 -> transparent overlay color

const u64 gDefaultCol = GS_SETREG_RGBA(0x80, 0x80, 0x80, 0x80); // Special color for texture multiplication
const u64 gDefaultAlpha = GS_SETREG_ALPHA(0, 1, 0, 1, 0);

void rmInvalidateTexture(GSTEXTURE *txt)
{
    gsKit_TexManager_invalidate(gsGlobal, txt);
}

void rmUnloadTexture(GSTEXTURE *txt)
{
    gsKit_TexManager_free(gsGlobal, txt);
}

void rmStartFrame(void)
{
    if (hires == 0)
        gsKit_clear(gsGlobal, gColBlack);

    order = 0;
}

void rmEndFrame(void)
{
    if (hires) {
        gsKit_hires_sync(gsGlobal);
        gsKit_hires_flip(gsGlobal);
    } else {
        gsKit_set_finish(gsGlobal);
        gsKit_queue_exec(gsGlobal);

        // Wait for draw ops to finish
        gsKit_finish();

        if (!gsGlobal->FirstFrame) {
            SleepThread();
            guiWakeupCount = 0;

            if (gsGlobal->DoubleBuffering == GS_SETTING_ON) {
                GS_SET_DISPFB2(gsGlobal->ScreenBuffer[gsGlobal->ActiveBuffer & 1] / 8192,
                               gsGlobal->Width / 64, gsGlobal->PSM, 0, 0);

                gsGlobal->ActiveBuffer ^= 1;
            }
        }

        gsKit_setactive(gsGlobal);
    }

    gsKit_TexManager_nextFrame(gsGlobal);
}

static int rmOnVSync(int cause)
{
    if (guiWakeupCount == 0) {
        guiWakeupCount = 1;
        iWakeupThread(guiThreadID);
    }

    ExitHandler();
    return 0;
}

void rmInit()
{
    short int mode = gsKit_check_rom();

    rm_mode_table[RM_VMODE_AUTO].mode = mode;
    rm_mode_table[RM_VMODE_AUTO].height = (mode == GS_MODE_PAL) ? 512 : 448;
    rm_mode_table[RM_VMODE_AUTO].PAR1 = (mode == GS_MODE_PAL) ? 16 : 14;

    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
                D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);

    // Initialize the DMAC
    dmaKit_chan_init(DMA_CHANNEL_GIF);

    rmSetMode(1);

    order = 0;

    guiWakeupCount = 0;
    guiThreadID = GetThreadId();
}

int rmSetMode(int force)
{
    if (gVMode < RM_VMODE_AUTO || gVMode >= NUM_RM_VMODES)
        gVMode = RM_VMODE_AUTO;

    // we don't want to set the vmode without a reason...
    int changed = (vmode != gVMode || force);
    if (changed) {
        // Cleanup previous gsKit instance
        if (vmode >= 0)
            rmEnd();

        vmode = gVMode;
        hires = (rm_mode_table[vmode].passes > 1) ? 1 : 0;

        if (hires) {
            gsGlobal = gsKit_hires_init_global();
        } else {
            gsGlobal = gsKit_init_global();
            vsync_id = gsKit_add_vsync_handler(&rmOnVSync);
        }
        gsGlobal->Mode = rm_mode_table[vmode].mode;
        gsGlobal->Width = rm_mode_table[vmode].width;
        gsGlobal->Height = rm_mode_table[vmode].height;
        gsGlobal->Interlace = rm_mode_table[vmode].interlace;
        gsGlobal->Field = rm_mode_table[vmode].field;
        gsGlobal->PSM = GS_PSM_CT24;
        // Higher resolution use too much VRAM
        // so automatically switch back to 16bit color depth
        if ((gsGlobal->Width * gsGlobal->Height) > (704 * 576))
            gsGlobal->PSM = GS_PSM_CT16S;
        gsGlobal->PSMZ = GS_PSMZ_16S;
        gsGlobal->ZBuffering = GS_SETTING_OFF;
        gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
        gsGlobal->DoubleBuffering = GS_SETTING_ON;
        gsGlobal->Dithering = GS_SETTING_ON;

        // Do not draw pixels if they are fully transparent
        // gsGlobal->Test->ATE  = GS_SETTING_ON;
        gsGlobal->Test->ATST = 7; // NOTEQUAL to AREF passes
        gsGlobal->Test->AREF = 0x00;
        gsGlobal->Test->AFAIL = 0; // KEEP

        if ((gsGlobal->Interlace == GS_INTERLACED) && (gsGlobal->Field == GS_FRAME))
            gsGlobal->Height /= 2;

        // Coordinate space ranges from 0 to 4096 pixels
        // Center the buffer in the coordinate space
        gsGlobal->OffsetX = ((4096 - gsGlobal->Width) / 2) * 16;
        gsGlobal->OffsetY = ((4096 - gsGlobal->Height) / 2) * 16;

        if (hires) {
            gsKit_hires_init_screen(gsGlobal, rm_mode_table[vmode].passes);
        } else {
            gsKit_init_screen(gsGlobal);
            gsKit_mode_switch(gsGlobal, GS_ONESHOT);
        }

        gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
        gsKit_set_primalpha(gsGlobal, gDefaultAlpha, 0);

        // reset the contents of the screen to avoid garbage being displayed
        if (hires) {
            gsKit_hires_sync(gsGlobal);
            gsKit_hires_flip(gsGlobal);
        } else {
            gsKit_clear(gsGlobal, gColBlack);
            gsKit_sync_flip(gsGlobal);
        }

        LOG("RENDERMAN New vmode: %d, %d x %d\n", vmode, gsGlobal->Width, gsGlobal->Height);
    }

    rmSetDisplayOffset(gXOff, gYOff);
    rmSetOverscan(gOverscan);
    rmSetAspectRatio((gWideScreen == 0) ? RM_ARATIO_4_3 : RM_ARATIO_16_9);

    return changed;
}

void rmGetScreenExtentsNative(int *w, int *h)
{
    *w = iDisplayWidth;
    *h = iDisplayHeight;
}

void rmGetScreenExtents(int *w, int *h)
{
    // Emulate 640x480 (square pixel VGA)
    *w = 640;
    *h = 480;
}

#define RM_CORNER_TEX_SIZE 32

static GSTEXTURE rmCornerFillTex;
static GSTEXTURE rmCornerBorderTex[3]; // thin (~16%), medium (~30%), thick (~48%)
static int rmCornerTexReady = 0;

static void rmFreeCornerTextures(void)
{
    if (!rmCornerTexReady)
        return;

    if (rmCornerFillTex.Mem) {
        rmUnloadTexture(&rmCornerFillTex);
        free(rmCornerFillTex.Mem);
        memset(&rmCornerFillTex, 0, sizeof(rmCornerFillTex));
    }
    for (int i = 0; i < 3; i++) {
        if (rmCornerBorderTex[i].Mem) {
            rmUnloadTexture(&rmCornerBorderTex[i]);
            free(rmCornerBorderTex[i].Mem);
            memset(&rmCornerBorderTex[i], 0, sizeof(rmCornerBorderTex[i]));
        }
    }
    rmCornerTexReady = 0;
}

static int rmBuildCornerTex(GSTEXTURE *tex, float innerRatio)
{
    const int S = RM_CORNER_TEX_SIZE;
    const size_t bytes = (size_t)S * (size_t)S * 4u;
    u32 *pix = (u32 *)memalign(128, bytes);
    if (!pix)
        return 0;

    float outerR = (float)S;
    float innerR = outerR * innerRatio;

    for (int py = 0; py < S; py++) {
        float dy = outerR - ((float)py + 0.5f);
        for (int px = 0; px < S; px++) {
            float dx = outerR - ((float)px + 0.5f);
            float d = sqrtf(dx * dx + dy * dy);

            float covOuter = outerR - d + 0.5f;
            if (covOuter < 0.0f)
                covOuter = 0.0f;
            else if (covOuter > 1.0f)
                covOuter = 1.0f;

            float cov = covOuter;
            if (innerRatio > 0.0f) {
                float covInner = d - innerR + 0.5f;
                if (covInner < 0.0f)
                    covInner = 0.0f;
                else if (covInner > 1.0f)
                    covInner = 1.0f;
                if (covInner < cov)
                    cov = covInner;
            }

            // PS2 GS TFX=MODULATE uses 0x80 as 1.0x for both RGB and Alpha
            u32 a = (u32)(cov * 128.0f + 0.5f);
            if (a > 0x80u)
                a = 0x80u;
            pix[py * S + px] = (a << 24) | 0x00808080u;
        }
    }

    SyncDCache(pix, (u8 *)pix + bytes);

    memset(tex, 0, sizeof(*tex));
    tex->Width = S;
    tex->Height = S;
    tex->PSM = GS_PSM_CT32;
    tex->Filter = GS_FILTER_LINEAR;
    tex->Mem = pix;
    return 1;
}

static int rmEnsureCornerTextures(void)
{
    if (rmCornerTexReady)
        return 1;

    static const float innerRatios[3] = {0.84f, 0.70f, 0.52f};
    if (!rmBuildCornerTex(&rmCornerFillTex, 0.0f))
        return 0;
    for (int i = 0; i < 3; i++) {
        if (!rmBuildCornerTex(&rmCornerBorderTex[i], innerRatios[i])) {
            rmCornerTexReady = 1;
            rmFreeCornerTextures();
            return 0;
        }
    }
    rmCornerTexReady = 1;
    return 1;
}

void rmEnd(void)
{
    rmFreeCornerTextures();
    if (hires) {
        gsKit_hires_deinit_global(gsGlobal);
    } else {
        gsKit_deinit_global(gsGlobal);
        gsKit_remove_vsync_handler(vsync_id);
    }

    vmode = -1;
}

#define X_SCALE(x) (((x)*iDisplayWidth) / 640)
#define Y_SCALE(y) (((y)*iDisplayHeight) / 480)
/** If txt is null, don't use DIM_UNDEF size */
static void rmSetupQuad(GSTEXTURE *txt, int x, int y, short aligned, int w, int h, short scaled, u64 color, rm_quad_t *q)
{
    if (w == DIM_UNDEF)
        w = txt->Width;
    if (h == DIM_UNDEF)
        h = txt->Height;

    // Legacy scaling
    x = X_SCALE(x);
    y = Y_SCALE(y);
    if (scaled & SCALING_RATIO)
        w = X_SCALE(w * iAspectWidth) >> 2;
    else
        w = X_SCALE(w);
    h = Y_SCALE(h);

    // Align LEFT/HCENTER/RIGHT
    if (aligned & ALIGN_HCENTER)
        q->ul.x = x - (w >> 1);
    else if (aligned & ALIGN_RIGHT)
        q->ul.x = x - w;
    else
        q->ul.x = x;
    q->br.x = q->ul.x + w;

    // Align TOP/VCENTER/BOTTOM
    if (aligned & ALIGN_VCENTER)
        q->ul.y = y - (h >> 1);
    else if (aligned & ALIGN_BOTTOM)
        q->ul.y = y - h;
    else
        q->ul.y = y;
    q->br.y = q->ul.y + h;

    q->color = color;
    if (txt) {
        q->txt = txt;
        q->ul.u = 0;
        q->ul.v = 0;
        q->br.u = txt->Width;
        q->br.v = txt->Height;
    }
}

void rmDrawQuad(rm_quad_t *q)
{
    if ((q->txt->PSM == GS_PSM_CT32) || (q->txt->Clut && q->txt->ClutPSM == GS_PSM_CT32)) {
        gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
        gsKit_set_test(gsGlobal, GS_ATEST_ON);
    } else {
        gsGlobal->PrimAlphaEnable = GS_SETTING_OFF;
        gsKit_set_test(gsGlobal, GS_ATEST_OFF);
    }

    gsKit_TexManager_bind(gsGlobal, q->txt);
    gsKit_prim_sprite_texture(gsGlobal, q->txt,
                              q->ul.x + fRenderXOff, q->ul.y + fRenderYOff,
                              q->ul.u, q->ul.v,
                              q->br.x + fRenderXOff, q->br.y + fRenderYOff,
                              q->br.u, q->br.v, order, q->color);
    order++;
}

void rmDrawPixmap(GSTEXTURE *txt, int x, int y, short aligned, int w, int h, short scaled, u64 color)
{
    rm_quad_t quad;
    rmSetupQuad(txt, x, y, aligned, w, h, scaled, color, &quad);
    rmDrawQuad(&quad);
}

void rmDrawRoundedPixmap(GSTEXTURE *txt, int x, int y, int w, int h, int radius, short scaled, u64 color)
{
    if (!txt || !txt->Mem || w <= 0 || h <= 0)
        return;

    if (radius <= 1) {
        rmDrawPixmap(txt, x, y, ALIGN_NONE, w, h, scaled, color);
        return;
    }

    int maxR = (w < h ? w : h) / 2;
    if (radius > maxR)
        radius = maxR;

    float sx = (float)X_SCALE(x) + fRenderXOff;
    float sy = (float)Y_SCALE(y) + fRenderYOff;
    float sw = (scaled & SCALING_RATIO) ? (float)(X_SCALE(w * iAspectWidth) >> 2) : (float)X_SCALE(w);
    float sh = (float)Y_SCALE(h);

    if ((txt->PSM == GS_PSM_CT32) || (txt->Clut && txt->ClutPSM == GS_PSM_CT32)) {
        gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
        gsKit_set_test(gsGlobal, GS_ATEST_ON);
    } else {
        gsGlobal->PrimAlphaEnable = GS_SETTING_OFF;
        gsKit_set_test(gsGlobal, GS_ATEST_OFF);
    }

    gsKit_TexManager_bind(gsGlobal, txt);

    float texW = (float)txt->Width;
    float texH = (float)txt->Height;

    // Middle full-width band
    if (h > radius * 2) {
        float y0 = sy + sh * ((float)radius / (float)h);
        float y1 = sy + sh * ((float)(h - radius) / (float)h);
        float v0 = texH * ((float)radius / (float)h);
        float v1 = texH * ((float)(h - radius) / (float)h);
        gsKit_prim_sprite_texture(gsGlobal, txt, sx, y0, 0.0f, v0, sx + sw, y1, texW, v1, order, color);
        order++;
    }

    // Rounded top & bottom caps (1px or 2px horizontal slices for smooth curves & fast GS draw)
    int step = (radius > 24) ? 2 : 1;
    int r2 = radius * radius;
    for (int i = 0; i < radius; i += step) {
        int dy = radius - i;
        int dx = 0;
        int dy2 = dy * dy;
        while ((dx + 1) * (dx + 1) + dy2 <= r2)
            dx++;
        int inset = radius - dx;
        int stripH = (i + step <= radius) ? step : (radius - i);
        int rw = w - inset * 2;
        if (rw <= 0)
            continue;

        float fx0 = sx + sw * ((float)inset / (float)w);
        float fx1 = sx + sw * ((float)(w - inset) / (float)w);
        float u0 = texW * ((float)inset / (float)w);
        float u1 = texW * ((float)(w - inset) / (float)w);

        // Top strip
        float ty0 = sy + sh * ((float)i / (float)h);
        float ty1 = sy + sh * ((float)(i + stripH) / (float)h);
        float tv0 = texH * ((float)i / (float)h);
        float tv1 = texH * ((float)(i + stripH) / (float)h);
        gsKit_prim_sprite_texture(gsGlobal, txt, fx0, ty0, u0, tv0, fx1, ty1, u1, tv1, order, color);
        order++;

        // Bottom strip
        int bi = h - i - stripH;
        float by0 = sy + sh * ((float)bi / (float)h);
        float by1 = sy + sh * ((float)(bi + stripH) / (float)h);
        float bv0 = texH * ((float)bi / (float)h);
        float bv1 = texH * ((float)(bi + stripH) / (float)h);
        gsKit_prim_sprite_texture(gsGlobal, txt, fx0, by0, u0, bv0, fx1, by1, u1, bv1, order, color);
        order++;
    }
}

void rmDrawOverlayPixmap(GSTEXTURE *overlay, int x, int y, short aligned, int w, int h, short scaled, u64 color,
                         GSTEXTURE *inlay, int ulx, int uly, int urx, int ury, int blx, int bly, int brx, int bry)
{
    rm_quad_t quad;
    rmSetupQuad(overlay, x, y, aligned, w, h, scaled, color, &quad);
    ulx = X_SCALE(ulx * iAspectWidth) >> 2;
    urx = X_SCALE(urx * iAspectWidth) >> 2;
    blx = X_SCALE(blx * iAspectWidth) >> 2;
    brx = X_SCALE(brx * iAspectWidth) >> 2;
    uly = Y_SCALE(uly);
    ury = Y_SCALE(ury);
    bly = Y_SCALE(bly);
    bry = Y_SCALE(bry);

    if ((inlay->PSM == GS_PSM_CT32) || (inlay->Clut && inlay->ClutPSM == GS_PSM_CT32))
        gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
    else
        gsGlobal->PrimAlphaEnable = GS_SETTING_OFF;

    gsKit_TexManager_bind(gsGlobal, inlay);
    gsKit_prim_quad_texture(gsGlobal, inlay,
                            quad.ul.x + ulx + fRenderXOff, quad.ul.y + uly + fRenderYOff,
                            0.0f, 0.0f,
                            quad.ul.x + urx + fRenderXOff, quad.ul.y + ury + fRenderYOff,
                            inlay->Width, 0.0f,
                            quad.ul.x + blx + fRenderXOff, quad.ul.y + bly + fRenderYOff,
                            0.0f, inlay->Height,
                            quad.ul.x + brx + fRenderXOff, quad.ul.y + bry + fRenderYOff,
                            inlay->Width, inlay->Height, order, gDefaultCol);
    order++;

    rmDrawQuad(&quad);
}

void rmDrawRect(int x, int y, int w, int h, u64 color)
{
    float fx = X_SCALE(x) + fRenderXOff;
    float fy = Y_SCALE(y) + fRenderYOff;
    float fw = X_SCALE(w);
    float fh = Y_SCALE(h);

    gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
    gsKit_prim_sprite(gsGlobal, fx, fy, fx + fw, fy + fh, order, color);
    order++;
}

void rmDrawGradientRect(int x, int y, int w, int h, u64 colTL, u64 colTR, u64 colBL, u64 colBR)
{
    float fx0 = X_SCALE(x) + fRenderXOff;
    float fy0 = Y_SCALE(y) + fRenderYOff;
    float fx1 = fx0 + X_SCALE(w);
    float fy1 = fy0 + Y_SCALE(h);

    gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
    gsKit_prim_quad_gouraud(gsGlobal,
                            fx0, fy0, fx1, fy0,
                            fx0, fy1, fx1, fy1,
                            order, colTL, colTR, colBL, colBR);
    order++;
}

void rmDrawRoundedRect(int x, int y, int w, int h, int radius, u64 color)
{
    if (radius <= 1 || w <= 2 || h <= 2) {
        rmDrawRect(x, y, w, h, color);
        return;
    }

    int ry = radius;
    if (ry > h / 2)
        ry = h / 2;
    int rx = (iAspectWidth == 3) ? ((ry * 3 + 2) / 4) : ry;
    if (rx < 1)
        rx = 1;
    if (rx > w / 2)
        rx = w / 2;

    if (!rmEnsureCornerTextures()) {
        rmDrawRect(x, y, w, h, color);
        return;
    }

    float fx0 = (float)X_SCALE(x) + fRenderXOff;
    float fy0 = (float)Y_SCALE(y) + fRenderYOff;
    float fx1 = (float)X_SCALE(x + w) + fRenderXOff;
    float fy1 = (float)Y_SCALE(y + h) + fRenderYOff;
    float frx = (float)X_SCALE(x + rx) + fRenderXOff - fx0;
    float fry = (float)Y_SCALE(y + ry) + fRenderYOff - fy0;
    float fS = (float)RM_CORNER_TEX_SIZE;

    // 1. Four anti-aliased 9-slice corner sprites (single texture bind, zero overlap)
    gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
    gsKit_set_test(gsGlobal, GS_ATEST_ON);
    gsKit_TexManager_bind(gsGlobal, &rmCornerFillTex);

    // Top-Left
    gsKit_prim_sprite_texture(gsGlobal, &rmCornerFillTex, fx0, fy0, 0.0f, 0.0f, fx0 + frx, fy0 + fry, fS, fS, order, color);
    // Top-Right
    gsKit_prim_sprite_texture(gsGlobal, &rmCornerFillTex, fx1 - frx, fy0, fS, 0.0f, fx1, fy0 + fry, 0.0f, fS, order, color);
    // Bottom-Left
    gsKit_prim_sprite_texture(gsGlobal, &rmCornerFillTex, fx0, fy1 - fry, 0.0f, fS, fx0 + frx, fy1, fS, 0.0f, order, color);
    // Bottom-Right
    gsKit_prim_sprite_texture(gsGlobal, &rmCornerFillTex, fx1 - frx, fy1 - fry, fS, fS, fx1, fy1, 0.0f, 0.0f, order, color);

    // 2. Three non-overlapping solid fill rectangles (top, middle, bottom)
    if (fx1 - frx > fx0 + frx) {
        gsKit_prim_sprite(gsGlobal, fx0 + frx, fy0, fx1 - frx, fy0 + fry, order, color);
        gsKit_prim_sprite(gsGlobal, fx0 + frx, fy1 - fry, fx1 - frx, fy1, order, color);
    }
    if (fy1 - fry > fy0 + fry) {
        gsKit_prim_sprite(gsGlobal, fx0, fy0 + fry, fx1, fy1 - fry, order, color);
    }
    order++;
}

void rmDrawBorderRect(int x, int y, int w, int h, int left, int right, int top, int bottom, u64 color)
{
    if (top > 0)
        rmDrawRect(x, y, w, top, color);
    if (bottom > 0)
        rmDrawRect(x, y + h - bottom, w, bottom, color);
    if (left > 0)
        rmDrawRect(x, y + top, left, h - top - bottom, color);
    if (right > 0)
        rmDrawRect(x + w - right, y + top, right, h - top - bottom, color);
}

void rmDrawRoundedBorderRect(int x, int y, int w, int h, int left, int right, int top, int bottom, int radius, u64 color)
{
    if (radius <= 1 || w <= 2 || h <= 2) {
        rmDrawBorderRect(x, y, w, h, left, right, top, bottom, color);
        return;
    }

    int ry = radius;
    if (ry > h / 2)
        ry = h / 2;
    int rx = (iAspectWidth == 3) ? ((ry * 3 + 2) / 4) : ry;
    if (rx < 1)
        rx = 1;
    if (rx > w / 2)
        rx = w / 2;

    if (!rmEnsureCornerTextures()) {
        rmDrawBorderRect(x, y, w, h, left, right, top, bottom, color);
        return;
    }

    int bw = top > bottom ? top : bottom;
    if (bw <= 0)
        bw = left > right ? left : right;
    float ratio = (ry > 0) ? ((float)bw / (float)ry) : 0.25f;
    int tier = (ratio <= 0.21f) ? 0 : ((ratio <= 0.38f) ? 1 : 2);
    GSTEXTURE *arcTex = &rmCornerBorderTex[tier];

    float fx0 = (float)X_SCALE(x) + fRenderXOff;
    float fy0 = (float)Y_SCALE(y) + fRenderYOff;
    float fx1 = (float)X_SCALE(x + w) + fRenderXOff;
    float fy1 = (float)Y_SCALE(y + h) + fRenderYOff;
    float frx = (float)X_SCALE(x + rx) + fRenderXOff - fx0;
    float fry = (float)Y_SCALE(y + ry) + fRenderYOff - fy0;
    float fL = (left > 0) ? ((float)X_SCALE(x + left) + fRenderXOff - fx0) : 0.0f;
    float fR = (right > 0) ? (fx1 - ((float)X_SCALE(x + w - right) + fRenderXOff)) : 0.0f;
    float fT = (top > 0) ? ((float)Y_SCALE(y + top) + fRenderYOff - fy0) : 0.0f;
    float fB = (bottom > 0) ? (fy1 - ((float)Y_SCALE(y + h - bottom) + fRenderYOff)) : 0.0f;
    float fS = (float)RM_CORNER_TEX_SIZE;

    // 1. Four anti-aliased 9-slice corner arcs (single texture bind, zero overlap)
    gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
    gsKit_set_test(gsGlobal, GS_ATEST_ON);
    gsKit_TexManager_bind(gsGlobal, arcTex);

    if (top > 0 || left > 0)
        gsKit_prim_sprite_texture(gsGlobal, arcTex, fx0, fy0, 0.0f, 0.0f, fx0 + frx, fy0 + fry, fS, fS, order, color);
    if (top > 0 || right > 0)
        gsKit_prim_sprite_texture(gsGlobal, arcTex, fx1 - frx, fy0, fS, 0.0f, fx1, fy0 + fry, 0.0f, fS, order, color);
    if (bottom > 0 || left > 0)
        gsKit_prim_sprite_texture(gsGlobal, arcTex, fx0, fy1 - fry, 0.0f, fS, fx0 + frx, fy1, fS, 0.0f, order, color);
    if (bottom > 0 || right > 0)
        gsKit_prim_sprite_texture(gsGlobal, arcTex, fx1 - frx, fy1 - fry, fS, fS, fx1, fy1, 0.0f, 0.0f, order, color);

    // 2. Four straight edges between corners (zero overlap with corners)
    if (fx1 - frx > fx0 + frx) {
        if (top > 0)
            gsKit_prim_sprite(gsGlobal, fx0 + frx, fy0, fx1 - frx, fy0 + fT, order, color);
        if (bottom > 0)
            gsKit_prim_sprite(gsGlobal, fx0 + frx, fy1 - fB, fx1 - frx, fy1, order, color);
    }
    if (fy1 - fry > fy0 + fry) {
        if (left > 0)
            gsKit_prim_sprite(gsGlobal, fx0, fy0 + fry, fx0 + fL, fy1 - fry, order, color);
        if (right > 0)
            gsKit_prim_sprite(gsGlobal, fx1 - fR, fy0 + fry, fx1, fy1 - fry, order, color);
    }
    order++;
}

void rmSetScissor(int x, int y, int w, int h)
{
    // In hires multi-pass modes (720p/1080i), gsKit_hires owns the hardware scissor per pass
    if (hires)
        return;

    int x0 = X_SCALE(x) + iDisplayXOff;
    int y0 = Y_SCALE(y) + iDisplayYOff;
    int x1 = X_SCALE(x + w) + iDisplayXOff - 1;
    int y1 = Y_SCALE(y + h) + iDisplayYOff - 1;

    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 >= gsGlobal->Width)
        x1 = gsGlobal->Width - 1;
    if (y1 >= gsGlobal->Height)
        y1 = gsGlobal->Height - 1;
    if (x1 < x0)
        x1 = x0;
    if (y1 < y0)
        y1 = y0;

    gsKit_set_scissor(gsGlobal, GS_SETREG_SCISSOR(x0, x1, y0, y1));
}

void rmResetScissor(void)
{
    if (hires)
        return;
    gsKit_set_scissor(gsGlobal, GS_SCISSOR_RESET);
}

void rmDrawLine(int x1, int y1, int x2, int y2, u64 color)
{
    float fx1 = X_SCALE(x1) + fRenderXOff;
    float fy1 = Y_SCALE(y1) + fRenderYOff;
    float fx2 = X_SCALE(x2) + fRenderXOff;
    float fy2 = Y_SCALE(y2) + fRenderYOff;

    gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
    gsKit_prim_line(gsGlobal, fx1, fy1, fx2, fy2, order, color);
    order++;
}

void rmSetDisplayOffset(int x, int y)
{
    gsKit_set_display_offset(gsGlobal, x * rm_mode_table[vmode].VCK, y);
}

void rmSetAspectRatio(enum rm_aratio dar)
{
    DAR = dar;

    switch (DAR) {
        case RM_ARATIO_4_3:
            iAspectWidth = 4; // width = width * 4 / 4
            break;
        case RM_ARATIO_16_9:
            iAspectWidth = 3; // width = width * 3 / 4
            break;
    };
}

int rmWideScale(int x)
{
    return (x * iAspectWidth) >> 2;
}

// Get the pixel aspect ratio (how wide or narrow are the pixels?)
float rmGetPAR()
{
    float fPAR = (float)rm_mode_table[vmode].PAR2 / (float)rm_mode_table[vmode].PAR1;

    // In anamorphic mode the pixels are stretched to 16:9
    if ((DAR == RM_ARATIO_16_9) && (rm_mode_table[vmode].aratio == RM_ARATIO_4_3))
        fPAR *= 0.75f;

    // In interlaced frame mode, the pixel are (virtually) twice as high
    if ((gsGlobal->Interlace == GS_INTERLACED) && (gsGlobal->Field == GS_FRAME))
        fPAR *= 2.0f;

    return fPAR;
}

// Get interfaced frame mode
int rmGetInterlacedFrameMode()
{
    if ((gsGlobal->Interlace == GS_INTERLACED) && (gsGlobal->Field == GS_FRAME))
        return 1;

    return 0;
}

int rmScaleX(int x)
{
    return X_SCALE(x);
}

int rmScaleY(int y)
{
    return Y_SCALE(y);
}

int rmUnScaleX(int x)
{
    return (x * 640) / iDisplayWidth;
}

int rmUnScaleY(int y)
{
    return (y * 480) / iDisplayHeight;
}

void rmSetOverscan(int overscan)
{
    iDisplayXOff = (gsGlobal->Width * overscan) / (2 * 1000);
    iDisplayYOff = (gsGlobal->Height * overscan) / (2 * 1000);
    iDisplayWidth = gsGlobal->Width - (2 * iDisplayXOff);
    iDisplayHeight = gsGlobal->Height - (2 * iDisplayYOff);

    fRenderXOff = (float)iDisplayXOff - 0.5f;
    fRenderYOff = (float)iDisplayYOff - 0.5f;

    if (rmGetInterlacedFrameMode() == 1)
        fRenderYOff += 0.25f;
}

unsigned char rmGetHsync(void)
{
    return rm_mode_table[vmode].hsync;
}
