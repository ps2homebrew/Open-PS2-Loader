#include "include/opl.h"
#include "include/texcache.h"
#include "include/textures.h"
#include "include/ioman.h"
#include "include/gui.h"
#include "include/util.h"
#include "include/renderman.h"
#include <kernel.h>
#include <math.h>
#include <malloc.h>

typedef struct
{
    image_cache_t *cache;
    cache_entry_t *entry;
    item_list_t *list;
    // only for comparison if the deferred action is still valid
    int cacheUID;
    char *value;
} load_image_request_t;

/// Converts CT24 or T8+Clut textures to CT32 in place. Returns 1 if texture is CT32 on exit.
static int texEnsureCT32(GSTEXTURE *texture)
{
    if (!texture || !texture->Mem)
        return 0;
    if (texture->PSM == GS_PSM_CT32)
        return 1;

    int w = texture->Width;
    int h = texture->Height;
    size_t newSize = gsKit_texture_size_ee(w, h, GS_PSM_CT32);
    unsigned char *dst = (unsigned char *)memalign(128, newSize);
    if (!dst)
        return 0;

    int count = w * h;
    if (texture->PSM == GS_PSM_CT24) {
        unsigned char *src = (unsigned char *)texture->Mem;
        int i;
        for (i = 0; i < count; i++) {
            dst[4 * i + 0] = src[3 * i + 0];
            dst[4 * i + 1] = src[3 * i + 1];
            dst[4 * i + 2] = src[3 * i + 2];
            dst[4 * i + 3] = 0x80;
        }
    } else if (texture->PSM == GS_PSM_T8 && texture->Clut) {
        unsigned char *src = (unsigned char *)texture->Mem;
        unsigned char *clut = (unsigned char *)texture->Clut;
        int i;
        for (i = 0; i < count; i++) {
            int idx = src[i];
            if ((idx & 0x18) == 8)
                idx += 8;
            else if ((idx & 0x18) == 16)
                idx -= 8;
            dst[4 * i + 0] = clut[4 * idx + 0];
            dst[4 * i + 1] = clut[4 * idx + 1];
            dst[4 * i + 2] = clut[4 * idx + 2];
            dst[4 * i + 3] = clut[4 * idx + 3];
        }
    } else {
        free(dst);
        return 0;
    }

    if (texture->Vram)
        rmUnloadTexture(texture);
    free(texture->Mem);
    if (texture->Clut) {
        free(texture->Clut);
        texture->Clut = NULL;
        texture->VramClut = 0;
    }
    texture->Mem = (u32 *)dst;
    texture->PSM = GS_PSM_CT32;
    return 1;
}

/// Bilinear downscale of a CT32 texture to fit within (maxW, maxH). Never upscales.
static void texDownscaleCT32(GSTEXTURE *texture, int maxW, int maxH)
{
    int sw = texture->Width;
    int sh = texture->Height;
    if (maxW <= 0 || maxH <= 0 || (sw <= maxW && sh <= maxH))
        return;

    int dw = sw;
    int dh = sh;
    if (dw * maxH > maxW * dh) {
        dw = maxW;
        dh = (sh * maxW) / sw;
    } else {
        dh = maxH;
        dw = (sw * maxH) / sh;
    }
    // Keep dimensions >= 4 and even for clean GS page alignment
    dw &= ~1;
    dh &= ~1;
    if (dw < 4)
        dw = 4;
    if (dh < 4)
        dh = 4;
    if (dw >= sw && dh >= sh)
        return;

    size_t dstSize = gsKit_texture_size_ee(dw, dh, GS_PSM_CT32);
    unsigned char *dst = (unsigned char *)memalign(128, dstSize);
    if (!dst)
        return;

    unsigned char *src = (unsigned char *)texture->Mem;
    int y, x;
    for (y = 0; y < dh; y++) {
        int sy_fp = (y * (sh - 1) * 256) / (dh - 1);
        int sy0 = sy_fp >> 8;
        int sy1 = (sy0 + 1 < sh) ? sy0 + 1 : sy0;
        int fy = sy_fp & 255;
        int iy = 256 - fy;

        for (x = 0; x < dw; x++) {
            int sx_fp = (x * (sw - 1) * 256) / (dw - 1);
            int sx0 = sx_fp >> 8;
            int sx1 = (sx0 + 1 < sw) ? sx0 + 1 : sx0;
            int fx = sx_fp & 255;
            int ix = 256 - fx;

            unsigned char *p00 = src + (sy0 * sw + sx0) * 4;
            unsigned char *p10 = src + (sy0 * sw + sx1) * 4;
            unsigned char *p01 = src + (sy1 * sw + sx0) * 4;
            unsigned char *p11 = src + (sy1 * sw + sx1) * 4;

            int w00 = ix * iy;
            int w10 = fx * iy;
            int w01 = ix * fy;
            int w11 = fx * fy;

            unsigned char *out = dst + (y * dw + x) * 4;
            int ch;
            for (ch = 0; ch < 4; ch++)
                out[ch] = (unsigned char)((p00[ch] * w00 + p10[ch] * w10 + p01[ch] * w01 + p11[ch] * w11) >> 16);
        }
    }

    if (texture->Vram)
        rmUnloadTexture(texture);
    free(texture->Mem);
    texture->Mem = (u32 *)dst;
    texture->Width = dw;
    texture->Height = dh;
}

