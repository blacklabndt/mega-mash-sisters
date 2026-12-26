/* The game's "window" on the PS4: the TV, 1920 x 1080 at 60 Hz, through VideoOut. DXVK presents
 * there with its PS4 window system (the port's DXVK, patches/dxvk-ps4.patch: any HWND is the
 * screen; the swapchain is the port's port/ps4_vk_wsi.cpp). There is no keyboard; the pads are
 * hle_pad.c's (its PS4 backend). The main thread has no events to run: it waits, and prints the
 * status when asked to. */
#include <stdio.h>
#include <stdlib.h>

#include <windows.h>

#include "../display.h"

#define SCREEN ((void *)(uintptr_t)1)   /* (the HWND every swap chain is made for) */

SHORT GetAsyncKeyState(int vk) { (void)vk; return 0; }
HWND GetForegroundWindow(void) { return (HWND)SCREEN; }
void *rt_window(void) { return SCREEN; }

int rt_window_init(void) {
    setenv("DXVK_WSI_DRIVER", "PS4", 1);
#if defined(SSBU_OUTPUT_4K)
    display_note_size(3840,2160);
    display_note_refresh(60);
    fprintf(stderr,"[gfx] requested screen: 3840x2160 at 60 Hz (VideoOut)\n");
#elif defined(SSBU_OUTPUT_1440)
    display_note_size(2560,1440);
    display_note_refresh(60);
    fprintf(stderr,"[gfx] requested screen: 2560x1440 at 60 Hz (VideoOut)\n");
#else
    display_note_size(1920, 1080);
    display_note_refresh(60);
    fprintf(stderr, "[gfx] the screen: 1920x1080 at 60 Hz (VideoOut)\n");
#endif
    return 1;
}

/* Runs on the main thread for good. `status` is called every `every` seconds (0: never). */
void rt_window_loop(int every, void (*status)(void)) {
    for (;;) {
        Sleep(every > 0 ? (DWORD)every * 1000 : 1000);
        if (every > 0 && status) status();
    }
}
