/*
  Copyright 2009-2010, jimmikaelkael
  Licenced under Academic Free License version 3.0
  Review Open PS2 Loader README & LICENSE files for further details.
*/

#include "internal.h"

#define MAX_PATH_ENTRY 128
#define MAX_DIR_DEPTH 6
#define MAX_DIR_ENTRY 64

static void cdvdman_trimspaces(char *str);
static struct dirTocEntry *cdvdman_locatefile(const char *name, int layer);
static int cdvdman_findfile(sceCdlFILE *pcd_file, const char *name, int layer);

// The max lsn/sectors available based on value retrieved from iso. Used for out of bounds checking. Only check if value non zero.
u32 mediaLsnCount;

typedef struct
{
    u32 rootDirtocLBA;
    u32 rootDirtocLength;
} layer_info_t;

static layer_info_t layer_info[2];

typedef struct {
    u16 parent;
    u32 lbn;
    char name[32];
} path_entry_t;

static path_entry_t path_cache[MAX_PATH_ENTRY];
static u32 path_table_lba[2];
static u16 path_table_len;
static int path_cache_layer = -1;

//-------------------------------------------------------------------------
static void cdvdman_trimspaces(char *str)
{
    int i, len;
    char *p;

    len = strlen(str);
    if (len == 0)
        return;

    for (i = len - 1; i != -1; i--) {
        p = &str[i];
        if ((*p != 0x20) && (*p != 0x2e))
            break;
        *p = 0;
    }
}

static int cdvdman_finddir(const char *name, u16 parent)
{
    int i;
    for (i = 0; i < path_table_len; i++) {
        if ((path_cache[i].parent == parent) && (strcmp(path_cache[i].name, name) == 0)) {
            return i + 1;
        }
    }

    DPRINTF("cdvdman_finddir %s not found\n", name);

    return -1;
}

static void cdvdman_cache_path_table(int layer)
{
    u8 *p, *sector_end;
    u8 di_len, name_len;
    u32 lba;
    int i;

    path_table_len = 0;
    path_cache_layer = -1;

    lba = path_table_lba[layer];

    if (lba == 0) {
        return;
    }

    if (sceCdRead(lba, 1, cdvdman_buf, NULL) == 0) {
        DPRINTF("cdvdman_cache_path_table unable to read path table LBA on layer %d\n", layer);
        return;
    }
    sceCdSync(0);

    p = cdvdman_buf;
    sector_end = cdvdman_buf + 2048;
    for (i = 0 ; i < MAX_PATH_ENTRY; i++) {
        if (p >= sector_end) {
            break;
        }

        di_len = *p;

        if (di_len == 0u) {
            break;
        }

        if (p + 8 + di_len > sector_end) {
            break;
        }

        name_len = di_len > 31 ? 31 : di_len;

        memcpy(&(path_cache[i].lbn), &p[0x02], 4);
        memcpy(&(path_cache[i].parent), &p[0x06], 2);

        memcpy(path_cache[i].name, &p[0x08], name_len);
        path_cache[i].name[name_len] = '\0';

        p += 8 + di_len + (di_len & 1);

    }

    path_table_len = i;
    path_cache_layer = i > 0 ? layer : -1; // Force to rebuild cache if empty
}

//-------------------------------------------------------------------------
static struct dirTocEntry *cdvdman_locatefile(const char *name, int layer)
{
    const char *p, *slash;
    int parent;
    u32 lbn;
    int dir_depth;
    int tocPos;
    int dir_entry;
    char curdir[32];
    char filename[15];
    struct dirTocEntry *tocEntryPointer;

    if (path_cache_layer != layer) {
        DPRINTF("cdvdman_locatefile unable to locate %s: wrong layer in cache\n", name);
        return NULL;
    }

    if (path_table_len == 0) {
        DPRINTF("cdvdman_locatefile unable to locate %s: path table cache is empty\n", name);
        return NULL;
    }

    if (name[0] != '\\') {
        DPRINTF("cdvdman_locatefile unable to locate %s: does not start with \\\n", name);
        return NULL; // Invalid path
    }

    // Look for the directory entry in the cache
    // Note: parent is defined as 1-based by ISO9660
    p = name + 1;
    parent = 0x1;
    dir_depth = 0;
    do {
        slash = strchr(p, '\\');

        if (slash != NULL) {
            if (dir_depth >= MAX_DIR_DEPTH) {
                DPRINTF("cdvdman_locatefile max depth reached: %s\n", name);
                return NULL;
            }

            int len = slash - p;
            if (len > 31) {
                parent = -1;
                break;
            }

            strncpy(curdir, p, len);
            curdir[len] = 0;

            parent = cdvdman_finddir(curdir, (u16)parent);
            p = slash + 1;
        }

        dir_depth++;
    } while ((parent >= 0) && (slash != NULL));

