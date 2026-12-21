#include "include/opl.h"
#include "include/oplui.h"
#include "include/util.h"
#include "include/renderman.h"
#include "include/fntsys.h"
#include "include/themes.h"
#include "include/textures.h"
#include "include/texcache.h"
#include "include/gui.h"
#include "include/pad.h"
#include "include/lang.h"
#include "include/iosupport.h"
#include "include/ioman.h"

#include <libcdvd.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CLAY_DISABLE_SIMD
#define CLAY_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#include "thirdparty/clay.h"
#pragma GCC diagnostic pop

#define OPLUI_MAX_ELEMENTS        128
#define OPLUI_MAX_TEXT_WORDS      320
#define OPLUI_TEXT_BUF_SIZE       256
#define OPLUI_DEFAULT_LINE_HEIGHT 18
#define OPLUI_MAX_DEPTH           24
#define OPLUI_STR_POOL_SLOTS      48
#define OPLUI_STR_POOL_LEN        128
#define OPLUI_IMAGE_CMD_SLOTS     64
#define OPLUI_MAX_FOCUSABLES      32
#define OPLUI_MAX_FOCUS_GROUPS    16
#define OPLUI_MAX_ANIM_SLOTS      64
#define OPLUI_MAX_LIST_ANIMS      8
#define OPLUI_TEXT_CACHE_SLOTS    32

typedef enum {
    RN_STATE_NORMAL = 0,
    RN_STATE_SELECTED,
    RN_STATE_FOCUS,
    RN_STATE_DISABLED,
    RN_STATE_UNRECOGNIZED,
} RNVisualState;

typedef struct
{
    int32_t focusId; // Static nodeIdx (0..1023) or dynamic tab ID (10000+)
    int16_t nodeIdx;
    int16_t focusTargetNode;
    Clay_ElementId clayId;
    float x;
    float y;
    float w;
    float h;
    uint8_t type;
    uint8_t focusFlags;
    uint8_t action;
    uint8_t horizontal;
    uint8_t dataSource;
    int16_t numColumns;
    int16_t nextFocus[4]; // OPLUI_DIR_UP / DOWN / LEFT / RIGHT
    int16_t focusGroup;   // Enclosing container nodeIdx with RN_FLAG_FOCUS_RESTORE (or RN_DATA_DEVICES), -1 if none
    uint8_t isActive;     // 1 if this entry is currently active (e.g. selected device tab)
    menu_list_t *boundMenu;
} RNFocusEntry;

typedef struct
{
    GSTEXTURE *tex;
    image_texture_t *overlay; // Optional isometric case overlay (rmDrawOverlayPixmap)
    u64 tint;
    u64 borderCol;
    uint8_t resizeMode;
    uint8_t borderRadius;
    uint8_t borderRadiusPct;
    uint8_t borderLeft;
    uint8_t borderRight;
    uint8_t borderTop;
    uint8_t borderBottom;
    uint8_t borderRadiusRaw;
    uint8_t borderRadiusPctRaw;
} RNImageDrawCmd;

typedef struct
{
    RNThemeHeader header;
    RNStyle *styles;
    RNNode *nodes;
    GSTEXTURE *images;
    char *strings;
    image_cache_t *artCaches[RN_IMG_COUNT];
} RNThemeData;

typedef struct
{
    RNThemeData *theme;
    menu_list_t *menu;
    menu_list_t *selectedMenu; // Root active menu (for active tab highlight)
    submenu_list_t *item;
    config_set_t *itemConfig;
    uint8_t visualState; // RNVisualState inherited by child View/Text/Image
    uint8_t inFlatList;
    uint8_t inDeviceList;
    uint8_t deviceListFlags;
    int deviceSlot;
    int16_t focusGroup; // Current enclosing focus-restore group nodeIdx (-1 = none)
    int depth;
    uint32_t instanceCounter;
    float animRate; // Per-frame exponential ease-out factor (0..1, 1.0 = instant)
    float opacity;  // Inherited opacity multiplier from ancestors (0.0 .. 1.0)
} RNRenderCtx;

static void *opluiArenaMem = NULL;
static Clay_Context *opluiContext = NULL;

static char opluiStrPool[OPLUI_STR_POOL_SLOTS][OPLUI_STR_POOL_LEN];
static int opluiStrPoolNext = 0;

static RNImageDrawCmd opluiImgCmdPool[OPLUI_IMAGE_CMD_SLOTS];
static int opluiImgCmdNext = 0;

static int opluiTabsFocused = 0;

typedef struct
{
    uint32_t key;
    uint32_t lastFrame;
    float curScale;
    float curW;
    float curH;
    float curReveal;
    float curOpacity;
    uint8_t hasScale;
    uint8_t hasW;
    uint8_t hasH;
    uint8_t hasReveal;
    uint8_t hasOpacity;
} RNAnimSlot;

typedef struct
{
    int16_t nodeIdx;
    submenu_list_t *lastItemPtr;
    float scrollOffset;
    float lastListW;
    float lastListH;
} RNFlatListAnim;

static RNAnimSlot opluiAnims[OPLUI_MAX_ANIM_SLOTS];
static uint32_t opluiAnimFrame = 0;
static RNFlatListAnim opluiListAnims[OPLUI_MAX_LIST_ANIMS];
static int opluiListAnimCount = 0;

typedef struct
{
    int16_t screenType;
    int16_t groupId;
    int32_t lastFocusId;
} RNFocusGroupMem;

static RNFocusEntry opluiFocusables[OPLUI_MAX_FOCUSABLES];
static int opluiFocusableCount = 0;
static int32_t opluiFocusedNode = -1;
static int opluiFocusScreenType = -1;
static int16_t opluiFocusRootNode = -1;
static RNFocusGroupMem opluiGroupMem[OPLUI_MAX_FOCUS_GROUPS];
static int opluiGroupMemCount = 0;

static char opluiClockBuf[16] = "00:00";
static int opluiClockFrame = 0;

static u64 rnColorToGS(RNColor c)
{
    unsigned int a = ((unsigned int)c.a * 0x80u) / 255u;
    if (a > 0x80u)
        a = 0x80u;
    return GS_SETREG_RGBA(c.r, c.g, c.b, a);
}

static uint8_t rnOpacityToByte(float op)
{
    int v = (int)(op * 255.0f + 0.5f);
    if (v < 0)
        v = 0;
    if (v > 255)
        v = 255;
    return (uint8_t)v;
}

static Clay_Color rnColorToClay(RNColor c, uint8_t opacity)
{
    float op = (float)opacity / 255.0f;
    Clay_Color out = {(float)c.r, (float)c.g, (float)c.b, (float)c.a * op};
    return out;
}

static RNColor rnGStoColor(u64 gsCol)
{
    uint8_t r = (uint8_t)(gsCol & 0xFFu);
    uint8_t g = (uint8_t)((gsCol >> 8) & 0xFFu);
    uint8_t b = (uint8_t)((gsCol >> 16) & 0xFFu);
    uint8_t a = (uint8_t)((gsCol >> 24) & 0xFFu);
    uint8_t a255 = (a >= 0x80u) ? 255u : (uint8_t)(((unsigned int)a * 255u) / 128u);
    RNColor c = {r, g, b, a255};
    return c;
}

static u64 rnClayColorToGS(Clay_Color c)
{
    unsigned int r = (unsigned int)c.r;
    unsigned int g = (unsigned int)c.g;
    unsigned int b = (unsigned int)c.b;
    unsigned int a = ((unsigned int)c.a * 0x80u) / 255u;
    if (r > 255)
        r = 255;
    if (g > 255)
        g = 255;
    if (b > 255)
        b = 255;
    if (a > 0x80u)
        a = 0x80u;
    return GS_SETREG_RGBA(r, g, b, a);
}

static int rnResolveRadius(int w, int h, uint8_t radius, uint8_t isPct)
{
    if (radius == 0 || w <= 0 || h <= 0)
        return 0;
    int minDim = (w < h) ? w : h;
    int maxR = minDim / 2;
    if (isPct) {
        if (radius >= 50)
            return maxR;
        int r = (minDim * (int)radius) / 100;
        return (r > maxR) ? maxR : r;
    }
    return ((int)radius > maxR) ? maxR : (int)radius;
}

static void rnHandleError(Clay_ErrorData errorData)
{
    (void)errorData;
}

static int rnIsWideAspect(void)
{
    return (rmWideScale(4) == 3) ? 1 : 0;
}

// Logical square-pixel canvas for Clay:
// - 4:3 (Widescreen OFF): 640 x 480
// - 16:9 (Widescreen ON / 720p / 1080i): 854 x 480
static void rnGetLogicalExtents(int *w, int *h)
{
    int sw = 640;
    int sh = 480;
    rmGetScreenExtents(&sw, &sh);
    if (rnIsWideAspect())
        sw = (sw * 4 + 2) / 3; // 640 -> 854
    if (w)
        *w = sw;
    if (h)
        *h = sh;
}

// Maps a logical Clay X coordinate (0..640 or 0..854) into renderman's virtual 640-wide X space
static int rnLogicalToRmX(float lx)
{
    float rx = rnIsWideAspect() ? (lx * 0.75f) : lx;
    return (int)(rx + (rx >= 0.0f ? 0.5f : -0.5f));
}

// Maps a renderman virtual 640-wide width into logical Clay square-pixel width
static float rnRmToLogicalW(int rmW)
{
    return rnIsWideAspect() ? ((float)rmW * (4.0f / 3.0f)) : (float)rmW;
}

typedef struct
{
    uint32_t hash;
    int16_t len;
    int8_t fontId;
    int8_t wide;
    float width;
} RNTextMeasureCacheEntry;

static RNTextMeasureCacheEntry opluiTextCache[OPLUI_TEXT_CACHE_SLOTS];

static Clay_Dimensions rnMeasureText(Clay_StringSlice text, Clay_TextElementConfig *config, void *userData)
{
    (void)userData;
    int len = text.length;
    if (len < 0)
        len = 0;
    if (len >= OPLUI_TEXT_BUF_SIZE)
        len = OPLUI_TEXT_BUF_SIZE - 1;

    int fontId = (config && config->fontId < THM_MAX_FONTS && gTheme) ? gTheme->fonts[config->fontId] : FNT_DEFAULT;
    int height = (config && config->lineHeight > 0) ? config->lineHeight : OPLUI_DEFAULT_LINE_HEIGHT;
    int wide = rnIsWideAspect();

    // Fast FNV-1a lookup to avoid redundant fntCalcDimensions() calls at 60 FPS
    uint32_t h = 2166136261u;
    for (int i = 0; i < len; i++) {
        h ^= (uint8_t)text.chars[i];
        h *= 16777619u;
    }
    uint32_t slot = (h ^ (uint32_t)fontId) & (OPLUI_TEXT_CACHE_SLOTS - 1);
    RNTextMeasureCacheEntry *ce = &opluiTextCache[slot];
    if (ce->hash == h && ce->len == (int16_t)len && ce->fontId == (int8_t)fontId && ce->wide == (int8_t)wide) {
        Clay_Dimensions cached = {ce->width, (float)height};
        return cached;
    }

    char buf[OPLUI_TEXT_BUF_SIZE];
    memcpy(buf, text.chars, len);
    buf[len] = '\0';

    // fntCalcDimensions returns native screen pixels -> virtual 640 -> logical Clay square-pixel width
    float width = rnRmToLogicalW(rmUnScaleX(fntCalcDimensions(fontId, buf)));

    ce->hash = h;
    ce->len = (int16_t)len;
    ce->fontId = (int8_t)fontId;
    ce->wide = (int8_t)wide;
    ce->width = width;

    Clay_Dimensions dims = {width, (float)height};
    return dims;
}

static Clay_String rnPoolString(const char *str)
{
    if (!str)
        str = "";
    if (opluiStrPoolNext >= OPLUI_STR_POOL_SLOTS) {
        Clay_String s = {.isStaticallyAllocated = false, .length = (int32_t)strlen(str), .chars = str};
        return s;
    }

    char *dst = opluiStrPool[opluiStrPoolNext++];
    strncpy(dst, str, OPLUI_STR_POOL_LEN - 1);
    dst[OPLUI_STR_POOL_LEN - 1] = '\0';

    Clay_String s = {.isStaticallyAllocated = false, .length = (int32_t)strlen(dst), .chars = dst};
    return s;
}

static RNImageDrawCmd *rnAllocImgCmd(void)
{
    if (opluiImgCmdNext >= OPLUI_IMAGE_CMD_SLOTS)
        return NULL;
    RNImageDrawCmd *cmd = &opluiImgCmdPool[opluiImgCmdNext++];
    memset(cmd, 0, sizeof(*cmd));
    return cmd;
}

static const char *rnGetString(RNThemeData *td, uint32_t offset)
{
    if (!td || !td->strings || offset >= td->header.stringTableSize)
        return "";
    return td->strings + offset;
}

static void rnUpdateClock(void)
{
    if ((opluiClockFrame++ % 60) != 0)
        return;

    sceCdCLOCK clk;
    if (sceCdReadClock(&clk) != 0) {
        int hh = ((clk.hour >> 4) & 0x0F) * 10 + (clk.hour & 0x0F);
        int mm = ((clk.minute >> 4) & 0x0F) * 10 + (clk.minute & 0x0F);
        snprintf(opluiClockBuf, sizeof(opluiClockBuf), "%02d:%02d", hh % 24, mm % 60);
    }
}

// Draws a texture inside logical square-pixel box (lx,ly,lw,lh) honoring React Native resizeMode.
// Mapping logical X -> renderman 640-wide space automatically preserves 1:1 square pixels in both 4:3 and 16:9!
static void rnDrawImageInBox(const RNImageDrawCmd *img, float lx, float ly, float lw, float lh)
{
    if (!img || !img->tex || !img->tex->Mem || lw <= 0.0f || lh <= 0.0f)
        return;

    GSTEXTURE *tex = img->tex;

    // Isometric case overlay mode (e.g. PS2 DVD case around cover art)
    if (img->overlay && img->overlay->source.Mem) {
        image_texture_t *ov = img->overlay;
        int cx = rnLogicalToRmX(lx + lw * 0.5f);
        int cy = (int)(ly + lh * 0.5f + 0.5f);
        rmDrawOverlayPixmap(&ov->source, cx, cy, ALIGN_CENTER, DIM_UNDEF, DIM_UNDEF, SCALING_RATIO, gDefaultCol,
                            tex, ov->upperLeft_x, ov->upperLeft_y, ov->upperRight_x, ov->upperRight_y,
                            ov->lowerLeft_x, ov->lowerLeft_y, ov->lowerRight_x, ov->lowerRight_y);
        return;
    }

    float drawLX = lx;
    float drawLY = ly;
    float drawLW = lw;
    float drawLH = lh;

    if (img->resizeMode == RN_RESIZE_STRETCH) {
        // Fill logical box as-is
    } else if (img->resizeMode == RN_RESIZE_CENTER) {
        // Native square-pixel texture size centered in logical box
        drawLW = (float)tex->Width;
        drawLH = (float)tex->Height;
        drawLX = lx + (lw - drawLW) * 0.5f;
        drawLY = ly + (lh - drawLH) * 0.5f;
    } else {
        // RN_RESIZE_CONTAIN (or COVER): preserve real square-pixel texture aspect ratio
        float texW = (float)tex->Width;
        float texH = (float)tex->Height;
        if (texW > 0.0f && texH > 0.0f) {
            float scaleW = lw / texW;
            float scaleH = lh / texH;
            float sc = (img->resizeMode == RN_RESIZE_COVER) ? (scaleW > scaleH ? scaleW : scaleH) : (scaleW < scaleH ? scaleW : scaleH);
            drawLW = texW * sc;
            drawLH = texH * sc;
            drawLX = lx + (lw - drawLW) * 0.5f;
            drawLY = ly + (lh - drawLH) * 0.5f;
        }
    }

    int drawX = rnLogicalToRmX(drawLX);
    int drawW = rnLogicalToRmX(drawLX + drawLW) - drawX;
    int drawY = (int)(drawLY + 0.5f);
    int drawH = (int)(drawLH + 0.5f);
    if (drawW <= 0 || drawH <= 0)
        return;

    int r = rnResolveRadius(drawW, drawH, img->borderRadius, img->borderRadiusPct);
    if (r > 1)
        rmDrawRoundedPixmap(tex, drawX, drawY, drawW, drawH, r, SCALING_NONE, img->tint);
    else
        rmDrawPixmap(tex, drawX, drawY, ALIGN_NONE, drawW, drawH, SCALING_NONE, img->tint);

    if (img->borderLeft || img->borderRight || img->borderTop || img->borderBottom) {
        int bL = (img->borderLeft > 0) ? ((rnLogicalToRmX((float)img->borderLeft) > 0) ? rnLogicalToRmX((float)img->borderLeft) : 1) : 0;
        int bR = (img->borderRight > 0) ? ((rnLogicalToRmX((float)img->borderRight) > 0) ? rnLogicalToRmX((float)img->borderRight) : 1) : 0;
        int br = rnResolveRadius((int)(drawLW + 0.5f), drawH, img->borderRadiusRaw, img->borderRadiusPctRaw);
        if (br > 1)
            rmDrawRoundedBorderRect(drawX, drawY, drawW, drawH, bL, bR, img->borderTop, img->borderBottom, br, img->borderCol);
        else
            rmDrawBorderRect(drawX, drawY, drawW, drawH, bL, bR, img->borderTop, img->borderBottom, img->borderCol);
    }
}

