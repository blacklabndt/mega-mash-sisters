/* PS5 frame generation and Native AA: the settings menu's two rows (gpu_menu.c's ps5_menu_* hooks, weak there) and the
 * delay buffer's present. Included by gpu_d3d11.c only, after layer.h. The menu runs inside a present, with the
 * renderer's lock. Both are saved in display.ini and taken up again at the next start (layer.h's lm_restore). */
#ifndef PS5_FG_LAYER_MENU_H
#define PS5_FG_LAYER_MENU_H
extern unsigned menu56_aa_cost(void);   /* (the bridge) the AA resolve's GPU time, us; 0 not measured */
static int menu_rate_ok(const Menu56Stats *s){return s->rate_mhz>=119000&&s->rate_mhz<=121000;}

/* change: turn it on or off first; value: what the row says; 1: the row is shown */
#if PS5_FRAME_GEN+0
int ps5_menu_frame_generation(int change,char *value,size_t size);
int ps5_menu_frame_generation(int change,char *value,size_t size){
    if(change){
        fg_toggle(&fg_state);lm_taken=rt_now_ns();
        settings_ini_set(display_ini_path(),NULL,LM_KEY_FG,fg_state.requested?"on":"off");
    }
    Menu56Stats s;menu56_stats(&s);
    const char *why=s.reason?s.reason:"";
    if(!fg_state.requested)snprintf(value,size,"Off");
    else if(s.failed)snprintf(value,size,"On - stopped after an error: close and start the game again");
    else if(!menu_rate_ok(&s))snprintf(value,size,"On - needs a 120 Hz screen");
    else if(!s.latched||!s.play_fg)snprintf(value,size,"On - starts when you close this menu");
    else if(s.gen_pct>=1)snprintf(value,size,"On - %.0f fps shown",s.shown_fps);
    else if(!strcmp(why,"Native (timing)"))snprintf(value,size,"On - no time left for extra frames");
    else snprintf(value,size,"On - waiting for a match");
    return 1;
}
#endif
/* dir: 1 the next resolution, -1 the one before, 0 none; saved, and drawn at from the next start (gpu_d3d11.c scale_wanted) */
int ps5_menu_resolution(int dir,char *value,size_t size);
int ps5_menu_resolution(int dir,char *value,size_t size){
    int now=display_resolution(),want=display_resolution_saved();
    if(dir){
        want=ps5_resolution_step(want,dir);
        display_set_resolution(want);
        int saved=settings_ini_set(display_ini_path(),NULL,"resolution",PS5_RESOLUTION[want].value);   /* (in the file when it returns) */
        char how[80],back[24]="";
        int there=settings_ini_get(display_ini_path(),NULL,"resolution",back,sizeof back);
        fprintf(stderr,"[settings] resolution %s in %s: \"%s\"\n",saved&&there&&!strcmp(back,PS5_RESOLUTION[want].value)?"saved":"NOT saved",display_ini_path(),there?back:"");
        ps5_resolution_scaling(how,sizeof how,PS5_RESOLUTION[want].w,PS5_RESOLUTION[want].h,menu56_out_w,menu56_out_h,
                               fsr_selected()&&(fsr_cb||now==PS5_RESOLUTION_4K),display_fsr_sharpness());
        fprintf(stderr,"[settings] resolution = %ux%u (render), output %ux%u, scaling = %s (from the menu, saved: from the next start; %ux%u until then)\n",
                PS5_RESOLUTION[want].w,PS5_RESOLUTION[want].h,menu56_out_w,menu56_out_h,how,lm_w,lm_h);
    }
    snprintf(value,size,"%s%s",PS5_RESOLUTION[want].name,want!=now?" - after closing and starting the game again":"");
    return 1;
}
#ifdef PS5_NATIVE_AA
int ps5_menu_native_aa(int change,char *value,size_t size);
int ps5_menu_native_aa(int change,char *value,size_t size){
    if(lm_small()){snprintf(value,size,"Off - needs the resolution %s",PS5_RESOLUTION[PS5_RESOLUTION_4K].name);return 1;}   /* (the saved choice stays) */
    if(change){
        aa_requested=!aa_requested;
        settings_ini_set(display_ini_path(),NULL,LM_KEY_AA,aa_requested?"on":"off");
    }
    Menu56Stats s;menu56_stats(&s);
    unsigned us=menu56_aa_cost();
    if(!aa_requested)snprintf(value,size,"Off");
    else if(s.failed||s.aa_failed)snprintf(value,size,"On - stopped after an error: close and start the game again");
    else if(!menu_rate_ok(&s))snprintf(value,size,"On - needs a 120 Hz screen");
    else if(!s.latched||!s.play_aa_on)snprintf(value,size,"On - starts when you close this menu");
    else if(!s.play_aa)snprintf(value,size,"On - waiting for a match");
    else if(us)snprintf(value,size,"On - %.1f ms",us/1000.0);
    else snprintf(value,size,"On");
    return 1;
}
#endif