    if (parent < 0) {
        DPRINTF("cdvdman_locatefile %s dir not found\n", name);
        return NULL;
    }

    if ((p[0] == '\0') && (parent == 1)) {
        DPRINTF("cdvdman_locatefile unable to locate %s: invalid path\n", name);
        return NULL; // Invalid path
    }

    lbn = path_cache[parent-1].lbn;
    if ((layer != 0) && !(cdvdman_settings.common.flags & IOPCORE_COMPAT_EMU_DVDDL)) {
        int on_dual;
        u32 layer1_start;
        sceCdReadDvdDualInfo(&on_dual, (unsigned int *)&layer1_start);
        lbn += layer1_start;
    }

    if (sceCdRead(lbn, 1, cdvdman_buf, NULL) == 0) {
        return NULL;
    }

    sceCdSync(0);

    DPRINTF("cdvdman_locatefile tocLBA read done\n");

    tocPos = 0;
    dir_entry = 0;
    do {
        tocEntryPointer = (struct dirTocEntry *)&cdvdman_buf[tocPos];

        if (tocEntryPointer->length == 0) {
            break;
        }

        int filename_len = tocEntryPointer->filenameLength > 14 ? 14 : tocEntryPointer->filenameLength;
        if (tocPos + offsetof(struct dirTocEntry, filename) + filename_len > 2048) {
            break;
        }

        if (filename_len) {
            strncpy(filename, tocEntryPointer->filename, filename_len); // copy filename
            filename[filename_len] = 0;

            if (!strncmp(p, filename, 12)) {
                DPRINTF("cdvdman_locatefile found file! LBA=%d size=%d\n", (int)tocEntryPointer->fileLBA, (int)tocEntryPointer->fileSize);
                return tocEntryPointer;
            }
        }

        tocPos += (tocEntryPointer->length << 16) >> 16;
        dir_entry++;

    } while ((tocPos < 2016) && (dir_entry < MAX_DIR_ENTRY));

    DPRINTF("cdvdman_locatefile %s file not found\n", name);

    return NULL;
}

//-------------------------------------------------------------------------
static int cdvdman_findfile(sceCdlFILE *pcdfile, const char *name, int layer)
{
    static char cdvdman_filepath[256];
    u32 lsn;
    struct dirTocEntry *tocEntryPointer;
    layer_info_t *pLayerInfo;

    cdvdman_init();

    if (cdvdman_settings.common.flags & IOPCORE_COMPAT_EMU_DVDDL)
        layer = 0;
    pLayerInfo = (layer != 0) ? &layer_info[1] : &layer_info[0]; // SCE CDVDMAN simply treats a non-zero value as a signal for the 2nd layer.

    WaitSema(cdvdman_searchfilesema);

    DPRINTF("cdvdman_findfile %s layer%d\n", name, layer);

    strncpy(cdvdman_filepath, name, sizeof(cdvdman_filepath));
    cdvdman_filepath[sizeof(cdvdman_filepath) - 1] = '\0';
    cdvdman_trimspaces(cdvdman_filepath);

    DPRINTF("cdvdman_findfile cdvdman_filepath=%s\n", cdvdman_filepath);

    if (pLayerInfo->rootDirtocLBA == 0) {
        SignalSema(cdvdman_searchfilesema);
        return 0;
    }

    if (!!layer != path_cache_layer) {
        cdvdman_cache_path_table(!!layer);
    }

    tocEntryPointer = cdvdman_locatefile(cdvdman_filepath, !!layer);
    if (tocEntryPointer == NULL) {
        SignalSema(cdvdman_searchfilesema);
        return 0;
    }

    lsn = tocEntryPointer->fileLBA;
    if (layer) {
        sceCdReadDvdDualInfo((int *)&pcdfile->lsn, (unsigned int *)&pcdfile->size);
        lsn += pcdfile->size;
    }

    pcdfile->lsn = lsn;
    // Skip Videos: Apply 0 (zero) filesize to PSS videos
    if ((cdvdman_settings.common.flags & IOPCORE_COMPAT_0_SKIP_VIDEOS) &&
        (strlen(cdvdman_filepath) >= 6) &&
        ((!strncmp(&cdvdman_filepath[strlen(cdvdman_filepath) - 6], ".PSS", 4)) ||
         (!strncmp(&cdvdman_filepath[strlen(cdvdman_filepath) - 6], ".pss", 4))))
        pcdfile->size = 0;
    else
        pcdfile->size = tocEntryPointer->fileSize;

    u8 filename_len = tocEntryPointer->filenameLength > (sizeof(pcdfile->name) - 1) ?
                      sizeof(pcdfile->name) - 1 : tocEntryPointer->filenameLength;
    memcpy(pcdfile->name, tocEntryPointer->filename, filename_len);
    pcdfile->name[filename_len] = '\0';

    DPRINTF("cdvdman_findfile found %s\n", name);

    SignalSema(cdvdman_searchfilesema);

    return 1;
}