void opluiInit(void)
{
    if (opluiContext)
        return;

    Clay_SetMaxElementCount(OPLUI_MAX_ELEMENTS);
    Clay_SetMaxMeasureTextCacheWordCount(OPLUI_MAX_TEXT_WORDS);

    uint32_t minMem = Clay_MinMemorySize();
    opluiArenaMem = memalign(16, minMem);
    if (!opluiArenaMem)
        return;

    int screenW = 640;
    int screenH = 480;
    rmGetScreenExtents(&screenW, &screenH);

    Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(minMem, opluiArenaMem);
    Clay_Dimensions dims = {(float)screenW, (float)screenH};
    Clay_ErrorHandler errHandler = {rnHandleError, NULL};

    opluiContext = Clay_Initialize(arena, dims, errHandler);
    Clay_SetMeasureTextFunction(rnMeasureText, NULL);
}

void opluiEnd(void)
{
    if (opluiArenaMem) {
        free(opluiArenaMem);
        opluiArenaMem = NULL;
    }
    opluiContext = NULL;
}

int opluiIsReady(void)
{
    return (opluiContext != NULL) ? 1 : 0;
}

int opluiGetNavMode(void)
{
    if (!gTheme || !gTheme->opluiTheme)
        return OPLUI_NAV_VERTICAL;
    RNThemeData *td = (RNThemeData *)gTheme->opluiTheme;
    return (int)td->header.navMode;
}

int opluiGetGridColumns(void)
{
    if (!gTheme || !gTheme->opluiTheme)
        return 4;
    RNThemeData *td = (RNThemeData *)gTheme->opluiTheme;
    return (td->header.gridColumns > 0) ? (int)td->header.gridColumns : 4;
}

int opluiIsTabsFocused(void)
{
    return opluiTabsFocused;
}

void opluiSetTabsFocused(int focused)
{
    opluiTabsFocused = focused ? 1 : 0;
}

int opluiHasFocusables(void)
{
    return (opluiFocusableCount > 0) ? 1 : 0;
}

int opluiGetFocusedNode(void)
{
    return (int)opluiFocusedNode;
}

static const RNFocusEntry *rnFindFocusableById(int32_t focusId);
static const RNFocusEntry *rnFindFocusableByNode(int16_t nodeIdx);
static void rnRememberGroupFocus(int screenType, int16_t groupId, int32_t focusId);
static int32_t rnResolveGroupEntry(const RNFocusEntry *cur, const RNFocusEntry *target);

void opluiSetFocusedNode(int16_t nodeIdx)
{
    const RNFocusEntry *cur = rnFindFocusableById(opluiFocusedNode);
    const RNFocusEntry *target = rnFindFocusableByNode(nodeIdx);
    int32_t newId = target ? rnResolveGroupEntry(cur, target) : (int32_t)nodeIdx;

    if (opluiFocusedNode != newId) {
        if (cur && cur->focusGroup >= 0)
            rnRememberGroupFocus(opluiFocusScreenType, cur->focusGroup, cur->focusId);
        opluiFocusedNode = newId;
        const RNFocusEntry *newEntry = rnFindFocusableById(newId);
        if (newEntry && newEntry->focusGroup >= 0)
            rnRememberGroupFocus(opluiFocusScreenType, newEntry->focusGroup, newEntry->focusId);
    }
}

static float rnCalcAnimRate(int durationMs)
{
    if (durationMs <= 0)
        return 1.0f;
    float frames = ((float)durationMs / 1000.0f) * 60.0f;
    if (frames < 1.0f)
        frames = 1.0f;
    return 1.0f - expf(-3.0f / frames);
}

static float rnGetStyleAnimRate(const RNStyle *s, float defaultRate)
{
    if (!s)
        return defaultRate;
    if (s->transitionMs == 0)
        return 1.0f;
    if (s->transitionMs > 0)
        return rnCalcAnimRate((int)s->transitionMs);
    return defaultRate;
}

static float rnStepVal(float *cur, float target, float rate, float eps)
{
    if (rate >= 0.999f) {
        *cur = target;
        return target;
    }
    float diff = target - *cur;
    if (fabsf(diff) < eps)
        *cur = target;
    else
        *cur += diff * rate;
    return *cur;
}

static RNAnimSlot *rnGetAnimSlot(uint32_t key)
{
    if (key == 0)
        return NULL;

    int freeIdx = -1;
    int oldestIdx = 0;
    uint32_t oldestFrame = 0xFFFFFFFFu;

    for (int i = 0; i < OPLUI_MAX_ANIM_SLOTS; i++) {
        if (opluiAnims[i].key == key)
            return &opluiAnims[i];
        if (opluiAnims[i].key == 0 && freeIdx < 0)
            freeIdx = i;
        if (opluiAnims[i].lastFrame < oldestFrame) {
            oldestFrame = opluiAnims[i].lastFrame;
            oldestIdx = i;
        }
    }

    int idx = (freeIdx >= 0) ? freeIdx : oldestIdx;
    memset(&opluiAnims[idx], 0, sizeof(opluiAnims[idx]));
    opluiAnims[idx].key = key;
    return &opluiAnims[idx];
}

static float rnStepRevealAnim(uint32_t key, float targetReveal, float rate)
{
    RNAnimSlot *slot = rnGetAnimSlot(key);
    if (!slot)
        return targetReveal;
    if (!slot->hasReveal) {
        slot->curReveal = targetReveal;
        slot->hasReveal = 1;
        return targetReveal;
    }
    if (slot->lastFrame != opluiAnimFrame)
        rnStepVal(&slot->curReveal, targetReveal, rate, 0.01f);
    return slot->curReveal;
}

static uint8_t rnStepOpacityAnim(uint32_t key, uint8_t rawOpacity, float rate)
{
    float targetOp = (float)rawOpacity;
    RNAnimSlot *slot = rnGetAnimSlot(key);
    if (!slot)
        return rawOpacity;
    if (!slot->hasOpacity) {
        slot->curOpacity = targetOp;
        slot->hasOpacity = 1;
    } else if (slot->lastFrame != opluiAnimFrame) {
        rnStepVal(&slot->curOpacity, targetOp, rate, 0.5f);
    }
    int v = (int)(slot->curOpacity + 0.5f);
    if (v < 0)
        v = 0;
    if (v > 255)
        v = 255;
    return (uint8_t)v;
}

static RNFlatListAnim *rnGetFlatListAnim(int16_t nodeIdx)
{
    for (int i = 0; i < opluiListAnimCount; i++) {
        if (opluiListAnims[i].nodeIdx == nodeIdx)
            return &opluiListAnims[i];
    }
    if (opluiListAnimCount < OPLUI_MAX_LIST_ANIMS) {
        RNFlatListAnim *la = &opluiListAnims[opluiListAnimCount++];
        memset(la, 0, sizeof(*la));
        la->nodeIdx = nodeIdx;
        return la;
    }
    return NULL;
}

static uint32_t rnMakeAnimKey(const RNRenderCtx *ctx, int16_t nodeIdx)
{
    uint32_t n = (uint32_t)(nodeIdx & 0x3FF);
    if (ctx->inFlatList && ctx->item) {
        uint32_t mHash = ((uint32_t)(uintptr_t)ctx->menu >> 4) & 0x3Fu;
        uint32_t itemId = (uint32_t)(ctx->item->item.id & 0x3FFFu);
        return 0x80000000u | (n << 20) | (mHash << 14) | itemId;
    }
    if (ctx->inDeviceList)
        return 0x40000000u | (n << 8) | (uint32_t)(ctx->deviceSlot & 0xFF);
    return 0x20000000u | n;
}

void opluiResetFocus(void)
{
    opluiFocusableCount = 0;
    opluiFocusedNode = -1;
    opluiFocusScreenType = -1;
    opluiFocusRootNode = -1;
    opluiGroupMemCount = 0;
    opluiTabsFocused = 0;
    memset(opluiAnims, 0, sizeof(opluiAnims));
    memset(opluiListAnims, 0, sizeof(opluiListAnims));
    opluiListAnimCount = 0;
}

static void rnRememberGroupFocus(int screenType, int16_t groupId, int32_t focusId)
{
    if (groupId < 0 || focusId < 0)
        return;
    for (int i = 0; i < opluiGroupMemCount; i++) {
        if (opluiGroupMem[i].screenType == (int16_t)screenType && opluiGroupMem[i].groupId == groupId) {
            opluiGroupMem[i].lastFocusId = focusId;
            return;
        }
    }
    if (opluiGroupMemCount < OPLUI_MAX_FOCUS_GROUPS) {
        opluiGroupMem[opluiGroupMemCount].screenType = (int16_t)screenType;
        opluiGroupMem[opluiGroupMemCount].groupId = groupId;
        opluiGroupMem[opluiGroupMemCount].lastFocusId = focusId;
        opluiGroupMemCount++;
    }
}

static int32_t rnLookupGroupFocus(int screenType, int16_t groupId)
{
    if (groupId < 0)
        return -1;
    for (int i = 0; i < opluiGroupMemCount; i++) {
        if (opluiGroupMem[i].screenType == (int16_t)screenType && opluiGroupMem[i].groupId == groupId)
            return opluiGroupMem[i].lastFocusId;
    }
    return -1;
}

static const RNFocusEntry *rnFindFocusableById(int32_t focusId)
{
    for (int i = 0; i < opluiFocusableCount; i++) {
        if (opluiFocusables[i].focusId == focusId)
            return &opluiFocusables[i];
    }
    return NULL;
}

static const RNFocusEntry *rnFindFocusableByNode(int16_t nodeIdx)
{
    for (int i = 0; i < opluiFocusableCount; i++) {
        if (opluiFocusables[i].focusId == (int32_t)nodeIdx || opluiFocusables[i].nodeIdx == nodeIdx)
            return &opluiFocusables[i];
    }
    // Fallback: allow nextFocus* or focusTargetNode to reference a focus-restore container directly
    for (int i = 0; i < opluiFocusableCount; i++) {
        if (opluiFocusables[i].focusGroup == nodeIdx)
            return &opluiFocusables[i];
    }
    return NULL;
}

static int32_t rnResolveGroupEntry(const RNFocusEntry *cur, const RNFocusEntry *target)
{
    if (!target)
        return -1;
    if (target->focusGroup < 0)
        return target->focusId;
    // Moving within the same focus group: keep direct spatial/explicit target
    if (cur && cur->focusGroup == target->focusGroup)
        return target->focusId;

    // Entering a focus-restore group from outside:
    // 1. Prefer the currently active child (e.g. selected device tab)
    for (int i = 0; i < opluiFocusableCount; i++) {
        if (opluiFocusables[i].focusGroup == target->focusGroup && opluiFocusables[i].isActive)
            return opluiFocusables[i].focusId;
    }

    // 2. Otherwise restore the last focused child remembered for this (screenType, group)
    int32_t remembered = rnLookupGroupFocus(opluiFocusScreenType, target->focusGroup);
    if (remembered >= 0) {
        const RNFocusEntry *remEntry = rnFindFocusableById(remembered);
        if (remEntry && remEntry->focusGroup == target->focusGroup)
            return remEntry->focusId;
    }

    return target->focusId;
}

static void rnRegisterFocusableEx(int32_t focusId, int16_t nodeIdx, Clay_ElementId clayId, const RNNode *n, uint8_t extraFlags, uint8_t actionOverride, menu_list_t *boundMenu, int16_t focusGroup, uint8_t isActive)
{
    if (!n || opluiFocusableCount >= OPLUI_MAX_FOCUSABLES)
        return;
    if (rnFindFocusableById(focusId) != NULL)
        return;

    RNFocusEntry *e = &opluiFocusables[opluiFocusableCount++];
    memset(e, 0, sizeof(*e));
    e->focusId = focusId;
    e->nodeIdx = nodeIdx;
    e->focusTargetNode = n->focusTargetNode;
    e->clayId = clayId;
    e->type = n->type;
    e->focusFlags = n->focusFlags | extraFlags;
    e->action = (actionOverride != RN_ACTION_NONE) ? actionOverride : n->action;
    e->horizontal = n->horizontal;
    e->dataSource = n->dataSource;
    e->numColumns = (n->numColumns > 1) ? n->numColumns : 1;
    e->nextFocus[OPLUI_DIR_UP] = n->nextFocusUp;
    e->nextFocus[OPLUI_DIR_DOWN] = n->nextFocusDown;
    e->nextFocus[OPLUI_DIR_LEFT] = n->nextFocusLeft;
    e->nextFocus[OPLUI_DIR_RIGHT] = n->nextFocusRight;
    e->focusGroup = focusGroup;
    e->isActive = isActive;
    e->boundMenu = boundMenu;
}

static void rnRegisterFocusable(int16_t nodeIdx, Clay_ElementId clayId, const RNNode *n, int16_t focusGroup)
{
    uint8_t act = n->action;
    int16_t focusTgt = n->focusTargetNode;
    // For FlatList, if the list itself has no explicit action, inherit the declared action/focusTarget from its first child item template
    if (n->type == RN_FLATLIST && act == RN_ACTION_NONE && gTheme && gTheme->opluiTheme) {
        const RNThemeData *td = (const RNThemeData *)gTheme->opluiTheme;
        if (n->firstChild >= 0 && n->firstChild < (int16_t)td->header.nodeCount) {
            const RNNode *ch = &td->nodes[n->firstChild];
            if (ch->action != RN_ACTION_NONE) {
                act = ch->action;
                if (focusTgt < 0)
                    focusTgt = ch->focusTargetNode;
            }
        }
    }
    rnRegisterFocusableEx((int32_t)nodeIdx, nodeIdx, clayId, n, 0, act, NULL, focusGroup, 0);
    if (opluiFocusableCount > 0 && opluiFocusables[opluiFocusableCount - 1].focusId == (int32_t)nodeIdx)
        opluiFocusables[opluiFocusableCount - 1].focusTargetNode = focusTgt;
}

static void rnFinalizeFocusBounds(void)
{
    int focusedValid = 0;
    int32_t initialId = -1;
    int32_t firstFlatList = -1;

    for (int i = 0; i < opluiFocusableCount; i++) {
        RNFocusEntry *e = &opluiFocusables[i];
        Clay_ElementData data = Clay_GetElementData(e->clayId);
        if (data.found) {
            e->x = data.boundingBox.x;
            e->y = data.boundingBox.y;
            e->w = data.boundingBox.width;
            e->h = data.boundingBox.height;
            if (e->type == RN_FLATLIST) {
                RNFlatListAnim *la = rnGetFlatListAnim(e->nodeIdx);
                if (la && e->w > 0.0f)
                    la->lastListW = e->w;
                if (la && e->h > 0.0f)
                    la->lastListH = e->h;
            }
        }
        if (e->focusId == opluiFocusedNode)
            focusedValid = 1;
        if (initialId < 0 && (e->focusFlags & RN_FLAG_INITIAL_FOCUS))
            initialId = e->focusId;
        if (firstFlatList < 0 && e->type == RN_FLATLIST)
            firstFlatList = e->focusId;
    }

    if (!focusedValid) {
        if (initialId >= 0)
            opluiFocusedNode = initialId;
        else if (firstFlatList >= 0)
            opluiFocusedNode = firstFlatList;
        else if (opluiFocusableCount > 0)
            opluiFocusedNode = opluiFocusables[0].focusId;
        else
            opluiFocusedNode = -1;
    }

    if (opluiFocusedNode >= 0) {
        const RNFocusEntry *cur = rnFindFocusableById(opluiFocusedNode);
        if (cur && cur->focusGroup >= 0)
            rnRememberGroupFocus(opluiFocusScreenType, cur->focusGroup, cur->focusId);
    }
}

