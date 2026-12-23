#ifndef MCEMU_BDM_MAP_H
#define MCEMU_BDM_MAP_H

#include <usbhdfsd-common.h>

// Shared by the EE launcher and the IOP BDM memory card driver.
#define VMC_MAX_FRAGS 64

typedef struct
{
    u32 count;
    bd_fragment_t frags[VMC_MAX_FRAGS];
} bdm_vmc_map_t;

#endif