//-------------------------------------------------------------------------
int sceCdSearchFile(sceCdlFILE *pcd_file, const char *name)
{
    DPRINTF("sceCdSearchFile %s\n", name);

    return cdvdman_findfile(pcd_file, name, 0);
}

//-------------------------------------------------------------------------
int sceCdLayerSearchFile(sceCdlFILE *fp, const char *name, int layer)
{
    DPRINTF("sceCdLayerSearchFile %s\n", name);

    return cdvdman_findfile(fp, name, layer);
}

void cdvdman_searchfile_init(void)
{
    path_cache_layer = -1;

    // Read the volume descriptor
    sceCdRead(16, 1, cdvdman_buf, NULL);
    sceCdSync(0);

    struct dirTocEntry *tocEntryPointer = (struct dirTocEntry *)&cdvdman_buf[0x9c];
    layer_info[0].rootDirtocLBA = tocEntryPointer->fileLBA;
    layer_info[0].rootDirtocLength = tocEntryPointer->fileSize;

    // PVD Volume Space Size field
    mediaLsnCount = *(u32 *)&cdvdman_buf[0x50];
    DPRINTF("cdvdman_searchfile_init mediaLsnCount=%d\n", mediaLsnCount);

    // Path table LBA
    switch(cdvdman_settings.common.media) {
        // CD
        case SCECdPSCD:
        case SCECdPSCDDA:
        case SCECdPS2CD:
        case SCECdPS2CDDA:
            path_table_lba[0] = *(u32*)&cdvdman_buf[0x8c];
            break;
        default: // Assume DVD
            path_table_lba[0] = 257; // Fixed value by Sony
            break;
    }

    path_table_lba[1] = 0;

    // DVD DL support
    if (!(cdvdman_settings.common.flags & IOPCORE_COMPAT_EMU_DVDDL)) {
        int on_dual;
        u32 layer1_start;
        sceCdReadDvdDualInfo(&on_dual, (unsigned int *)&layer1_start);
        if (on_dual) {
            u32 lsn0 = mediaLsnCount;
            // So that CdRead below can read more than first layer.
            mediaLsnCount = 0;
            sceCdRead(layer1_start + 16, 1, cdvdman_buf, NULL);
            sceCdSync(0);
            tocEntryPointer = (struct dirTocEntry *)&cdvdman_buf[0x9c];
            layer_info[1].rootDirtocLBA = layer1_start + tocEntryPointer->fileLBA;
            layer_info[1].rootDirtocLength = tocEntryPointer->fileSize;

            u32 lsn1 = *(u32 *)&cdvdman_buf[0x50];
            DPRINTF("cdvdman_searchfile_init DVD9 L0 mediaLsnCount=%d \n", lsn0);
            DPRINTF("cdvdman_searchfile_init DVD9 L1 mediaLsnCount=%d \n", lsn1);
            mediaLsnCount = lsn0 + lsn1 - 16;
            DPRINTF("cdvdman_searchfile_init DVD9 mediaLsnCount=%d\n", mediaLsnCount);

            // Path table LBA (L1)
            path_table_lba[1] = layer1_start + 257; // Fixed value by Sony
        }
    }

    // The PVD Volume Space Size only describes the ISO9660 volume, not the whole disc.
    // Badly mastered discs (e.g. SLES_533.98) keep data past the end of the volume and
    // read it by raw LBA, which works on real hardware. Prefer the real media sector
    // count measured by the loader whenever it was provided.
    if (cdvdman_settings.common.mediaLsnCount) {
        mediaLsnCount = cdvdman_settings.common.mediaLsnCount;
        DPRINTF("cdvdman_searchfile_init loader-provided mediaLsnCount=%d\n", mediaLsnCount);
    }
}