int opluiGetFocusedInfo(uint8_t *outType, uint8_t *outFlags, uint8_t *outAction, uint8_t *outHorizontal, int16_t *outCols, uint8_t *outDataSource)
{
    const RNFocusEntry *cur = rnFindFocusableById(opluiFocusedNode);
    if (!cur)
        return 0;
    if (outType)
        *outType = cur->type;
    if (outFlags)
        *outFlags = cur->focusFlags;
    if (outAction)
        *outAction = cur->action;
    if (outHorizontal)
        *outHorizontal = cur->horizontal;
    if (outCols)
        *outCols = cur->numColumns;
    if (outDataSource)
        *outDataSource = cur->dataSource;
    return 1;
}

menu_list_t *opluiGetFocusedDeviceMenu(void)
{
    const RNFocusEntry *cur = rnFindFocusableById(opluiFocusedNode);
    return cur ? cur->boundMenu : NULL;
}

int16_t opluiGetFocusedTargetNode(void)
{
    const RNFocusEntry *cur = rnFindFocusableById(opluiFocusedNode);
    return cur ? cur->focusTargetNode : -1;
}

int opluiMoveFocus(int dir)
{
    if (dir < 0 || dir > 3 || opluiFocusableCount <= 1)
        return 0;

    const RNFocusEntry *cur = rnFindFocusableById(opluiFocusedNode);
    if (!cur)
        return 0;

    // 1. Explicit nextFocus override (RN_FOCUS_LOCK or self-reference locks movement in this direction)
    int16_t explicitTarget = cur->nextFocus[dir];
    if (explicitTarget == RN_FOCUS_LOCK || explicitTarget == cur->nodeIdx)
        return 0;
    if (explicitTarget >= 0) {
        const RNFocusEntry *target = rnFindFocusableByNode(explicitTarget);
        if (target) {
            int32_t resolvedId = rnResolveGroupEntry(cur, target);
            if (resolvedId >= 0 && resolvedId != cur->focusId) {
                if (cur->focusGroup >= 0)
                    rnRememberGroupFocus(opluiFocusScreenType, cur->focusGroup, cur->focusId);
                opluiFocusedNode = resolvedId;
                const RNFocusEntry *newEntry = rnFindFocusableById(resolvedId);
                if (newEntry && newEntry->focusGroup >= 0)
                    rnRememberGroupFocus(opluiFocusScreenType, newEntry->focusGroup, newEntry->focusId);
                return 1;
            }
            return 0;
        }
    }

    // 2. Automatic spatial navigation using Clay bounding boxes (span-aware so wide lists are never skipped)
    float curL = cur->x;
    float curR = cur->x + cur->w;
    float curT = cur->y;
    float curB = cur->y + cur->h;
    float curCx = cur->x + cur->w * 0.5f;
    float curCy = cur->y + cur->h * 0.5f;
    int32_t bestFocusId = -1;
    float bestScore = 1e30f;

    for (int i = 0; i < opluiFocusableCount; i++) {
        const RNFocusEntry *cand = &opluiFocusables[i];
        if (cand->focusId == cur->focusId || cand->w <= 0.0f || cand->h <= 0.0f)
            continue;

        float candL = cand->x;
        float candR = cand->x + cand->w;
        float candT = cand->y;
        float candB = cand->y + cand->h;
        float candCx = cand->x + cand->w * 0.5f;
        float candCy = cand->y + cand->h * 0.5f;

        float primary = 0.0f;
        float perp = 0.0f;
        if (dir == OPLUI_DIR_UP) {
            if (candCy >= curCy - 1.0f)
                continue;
            primary = (curT >= candB) ? (curT - candB) : (curCy - candCy);
            if (curCx < candL)
                perp = candL - curCx;
            else if (curCx > candR)
                perp = curCx - candR;
            else
                perp = 0.0f;
        } else if (dir == OPLUI_DIR_DOWN) {
            if (candCy <= curCy + 1.0f)
                continue;
            primary = (candT >= curB) ? (candT - curB) : (candCy - curCy);
            if (curCx < candL)
                perp = candL - curCx;
            else if (curCx > candR)
                perp = curCx - candR;
            else
                perp = 0.0f;
        } else if (dir == OPLUI_DIR_LEFT) {
            if (candCx >= curCx - 1.0f || candB <= curT || candT >= curB)
                continue;
            primary = (curL >= candR) ? (curL - candR) : (curCx - candCx);
            if (curCy < candT)
                perp = candT - curCy;
            else if (curCy > candB)
                perp = curCy - candB;
            else
                perp = 0.0f;
        } else { // OPLUI_DIR_RIGHT
            if (candCx <= curCx + 1.0f || candB <= curT || candT >= curB)
                continue;
            primary = (candL >= curR) ? (candL - curR) : (candCx - curCx);
            if (curCy < candT)
                perp = candT - curCy;
            else if (curCy > candB)
                perp = curCy - candB;
            else
                perp = 0.0f;
        }

        float score = primary + 4.0f * perp;
        if (score < bestScore) {
            bestScore = score;
            bestFocusId = cand->focusId;
        }
    }

    if (bestFocusId >= 0) {
        const RNFocusEntry *bestEntry = rnFindFocusableById(bestFocusId);
        int32_t resolvedId = bestEntry ? rnResolveGroupEntry(cur, bestEntry) : bestFocusId;
        if (resolvedId >= 0 && resolvedId != cur->focusId) {
            if (cur->focusGroup >= 0)
                rnRememberGroupFocus(opluiFocusScreenType, cur->focusGroup, cur->focusId);
            opluiFocusedNode = resolvedId;
            const RNFocusEntry *newEntry = rnFindFocusableById(resolvedId);
            if (newEntry && newEntry->focusGroup >= 0)
                rnRememberGroupFocus(opluiFocusScreenType, newEntry->focusGroup, newEntry->focusId);
            return 1;
        }
    }
    return 0;
}

uint8_t opluiGetShortcutAction(int screenType, int shortcutIdx)
{
    if (!gTheme || !gTheme->opluiTheme || shortcutIdx < 0 || shortcutIdx >= RN_SHORTCUT_COUNT)
        return RN_ACTION_NONE;
    const RNThemeData *td = (const RNThemeData *)gTheme->opluiTheme;
    if (screenType >= 0 && screenType < 4) {
        uint8_t scrAct = td->header.screenShortcuts[screenType][shortcutIdx];
        if (scrAct != RN_SHORTCUT_INHERIT)
            return scrAct;
    }
    return td->header.shortcuts[shortcutIdx];
}

static menu_list_t *rnFindDeviceMenuStrict(menu_list_t *selectedMenu, uint8_t dataSource)
{
    if (!selectedMenu)
        return NULL;
    if (dataSource == RN_DATA_CURRENT_MENU)
        return selectedMenu;

    menu_list_t *head = selectedMenu;
    while (head->prev)
        head = head->prev;

    for (menu_list_t *m = head; m; m = m->next) {
        if (!m->item || !m->item->userdata)
            continue;
        item_list_t *list = (item_list_t *)m->item->userdata;
        if (dataSource == RN_DATA_BDM && list->mode >= BDM_MODE && list->mode <= BDM_MODE4)
            return m;
        if (dataSource == RN_DATA_ETH && list->mode == ETH_MODE)
            return m;
        if (dataSource == RN_DATA_HDD && list->mode == HDD_MODE)
            return m;
        if (dataSource == RN_DATA_APPS && list->mode == APP_MODE)
            return m;
    }
    return NULL;
}

menu_list_t *opluiResolveFlatListMenu(menu_list_t *selectedMenu, uint8_t dataSource)
{
    menu_list_t *found = rnFindDeviceMenuStrict(selectedMenu, dataSource);
    return found ? found : selectedMenu;
}

void opluiFreeTheme(void *opluiTheme)
{
    opluiResetFocus();
    RNThemeData *td = (RNThemeData *)opluiTheme;
    if (!td)
        return;

    for (int i = 0; i < RN_IMG_COUNT; i++) {
        if (td->artCaches[i]) {
            cacheDestroyCache(td->artCaches[i]);
            td->artCaches[i] = NULL;
        }
    }

    if (td->images) {
        for (uint16_t i = 0; i < td->header.imageCount; i++) {
            if (td->images[i].Mem) {
                rmUnloadTexture(&td->images[i]);
                texFree(&td->images[i]);
            }
        }
        free(td->images);
    }

    if (td->styles)
        free(td->styles);
    if (td->nodes)
        free(td->nodes);
    if (td->strings)
        free(td->strings);

    free(td);
}

static const char *rnArtSuffix(uint8_t imgSource)
{
    switch (imgSource) {
        case RN_IMG_ART_BG:
            return "BG";
        case RN_IMG_ART_DISC:
            return "ICO";
        case RN_IMG_ART_LOGO:
            return "LGO";
        case RN_IMG_ART_SCR:
            return "SCR";
        case RN_IMG_ART_SCR2:
            return "SCR2";
        case RN_IMG_ART_COVER:
        default:
            return "COV";
    }
}

// Computes the maximum physical render dimensions (in 640x480 renderman space) that an RN_IMAGE node can occupy
// across all of its applicable visual states (normal, focus, selected, disabled, unrecognized).
static void rnAccumulateImageTargetSize(const RNThemeData *td, const RNNode *n, int *outMaxW, int *outMaxH)
{
    if (!td || !td->styles || !n)
        return;

    const int16_t styleIds[5] = {
        n->styleIdx, n->focusStyleIdx, n->selectedStyleIdx, n->disabledStyleIdx, n->unrecognizedStyleIdx};

    for (int k = 0; k < 5; k++) {
        int16_t sidx = styleIds[k];
        if (sidx < 0 || sidx >= (int16_t)td->header.styleCount)
            continue;
        const RNStyle *st = &td->styles[sidx];
        if (st->display == RN_DISPLAY_NONE)
            continue;

        float sc = (st->scale > 0.01f) ? st->scale : 1.0f;
        int w = 0;
        int h = 0;

        if (st->widthUnit == RN_UNIT_PX && st->width > 0.0f)
            w = (int)ceilf(st->width * sc);
        else if (st->widthUnit == RN_UNIT_PERCENT && st->width > 0.0f)
            w = (int)ceilf((st->width / 100.0f) * 640.0f * sc);
        else
            w = 640; // Auto / flex: keep full framebuffer width cap

        if (st->heightUnit == RN_UNIT_PX && st->height > 0.0f)
            h = (int)ceilf(st->height * sc);
        else if (st->heightUnit == RN_UNIT_PERCENT && st->height > 0.0f)
            h = (int)ceilf((st->height / 100.0f) * 480.0f * sc);
        else
            h = 480; // Auto / flex: keep full framebuffer height cap

        if (w > 640)
            w = 640;
        if (h > 480)
            h = 480;
        // Round up to even pixel count for clean GS alignment
        if (w > 0)
            w = (w + 1) & ~1;
        if (h > 0)
            h = (h + 1) & ~1;

        if (w > *outMaxW)
            *outMaxW = w;
        if (h > *outMaxH)
            *outMaxH = h;
    }
}

int opluiLoadTheme(const char *themePath, theme_t *theme)
{
    if (!themePath || !theme)
        return 0;

    char filePath[256];
    snprintf(filePath, sizeof(filePath), "%stheme.oplui", themePath);

    FILE *fp = fopen(filePath, "rb");
    if (!fp)
        return 0;

    RNThemeData *td = (RNThemeData *)calloc(1, sizeof(RNThemeData));
    if (!td) {
        fclose(fp);
        return 0;
    }

    if (fread(&td->header, sizeof(RNThemeHeader), 1, fp) != 1 ||
        td->header.magic != OPLUI_MAGIC ||
        td->header.version != OPLUI_VERSION ||
        td->header.nodeCount == 0 ||
        td->header.nodeCount > 1024 ||
        td->header.styleCount > 1024 ||
        td->header.imageCount > 128 ||
        td->header.stringTableSize > (256u * 1024u)) {
        fclose(fp);
        free(td);
        return 0;
    }

    if (td->header.styleCount > 0) {
        td->styles = (RNStyle *)calloc(td->header.styleCount, sizeof(RNStyle));
        if (!td->styles || fread(td->styles, sizeof(RNStyle), td->header.styleCount, fp) != td->header.styleCount) {
            fclose(fp);
            opluiFreeTheme(td);
            return 0;
        }
    }

    td->nodes = (RNNode *)calloc(td->header.nodeCount, sizeof(RNNode));
    if (!td->nodes || fread(td->nodes, sizeof(RNNode), td->header.nodeCount, fp) != td->header.nodeCount) {
        fclose(fp);
        opluiFreeTheme(td);
        return 0;
    }

    RNImageEntry *imgEntries = NULL;
    if (td->header.imageCount > 0) {
        imgEntries = (RNImageEntry *)calloc(td->header.imageCount, sizeof(RNImageEntry));
        td->images = (GSTEXTURE *)calloc(td->header.imageCount, sizeof(GSTEXTURE));
        if (!imgEntries || !td->images ||
            fread(imgEntries, sizeof(RNImageEntry), td->header.imageCount, fp) != td->header.imageCount) {
            if (imgEntries)
                free(imgEntries);
            fclose(fp);
            opluiFreeTheme(td);
            return 0;
        }
    }

    if (td->header.stringTableSize > 0) {
        td->strings = (char *)malloc(td->header.stringTableSize + 1);
        if (!td->strings || fread(td->strings, 1, td->header.stringTableSize, fp) != td->header.stringTableSize) {
            if (imgEntries)
                free(imgEntries);
            fclose(fp);
            opluiFreeTheme(td);
            return 0;
        }
        td->strings[td->header.stringTableSize] = '\0';
    }

    fclose(fp);

    // Scan all RN_IMAGE nodes first so we know the exact maximum display size on screen for every
    // game artwork source and every theme image before loading / caching them into RAM & VRAM.
    uint8_t usedArt[RN_IMG_COUNT];
    uint8_t artRadius[RN_IMG_COUNT];
    int artMaxW[RN_IMG_COUNT];
    int artMaxH[RN_IMG_COUNT];
    int thmImgMaxW[128];
    int thmImgMaxH[128];
    memset(usedArt, 0, sizeof(usedArt));
    memset(artRadius, 0, sizeof(artRadius));
    memset(artMaxW, 0, sizeof(artMaxW));
    memset(artMaxH, 0, sizeof(artMaxH));
    memset(thmImgMaxW, 0, sizeof(thmImgMaxW));
    memset(thmImgMaxH, 0, sizeof(thmImgMaxH));

    for (uint16_t i = 0; i < td->header.nodeCount; i++) {
        const RNNode *n = &td->nodes[i];
        if (n->type != RN_IMAGE)
            continue;

        uint8_t s = n->imageSource;
        if (s >= RN_IMG_ART_COVER && s <= RN_IMG_ART_SCR2) {
            usedArt[s] = 1;
            rnAccumulateImageTargetSize(td, n, &artMaxW[s], &artMaxH[s]);
            int16_t sidx = n->styleIdx;
            if (td->styles && sidx >= 0 && sidx < (int16_t)td->header.styleCount) {
                uint8_t r = td->styles[sidx].borderRadius;
                if (!td->styles[sidx].borderRadiusPct && r > artRadius[s])
                    artRadius[s] = r;
            }
        } else if (s == RN_IMG_THEME && n->imageIdx >= 0 && n->imageIdx < (int16_t)td->header.imageCount) {
            rnAccumulateImageTargetSize(td, n, &thmImgMaxW[n->imageIdx], &thmImgMaxH[n->imageIdx]);
        }
    }

    // Load theme images and dynamically downscale oversized files to their max displayed size in RAM
    for (uint16_t i = 0; i < td->header.imageCount; i++) {
        const char *relName = rnGetString(td, imgEntries[i].pathOffset);
        if (relName[0] != '\0') {
            char imgPath[256];
            snprintf(imgPath, sizeof(imgPath), "%s%s", themePath, relName);
            if (texDiscoverLoad(&td->images[i], imgPath, -1) >= 0) {
                if (thmImgMaxW[i] > 0 && thmImgMaxH[i] > 0) {
                    // Request 16-bit only for large theme images (> 320x240); cacheOptimizeTexture
                    // automatically keeps 32-bit if any pixel has transparency (e.g. character cutouts).
                    int use16Bit = ((long)thmImgMaxW[i] * (long)thmImgMaxH[i] > (320L * 240L)) ? 1 : 0;
                    cacheOptimizeTexture(&td->images[i], thmImgMaxW[i], thmImgMaxH[i], use16Bit, 0);
                }
            } else {
                int internalId = texLookupInternalTexId(relName);
                if (internalId >= 0)
                    texLoadInternal(&td->images[i], internalId);
            }
        }
    }

    // Optional safe dialog background image (capped to 640x480 16-bit to protect GS VRAM)
    if (td->header.dialogBgImageIdx >= 0 && td->header.dialogBgImageIdx < (int16_t)td->header.imageCount) {
        const char *bgRel = rnGetString(td, imgEntries[td->header.dialogBgImageIdx].pathOffset);
        if (bgRel[0] != '\0') {
            char bgPath[256];
            snprintf(bgPath, sizeof(bgPath), "%s%s", themePath, bgRel);
            if (texDiscoverLoad(&theme->dialogStyle.bgTexture, bgPath, -1) >= 0) {
                cacheOptimizeTexture(&theme->dialogStyle.bgTexture, 640, 480, 1, 0);
                theme->dialogStyle.hasCustomBg = 1;
            }
        }
    }

    if (imgEntries)
        free(imgEntries);

    // Allocate dynamically-sized artwork caches only for art sources used by this theme
    for (uint8_t s = RN_IMG_ART_COVER; s <= RN_IMG_ART_SCR2; s++) {
        if (usedArt[s]) {
            int cacheSize = 2;
            int maxW = artMaxW[s];
            int maxH = artMaxH[s];
            int bakeRadius = 0;

            if (s == RN_IMG_ART_COVER) {
                cacheSize = 8;
                bakeRadius = artRadius[s];
            } else if (s == RN_IMG_ART_BG) {
                cacheSize = 2;
            } else if (s == RN_IMG_ART_SCR || s == RN_IMG_ART_SCR2) {
                cacheSize = 2;
                bakeRadius = artRadius[s];
            } else {
                // DISC / LOGO
                cacheSize = 4;
            }

            if (maxW <= 0)
                maxW = 640;
            if (maxH <= 0)
                maxH = 480;

            // Unified rule for all artwork: request 16-bit only for large images (> 320x240);
            // cacheOptimizeTexture automatically keeps 32-bit if any pixel has transparency.
            int use16Bit = ((long)maxW * (long)maxH > (320L * 240L)) ? 1 : 0;

            // Pass "ART", 1 (prefix relative) just like themes.c so itemGetImage never receives NULL prefix
            image_cache_t *c = cacheInitCache(theme->gameCacheCount, "ART", 1, rnArtSuffix(s), cacheSize);
            if (c) {
                c->maxWidth = maxW;
                c->maxHeight = maxH;
                c->use16Bit = use16Bit;
                c->cornerRadius = bakeRadius;
                td->artCaches[s] = c;
                theme->gameCacheCount++;
            }
        }
    }

    // Apply safe dialog styling (colors, font, background only; positions & texts remain fixed)
    if (td->header.dialogFlags & 0x01)
        theme->textColor = rnColorToGS(td->header.dialogTextColor);
    if (td->header.dialogFlags & 0x02)
        theme->uiTextColor = rnColorToGS(td->header.dialogUiTextColor);
    if (td->header.dialogFlags & 0x04)
        theme->selTextColor = rnColorToGS(td->header.dialogSelTextColor);
    if (td->header.dialogFlags & 0x08)
        theme->dialogStyle.borderColor = rnColorToGS(td->header.dialogBorderColor);
    if (td->header.dialogFlags & 0x10) {
        theme->dialogStyle.hasBgOverlay = 1;
        theme->dialogStyle.bgOverlayColor = rnColorToGS(td->header.dialogBgOverlay);
    }
    if (td->header.dialogFontSlot < THM_MAX_FONTS)
        theme->dialogStyle.fontSlot = td->header.dialogFontSlot;

    theme->opluiTheme = td;
    return 1;
}

