#pragma once
#include <time.h>
static inline long ps5_standard_seconds_west(void) {
    struct tm local = {0};
    local.tm_year = 100;
    local.tm_mday = 1;
    local.tm_isdst = 0;
    return (long)(mktime(&local) - (time_t)946684800);
}
#define timezone ps5_standard_seconds_west()
#include "../../linux/include/windows.h"
#undef timezone