/// Converts a CT32 texture to 16-bit GS_PSM_CT16 (A1B5G5R5) to halve RAM and GS VRAM footprint.
static void texConvertToCT16(GSTEXTURE *texture)
{
    if (!texture || !texture->Mem || texture->PSM != GS_PSM_CT32)
        return;

    int w = texture->Width;
    int h = texture->Height;
    size_t dstSize = gsKit_texture_size_ee(w, h, GS_PSM_CT16);
    u16 *dst = (u16 *)memalign(128, dstSize);
    if (!dst)
        return;

    unsigned char *src = (unsigned char *)texture->Mem;
    int count = w * h;
    int i;
    for (i = 0; i < count; i++) {
        u16 r = (src[4 * i + 0] >> 3) & 0x1F;
        u16 g = (src[4 * i + 1] >> 3) & 0x1F;
        u16 b = (src[4 * i + 2] >> 3) & 0x1F;
        dst[i] = (u16)(r | (g << 5) | (b << 10) | 0x8000);
    }

    if (texture->Vram)
        rmUnloadTexture(texture);
    free(texture->Mem);
    texture->Mem = (u32 *)dst;
    texture->PSM = GS_PSM_CT16;
}

void cacheRoundTextureCorners(GSTEXTURE *texture, int radius)
{
    if (!texture || !texture->Mem || radius <= 0)
        return;

    int w = texture->Width;
    int h = texture->Height;
    if (w < 4 || h < 4)
        return;

    if (!texEnsureCT32(texture))
        return;

    int maxR = (w < h ? w : h) / 2;
    if (radius > maxR)
        radius = maxR;

    // Apply anti-aliased alpha mask to the 4 corner squares (radius x radius)
    unsigned char *px = (unsigned char *)texture->Mem;
    float rf = (float)radius;
    int y, x;
    for (y = 0; y < radius; y++) {
        float dy = rf - ((float)y + 0.5f);
        for (x = 0; x < radius; x++) {
            float dx = rf - ((float)x + 0.5f);
            float dist = sqrtf(dx * dx + dy * dy);
            if (dist <= rf - 0.75f)
                continue;

            float cov = (dist >= rf + 0.25f) ? 0.0f : (rf + 0.25f - dist);
            int coords[4][2] = {
                {x, y},
                {w - 1 - x, y},
                {x, h - 1 - y},
                {w - 1 - x, h - 1 - y},
            };
            int c;
            for (c = 0; c < 4; c++) {
                int idx = (coords[c][1] * w + coords[c][0]) * 4 + 3;
                px[idx] = (unsigned char)(px[idx] * cov);
            }
        }
    }

    size_t texSize = gsKit_texture_size_ee(texture->Width, texture->Height, texture->PSM);
    SyncDCache(texture->Mem, (unsigned char *)texture->Mem + texSize);
    if (texture->Vram)
        rmInvalidateTexture(texture);
}

/// Returns 1 if a CT32 texture contains any transparent/semi-transparent pixel (GS alpha < 0x7E out of 0x80).
static int texHasTransparency(const GSTEXTURE *texture)
{
    if (!texture || !texture->Mem || texture->PSM != GS_PSM_CT32)
        return 0;

    unsigned char *px = (unsigned char *)texture->Mem;
    int count = texture->Width * texture->Height;
    int i;
    for (i = 0; i < count; i++) {
        if (px[4 * i + 3] < 0x7E)
            return 1;
    }
    return 0;
}

void cacheOptimizeTexture(GSTEXTURE *texture, int maxW, int maxH, int use16Bit, int cornerRadius)
{
    if (!texture || !texture->Mem)
        return;

    int needDownscale = (maxW > 0 && maxH > 0 && (texture->Width > maxW || texture->Height > maxH));
    if (!needDownscale && !use16Bit && cornerRadius <= 0)
        return;

    if (!texEnsureCT32(texture))
        return;

    if (needDownscale)
        texDownscaleCT32(texture, maxW, maxH);

    if (cornerRadius > 0) {
        cacheRoundTextureCorners(texture, cornerRadius);
        return; // already synced
    }

    if (use16Bit && !texHasTransparency(texture))
        texConvertToCT16(texture);

    size_t texSize = gsKit_texture_size_ee(texture->Width, texture->Height, texture->PSM);
    SyncDCache(texture->Mem, (unsigned char *)texture->Mem + texSize);
    if (texture->Vram)
        rmInvalidateTexture(texture);
}