static int16_t rnGetScreenRoot(RNThemeData *td, int screenType)
{
    if (!td)
        return -1;
    switch (screenType) {
        case OPLUI_SCREEN_MAIN:
            return td->header.mainRoot;
        case OPLUI_SCREEN_INFO:
            return td->header.infoRoot;
        case OPLUI_SCREEN_APPS_MAIN:
            return td->header.appsMainRoot >= 0 ? td->header.appsMainRoot : td->header.mainRoot;
        case OPLUI_SCREEN_APPS_INFO:
            return td->header.appsInfoRoot >= 0 ? td->header.appsInfoRoot : td->header.infoRoot;
        default:
            return -1;
    }
}

int opluiHasScreen(int screenType)
{
    if (!opluiContext || !gTheme || !gTheme->opluiTheme)
        return 0;
    RNThemeData *td = (RNThemeData *)gTheme->opluiTheme;
    int16_t root = rnGetScreenRoot(td, screenType);
    return (root >= 0 && root < (int16_t)td->header.nodeCount) ? 1 : 0;
}

static mutable_image_t *rnFindDefaultArtInList(theme_element_t *elem, const char *suffix)
{
    while (elem) {
        // ELEM_TYPE_GAME_IMAGE (3) or ELEM_TYPE_BACKGROUND (5)
        if ((elem->type == 3 || elem->type == 5) && elem->extended) {
            mutable_image_t *img = (mutable_image_t *)elem->extended;
            if (img->cache && img->cache->suffix && strcmp(img->cache->suffix, suffix) == 0)
                return img;
        }
        elem = elem->next;
    }
    return NULL;
}

static mutable_image_t *rnFindDefaultArtElement(menu_list_t *menu, const char *suffix)
{
    if (!gTheme || !menu || !menu->item || !suffix)
        return NULL;
    item_list_t *list = (item_list_t *)menu->item->userdata;
    int isApp = (list && list->mode == APP_MODE);
    mutable_image_t *found = rnFindDefaultArtInList(isApp ? gTheme->appsMainElems.first : gTheme->mainElems.first, suffix);
    if (found)
        return found;
    return rnFindDefaultArtInList(isApp ? gTheme->appsInfoElems.first : gTheme->infoElems.first, suffix);
}

static GSTEXTURE *rnResolveImageTexture(RNRenderCtx *ctx, uint8_t imgSource, int16_t imageIdx)
{
    if (!ctx || !ctx->menu || !ctx->menu->item)
        return NULL;

    if (imgSource == RN_IMG_THEME) {
        if (ctx->theme && imageIdx >= 0 && imageIdx < (int16_t)ctx->theme->header.imageCount)
            return &ctx->theme->images[imageIdx];
        return NULL;
    }

    if (imgSource == RN_IMG_DEVICE_ICON) {
        int id = ctx->menu->item->icon_id;
        return (id >= 0) ? thmGetTexture((unsigned int)id) : NULL;
    }

    if (imgSource == RN_IMG_LOADING_ICON) {
        if (!ioHasPendingRequests() || !gTheme || gTheme->loadingIconCount <= 0)
            return NULL;
        int frame = (guiFrameId >> 2) % gTheme->loadingIconCount;
        return thmGetTexture((unsigned int)(LOAD0_ICON + frame));
    }

    // Game artwork (COV, BG, ICO, LGO, SCR, SCR2)
    submenu_list_t *target = ctx->item ? ctx->item : ctx->menu->item->current;
    item_list_t *list = (item_list_t *)ctx->menu->item->userdata;

    if (target && gEnableArt && ctx->theme && imgSource < RN_IMG_COUNT && ctx->theme->artCaches[imgSource] && list && list->itemGetStartup) {
        image_cache_t *c = ctx->theme->artCaches[imgSource];
        if (target->item.cache_id && target->item.cache_uid) {
            char *startup = list->itemGetStartup(list, target->item.id);
            GSTEXTURE *tex = cacheGetTexture(c, list, &target->item.cache_id[c->userId], &target->item.cache_uid[c->userId], startup);
            if (tex && tex->Mem)
                return tex;
        }
    }

    // Fallback to OPL's default theme element cache (matched by suffix: COV, ICO, BG, SCR)
    const char *suffix = rnArtSuffix(imgSource);
    int fallbackId = -1;
    if (imgSource == RN_IMG_ART_COVER)
        fallbackId = COVER_DEFAULT;
    else if (imgSource == RN_IMG_ART_DISC)
        fallbackId = DISC_DEFAULT;
    else if (imgSource == RN_IMG_ART_BG)
        fallbackId = MAIN_BG;
    else if (imgSource == RN_IMG_ART_SCR || imgSource == RN_IMG_ART_SCR2)
        fallbackId = SCREEN_DEFAULT;

    if (target && gEnableArt && gTheme && list && list->itemGetStartup) {
        mutable_image_t *img = rnFindDefaultArtElement(ctx->menu, suffix);
        if (img) {
            if (img->cache && target->item.cache_id && target->item.cache_uid) {
                char *startup = list->itemGetStartup(list, target->item.id);
                GSTEXTURE *tex = cacheGetTexture(img->cache, list, &target->item.cache_id[img->cache->userId], &target->item.cache_uid[img->cache->userId], startup);
                if (tex && tex->Mem)
                    return tex;
            }
            if (img->defaultTexture && img->defaultTexture->source.Mem)
                return &img->defaultTexture->source;
        }
    }

    if (ctx->theme && imageIdx >= 0 && imageIdx < (int16_t)ctx->theme->header.imageCount && ctx->theme->images[imageIdx].Mem)
        return &ctx->theme->images[imageIdx];

    return (fallbackId >= 0) ? thmGetTexture((unsigned int)fallbackId) : NULL;
}

static Clay_String rnResolveText(RNRenderCtx *ctx, uint8_t textSource, uint32_t textOffset)
{
    char tmp[64];
    menu_item_t *menuItem = ctx->menu->item;
    item_list_t *support = (item_list_t *)menuItem->userdata;
    submenu_list_t *curItem = ctx->item ? ctx->item : menuItem->current;
    submenu_list_t *selItem = menuItem->current;

    switch (textSource) {
        case RN_TEXT_STATIC:
            return rnPoolString(rnGetString(ctx->theme, textOffset));
        case RN_TEXT_GAME_TITLE:
            return rnPoolString(curItem ? submenuItemGetText(&curItem->item) : _l(_STR_NO_ITEMS));
        case RN_TEXT_GAME_ID:
            if (curItem && support && support->itemGetStartup)
                return rnPoolString(support->itemGetStartup(support, curItem->item.id));
            return rnPoolString("");
        case RN_TEXT_SELECTED_TITLE:
            return rnPoolString(selItem ? submenuItemGetText(&selItem->item) : _l(_STR_NO_ITEMS));
        case RN_TEXT_SELECTED_ID:
            if (selItem && support && support->itemGetStartup)
                return rnPoolString(support->itemGetStartup(support, selItem->item.id));
            return rnPoolString("");
        case RN_TEXT_DEVICE_NAME:
            return rnPoolString(menuItemGetText(menuItem));
        case RN_TEXT_DEVICE_COUNT: {
            int count = (support && support->itemGetCount) ? support->itemGetCount(support) : 0;
            snprintf(tmp, sizeof(tmp), "%d", count);
            return rnPoolString(tmp);
        }
        case RN_TEXT_CLOCK:
            rnUpdateClock();
            return rnPoolString(opluiClockBuf);
        case RN_TEXT_GAME_ATTR: {
            const char *key = rnGetString(ctx->theme, textOffset);
            const char *val = NULL;
            if (ctx->itemConfig && key[0] != '\0' && configGetStr(ctx->itemConfig, key, &val) && val)
                return rnPoolString(val);
            return rnPoolString("");
        }
        default:
            return rnPoolString("");
    }
}

static Clay_SizingAxis rnSizingFromStyle(uint8_t unit, float val, float flex, float scale)
{
    if (flex > 0.0f && unit == RN_UNIT_AUTO)
        return CLAY_SIZING_GROW(0);
    if (unit == RN_UNIT_PX)
        return CLAY_SIZING_FIXED(val * scale);
    if (unit == RN_UNIT_PERCENT)
        return CLAY_SIZING_PERCENT(val / 100.0f);
    return CLAY_SIZING_FIT(0);
}

static float rnApplyStyleToDecl(Clay_ElementDeclaration *decl, const RNStyle *s, uint32_t animKey, float defaultAnimRate, float parentOpacity)
{
    memset(decl, 0, sizeof(*decl));
    if (!s)
        return parentOpacity;

    float rate = rnGetStyleAnimRate(s, defaultAnimRate);
    float targetSc = (s->scale > 0.0f) ? s->scale : 1.0f;
    float sc = targetSc;
    float wVal = s->width;
    float hVal = s->height;
    uint8_t selfOp = s->opacity;

    RNAnimSlot *slot = rnGetAnimSlot(animKey);
    if (slot) {
        int canStep = (slot->lastFrame != opluiAnimFrame);
        if (!slot->hasScale) {
            slot->curScale = targetSc;
            slot->hasScale = 1;
        } else if (canStep) {
            rnStepVal(&slot->curScale, targetSc, rate, 0.002f);
        }
        sc = slot->curScale;

        if (s->widthUnit == RN_UNIT_PX) {
            if (!slot->hasW) {
                slot->curW = s->width;
                slot->hasW = 1;
            } else if (canStep) {
                rnStepVal(&slot->curW, s->width, rate, 0.25f);
            }
            wVal = slot->curW;
        } else {
            slot->hasW = 0;
        }

        if (s->heightUnit == RN_UNIT_PX) {
            if (!slot->hasH) {
                slot->curH = s->height;
                slot->hasH = 1;
            } else if (canStep) {
                rnStepVal(&slot->curH, s->height, rate, 0.25f);
            }
            hVal = slot->curH;
        } else {
            slot->hasH = 0;
        }

        float targetOp = (float)selfOp;
        if (!slot->hasOpacity) {
            slot->curOpacity = targetOp;
            slot->hasOpacity = 1;
        } else if (canStep) {
            rnStepVal(&slot->curOpacity, targetOp, rate, 0.5f);
        }
        int opInt = (int)(slot->curOpacity + 0.5f);
        if (opInt < 0)
            opInt = 0;
        if (opInt > 255)
            opInt = 255;
        selfOp = (uint8_t)opInt;

        slot->lastFrame = opluiAnimFrame;
    }

    float effOpF = parentOpacity * ((float)selfOp / 255.0f);
    uint8_t effOp = rnOpacityToByte(effOpF);

    decl->layout.sizing.width = rnSizingFromStyle(s->widthUnit, wVal, s->flex, sc);
    decl->layout.sizing.height = rnSizingFromStyle(s->heightUnit, hVal, s->flex, sc);
    decl->layout.padding.left = s->paddingLeft;
    decl->layout.padding.right = s->paddingRight;
    decl->layout.padding.top = s->paddingTop;
    decl->layout.padding.bottom = s->paddingBottom;
    decl->layout.childGap = s->gap;
    decl->layout.layoutDirection = (s->flexDirection == RN_FLEX_ROW) ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM;

    // Map justifyContent & alignItems to Clay childAlignment
    if (s->flexDirection == RN_FLEX_ROW) {
        decl->layout.childAlignment.x = (s->justifyContent == RN_ALIGN_CENTER) ? CLAY_ALIGN_X_CENTER : (s->justifyContent == RN_ALIGN_END ? CLAY_ALIGN_X_RIGHT : CLAY_ALIGN_X_LEFT);
        decl->layout.childAlignment.y = (s->alignItems == RN_ALIGN_CENTER) ? CLAY_ALIGN_Y_CENTER : (s->alignItems == RN_ALIGN_END ? CLAY_ALIGN_Y_BOTTOM : CLAY_ALIGN_Y_TOP);
    } else {
        decl->layout.childAlignment.y = (s->justifyContent == RN_ALIGN_CENTER) ? CLAY_ALIGN_Y_CENTER : (s->justifyContent == RN_ALIGN_END ? CLAY_ALIGN_Y_BOTTOM : CLAY_ALIGN_Y_TOP);
        decl->layout.childAlignment.x = (s->alignItems == RN_ALIGN_CENTER) ? CLAY_ALIGN_X_CENTER : (s->alignItems == RN_ALIGN_END ? CLAY_ALIGN_X_RIGHT : CLAY_ALIGN_X_LEFT);
    }

    if (s->position >= RN_POS_ABSOLUTE && s->position <= RN_POS_ABSOLUTE_BR) {
        decl->floating.attachTo = CLAY_ATTACH_TO_PARENT;
        decl->floating.zIndex = s->zIndex;
        if (s->position == RN_POS_ABSOLUTE_TR) {
            decl->floating.attachPoints.element = CLAY_ATTACH_POINT_RIGHT_TOP;
            decl->floating.attachPoints.parent = CLAY_ATTACH_POINT_RIGHT_TOP;
            decl->floating.offset.x = -s->right;
            decl->floating.offset.y = s->top;
        } else if (s->position == RN_POS_ABSOLUTE_BL) {
            decl->floating.attachPoints.element = CLAY_ATTACH_POINT_LEFT_BOTTOM;
            decl->floating.attachPoints.parent = CLAY_ATTACH_POINT_LEFT_BOTTOM;
            decl->floating.offset.x = s->left;
            decl->floating.offset.y = -s->bottom;
        } else if (s->position == RN_POS_ABSOLUTE_BR) {
            decl->floating.attachPoints.element = CLAY_ATTACH_POINT_RIGHT_BOTTOM;
            decl->floating.attachPoints.parent = CLAY_ATTACH_POINT_RIGHT_BOTTOM;
            decl->floating.offset.x = -s->right;
            decl->floating.offset.y = -s->bottom;
        } else {
            decl->floating.attachPoints.element = CLAY_ATTACH_POINT_LEFT_TOP;
            decl->floating.attachPoints.parent = CLAY_ATTACH_POINT_LEFT_TOP;
            decl->floating.offset.x = s->left;
            decl->floating.offset.y = s->top;
        }
    }

    if (s->overflow == RN_OVERFLOW_HIDDEN) {
        decl->clip.horizontal = true;
        decl->clip.vertical = true;
    }

    decl->backgroundColor = rnColorToClay(s->backgroundColor, effOp);
    decl->cornerRadius = CLAY_CORNER_RADIUS((float)(s->borderRadiusPct ? (1000 + s->borderRadius) : s->borderRadius));

    if (s->borderColor.a > 0 && (s->borderLeftWidth || s->borderRightWidth || s->borderTopWidth || s->borderBottomWidth)) {
        decl->border.color = rnColorToClay(s->borderColor, effOp);
        decl->border.width.left = s->borderLeftWidth;
        decl->border.width.right = s->borderRightWidth;
        decl->border.width.top = s->borderTopWidth;
        decl->border.width.bottom = s->borderBottomWidth;
    }
    return effOpF;
}

