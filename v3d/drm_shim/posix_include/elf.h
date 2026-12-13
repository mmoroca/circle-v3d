#ifndef _CIRCLE_V3D_POSIX_ELF_H
#define _CIRCLE_V3D_POSIX_ELF_H
#include <stdint.h>
#define AT_NULL   0
#define AT_HWCAP  16
#define AT_HWCAP2 26
typedef struct {
    uint64_t a_type;
    union { uint64_t a_val; } a_un;
} Elf64_auxv_t;
#endif
