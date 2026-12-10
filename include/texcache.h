#ifndef __TEX_CACHE_H
#define __TEX_CACHE_H

#include "include/iosupport.h"

/// A single cache entry...
typedef struct
{
    GSTEXTURE texture;

    // NULL not queued, otherwise queue request record
    void *qr;

    // frame counter the icon was used the last time - oldest get rewritten first in case new icon is requested and cache is full. negative numbers mean
    // slot is free and can be used right now
    int lastUsed;

    int UID;
} cache_entry_t;


/// One texture cache instance
typedef struct
{
    /// User specified ID, not used in any way by the cache code (not even initialized!)
    int userId;

    /// count of entries (copy of the requested cache size upon cache initialization)
    int count;

    /// directory prefix for this cache (if any)
    char *prefix;
    int isPrefixRelative;
    char *suffix;

    int nextUID;

    /// Optional rounded corner radius (in texture pixels, 0 = sharp corners)
    int cornerRadius;
    /// Optional max dimensions in RAM/VRAM (0 = keep original; only downscales, never upscales)
    int maxWidth;
    int maxHeight;
    /// Non-zero converts opaque textures to 16-bit CT16 (halves VRAM and RAM usage)
    int use16Bit;

    /// the cache entries itself
    cache_entry_t *content;
} image_cache_t;

/** Initializes the cache subsystem.
 */
void cacheInit();

/** Terminates the cache. Does nothing currently. Users of this code have to destroy caches via cacheDestroyCache
 */
void cacheEnd();

/** Initializes a single cache
 */
image_cache_t *cacheInitCache(int userId, const char *prefix, int isPrefixRelative, const char *suffix, int count);

/** Destroys a given cache (unallocates all memory stored there, disconnects the pixmaps from the usage points).
 */
void cacheDestroyCache(image_cache_t *cache);

GSTEXTURE *cacheGetTexture(image_cache_t *cache, item_list_t *list, int *cacheId, int *UID, char *value);

/// Flags for cacheGetTextureEx
#define CACHE_GET_ONLY  0x01 ///< only return an already loaded texture (refreshes its LRU stamp), never queue a load
#define CACHE_GET_FORCE 0x02 ///< queue the load right away, ignoring the "inactive frames" delay (preloading)

GSTEXTURE *cacheGetTextureEx(image_cache_t *cache, item_list_t *list, int *cacheId, int *UID, char *value, int flags);

/// Applies anti-aliased transparent rounded corners to a texture in RAM (converts CT24/T8/T4 to CT32 if needed).
void cacheRoundTextureCorners(GSTEXTURE *texture, int radius);

/// Optimizes a loaded texture in RAM (before VRAM upload): downscales only if larger than maxW/maxH,
/// optionally bakes rounded corners, and optionally converts opaque textures to 16-bit CT16.
void cacheOptimizeTexture(GSTEXTURE *texture, int maxW, int maxH, int use16Bit, int cornerRadius);

#endif