static const RNStyle *rnGetNodeStyle(RNThemeData *td, const RNNode *n, uint8_t state)
{
    if (!td || !td->styles)
        return NULL;
    if (state == RN_STATE_FOCUS) {
        if (n->focusStyleIdx >= 0 && n->focusStyleIdx < (int16_t)td->header.styleCount)
            return &td->styles[n->focusStyleIdx];
        if (n->selectedStyleIdx >= 0 && n->selectedStyleIdx < (int16_t)td->header.styleCount)
            return &td->styles[n->selectedStyleIdx];
    } else if (state == RN_STATE_SELECTED) {
        if (n->selectedStyleIdx >= 0 && n->selectedStyleIdx < (int16_t)td->header.styleCount)
            return &td->styles[n->selectedStyleIdx];
    } else if (state == RN_STATE_DISABLED) {
        if (n->disabledStyleIdx >= 0 && n->disabledStyleIdx < (int16_t)td->header.styleCount)
            return &td->styles[n->disabledStyleIdx];
    } else if (state == RN_STATE_UNRECOGNIZED) {
        if (n->unrecognizedStyleIdx >= 0 && n->unrecognizedStyleIdx < (int16_t)td->header.styleCount)
            return &td->styles[n->unrecognizedStyleIdx];
        if (n->disabledStyleIdx >= 0 && n->disabledStyleIdx < (int16_t)td->header.styleCount)
            return &td->styles[n->disabledStyleIdx];
    }
    if (n->styleIdx >= 0 && n->styleIdx < (int16_t)td->header.styleCount)
        return &td->styles[n->styleIdx];
    return NULL;
}

static int rnDeviceMatchesFilter(uint8_t focusFlags, uint8_t deviceFilter, int isEnabled, int isRecognized)
{
    if (deviceFilter != RN_DEVFILTER_ALL) {
        uint8_t enMask = deviceFilter & (RN_DEVFILTER_ENABLED | RN_DEVFILTER_DISABLED);
        if (enMask) {
            if (isEnabled && !(enMask & RN_DEVFILTER_ENABLED))
                return 0;
            if (!isEnabled && !(enMask & RN_DEVFILTER_DISABLED))
                return 0;
        }
        uint8_t recMask = deviceFilter & (RN_DEVFILTER_RECOGNIZED | RN_DEVFILTER_UNRECOGNIZED);
        if (recMask) {
            if (isRecognized && !(recMask & RN_DEVFILTER_RECOGNIZED))
                return 0;
            if (!isRecognized && !(recMask & RN_DEVFILTER_UNRECOGNIZED))
                return 0;
        }
        return 1;
    }

    if ((focusFlags & RN_FLAG_HIDE_DISABLED) && !isEnabled)
        return 0;
    if ((focusFlags & RN_FLAG_HIDE_UNRECOGNIZED) && !isRecognized)
        return 0;
    return 1;
}

static int rnIsDeviceRecognized(menu_list_t *m)
{
    if (!m || !m->item)
        return 0;
    item_list_t *list = (item_list_t *)m->item->userdata;
    if (!list)
        return 0;
    if (list->enabled)
        return 1;
    if (list->itemGetCount && list->itemGetCount(list) > 0)
        return 1;
    return 0;
}

static void rnEmitNode(RNRenderCtx *ctx, int16_t nodeIdx);

static void rnEmitChildren(RNRenderCtx *ctx, int16_t firstChild)
{
    int16_t child = firstChild;
    int guard = 0;
    while (child >= 0 && child < (int16_t)ctx->theme->header.nodeCount && guard < 256) {
        rnEmitNode(ctx, child);
        child = ctx->theme->nodes[child].nextSibling;
        guard++;
    }
}

