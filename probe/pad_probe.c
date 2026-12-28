/* pad_probe: what SDL3 makes of the R36S' gamepad -- name, GUID, mapping, the raw joystick buttons and the
 * gamepad buttons each physical button gives, for 25 s (press every button, Start and Select included).
 * Built for aarch64-linux with the port's own libSDL3.a (port/tools/tc-aarch64-linux.cmake flags). */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>

static void say_guid(SDL_JoystickID id)
{
    SDL_GUID guid = SDL_GetJoystickGUIDForID(id);
    char text[64];
    SDL_GUIDToString(guid, text, sizeof(text));
    printf("  guid %s\n", text);
    {
        char *m = SDL_GetGamepadMappingForGUID(guid);
        printf("  mapping for guid: %s\n", m != NULL ? m : "(none)");
        SDL_free(m);
    }
}

int main(int argc, char **argv)
{
    int seconds = argc > 1 ? atoi(argv[1]) : 25;
    int n = 0;
    SDL_JoystickID *ids;
    const char *env = SDL_getenv("SDL_GAMECONTROLLERCONFIG");
    printf("pad_probe: SDL %d.%d.%d\n", SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION);
    printf("SDL_GAMECONTROLLERCONFIG=%s\n", env != NULL ? env : "(not set)");
    printf("SDL_VIDEODRIVER=%s SDL_AUDIODRIVER=%s\n", SDL_getenv("SDL_VIDEODRIVER"), SDL_getenv("SDL_AUDIODRIVER"));
    if (!SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK)) {
        printf("SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    ids = SDL_GetJoysticks(&n);
    printf("joysticks: %d\n", n);
    for (int i = 0; i < n; ++i) {
        SDL_Joystick *j = SDL_OpenJoystick(ids[i]);
        SDL_Gamepad *g;
        printf("joystick %d: id %u name \"%s\"\n", i, (unsigned)ids[i], SDL_GetJoystickNameForID(ids[i]));
        say_guid(ids[i]);
        printf("  vendor 0x%04x product 0x%04x\n", SDL_GetJoystickVendorForID(ids[i]), SDL_GetJoystickProductForID(ids[i]));
        if (j != NULL) {
            printf("  raw: %d buttons, %d axes, %d hats\n", SDL_GetNumJoystickButtons(j), SDL_GetNumJoystickAxes(j),
                   SDL_GetNumJoystickHats(j));
            SDL_CloseJoystick(j);
        } else {
            printf("  SDL_OpenJoystick: %s\n", SDL_GetError());
        }
        g = SDL_OpenGamepad(ids[i]);
        if (g != NULL) {
            char *m = SDL_GetGamepadMapping(g);
            printf("  gamepad: yes, mapping: %s\n", m != NULL ? m : "(none)");
            SDL_free(m);
            SDL_CloseGamepad(g);
        } else {
            printf("  gamepad: NO (%s)\n", SDL_GetError());
        }
    }
    SDL_free(ids);

    printf("--- listening %d s (press every button; Start and Select too) ---\n", seconds);
    fflush(stdout);
    {
        Uint64 end = SDL_GetTicks() + (Uint64)seconds * 1000;
        while (SDL_GetTicks() < end) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
                    printf("gamepad button %d (%s) %s\n", (int)e.gbutton.button,
                           SDL_GetGamepadStringForButton(e.gbutton.button), e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ? "DOWN" : "up");
                } else if (e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN || e.type == SDL_EVENT_JOYSTICK_BUTTON_UP) {
                    printf("joystick RAW button %d %s\n", (int)e.jbutton.button,
                           e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN ? "DOWN" : "up");
                } else if (e.type == SDL_EVENT_JOYSTICK_HAT_MOTION) {
                    printf("hat %d -> %d\n", (int)e.jhat.hat, (int)e.jhat.value);
                } else if (e.type == SDL_EVENT_JOYSTICK_AXIS_MOTION) {
                    if (e.jaxis.axis < 2) {
                        printf("axis %d -> %d\n", (int)e.jaxis.axis, (int)e.jaxis.value);
                    }
                } else if (e.type == SDL_EVENT_JOYSTICK_ADDED || e.type == SDL_EVENT_JOYSTICK_REMOVED) {
                    printf("joystick %s: id %u\n", e.type == SDL_EVENT_JOYSTICK_ADDED ? "added" : "removed", (unsigned)e.jdevice.which);
                }
                fflush(stdout);
            }
            SDL_Delay(5);
        }
    }
    SDL_Quit();
    printf("pad_probe done\n");
    return 0;
}
