#ifndef T1_TYPES_GPUCPU_H
#define T1_TYPES_GPUCPU_H

#include "T1_stdint.h"
#include "T1_types_public_gpucpu.h"

typedef struct
{
    uint32_t timestamp;
    uint32_t padding[3];
} T1GPUFrameConsts;

#endif // T1_TYPES_GPUCPU_H