static void rnEmitNode(RNRenderCtx *ctx, int16_t nodeIdx)
{
    if (nodeIdx < 0 || nodeIdx >= (int16_t)ctx->theme->header.nodeCount || ctx->depth >= OPLUI_MAX_DEPTH)
        return;

    const RNNode *n = &ctx->theme->nodes[nodeIdx];
    const RNStyle *st = rnGetNodeStyle(ctx->theme, n, ctx->visualState);
    uint32_t animKey = rnMakeAnimKey(ctx, nodeIdx);
    uint32_t instId = ctx->instanceCounter++;

    float revealT = 1.0f;
    if (n->type != RN_PRESSABLE && n->type != RN_FLATLIST) {
        float targetReveal = (st && st->display == RN_DISPLAY_NONE) ? 0.0f : 1.0f;
        float rRate = rnGetStyleAnimRate(st, ctx->animRate);
        revealT = rnStepRevealAnim(animKey, targetReveal, rRate);
        if (revealT <= 0.01f) {
            RNAnimSlot *sl = rnGetAnimSlot(animKey);
            if (sl)
                sl->lastFrame = opluiAnimFrame;
            return;
        }
    }

    if (n->type == RN_TEXT) {
        Clay_String txt = rnResolveText(ctx, n->textSource, n->textOffset);
        RNColor col = st ? st->color : (RNColor) {255, 255, 255, 255};
        uint8_t op = 255;
        uint8_t fnt = st ? st->fontFamily : 0;
        uint16_t lh = (st && st->lineHeight > 0) ? st->lineHeight : OPLUI_DEFAULT_LINE_HEIGHT;
        int wrap = (st && st->numberOfLines == 0);
        Clay_TextAlignment tAlign = CLAY_TEXT_ALIGN_LEFT;
        if (st && st->textAlign == 1)
            tAlign = CLAY_TEXT_ALIGN_CENTER;
        else if (st && st->textAlign == 2)
            tAlign = CLAY_TEXT_ALIGN_RIGHT;

        int isRevealing = (revealT < 0.99f);
        int needsBox = isRevealing || (st && (st->backgroundColor.a > 0 ||
                                              st->borderColor.a > 0 ||
                                              st->paddingTop || st->paddingBottom || st->paddingLeft || st->paddingRight ||
                                              st->overflow == RN_OVERFLOW_HIDDEN ||
                                              st->widthUnit != RN_UNIT_AUTO ||
                                              st->heightUnit != RN_UNIT_AUTO));
        if (needsBox) {
            Clay_ElementDeclaration tdecl;
            float textOpF = rnApplyStyleToDecl(&tdecl, st, animKey, ctx->animRate, ctx->opacity);
            op = rnOpacityToByte(textOpF);
            if (isRevealing) {
                Clay_TextElementConfig mCfg = {.fontId = fnt, .lineHeight = lh};
                Clay_StringSlice slice = {.length = txt.length, .chars = txt.chars, .baseChars = txt.chars};
                Clay_Dimensions dims = rnMeasureText(slice, &mCfg, NULL);
                tdecl.layout.sizing.width = CLAY_SIZING_FIXED(dims.width * revealT);
                tdecl.layout.sizing.height = CLAY_SIZING_FIXED((float)lh);
                tdecl.clip.horizontal = true;
                wrap = 0;
            }
            if (st && st->textAlign == 1)
                tdecl.layout.childAlignment.x = CLAY_ALIGN_X_CENTER;
            else if (st && st->textAlign == 2)
                tdecl.layout.childAlignment.x = CLAY_ALIGN_X_RIGHT;
            CLAY(CLAY_IDI("RNTextBox", instId), tdecl)
            {
                CLAY_TEXT(txt, CLAY_TEXT_CONFIG({
                                   .textColor = rnColorToClay(col, op),
                                   .fontId = fnt,
                                   .lineHeight = lh,
                                   .wrapMode = wrap ? CLAY_TEXT_WRAP_WORDS : CLAY_TEXT_WRAP_NONE,
                                   .textAlignment = tAlign,
                               }));
            }
        } else {
            float tRate = rnGetStyleAnimRate(st, ctx->animRate);
            uint8_t selfOp = rnStepOpacityAnim(animKey, st ? st->opacity : 255, tRate);
            op = rnOpacityToByte(ctx->opacity * ((float)selfOp / 255.0f));
            RNAnimSlot *sl = rnGetAnimSlot(animKey);
            if (sl)
                sl->lastFrame = opluiAnimFrame;
            CLAY_TEXT(txt, CLAY_TEXT_CONFIG({
                               .textColor = rnColorToClay(col, op),
                               .fontId = fnt,
                               .lineHeight = lh,
                               .wrapMode = wrap ? CLAY_TEXT_WRAP_WORDS : CLAY_TEXT_WRAP_NONE,
                               .textAlignment = tAlign,
                           }));
        }
        return;
    }

    Clay_ElementDeclaration decl;
    float effOpF = ctx->opacity;
    if (n->type != RN_PRESSABLE && !(n->type == RN_FLATLIST && n->dataSource != RN_DATA_DEVICES)) {
        effOpF = rnApplyStyleToDecl(&decl, st, animKey, ctx->animRate, ctx->opacity);
        if (revealT < 0.99f && st && st->widthUnit == RN_UNIT_PX)
            decl.layout.sizing.width = CLAY_SIZING_FIXED(decl.layout.sizing.width.size.minMax.min * revealT);
    } else {
        memset(&decl, 0, sizeof(decl));
    }

    if (n->type == RN_IMAGE) {
        uint8_t effOp = rnOpacityToByte(effOpF);
        GSTEXTURE *tex = (effOp > 0) ? rnResolveImageTexture(ctx, n->imageSource, n->imageIdx) : NULL;
        RNImageDrawCmd *cmd = (effOp > 0 && tex && tex->Mem) ? rnAllocImgCmd() : NULL;
        if (cmd) {
            cmd->tex = tex;
            cmd->resizeMode = st ? st->resizeMode : RN_RESIZE_CONTAIN;
            // If rounded corners were already baked into the cached texture on load, render as a single fast sprite
            int bakedCorners = (ctx->theme && n->imageSource < RN_IMG_COUNT &&
                                ctx->theme->artCaches[n->imageSource] &&
                                ctx->theme->artCaches[n->imageSource]->cornerRadius > 0);
            cmd->borderRadius = (st && !bakedCorners) ? st->borderRadius : 0;
            cmd->borderRadiusPct = (st && !bakedCorners) ? st->borderRadiusPct : 0;
            if (st && st->tintColor.a > 0) {
                cmd->tint = rnClayColorToGS(rnColorToClay(st->tintColor, effOp));
            } else {
                unsigned int a = ((unsigned int)effOp * 0x80u) / 255u;
                cmd->tint = GS_SETREG_RGBA(0x80, 0x80, 0x80, a);
            }
            if (st && st->borderColor.a > 0 &&
                (st->borderLeftWidth || st->borderRightWidth || st->borderTopWidth || st->borderBottomWidth)) {
                cmd->borderCol = rnClayColorToGS(rnColorToClay(st->borderColor, effOp));
                cmd->borderLeft = st->borderLeftWidth;
                cmd->borderRight = st->borderRightWidth;
                cmd->borderTop = st->borderTopWidth;
                cmd->borderBottom = st->borderBottomWidth;
                cmd->borderRadiusRaw = st->borderRadius;
                cmd->borderRadiusPctRaw = st->borderRadiusPct;
            }
            decl.custom.customData = cmd;
        }
        // Border is drawn tightly around the rendered image bounds inside rnDrawImageInBox
        memset(&decl.border, 0, sizeof(decl.border));
        CLAY(CLAY_IDI("RNImg", instId), decl) {}
        return;
    }

    ctx->depth++;

    if (n->type == RN_FLATLIST) {
        if (n->dataSource == RN_DATA_DEVICES) {
            // Dynamic OPL device tabs list: each child Pressable registers as its own focusable tab
            menu_list_t *head = ctx->selectedMenu ? ctx->selectedMenu : ctx->menu;
            while (head && head->prev)
                head = head->prev;

            menu_list_t *savedMenu = ctx->menu;
            uint8_t savedState = ctx->visualState;
            uint8_t savedInDev = ctx->inDeviceList;
            uint8_t savedDevFlags = ctx->deviceListFlags;
            int savedDevSlot = ctx->deviceSlot;
            int16_t savedGroup = ctx->focusGroup;
            float savedOpacity = ctx->opacity;
            ctx->focusGroup = nodeIdx;
            ctx->opacity = effOpF;

            decl.layout.layoutDirection = n->horizontal ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM;
            CLAY(CLAY_IDI("RNDevList", instId), decl)
            {
                int slot = 0;
                int rawIdx = 0;
                int maxWin = (n->windowSize > 0) ? n->windowSize : 16;
                for (menu_list_t *m = head; m && slot < maxWin; m = m->next, rawIdx++) {
                    if (!m->item)
                        continue;
                    int isVisible = m->item->visible ? 1 : 0;
                    int isRecognized = rnIsDeviceRecognized(m);
                    if (!rnDeviceMatchesFilter(n->focusFlags, n->deviceFilter, isVisible, isRecognized))
                        continue;

                    ctx->menu = m;
                    ctx->inDeviceList = 1;
                    ctx->deviceListFlags = n->focusFlags;
                    ctx->deviceSlot = rawIdx;
                    if (m == ctx->selectedMenu)
                        ctx->visualState = RN_STATE_SELECTED;
                    else if (!isRecognized)
                        ctx->visualState = RN_STATE_UNRECOGNIZED;
                    else if (!isVisible)
                        ctx->visualState = RN_STATE_DISABLED;
                    else
                        ctx->visualState = RN_STATE_NORMAL;

                    rnEmitChildren(ctx, n->firstChild);
                    slot++;
                }
            }

            ctx->menu = savedMenu;
            ctx->visualState = savedState;
            ctx->inDeviceList = savedInDev;
            ctx->deviceListFlags = savedDevFlags;
            ctx->deviceSlot = savedDevSlot;
            ctx->focusGroup = savedGroup;
            ctx->opacity = savedOpacity;
            ctx->depth--;
            return;
        }

        int cols = (n->numColumns > 1) ? n->numColumns : 1;
        int win = (n->windowSize > 0) ? n->windowSize : (n->horizontal ? 7 : 15);
        menu_list_t *listMenu = opluiResolveFlatListMenu(ctx->menu, n->dataSource);
        int isListFocused = ((int32_t)nodeIdx == opluiFocusedNode);
        const RNStyle *flSt = rnGetNodeStyle(ctx->theme, n, isListFocused ? RN_STATE_FOCUS : RN_STATE_NORMAL);
        effOpF = rnApplyStyleToDecl(&decl, flSt, animKey, ctx->animRate, ctx->opacity);

        if (isListFocused && gTheme && gTheme->itemsList && gTheme->itemsList->extended)
            ((items_list_t *)gTheme->itemsList->extended)->displayedItems = win;

        menu_item_t *listMenuItem = (listMenu && listMenu->item) ? listMenu->item : ctx->menu->item;
        submenu_list_t *cur = listMenuItem->current ? listMenuItem->current : listMenuItem->submenu;
        int isAnchoredMode = (cols <= 1) && (n->horizontal ? !(n->focusFlags & RN_FLAG_SCROLL_ALT) : ((n->focusFlags & RN_FLAG_SCROLL_ALT) != 0));
        submenu_list_t *it = isAnchoredMode ? cur : (listMenuItem->pagestart ? listMenuItem->pagestart : listMenuItem->submenu);

        menu_list_t *savedMenu = ctx->menu;
        submenu_list_t *savedItem = ctx->item;
        uint8_t savedState = ctx->visualState;
        uint8_t savedInFL = ctx->inFlatList;
        float savedOpacity = ctx->opacity;
        ctx->menu = listMenu ? listMenu : savedMenu;
        ctx->inFlatList = 1;
        ctx->opacity = effOpF;

        if (cols > 1 && !n->horizontal) {
            Clay_ElementId gridId = CLAY_IDI("RNFlatGrid", instId);
            if (!(flSt && flSt->nonFocusable))
                rnRegisterFocusable(nodeIdx, gridId, n, ctx->focusGroup);
            decl.layout.layoutDirection = CLAY_TOP_TO_BOTTOM;
            CLAY(gridId, decl)
            {
                int count = 0;
                int rowIdx = 0;
                while (it && count < win) {
                    CLAY(CLAY_IDI("RNGridRow", instId * 32u + (uint32_t)rowIdx), {
                                                                                     .layout = {
                                                                                         .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                                                                                         .childGap = flSt ? flSt->gap : 8,
                                                                                         .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                                                                     },
                                                                                 })
                    {
                        for (int c = 0; c < cols && it && count < win; c++) {
                            ctx->item = it;
                            if (it == listMenuItem->current)
                                ctx->visualState = isListFocused ? RN_STATE_FOCUS : RN_STATE_SELECTED;
                            else
                                ctx->visualState = RN_STATE_NORMAL;
                            rnEmitChildren(ctx, n->firstChild);
                            it = it->next;
                            count++;
                        }
                    }
                    rowIdx++;
                }
            }
        } else if (n->horizontal && !isAnchoredMode) {
            // Horizontal FlatList in edge scroll mode (windowed, focus moves across visible items)
            Clay_ElementId listId = CLAY_IDI("RNFlatList", instId);
            if (!(flSt && flSt->nonFocusable))
                rnRegisterFocusable(nodeIdx, listId, n, ctx->focusGroup);
            decl.layout.layoutDirection = CLAY_LEFT_TO_RIGHT;
            CLAY(listId, decl)
            {
                int count = 0;
                while (it && count < win) {
                    ctx->item = it;
                    if (it == listMenuItem->current)
                        ctx->visualState = isListFocused ? RN_STATE_FOCUS : RN_STATE_SELECTED;
                    else
                        ctx->visualState = RN_STATE_NORMAL;
                    rnEmitChildren(ctx, n->firstChild);
                    it = it->next;
                    count++;
                }
            }
        } else if (n->horizontal) {
            // Horizontal FlatList: anchored smooth scrollOffset + START / CENTER (Freestyle Dash) / END anchor
            RNFlatListAnim *la = rnGetFlatListAnim(nodeIdx);
            float itemW = 110.0f;
            float focusW = itemW;
            if (n->firstChild >= 0 && n->firstChild < (int16_t)ctx->theme->header.nodeCount) {
                const RNNode *cn = &ctx->theme->nodes[n->firstChild];
                const RNStyle *cNorm = rnGetNodeStyle(ctx->theme, cn, RN_STATE_NORMAL);
                const RNStyle *cFoc = rnGetNodeStyle(ctx->theme, cn, RN_STATE_FOCUS);
                if (cNorm && cNorm->widthUnit == RN_UNIT_PX && cNorm->width > 0.0f)
                    itemW = cNorm->width * ((cNorm->scale > 0.0f) ? cNorm->scale : 1.0f);
                if (cFoc && cFoc->widthUnit == RN_UNIT_PX && cFoc->width > 0.0f)
                    focusW = cFoc->width * ((cFoc->scale > 0.0f) ? cFoc->scale : 1.0f);
                else
                    focusW = itemW;
            }
            float gap = flSt ? (float)flSt->gap : 0.0f;
            float stride = itemW + gap;
            if (stride < 1.0f)
                stride = 1.0f;

            float scrollOff = 0.0f;
            float listW = 0.0f;
            if (la) {
                if (la->lastItemPtr && cur && cur != la->lastItemPtr) {
                    if (la->lastItemPtr->next == cur)
                        la->scrollOffset += stride;
                    else if (la->lastItemPtr->prev == cur)
                        la->scrollOffset -= stride;
                    else
                        la->scrollOffset = 0.0f;
                } else if (!cur) {
                    la->scrollOffset = 0.0f;
                }
                la->lastItemPtr = cur;

                float listRate = ctx->animRate;
                if (flSt && flSt->transitionMs == 0)
                    listRate = 1.0f;
                else if (flSt && flSt->transitionMs > 0)
                    listRate = rnCalcAnimRate((int)flSt->transitionMs);

                if (listRate >= 0.999f || fabsf(la->scrollOffset) < 0.5f)
                    la->scrollOffset = 0.0f;
                else
                    la->scrollOffset *= (1.0f - listRate);

                scrollOff = la->scrollOffset;
                listW = la->lastListW;
            }

            if (listW <= 0.0f) {
                int lw = 640;
                rnGetLogicalExtents(&lw, NULL);
                listW = (float)lw;
            }

            float padL = flSt ? (float)flSt->paddingLeft : 0.0f;
            float padR = flSt ? (float)flSt->paddingRight : 0.0f;
            float innerW = listW - padL - padR;
            if (innerW < focusW)
                innerW = focusW;

            uint8_t justify = flSt ? flSt->justifyContent : RN_ALIGN_START;
            float anchorX = 0.0f;
            if (justify == RN_ALIGN_CENTER)
                anchorX = (innerW - focusW) * 0.5f;
            else if (justify == RN_ALIGN_END)
                anchorX = innerW - focusW;

            int maxPrev = (anchorX > 0.0f) ? ((int)((anchorX + stride) / stride) + 1) : ((scrollOff > 0.5f) ? 1 : 0);
            if (maxPrev > 6)
                maxPrev = 6;

            int prevCount = 0;
            it = cur;
            while (it && it->prev && prevCount < maxPrev) {
                it = it->prev;
                prevCount++;
            }

            float leftOffset = anchorX - (float)prevCount * stride + scrollOff;
            int totalToEmit = prevCount + win + ((scrollOff != 0.0f) ? 1 : 0);
            if (totalToEmit > 12)
                totalToEmit = 12;

            Clay_ElementId listId = CLAY_IDI("RNFlatList", instId);
            if (!(flSt && flSt->nonFocusable))
                rnRegisterFocusable(nodeIdx, listId, n, ctx->focusGroup);
            decl.layout.layoutDirection = CLAY_LEFT_TO_RIGHT;
            decl.layout.childAlignment.x = CLAY_ALIGN_X_LEFT;
            decl.clip.horizontal = true;
            decl.clip.childOffset.x = leftOffset;
            CLAY(listId, decl)
            {
                int count = 0;
                while (it && count < totalToEmit) {
                    ctx->item = it;
                    if (it == listMenuItem->current)
                        ctx->visualState = isListFocused ? RN_STATE_FOCUS : RN_STATE_SELECTED;
                    else
                        ctx->visualState = RN_STATE_NORMAL;
                    rnEmitChildren(ctx, n->firstChild);
                    it = it->next;
                    count++;
                }
            }
        } else if (isAnchoredMode) {
            // Vertical FlatList: anchored smooth scrollOffset + START / CENTER / END anchor
            RNFlatListAnim *la = rnGetFlatListAnim(nodeIdx);
            float itemH = 34.0f;
            float focusH = itemH;
            if (n->firstChild >= 0 && n->firstChild < (int16_t)ctx->theme->header.nodeCount) {
                const RNNode *cn = &ctx->theme->nodes[n->firstChild];
                const RNStyle *cNorm = rnGetNodeStyle(ctx->theme, cn, RN_STATE_NORMAL);
                const RNStyle *cFoc = rnGetNodeStyle(ctx->theme, cn, RN_STATE_FOCUS);
                if (cNorm && cNorm->heightUnit == RN_UNIT_PX && cNorm->height > 0.0f)
                    itemH = cNorm->height * ((cNorm->scale > 0.0f) ? cNorm->scale : 1.0f);
                if (cFoc && cFoc->heightUnit == RN_UNIT_PX && cFoc->height > 0.0f)
                    focusH = cFoc->height * ((cFoc->scale > 0.0f) ? cFoc->scale : 1.0f);
                else
                    focusH = itemH;
            }
            float gap = flSt ? (float)flSt->gap : 0.0f;
            float stride = itemH + gap;
            if (stride < 1.0f)
                stride = 1.0f;

            float scrollOff = 0.0f;
            float listH = 0.0f;
            if (la) {
                if (la->lastItemPtr && cur && cur != la->lastItemPtr) {
                    if (la->lastItemPtr->next == cur)
                        la->scrollOffset += stride;
                    else if (la->lastItemPtr->prev == cur)
                        la->scrollOffset -= stride;
                    else
                        la->scrollOffset = 0.0f;
                } else if (!cur) {
                    la->scrollOffset = 0.0f;
                }
                la->lastItemPtr = cur;

                float listRate = ctx->animRate;
                if (flSt && flSt->transitionMs == 0)
                    listRate = 1.0f;
                else if (flSt && flSt->transitionMs > 0)
                    listRate = rnCalcAnimRate((int)flSt->transitionMs);

                if (listRate >= 0.999f || fabsf(la->scrollOffset) < 0.5f)
                    la->scrollOffset = 0.0f;
                else
                    la->scrollOffset *= (1.0f - listRate);

                scrollOff = la->scrollOffset;
                listH = la->lastListH;
            }

            if (listH <= 0.0f)
                listH = 360.0f;

            float padT = flSt ? (float)flSt->paddingTop : 0.0f;
            float padB = flSt ? (float)flSt->paddingBottom : 0.0f;
            float innerH = listH - padT - padB;
            if (innerH < focusH)
                innerH = focusH;

            uint8_t justify = flSt ? flSt->justifyContent : RN_ALIGN_START;
            float anchorY = 0.0f;
            if (justify == RN_ALIGN_CENTER)
                anchorY = (innerH - focusH) * 0.5f;
            else if (justify == RN_ALIGN_END)
                anchorY = innerH - focusH;

            int maxPrev = (anchorY > 0.0f) ? ((int)((anchorY + stride) / stride) + 1) : ((scrollOff > 0.5f) ? 1 : 0);
            if (maxPrev > 8)
                maxPrev = 8;

            int prevCount = 0;
            it = cur;
            while (it && it->prev && prevCount < maxPrev) {
                it = it->prev;
                prevCount++;
            }

            float topOffset = anchorY - (float)prevCount * stride + scrollOff;
            int totalToEmit = prevCount + win + ((scrollOff != 0.0f) ? 1 : 0);
            if (totalToEmit > 18)
                totalToEmit = 18;

            Clay_ElementId listId = CLAY_IDI("RNFlatList", instId);
            if (!(flSt && flSt->nonFocusable))
                rnRegisterFocusable(nodeIdx, listId, n, ctx->focusGroup);
            decl.layout.layoutDirection = CLAY_TOP_TO_BOTTOM;
            decl.layout.childAlignment.y = CLAY_ALIGN_Y_TOP;
            decl.clip.vertical = true;
            decl.clip.childOffset.y = topOffset;
            CLAY(listId, decl)
            {
                int count = 0;
                while (it && count < totalToEmit) {
                    ctx->item = it;
                    if (it == listMenuItem->current)
                        ctx->visualState = isListFocused ? RN_STATE_FOCUS : RN_STATE_SELECTED;
                    else
                        ctx->visualState = RN_STATE_NORMAL;
                    rnEmitChildren(ctx, n->firstChild);
                    it = it->next;
                    count++;
                }
            }
        } else {
            Clay_ElementId listId = CLAY_IDI("RNFlatList", instId);
            if (!(flSt && flSt->nonFocusable))
                rnRegisterFocusable(nodeIdx, listId, n, ctx->focusGroup);
            decl.layout.layoutDirection = CLAY_TOP_TO_BOTTOM;
            CLAY(listId, decl)
            {
                int count = 0;
                while (it && count < win) {
                    ctx->item = it;
                    if (it == listMenuItem->current)
                        ctx->visualState = isListFocused ? RN_STATE_FOCUS : RN_STATE_SELECTED;
                    else
                        ctx->visualState = RN_STATE_NORMAL;
                    rnEmitChildren(ctx, n->firstChild);
                    it = it->next;
                    count++;
                }
            }
        }

        // FlatList look-ahead preload (next 2 items)
        for (int pre = 0; pre < 2 && it; pre++, it = it->next) {
            ctx->item = it;
            rnResolveImageTexture(ctx, RN_IMG_ART_COVER, -1);
        }

        ctx->menu = savedMenu;
        ctx->item = savedItem;
        ctx->visualState = savedState;
        ctx->inFlatList = savedInFL;
        ctx->opacity = savedOpacity;
    } else if (n->type == RN_PRESSABLE) {
        Clay_ElementId touchId = CLAY_IDI("RNTouch", instId);
        uint8_t savedState = ctx->visualState;
        uint8_t myState = ctx->visualState;

        if (ctx->inDeviceList) {
            const RNStyle *preSt = rnGetNodeStyle(ctx->theme, n, myState);
            if (!(preSt && preSt->nonFocusable)) {
                int32_t tabFocusId = 10000 + (int32_t)nodeIdx * 16 + ctx->deviceSlot;
                uint8_t act = (n->action != RN_ACTION_NONE) ? n->action : RN_ACTION_SELECT_DEVICE;
                uint8_t extra = RN_FLAG_FOCUSABLE | (ctx->deviceListFlags & RN_FLAG_AUTO_SELECT);
                uint8_t isAct = (ctx->menu == ctx->selectedMenu) ? 1 : 0;
                rnRegisterFocusableEx(tabFocusId, nodeIdx, touchId, n, extra, act, ctx->menu, ctx->focusGroup, isAct);
                if (tabFocusId == opluiFocusedNode)
                    myState = RN_STATE_FOCUS;
            }
        } else if (!ctx->inFlatList) {
            menu_list_t *bound = NULL;
            uint8_t isAct = 0;
            myState = RN_STATE_NORMAL;
            if (n->action == RN_ACTION_SELECT_DEVICE && n->dataSource != RN_DATA_CURRENT_MENU) {
                bound = rnFindDeviceMenuStrict(ctx->selectedMenu ? ctx->selectedMenu : ctx->menu, n->dataSource);
                int isVisible = (bound && bound->item && bound->item->visible) ? 1 : 0;
                int isRecognized = rnIsDeviceRecognized(bound);
                if (!rnDeviceMatchesFilter(n->focusFlags, n->deviceFilter, isVisible, isRecognized)) {
                    ctx->depth--;
                    return;
                }
                if (bound && bound == ctx->selectedMenu) {
                    myState = RN_STATE_SELECTED;
                    isAct = 1;
                } else if (!isRecognized) {
                    myState = RN_STATE_UNRECOGNIZED;
                } else if (!isVisible) {
                    myState = RN_STATE_DISABLED;
                }
            }
            const RNStyle *preSt = rnGetNodeStyle(ctx->theme, n, myState);
            if (!(preSt && preSt->nonFocusable)) {
                rnRegisterFocusableEx((int32_t)nodeIdx, nodeIdx, touchId, n, RN_FLAG_FOCUSABLE, RN_ACTION_NONE, bound, ctx->focusGroup, isAct);
                if ((int32_t)nodeIdx == opluiFocusedNode)
                    myState = RN_STATE_FOCUS;
            }
        }

        const RNStyle *tst = rnGetNodeStyle(ctx->theme, n, myState);
        effOpF = rnApplyStyleToDecl(&decl, tst, animKey, ctx->animRate, ctx->opacity);
        float savedOpacity = ctx->opacity;
        ctx->visualState = myState;
        ctx->opacity = effOpF;
        CLAY(touchId, decl)
        {
            rnEmitChildren(ctx, n->firstChild);
        }
        ctx->visualState = savedState;
        ctx->opacity = savedOpacity;
    } else {
        // RN_VIEW: pure layout/visual container (never focusable; inherits parent visual state)
        int16_t savedGroup = ctx->focusGroup;
        float savedOpacity = ctx->opacity;
        if (n->focusFlags & RN_FLAG_FOCUS_RESTORE)
            ctx->focusGroup = nodeIdx;
        ctx->opacity = effOpF;
        Clay_ElementId viewId = CLAY_IDI("RNView", instId);
        CLAY(viewId, decl)
        {
            rnEmitChildren(ctx, n->firstChild);
        }
        ctx->focusGroup = savedGroup;
        ctx->opacity = savedOpacity;
    }

    ctx->depth--;
}