/* ---- the delay buffer ----
 * In heavy scenes the interpolation ends after its midpoint: the picture shown is then the one before (lag_image), so that
 * the generated one between the two has a refresh more. fg_present_begin: 1 if this present shows lag_image. */
static struct {u64 guest;unsigned next;int reset;} lag_now;
static int fg_present_begin(u64 guest,const Surface *src,unsigned out_w,unsigned out_h){
    int phase_ok=lm_armed()&&(!aa_requested||(!aa_error&&fsr_display_rate()>=119000&&fsr_display_rate()<=121000))&&src&&src->hw==lm_w&&src->hh==lm_h&&final_tex&&final_srv&&final_w==lm_w&&final_h==lm_h;
    int dbuf_reset=!phase_ok||lm.frame-completed>4||dbuf_mode!=(unsigned)!!aa_requested;
    int idle_out=0;
#ifndef PS5_NO_LAGIDLE
    idle_out=lag_idle_due(shown)&&!sent_guest;
    if(idle_out){lag_idle_releases++;lag_idle=0;lag_off=1;lag_off_quick=0;}
#endif
    if(dbuf_reset||idle_out||(lag_active&&dbuf_exit&&!sent_guest)){
        if(lag_active)dbuf_stops++;
        lag_active=0;lag_request=0;lag_serial=0;lag_streak=0;
        dbuf_clean=dbuf_exit=0;dbuf_saved=0;
    }
    dbuf_mode=!!aa_requested;
    int buffered=lag_active;
    menu56_held=buffered;
    lat53_held=buffered;
    menu56_out_w=out_w;menu56_out_h=out_h;
    if(src){menu56_game_w=src->hw;menu56_game_h=src->hh;}
    u64 old_guest=lag_guest;
    unsigned next_serial=0;
    scanEpoch24=lm_epoch();scanGuest24=guest;seen24=sequence;
    if(phase_ok&&(lag_active||lag_request))for(int j=0;j<3;j++)
        if(slots_fg[j].guest==guest&&lm.frame-slots_fg[j].stamp<=2)next_serial=slots_fg[j].serial;
    if(!lag_active&&lag_request&&next_serial&&(!aa_requested||(aa_active&&lm.pair.have_history))&&lag_prepare()){
        lag_active=1;lag_request=0;lag_start++;
    }
    lm_real(buffered?old_guest:guest);
    if(!(lm.frame%300))fprintf(stderr,"[lag] frame=%u active=%u starts=%u buffered=%u failed=%u\n",lm.frame,lag_active,lag_start,lag_frames,lag_bad);
    lag_now.guest=guest;lag_now.next=next_serial;lag_now.reset=dbuf_reset;
    return buffered;
}
/* (the window's picture is drawn) the new picture into the buffer, for the next present */
static void fg_present_end(int buffered,u64 request,u64 entry){
    u64 guest=lag_now.guest;unsigned next_serial=lag_now.next;
    if(lag_active){
        u64 t=rt_now_ns();
        if(buffered&&dbuf_saved&&t>dbuf_saved){
            u64 span=t-dbuf_saved;
            dbuf_samples++;dbuf_total+=span;
            if(span>dbuf_max)dbuf_max=span;
        }
        dbuf_saved=t;
    }
    if(!(lm.frame%300)){
        fprintf(stderr,"[dbuf] frame=%u aa=%u buffered=%u exits=%u samples=%u sum_us=%llu max_us=%llu\n",lm.frame,dbuf_mode,(unsigned)buffered,dbuf_stops,dbuf_samples,(unsigned long long)(dbuf_total/1000),(unsigned long long)(dbuf_max/1000));
        fprintf(stderr,"[dbuf-claim] frame=%u seen=%u rescheduled=%u issued=%u delivered=%u\n",lm.frame,dbuf_seen,dbuf_rescheduled,dbuf_issued,dbuf_delivered);
        dbuf_samples=0;dbuf_total=dbuf_max=0;
    }
    u64 copy41=rt_now_ns();
    if(lag_active)ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource*)lag_image,(ID3D11Resource*)final_tex);
    event37(pick37(1),154,lag_active,copy41,rt_now_ns(),lm_epoch(),request,entry);
    if(lag_active){
        lag_guest=guest;lag_serial=buffered?next_serial:0;lag_epoch=lm_epoch();lag_frames++;
        copyEpoch24=lag_epoch;copyTime24=rt_now_ns();chosen24=next_serial;
    }
    event37(pick37(1),145,lag_active+2*buffered+4*lag_request+8*lag_now.reset+16*dbuf_exit,rt_now_ns(),lm_epoch(),next_serial,lag_serial,lm.frame);
    __atomic_store_n(&lag_published,lag_active,__ATOMIC_RELEASE);
    if(!(lm.frame%300))fprintf(stderr,"[snapshot] frame=%u retry=%u mismatch=%u\n",lm.frame,lag_retry,lag_mismatch);
}

