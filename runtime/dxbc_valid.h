#pragma once
#include <stdint.h>
#include <string.h>
static uint32_t dxbc_word(const unsigned char *p) {
    uint32_t v;
    memcpy(&v,p,4);
    return v;
}
/* Validate offsets and token lengths before handing cached bytecode to the driver. */
static int dxbc_valid(const void *data, size_t size, unsigned expected) {
    const unsigned char *p = data;
    if (!p || size < 36 || memcmp(p,"DXBC",4) || dxbc_word(p+24) != size) return 0;
    uint32_t count = dxbc_word(p+28);
    if (!count || count > (size-32)/4) return 0;
    int found = 0;
    for (size_t i=0; i<count; i++) {
        size_t pos = dxbc_word(p+32+i*4);
        if (pos < 32+4*(size_t)count || pos > size-8) return 0;
        size_t len = dxbc_word(p+pos+4);
        if (len > size-pos-8) return 0;
        if (!memcmp(p+pos,"SHEX",4) || !memcmp(p+pos,"SHDR",4)) {
            if (found || len < 8 || len%4 || dxbc_word(p+pos+12) != len/4) return 0;
            if ((dxbc_word(p+pos+8)>>16) != expected) return 0;
            found = 1;
        }
    }
    return found;
}