static void rnExecuteRenderCommands(Clay_RenderCommandArray commands)
{
    char textBuf[OPLUI_TEXT_BUF_SIZE];
    int clipDepth = 0;
    int clipStackX2[8];

    for (int32_t i = 0; i < commands.length; i++) {
        Clay_RenderCommand *cmd = Clay_RenderCommandArray_Get(&commands, i);
        Clay_BoundingBox box = cmd->boundingBox;
        int x = rnLogicalToRmX(box.x);
        int x2 = rnLogicalToRmX(box.x + box.width);
        int w = x2 - x;
        int y = (int)(box.y + 0.5f);
        int h = (int)(box.height + 0.5f);

        switch (cmd->commandType) {
            case CLAY_RENDER_COMMAND_TYPE_RECTANGLE: {
                if (cmd->renderData.rectangle.backgroundColor.a > 0.0f) {
                    u64 col = rnClayColorToGS(cmd->renderData.rectangle.backgroundColor);
                    int rawR = (int)cmd->renderData.rectangle.cornerRadius.topLeft;
                    int r = (rawR >= 1000) ? rnResolveRadius((int)(box.width + 0.5f), h, (uint8_t)(rawR - 1000), 1) : rnResolveRadius((int)(box.width + 0.5f), h, (uint8_t)rawR, 0);
                    if (r > 1)
                        rmDrawRoundedRect(x, y, w, h, r, col);
                    else
                        rmDrawRect(x, y, w, h, col);
                }
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_BORDER: {
                Clay_BorderRenderData *b = &cmd->renderData.border;
                if (b->color.a > 0.0f) {
                    u64 col = rnClayColorToGS(b->color);
                    int bL = (b->width.left > 0) ? ((rnLogicalToRmX((float)b->width.left) > 0) ? rnLogicalToRmX((float)b->width.left) : 1) : 0;
                    int bR = (b->width.right > 0) ? ((rnLogicalToRmX((float)b->width.right) > 0) ? rnLogicalToRmX((float)b->width.right) : 1) : 0;
                    int rawR = (int)b->cornerRadius.topLeft;
                    int r = (rawR >= 1000) ? rnResolveRadius((int)(box.width + 0.5f), h, (uint8_t)(rawR - 1000), 1) : rnResolveRadius((int)(box.width + 0.5f), h, (uint8_t)rawR, 0);
                    if (r > 1)
                        rmDrawRoundedBorderRect(x, y, w, h, bL, bR, b->width.top, b->width.bottom, r, col);
                    else
                        rmDrawBorderRect(x, y, w, h, bL, bR, b->width.top, b->width.bottom, col);
                }
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_TEXT: {
                Clay_TextRenderData *t = &cmd->renderData.text;
                int len = t->stringContents.length;
                if (len <= 0 || t->textColor.a <= 0.0f)
                    break;
                if (len >= (int)sizeof(textBuf))
                    len = (int)sizeof(textBuf) - 1;
                memcpy(textBuf, t->stringContents.chars, len);
                textBuf[len] = '\0';

                int fontId = (t->fontId < THM_MAX_FONTS && gTheme) ? gTheme->fonts[t->fontId] : FNT_DEFAULT;
                u64 col = rnClayColorToGS(t->textColor);
                int maxW = w;
                if (clipDepth > 0) {
                    int clipW = clipStackX2[clipDepth - 1] - x;
                    if (clipW <= 0)
                        break;
                    if (clipW < maxW)
                        maxW = clipW;
                }
                // Pass height=0 so fntRenderString never clips glyph descenders vertically
                fntRenderString(fontId, x, y, ALIGN_NONE, (size_t)maxW, 0, textBuf, col);
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_CUSTOM: {
                RNImageDrawCmd *img = (RNImageDrawCmd *)cmd->renderData.custom.customData;
                rnDrawImageInBox(img, box.x, box.y, box.width, box.height);
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START: {
                int sx = cmd->renderData.clip.horizontal ? x : 0;
                int sw = cmd->renderData.clip.horizontal ? w : 640;
                int sy = cmd->renderData.clip.vertical ? y : 0;
                int sh = cmd->renderData.clip.vertical ? h : 480;
                if (clipDepth < 8) {
                    int curX2 = cmd->renderData.clip.horizontal ? (x + w) : 640;
                    if (clipDepth > 0 && clipStackX2[clipDepth - 1] < curX2)
                        curX2 = clipStackX2[clipDepth - 1];
                    clipStackX2[clipDepth++] = curX2;
                }
                rmSetScissor(sx, sy, sw, sh);
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END: {
                if (clipDepth > 0)
                    clipDepth--;
                rmResetScissor();
                break;
            }
            default:
                break;
        }
    }

    rmResetScissor();
}

void opluiRenderScreen(int screenType, menu_list_t *selectedMenu, config_set_t *itemConfig)
{
    if (!opluiContext || !gTheme || !gTheme->opluiTheme || !selectedMenu || !selectedMenu->item)
        return;

    RNThemeData *td = (RNThemeData *)gTheme->opluiTheme;
    int16_t rootIdx = rnGetScreenRoot(td, screenType);
    if (rootIdx < 0 || rootIdx >= (int16_t)td->header.nodeCount)
        return;

    int logicalW = 640;
    int logicalH = 480;
    rnGetLogicalExtents(&logicalW, &logicalH);

    opluiAnimFrame++;
    float dt = 1.0f / 60.0f;
    float animRate = rnCalcAnimRate((int)td->header.animDurationMs);

    guiDrawBGPlasma();

    opluiStrPoolNext = 0;
    opluiImgCmdNext = 0;
    opluiFocusableCount = 0;
    if (opluiFocusRootNode != rootIdx) {
        opluiFocusRootNode = rootIdx;
        opluiFocusScreenType = screenType;
        opluiFocusedNode = -1;
    } else {
        opluiFocusScreenType = screenType;
    }

    Clay_SetCurrentContext(opluiContext);
    Clay_SetLayoutDimensions((Clay_Dimensions) {(float)logicalW, (float)logicalH});
    Clay_BeginLayout();

    RNRenderCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.theme = td;
    ctx.menu = selectedMenu;
    ctx.selectedMenu = selectedMenu;
    ctx.item = selectedMenu->item->current;
    ctx.itemConfig = itemConfig;
    ctx.visualState = RN_STATE_NORMAL;
    ctx.focusGroup = -1;
    ctx.depth = 0;
    ctx.instanceCounter = 1;
    ctx.animRate = animRate;
    ctx.opacity = 1.0f;

    rnEmitNode(&ctx, rootIdx);

    Clay_RenderCommandArray commands = Clay_EndLayout(dt);
    rnFinalizeFocusBounds();
    rnExecuteRenderCommands(commands);
}

// Helper to emit a React Native <Image> in the built-in default StyleSheet screen
static void rnDefaultImage(uint32_t id, GSTEXTURE *tex, image_texture_t *overlay, float w, float h, uint8_t resizeMode)
{
    if (!tex || !tex->Mem)
        return;
    RNImageDrawCmd *cmd = rnAllocImgCmd();
    if (!cmd)
        return;
    cmd->tex = tex;
    cmd->overlay = overlay;
    cmd->tint = gDefaultCol;
    cmd->resizeMode = resizeMode;
    cmd->borderRadius = 0;
    cmd->borderRadiusPct = 0;

    CLAY(CLAY_IDI("DefRNImg", id), {
                                       .layout = {.sizing = {CLAY_SIZING_FIXED(w), CLAY_SIZING_FIXED(h)}},
                                       .custom = {.customData = cmd},
                                   })
    {
    }
}

// Default OPL main screen built 100% on View, Text, Image, FlatList + StyleSheet,
// faithful to the classic OPL layout (conf_theme_OPL.cfg):
// - Left: 16-item FlatList (19px each, zero cut, synced with displayedItems)
// - Right: Cover + Disc + Game ID (not repeated game title)
// - Bottom-center above hints: Device tab icon (native aspect ratio, never squished!)
// - Bottom: Centered action hints bar
void opluiRenderDefaultMain(menu_list_t *selectedMenu, config_set_t *itemConfig)
{
    (void)itemConfig;
    if (!opluiContext || !selectedMenu || !selectedMenu->item || !gTheme)
        return;

    int screenW = 640;
    int screenH = 480;
    rmGetScreenExtents(&screenW, &screenH);
    int logicalW = 640;
    int logicalH = 480;
    rnGetLogicalExtents(&logicalW, &logicalH);

    // Classic OPL background (respects gEnableArt for dynamic game BG)
    GSTEXTURE *bgTex = NULL;
    if (gEnableArt) {
        RNRenderCtx bgCtx;
        memset(&bgCtx, 0, sizeof(bgCtx));
        bgCtx.menu = selectedMenu;
        bgCtx.item = selectedMenu->item->current;
        bgTex = rnResolveImageTexture(&bgCtx, RN_IMG_ART_BG, -1);
    }
    if (!bgTex || !bgTex->Mem)
        bgTex = thmGetTexture(MAIN_BG);
    if (bgTex && bgTex->Mem)
        rmDrawPixmap(bgTex, 0, 0, ALIGN_NONE, screenW, screenH, SCALING_NONE, gDefaultCol);
    else
        guiDrawBGPlasma();

    opluiStrPoolNext = 0;
    opluiImgCmdNext = 0;
    opluiFocusableCount = 0;

    menu_item_t *menuItem = selectedMenu->item;
    item_list_t *support = (item_list_t *)menuItem->userdata;
    submenu_list_t *cur = menuItem->current;
    GSTEXTURE *devIcon = (menuItem->icon_id >= 0) ? thmGetTexture((unsigned int)menuItem->icon_id) : NULL;

    GSTEXTURE *coverTex = NULL;
    GSTEXTURE *discTex = NULL;
    image_texture_t *coverOverlay = NULL;
    if (gEnableArt) {
        RNRenderCtx artCtx;
        memset(&artCtx, 0, sizeof(artCtx));
        artCtx.menu = selectedMenu;
        artCtx.item = cur;
        coverTex = rnResolveImageTexture(&artCtx, RN_IMG_ART_COVER, -1);
        discTex = rnResolveImageTexture(&artCtx, RN_IMG_ART_DISC, -1);
        mutable_image_t *coverElem = rnFindDefaultArtElement(selectedMenu, "COV");
        coverOverlay = coverElem ? coverElem->overlayTexture : NULL;
    }

    const char *gameIdText = "";
    if (cur && support && support->itemGetStartup) {
        const char *st = support->itemGetStartup(support, cur->item.id);
        if (st)
            gameIdText = st;
    }

    RNColor colText = rnGStoColor(gTheme->textColor);
    RNColor colSel = rnGStoColor(gTheme->selTextColor);

    // Exact classic OPL list capacity: 16 rows * 19px = 304px (matches conf_theme_OPL.cfg height=306)
    const int visibleRows = 16;
    if (gTheme->itemsList && gTheme->itemsList->extended)
        ((items_list_t *)gTheme->itemsList->extended)->displayedItems = visibleRows;

    Clay_SetCurrentContext(opluiContext);
    Clay_SetLayoutDimensions((Clay_Dimensions) {(float)logicalW, (float)logicalH});
    Clay_BeginLayout();

    // <View style={styles.screen}>
    CLAY(CLAY_ID("Screen"), {
                                .layout = {
                                    .sizing = {CLAY_SIZING_FIXED((float)logicalW), CLAY_SIZING_FIXED((float)logicalH)},
                                    .padding = {36, 12, 34, 12},
                                    .childGap = 6,
                                    .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                },
                            })
    {
        // <View style={styles.mainRow}> (height 330px: plenty of room for 16 * 19px = 304px without cutting!)
        CLAY(CLAY_ID("MainRow"), {
                                     .layout = {
                                         .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(330)},
                                         .childGap = 12,
                                         .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                     },
                                 })
        {
            // <FlatList style={styles.gameList} />
            CLAY(CLAY_ID("GameFlatList"), {
                                              .layout = {
                                                  .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                                                  .childGap = 0,
                                                  .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                              },
                                          })
            {
                submenu_list_t *it = menuItem->pagestart ? menuItem->pagestart : menuItem->submenu;
                if (!it) {
                    CLAY_TEXT(rnPoolString(_l(_STR_NO_ITEMS)), CLAY_TEXT_CONFIG({
                                                                   .textColor = rnColorToClay(colText, 255),
                                                                   .fontId = 0,
                                                                   .lineHeight = 19,
                                                               }));
                } else {
                    int idx = 0;
                    while (it && idx < visibleRows) {
                        int isSel = (it == cur);
                        CLAY(CLAY_IDI("FlatItem", idx), {
                                                            .layout = {
                                                                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(19)},
                                                                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                                                            },
                                                        })
                        {
                            CLAY_TEXT(rnPoolString(submenuItemGetText(&it->item)), CLAY_TEXT_CONFIG({
                                                                                       .textColor = rnColorToClay(isSel ? colSel : colText, 255),
                                                                                       .fontId = 0,
                                                                                       .lineHeight = 18,
                                                                                       .wrapMode = CLAY_TEXT_WRAP_NONE,
                                                                                   }));
                        }
                        it = it->next;
                        idx++;
                    }
                }
            }

            // <View style={styles.rightPane}>
            // When Cover Art is ON: Isometric cover + disc at bottom-left of cover + Game ID below
            // When Cover Art is OFF: Game ID aligned flush to the right edge at the same top height
            CLAY(CLAY_ID("RightPane"), {
                                           .layout = {
                                               .sizing = {CLAY_SIZING_FIXED(gEnableArt ? 195.0f : 150.0f), CLAY_SIZING_GROW(0)},
                                               .padding = {0, 4, 14, 0},
                                               .childGap = 10,
                                               .childAlignment = {.x = gEnableArt ? CLAY_ALIGN_X_CENTER : CLAY_ALIGN_X_RIGHT, .y = CLAY_ALIGN_Y_TOP},
                                               .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                           },
                                       })
            {
                if (gEnableArt && coverTex && coverTex->Mem) {
                    CLAY(CLAY_ID("CoverWrap"), {
                                                   .layout = {
                                                       .sizing = {CLAY_SIZING_FIXED(180.0f), CLAY_SIZING_FIXED(256.0f)},
                                                       .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER},
                                                   },
                                               })
                    {
                        rnDefaultImage(1, coverTex, coverOverlay, 180.0f, 256.0f, RN_RESIZE_CONTAIN);

                        // Disc image floating on bottom-left corner of the cover
                        if (discTex && discTex->Mem) {
                            RNImageDrawCmd *discCmd = rnAllocImgCmd();
                            if (discCmd) {
                                discCmd->tex = discTex;
                                discCmd->overlay = NULL;
                                discCmd->tint = gDefaultCol;
                                discCmd->resizeMode = RN_RESIZE_CONTAIN;
                                // In logical square-pixel space, case.png is always 256px wide centered in 180px CoverWrap (left edge = -38)
                                CLAY(CLAY_ID("DefDisc"), {
                                                             .layout = {.sizing = {CLAY_SIZING_FIXED(76.0f), CLAY_SIZING_FIXED(76.0f)}},
                                                             .floating = {
                                                                 .attachTo = CLAY_ATTACH_TO_PARENT,
                                                                 .attachPoints = {.element = CLAY_ATTACH_POINT_CENTER_CENTER, .parent = CLAY_ATTACH_POINT_LEFT_BOTTOM},
                                                                 .offset = {-38.0f, -12.0f},
                                                                 .zIndex = 5,
                                                             },
                                                             .custom = {.customData = discCmd},
                                                         })
                                {
                                }
                            }
                        }
                    }
                }

                if (gameIdText[0] != '\0') {
                    CLAY_TEXT(rnPoolString(gameIdText), CLAY_TEXT_CONFIG({
                                                            .textColor = rnColorToClay(colText, 255),
                                                            .fontId = 0,
                                                            .lineHeight = 18,
                                                        }));
                }
            }
        }

        // <View style={styles.deviceIconBar}> (Classic OPL: centered right above the bottom buttons, native aspect!)
        CLAY(CLAY_ID("DeviceIconBar"), {
                                           .layout = {
                                               .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(56)},
                                               .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER},
                                               .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                           },
                                       })
        {
            if (devIcon && devIcon->Mem)
                rnDefaultImage(3, devIcon, NULL, 160.0f, 52.0f, RN_RESIZE_CENTER);
        }

        // <View style={styles.hintsBar}> (Compact centered action hints at bottom)
        CLAY(CLAY_ID("HintsBar"), {
                                      .layout = {
                                          .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(26)},
                                          .childGap = 8,
                                          .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER},
                                          .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                      },
                                  })
        {
            menu_hint_item_t *h = menuItem->hints;
            int hIdx = 0;
            while (h && hIdx < 6) {
                GSTEXTURE *hIcon = (h->icon_id >= 0) ? thmGetTexture((unsigned int)h->icon_id) : NULL;
                CLAY(CLAY_IDI("HintItem", hIdx), {
                                                     .layout = {
                                                         .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(20)},
                                                         .childGap = 3,
                                                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                                                         .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                                     },
                                                 })
                {
                    if (hIcon && hIcon->Mem)
                        rnDefaultImage((uint32_t)(10 + hIdx), hIcon, NULL, 16.0f, 16.0f, RN_RESIZE_CONTAIN);

                    CLAY_TEXT(rnPoolString(_l(h->text_id)), CLAY_TEXT_CONFIG({
                                                                .textColor = rnColorToClay(colText, 255),
                                                                .fontId = 0,
                                                                .lineHeight = 18,
                                                            }));
                }
                h = h->next;
                hIdx++;
            }
        }
    }

    Clay_RenderCommandArray commands = Clay_EndLayout(1.0f / 60.0f);
    rnExecuteRenderCommands(commands);
}

