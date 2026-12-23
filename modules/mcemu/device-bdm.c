/*
   Copyright 2006-2008, Romz
   Copyright 2010, Polo
   Licenced under Academic Free License version 3.0
   Review OpenUsbLd README & LICENSE files for further details.
   */

#include "mcemu.h"

static int transferPage(int slot, void *buf, u32 page, int write)
{
    if ((unsigned int)slot >= MCEMU_PORTS)
        return 0;

    const McImageSpec *card = &vmcSpec[slot];
    if (!card->active || page >= card->cspec.CardSize || card->map.count > VMC_MAX_FRAGS)
        return 0;

    // The launcher verifies one 512-byte sector per page. Follow file order,
    // including when the next fragment lies earlier on the disk.
    for (u32 i = 0; i < card->map.count; i++) {
        const bd_fragment_t *frag = &card->map.frags[i];
        if (page < frag->count) {
            u64 lba = frag->sector + page;
            int result = write ? bdm_writeSector(lba, 1, buf) : bdm_readSector(lba, 1, buf);
            return result == 1;
        }
        page -= frag->count;
    }
    return 0;
}

int DeviceWritePage(int mc_num, void *buf, u32 page_num)
{
    return transferPage(mc_num, buf, page_num, 1);
}

int DeviceReadPage(int mc_num, void *buf, u32 page_num)
{
    return transferPage(mc_num, buf, page_num, 0);
}

void DeviceShutdown(void)
{
}