// Io handled action...
static void cacheLoadImage(void *data)
{
    load_image_request_t *req = data;

    // Safeguards...
    if (!req || !req->entry || !req->cache)
        return;

    item_list_t *handler = req->list;
    if (!handler)
        return;

    // the cache entry was already reused!
    if (req->cacheUID != req->entry->UID)
        return;

    // seems okay. we can proceed
    GSTEXTURE *texture = &req->entry->texture;
    texFree(texture);

    if (handler->itemGetImage(handler, req->cache->prefix, req->cache->isPrefixRelative, req->value, req->cache->suffix, texture, GS_PSM_CT24) < 0)
        req->entry->lastUsed = 0;
    else {
        cacheOptimizeTexture(texture, req->cache->maxWidth, req->cache->maxHeight, req->cache->use16Bit, req->cache->cornerRadius);
        req->entry->lastUsed = guiFrameId;
    }

    req->entry->qr = NULL;

    free(req);
}

void cacheInit()
{
    ioRegisterHandler(IO_CACHE_LOAD_ART, &cacheLoadImage);
}

void cacheEnd()
{
    // nothing to do... others have to destroy the cache via cacheDestroyCache
}

static void cacheClearItem(cache_entry_t *item, int freeTxt)
{
    if (freeTxt && item->texture.Mem) {
        rmUnloadTexture(&item->texture);
        free(item->texture.Mem);
        if (item->texture.Clut)
            free(item->texture.Clut);
    }

    memset(item, 0, sizeof(cache_entry_t));
    item->texture.Mem = NULL;
    item->texture.Vram = 0;
    item->texture.Clut = NULL;
    item->texture.VramClut = 0;
    item->texture.ClutStorageMode = GS_CLUT_STORAGE_CSM1; // Default
    item->qr = NULL;
    item->lastUsed = -1;
    item->UID = 0;
}

image_cache_t *cacheInitCache(int userId, const char *prefix, int isPrefixRelative, const char *suffix, int count)
{
    image_cache_t *cache = (image_cache_t *)malloc(sizeof(image_cache_t));
    cache->userId = userId;
    cache->count = count;
    cache->prefix = NULL;
    int length;
    if (prefix) {
        length = strlen(prefix) + 1;
        cache->prefix = (char *)malloc(length * sizeof(char));
        memcpy(cache->prefix, prefix, length);
    }
    cache->isPrefixRelative = isPrefixRelative;
    length = strlen(suffix) + 1;
    cache->suffix = (char *)malloc(length * sizeof(char));
    memcpy(cache->suffix, suffix, length);
    cache->nextUID = 1;
    cache->cornerRadius = 0;
    cache->maxWidth = 0;
    cache->maxHeight = 0;
    cache->use16Bit = 0;
    cache->content = (cache_entry_t *)malloc(count * sizeof(cache_entry_t));

    int i;
    for (i = 0; i < count; ++i)
        cacheClearItem(&cache->content[i], 0);

    return cache;
}

void cacheDestroyCache(image_cache_t *cache)
{
    int i;
    for (i = 0; i < cache->count; ++i) {
        cacheClearItem(&cache->content[i], 1);
    }

    free(cache->prefix);
    free(cache->suffix);
    free(cache->content);
    free(cache);
}

GSTEXTURE *cacheGetTexture(image_cache_t *cache, item_list_t *list, int *cacheId, int *UID, char *value)
{
    return cacheGetTextureEx(cache, list, cacheId, UID, value, 0);
}

GSTEXTURE *cacheGetTextureEx(image_cache_t *cache, item_list_t *list, int *cacheId, int *UID, char *value, int flags)
{
    if (*cacheId == -2) {
        return NULL;
    } else if (*cacheId != -1) {
        cache_entry_t *entry = &cache->content[*cacheId];
        if (entry->UID == *UID) {
            if (entry->qr)
                return NULL;
            else if (entry->lastUsed == 0) {
                *cacheId = -2;
                return NULL;
            } else {
                entry->lastUsed = guiFrameId;
                return &entry->texture;
            }
        }

        *cacheId = -1;
    }

    // CACHE_GET_ONLY: never start a new load (used to "touch" already loaded entries so they are not evicted)
    if (flags & CACHE_GET_ONLY)
        return NULL;

    // under the cache pre-delay (to avoid filling cache while moving around)
    // CACHE_GET_FORCE (look-ahead preloading) intentionally ignores it
    if (!(flags & CACHE_GET_FORCE) && guiInactiveFrames < list->delay)
        return NULL;

    cache_entry_t *currEntry, *oldestEntry = NULL;
    int i, rtime = guiFrameId;

    for (i = 0; i < cache->count; i++) {
        currEntry = &cache->content[i];
        if ((!currEntry->qr) && (currEntry->lastUsed < rtime)) {
            oldestEntry = currEntry;
            rtime = currEntry->lastUsed;
            *cacheId = i;
        }
    }

    if (oldestEntry) {
        load_image_request_t *req = malloc(sizeof(load_image_request_t) + strlen(value) + 1);
        req->cache = cache;
        req->entry = oldestEntry;
        req->list = list;
        req->value = (char *)req + sizeof(load_image_request_t);
        strcpy(req->value, value);
        req->cacheUID = cache->nextUID;

        cacheClearItem(oldestEntry, 1);
        oldestEntry->qr = req;
        oldestEntry->UID = cache->nextUID;

        *UID = cache->nextUID++;

        ioPutRequest(IO_CACHE_LOAD_ART, req);
    }

    return NULL;
}