static GSTEXTURE *rnFindInfoDefaultTexture(menu_list_t *menu, const char *texName)
{
    if (!gTheme || !menu || !menu->item || !texName)
        return NULL;
    item_list_t *list = (item_list_t *)menu->item->userdata;
    theme_element_t *elem = (list && list->mode == APP_MODE) ? gTheme->appsInfoElems.first : gTheme->infoElems.first;
    while (elem) {
        // AttributeImage (2), GameImage (3), StaticImage (4), Background (5)
        if ((elem->type == 2 || elem->type == 3 || elem->type == 4 || elem->type == 5) && elem->extended) {
            mutable_image_t *img = (mutable_image_t *)elem->extended;
            if (img->defaultTexture && img->defaultTexture->name &&
                strcmp(img->defaultTexture->name, texName) == 0 &&
                img->defaultTexture->source.Mem) {
                return &img->defaultTexture->source;
            }
        }
        elem = elem->next;
    }
    return NULL;
}

static GSTEXTURE *rnResolveAttrImage(menu_list_t *menu, config_set_t *itemConfig, const char *attrName, const char *defaultTexName)
{
    if (itemConfig && attrName) {
        const char *val = NULL;
        if (configGetStr(itemConfig, attrName, &val) && val && val[0] != '\0') {
            int texId = -1;
            const char *seppos = strchr(val, '/');
            if (!seppos) {
                texId = texLookupInternalTexId(val);
            } else {
                char imgName[32];
                snprintf(imgName, sizeof(imgName), "%s_%s", attrName, &seppos[1]);
                texId = texLookupInternalTexId(imgName);
            }
            if (texId >= 0) {
                GSTEXTURE *tex = thmGetTexture((unsigned int)texId);
                if (tex && tex->Mem)
                    return tex;
            }
        }
    }
    if (defaultTexName) {
        GSTEXTURE *defTex = rnFindInfoDefaultTexture(menu, defaultTexName);
        if (defTex && defTex->Mem)
            return defTex;
        int defId = texLookupInternalTexId(defaultTexName);
        if (defId >= 0) {
            defTex = thmGetTexture((unsigned int)defId);
            if (defTex && defTex->Mem)
                return defTex;
        }
    }
    return NULL;
}

static Clay_String rnFormatInfoAttr(config_set_t *itemConfig, const char *label, const char *attrKey, const char *suffix)
{
    char buf[OPLUI_STR_POOL_LEN];
    const char *val = NULL;
    if (itemConfig && attrKey && configGetStr(itemConfig, attrKey, &val) && val && val[0] != '\0') {
        if (suffix && suffix[0] != '\0')
            snprintf(buf, sizeof(buf), "%s %s %s", label, val, suffix);
        else
            snprintf(buf, sizeof(buf), "%s %s", label, val);
    } else {
        snprintf(buf, sizeof(buf), "%s", label);
    }
    return rnPoolString(buf);
}

// Default OPL info screen built 100% on View, Text, Image + StyleSheet,
// faithful to the classic OPL info layout (conf_theme_OPL.cfg):
// - Background: Dynamic game BG + classic INFO_BG overlay
// - Top: Metadata lines (Title, Genre, Release, Developer, Size, Description) + Device icon
// - Middle: Attribute badges (#Media, #Format, Vmode, Aspect, Scan) + Rating stars
// - Lower: Two game screenshots (SCR, SCR2) side by side
// - Bottom: Centered Run / Back hints bar
void opluiRenderDefaultInfo(menu_list_t *selectedMenu, config_set_t *itemConfig)
{
    if (!opluiContext || !selectedMenu || !selectedMenu->item || !gTheme)
        return;

    int screenW = 640;
    int screenH = 480;
    rmGetScreenExtents(&screenW, &screenH);
    int logicalW = 640;
    int logicalH = 480;
    rnGetLogicalExtents(&logicalW, &logicalH);

    submenu_list_t *cur = selectedMenu->item->current;

    // 1. Dynamic game BG + classic INFO_BG dark overlay (with horizontal divider)
    GSTEXTURE *bgTex = NULL;
    if (gEnableArt) {
        RNRenderCtx bgCtx;
        memset(&bgCtx, 0, sizeof(bgCtx));
        bgCtx.menu = selectedMenu;
        bgCtx.item = cur;
        bgTex = rnResolveImageTexture(&bgCtx, RN_IMG_ART_BG, -1);
    }
    if (!bgTex || !bgTex->Mem)
        bgTex = thmGetTexture(MAIN_BG);
    if (bgTex && bgTex->Mem)
        rmDrawPixmap(bgTex, 0, 0, ALIGN_NONE, screenW, screenH, SCALING_NONE, gDefaultCol);
    else
        guiDrawBGPlasma();

    GSTEXTURE *infoBg = rnFindInfoDefaultTexture(selectedMenu, "info");
    if (!infoBg || !infoBg->Mem)
        infoBg = thmGetTexture(INFO_BG);
    if (infoBg && infoBg->Mem)
        rmDrawPixmap(infoBg, 0, 0, ALIGN_NONE, screenW, screenH, SCALING_NONE, gDefaultCol);

    opluiStrPoolNext = 0;
    opluiImgCmdNext = 0;

    // Resolve screenshots (SCR / SCR2) with SCREEN_DEFAULT fallback
    GSTEXTURE *scr1Tex = NULL;
    GSTEXTURE *scr2Tex = NULL;
    if (gEnableArt) {
        RNRenderCtx artCtx;
        memset(&artCtx, 0, sizeof(artCtx));
        artCtx.menu = selectedMenu;
        artCtx.item = cur;
        scr1Tex = rnResolveImageTexture(&artCtx, RN_IMG_ART_SCR, -1);
        scr2Tex = rnResolveImageTexture(&artCtx, RN_IMG_ART_SCR2, -1);
    }
    if (!scr1Tex || !scr1Tex->Mem)
        scr1Tex = rnFindInfoDefaultTexture(selectedMenu, "screen");
    if (!scr2Tex || !scr2Tex->Mem)
        scr2Tex = rnFindInfoDefaultTexture(selectedMenu, "screen");

    // Resolve attribute badges
    const char *badgeAttrs[5] = {"#Media", "#Format", "Vmode", "Aspect", "Scan"};
    GSTEXTURE *badgeTex[5];
    for (int i = 0; i < 5; i++)
        badgeTex[i] = rnResolveAttrImage(selectedMenu, itemConfig, badgeAttrs[i], NULL);

    GSTEXTURE *ratingTex = rnResolveAttrImage(selectedMenu, itemConfig, "Rating", "Rating_0");
    GSTEXTURE *deviceTex = rnResolveAttrImage(selectedMenu, itemConfig, "Device", NULL);

    RNColor colText = rnGStoColor(gTheme->textColor);

    Clay_SetCurrentContext(opluiContext);
    Clay_SetLayoutDimensions((Clay_Dimensions) {(float)logicalW, (float)logicalH});
    Clay_BeginLayout();

    // <View style={styles.infoScreen}>
    CLAY(CLAY_ID("InfoScreen"), {
                                    .layout = {
                                        .sizing = {CLAY_SIZING_FIXED((float)logicalW), CLAY_SIZING_FIXED((float)logicalH)},
                                        .padding = {33, 33, 28, 12},
                                        .childGap = 6,
                                        .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                    },
                                })
    {
        // <View style={styles.metaRow}> (Metadata left + Device badge top-right)
        CLAY(CLAY_ID("InfoMetaRow"), {
                                         .layout = {
                                             .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(190)},
                                             .childGap = 8,
                                             .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                         },
                                     })
        {
            CLAY(CLAY_ID("InfoMetaCol"), {
                                             .layout = {
                                                 .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                                                 .childGap = 0,
                                                 .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                             },
                                         })
            {
                const char *labels[5] = {"Title:", "Genre:", "Release:", "Developer:", "Size:"};
                const char *keys[5] = {"Title", "Genre", "Release", "Developer", "#Size"};
                const char *suffixes[5] = {NULL, NULL, NULL, NULL, "MiB"};
                for (int i = 0; i < 5; i++) {
                    CLAY(CLAY_IDI("InfoLine", i), {
                                                      .layout = {
                                                          .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(19)},
                                                          .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                                                      },
                                                  })
                    {
                        CLAY_TEXT(rnFormatInfoAttr(itemConfig, labels[i], keys[i], suffixes[i]), CLAY_TEXT_CONFIG({
                                                                                                     .textColor = rnColorToClay(colText, 255),
                                                                                                     .fontId = 0,
                                                                                                     .lineHeight = 18,
                                                                                                     .wrapMode = CLAY_TEXT_WRAP_NONE,
                                                                                                 }));
                    }
                }

                // Description (wrapped up to ~80px)
                CLAY(CLAY_ID("InfoDesc"), {
                                              .layout = {
                                                  .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(84)},
                                                  .childAlignment = {.y = CLAY_ALIGN_Y_TOP},
                                              },
                                          })
                {
                    CLAY_TEXT(rnFormatInfoAttr(itemConfig, "Description:", "Description", NULL), CLAY_TEXT_CONFIG({
                                                                                                     .textColor = rnColorToClay(colText, 255),
                                                                                                     .fontId = 0,
                                                                                                     .lineHeight = 18,
                                                                                                     .wrapMode = CLAY_TEXT_WRAP_WORDS,
                                                                                                 }));
                }
            }

            if (deviceTex && deviceTex->Mem) {
                CLAY(CLAY_ID("InfoDeviceWrap"), {
                                                    .layout = {
                                                        .sizing = {CLAY_SIZING_FIXED(56), CLAY_SIZING_FIXED(40)},
                                                        .childAlignment = {.x = CLAY_ALIGN_X_RIGHT, .y = CLAY_ALIGN_Y_TOP},
                                                    },
                                                })
                {
                    rnDefaultImage(30, deviceTex, NULL, 48.0f, 32.0f, RN_RESIZE_CONTAIN);
                }
            }
        }

        // <View style={styles.badgesRow}> (Media/Format/Vmode/Aspect/Scan + Rating stars)
        CLAY(CLAY_ID("InfoBadgesRow"), {
                                           .layout = {
                                               .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(26)},
                                               .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                                               .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                           },
                                       })
        {
            CLAY(CLAY_ID("InfoBadgesLeft"), {
                                                .layout = {
                                                    .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(24)},
                                                    .childGap = 13,
                                                    .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                                                    .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                                },
                                            })
            {
                for (int i = 0; i < 5; i++) {
                    if (badgeTex[i] && badgeTex[i]->Mem)
                        rnDefaultImage((uint32_t)(40 + i), badgeTex[i], NULL, 42.0f, 22.0f, RN_RESIZE_CONTAIN);
                }
            }

            CLAY(CLAY_ID("InfoBadgesSpacer"), {
                                                  .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}},
                                              })
            {
            }

            if (ratingTex && ratingTex->Mem)
                rnDefaultImage(46, ratingTex, NULL, 86.0f, 22.0f, RN_RESIZE_CONTAIN);
        }

        // Divider clearance spacer so screenshots sit cleanly below INFO_BG line
        CLAY(CLAY_ID("InfoDivSpacer"), {
                                           .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(12)}},
                                       })
        {
        }

        // <View style={styles.screenshotsRow}> (SCR and SCR2 side by side)
        CLAY(CLAY_ID("InfoScreensRow"), {
                                            .layout = {
                                                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(156)},
                                                .childGap = 96,
                                                .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER},
                                                .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                            },
                                        })
        {
            if (scr1Tex && scr1Tex->Mem)
                rnDefaultImage(50, scr1Tex, NULL, 173.0f, 148.0f, RN_RESIZE_CONTAIN);
            if (scr2Tex && scr2Tex->Mem)
                rnDefaultImage(51, scr2Tex, NULL, 173.0f, 148.0f, RN_RESIZE_CONTAIN);
        }

        // Push hints bar to bottom
        CLAY(CLAY_ID("InfoBottomSpacer"), {
                                              .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}},
                                          })
        {
        }

        // <View style={styles.infoHintsBar}> ([X] Run  [O] Back)
        CLAY(CLAY_ID("InfoHintsBar"), {
                                          .layout = {
                                              .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(26)},
                                              .childGap = 14,
                                              .childAlignment = {.x = CLAY_ALIGN_X_CENTER, .y = CLAY_ALIGN_Y_CENTER},
                                              .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                          },
                                      })
        {
            unsigned int runIconId = (gSelectButton == KEY_CIRCLE) ? CIRCLE_ICON : CROSS_ICON;
            unsigned int backIconId = (gSelectButton == KEY_CIRCLE) ? CROSS_ICON : CIRCLE_ICON;
            GSTEXTURE *runIcon = thmGetTexture(runIconId);
            GSTEXTURE *backIcon = thmGetTexture(backIconId);

            CLAY(CLAY_ID("InfoHintRun"), {
                                             .layout = {
                                                 .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(20)},
                                                 .childGap = 4,
                                                 .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                                                 .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                             },
                                         })
            {
                if (runIcon && runIcon->Mem)
                    rnDefaultImage(60, runIcon, NULL, 16.0f, 16.0f, RN_RESIZE_CONTAIN);
                CLAY_TEXT(rnPoolString(_l(_STR_RUN)), CLAY_TEXT_CONFIG({
                                                          .textColor = rnColorToClay(colText, 255),
                                                          .fontId = 0,
                                                          .lineHeight = 18,
                                                      }));
            }

            CLAY(CLAY_ID("InfoHintBack"), {
                                              .layout = {
                                                  .sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(20)},
                                                  .childGap = 4,
                                                  .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                                                  .layoutDirection = CLAY_LEFT_TO_RIGHT,
                                              },
                                          })
            {
                if (backIcon && backIcon->Mem)
                    rnDefaultImage(61, backIcon, NULL, 16.0f, 16.0f, RN_RESIZE_CONTAIN);
                CLAY_TEXT(rnPoolString(_l(_STR_BACK)), CLAY_TEXT_CONFIG({
                                                           .textColor = rnColorToClay(colText, 255),
                                                           .fontId = 0,
                                                           .lineHeight = 18,
                                                       }));
            }
        }
    }

    Clay_RenderCommandArray commands = Clay_EndLayout(1.0f / 60.0f);
    rnExecuteRenderCommands(commands);
}