/* ---- the draw's hooks ---- */
static int fg_scene_draw(const Surface *c,const Surface *z,const D3D11_VIEWPORT *vp){   /* the scene's own pass, camera known, HUD not begun */
    return lm.found&&!lm.dispatched&&z&&z->guest==lm.z&&c&&c->format==0xd1&&vp->Width==(float)lm_w&&vp->Height==(float)lm_h;   /* (for AA only) */
}
static void fg_draw_viewport(const Surface *c,const Surface *z,D3D11_VIEWPORT *vp){   /* AA's jitter, before the viewport is set */
    if(!fg_scene_draw(c,z,vp))return;
    if(d_pending)d_try();
    if(aa_live){vp->TopLeftX-=aa_x;vp->TopLeftY-=aa_y;aa_shift++;}
}
/* (everything is bound) the frame's camera, the jitter of the draw it was found in, the HUD's start */
static void fg_draw_begin(int minus_one,float zmin,float zmax,Surface *c,Surface *z,u64 va,unsigned bytes,int depth,int blend,const D3D11_VIEWPORT *vp){
    cost_step("camera");
    lm_view(minus_one,zmin,zmax,c,z,va,bytes);
    if(depth&&fg_scene_draw(c,z,vp)){
        if(d_pending)d_try();
        if(aa_live&&aa_begin_shift==aa_shift){
            D3D11_VIEWPORT shifted=*vp;
            shifted.TopLeftX-=aa_x;shifted.TopLeftY-=aa_y;
            ID3D11DeviceContext_RSSetViewports(ctx,1,&shifted);cur.vp=shifted;aa_shift++;
        }
    }
    cost_step("motion");
    lm_before(c,blend,z&&depth);
    draw41=0;
}
static void fg_draw_end(Surface **rts,const Surface *z,int depth,int blend,unsigned count){
    if(count==3&&rts[0]&&rts[0]->hw==lm_w&&rts[0]->hh==lm_h&&!blend){draw41=rt_now_ns();following42=latest42();}
    cost_step("finish");
    lm_after(rts,blend,z&&depth,count);
}
#endif
