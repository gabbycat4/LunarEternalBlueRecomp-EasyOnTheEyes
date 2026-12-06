/* See lunar_pad.h. PS3 layouts and the "last pressed plays" rule come from Warriors of the
 * Eternal Sun (segagenesisrecomp/runner/gamepad.c, branch wotes), tested there with an
 * official PS3 pad over USB and Bluetooth next to a PS4 pad. */
#include "lunar_pad.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LP_MAX 8
static SDL_GameController *s_pad[LP_MAX];
static SDL_JoystickID s_jid[LP_MAX];
static int s_active = -1;

static int name_has(const char *name, const char *needle)
{
    if (!name || !needle) return 0;
    size_t n = strlen(needle);
    for (const char *p = name; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == n) return 1;
    }
    return 0;
}
static int looks_like_ps3(const char *name)
{
    if (!name || name_has(name, "motion sensors")) return 0;   /* hid-sony's accelerometer device */
    return name_has(name, "playstation(r)3") || name_has(name, "playstation 3") ||
           name_has(name, "ps3") || name_has(name, "sixaxis") || name_has(name, "dualshock 3") ||
           name_has(name, "dualshock3") || name_has(name, "shanwan") || name_has(name, "gasia");
}
static void describe_joystick(int index, const char *why)
{
    char guid[64];
    SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(index), guid, (int)sizeof guid);
    const char *name = SDL_JoystickNameForIndex(index);
    int gc = SDL_IsGameController(index);
    fprintf(stderr, "[gamepad] %s joystick %d: \"%s\" guid=%s %s\n", why, index,
            name ? name : "?", guid, gc ? "-> game controller" : "-> no controller mapping");
    if (gc) {
        char *m = SDL_GameControllerMappingForDeviceIndex(index);
        if (m) { fprintf(stderr, "[gamepad]   mapping: %.240s\n", m); SDL_free(m); }
    }
}
/* A PS3 pad without an SDL mapping: build one from its layout. */
static int ps3_fallback_mapping(int index)
{
    if (SDL_IsGameController(index)) return 0;
    const char *name = SDL_JoystickNameForIndex(index);
    if (!looks_like_ps3(name)) return 0;
    SDL_Joystick *j = SDL_JoystickOpen(index);
    if (!j) return 0;
    int nb = SDL_JoystickNumButtons(j), na = SDL_JoystickNumAxes(j), nh = SDL_JoystickNumHats(j);
    SDL_JoystickClose(j);
    char guid[64];
    SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(index), guid, (int)sizeof guid);
    char map[640];
    const char *layout;
    if (nb >= 17 && nh == 0) {          /* Linux hid-sony (kernel 4.x+): evdev order */
        layout = "kernel";
        snprintf(map, sizeof map,
                 "%s,PS3 Controller,a:b0,b:b1,y:b2,x:b3,leftshoulder:b4,rightshoulder:b5,%s,"
                 "back:b8,start:b9,guide:b10,leftstick:b11,rightstick:b12,"
                 "dpup:b13,dpdown:b14,dpleft:b15,dpright:b16,leftx:a0,lefty:a1,rightx:a3,righty:a4,",
                 guid, na >= 6 ? "lefttrigger:a2,righttrigger:a5" : "lefttrigger:b6,righttrigger:b7");
    } else if (nb == 19 && nh == 0) {   /* older kernels */
        layout = "old kernel";
        snprintf(map, sizeof map,
                 "%s,PS3 Controller,a:b14,b:b13,x:b15,y:b12,back:b0,start:b3,guide:b16,"
                 "leftstick:b1,rightstick:b2,dpup:b4,dpright:b5,dpdown:b6,dpleft:b7,"
                 "lefttrigger:b8,righttrigger:b9,leftshoulder:b10,rightshoulder:b11,"
                 "leftx:a0,lefty:a1,rightx:a2,righty:a3,", guid);
    } else if (nh >= 1 && nb >= 10) {   /* PC-mode clones (hat d-pad) */
        layout = "PC-mode clone";
        snprintf(map, sizeof map,
                 "%s,PS3 Controller,a:b2,b:b1,x:b3,y:b0,leftshoulder:b4,rightshoulder:b5,"
                 "lefttrigger:b6,righttrigger:b7,back:b8,start:b9,%s%s"
                 "dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,leftx:a0,lefty:a1,%s",
                 guid, nb >= 12 ? "leftstick:b10,rightstick:b11," : "", nb >= 13 ? "guide:b12," : "",
                 na >= 4 ? "rightx:a2,righty:a3," : "");
    } else {
        fprintf(stderr, "[gamepad] \"%s\" looks like a PS3 pad but has an unknown layout "
                "(%d buttons, %d axes, %d hats); add a line to gamecontrollerdb.txt next to the game\n",
                name, nb, na, nh);
        return 0;
    }
    if (SDL_GameControllerAddMapping(map) < 0) {
        fprintf(stderr, "[gamepad] PS3 mapping refused: %s\n", SDL_GetError());
        return 0;
    }
    fprintf(stderr, "[gamepad] \"%s\": PS3 layout (%s; %d buttons, %d axes, %d hats) mapped\n",
            name, layout, nb, na, nh);
    return SDL_IsGameController(index);
}
static void load_mappings(const char *dir)
{
    if (!dir) return;
    char path[4096];
    snprintf(path, sizeof path, "%sgamecontrollerdb.txt", dir);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fclose(f);
    int n = SDL_GameControllerAddMappingsFromFile(path);
    if (n < 0) fprintf(stderr, "[gamepad] %s: %s\n", path, SDL_GetError());
    else fprintf(stderr, "[gamepad] %d controller mapping(s) from %s\n", n, path);
}
static int find_jid(SDL_JoystickID jid)
{
    for (int i = 0; i < LP_MAX; i++) if (s_pad[i] && s_jid[i] == jid) return i;
    return -1;
}
static void open_index(int index, const char *why)
{
    SDL_JoystickID jid = SDL_JoystickGetDeviceInstanceID(index);
    if (find_jid(jid) >= 0) return;                 /* already open (start scan + event) */
    describe_joystick(index, why);
    if (!SDL_IsGameController(index) && !ps3_fallback_mapping(index)) return;
    int slot = -1;
    for (int i = 0; i < LP_MAX; i++) if (!s_pad[i]) { slot = i; break; }
    if (slot < 0) return;
    SDL_GameController *c = SDL_GameControllerOpen(index);
    if (!c) { fprintf(stderr, "[gamepad] open %d: %s\n", index, SDL_GetError()); return; }
    s_pad[slot] = c; s_jid[slot] = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(c));
    fprintf(stderr, "[gamepad] opened: %s%s\n", SDL_GameControllerName(c), s_active < 0 ? " (plays)" : " (press a button on it to play with it)");
    if (s_active < 0) s_active = slot;
}
void lunar_pad_pre_init(void)
{
    const char *e = getenv("LUNAR_PS3_HIDAPI");
    if (e && *e == '1') {
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS3, "1");
        fprintf(stderr, "[gamepad] LUNAR_PS3_HIDAPI=1: SDL drives PS3 pads directly (hidraw)\n");
    }
}
void lunar_pad_init(void)
{
    char *base = SDL_GetBasePath();
    load_mappings(base);
    if (base) SDL_free(base);
    load_mappings("./");
    int n = SDL_NumJoysticks();
    fprintf(stderr, "[gamepad] %d joystick(s) at start%s\n", n < 0 ? 0 : n,
            n > 0 ? "" : " (PS3: plug in the USB cable, or pair it over Bluetooth first)");
    for (int i = 0; i < n; i++) open_index(i, "found");
}
void lunar_pad_event(const SDL_Event *ev)
{
    switch (ev->type) {
    case SDL_JOYDEVICEADDED:            /* also covers pads that only get a mapping from us */
        open_index(ev->jdevice.which, "plugged in");
        break;
    case SDL_CONTROLLERDEVICEREMOVED: {
        int i = find_jid(ev->cdevice.which);
        if (i < 0) break;
        fprintf(stderr, "[gamepad] removed: %s\n", SDL_GameControllerName(s_pad[i]));
        SDL_GameControllerClose(s_pad[i]); s_pad[i] = NULL;
        if (s_active == i) {
            s_active = -1;
            for (int k = 0; k < LP_MAX; k++) if (s_pad[k]) { s_active = k; break; }
        }
        break; }
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERAXISMOTION: {
        if (ev->type == SDL_CONTROLLERAXISMOTION &&
            (ev->caxis.axis > SDL_CONTROLLER_AXIS_LEFTY || (ev->caxis.value > -20000 && ev->caxis.value < 20000))) break;
        SDL_JoystickID jid = ev->type == SDL_CONTROLLERBUTTONDOWN ? ev->cbutton.which : ev->caxis.which;
        int i = find_jid(jid);
        if (i >= 0 && i != s_active) {     /* the controller you press a button on plays */
            s_active = i;
            fprintf(stderr, "[gamepad] now playing: %s\n", SDL_GameControllerName(s_pad[i]));
        }
        break; }
    default: break;
    }
}
SDL_GameController *lunar_pad_active(void) { return s_active >= 0 ? s_pad[s_active] : NULL; }
void lunar_pad_close_all(void)
{
    for (int i = 0; i < LP_MAX; i++) if (s_pad[i]) { SDL_GameControllerClose(s_pad[i]); s_pad[i] = NULL; }
    s_active = -1;
}
