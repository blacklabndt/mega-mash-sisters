/* PS4: glibc's backtrace, from the unwinder (runtime/ps4/platform.c: _Unwind_Backtrace). */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
int backtrace(void **frames, int max);
#ifdef __cplusplus
}
#endif
