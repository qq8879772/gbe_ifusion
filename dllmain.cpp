/*
Copyright (c) Anthony Beaumont
This source code is licensed under the GNU LESSER GENERAL PUBLIC LICENSE Version 3
found in the LICENSE file in the root directory of this source tree.
*/

#include "dllmain.h"
#include <cstdint>
#include <cmath>
#include "flags.h"
#include "detours.h"
#include "util.h"
#include "version.h"
#include "simpleini/SimpleIni.h"

/* Virtual Xbox pads live in XInput/xbox_virtual.cpp. */
void InputFusion_XboxBridge_Pump();
void InputFusion_XboxBridge_Shutdown();

HANDLE InputFusion_SDL_Init_Wait = nullptr;
HANDLE InputFusion_SDL_Quit_Wait = nullptr;
std::atomic<bool> InputFusion_SDL_Event_Loop(true);

namespace {

    constexpr auto INPUTFUSION_SDL_EVENT_LOOP_DELAY = 10;

    void InputFusion_SDL_SetHints() {

        CSimpleIniW ini;
        ini.SetUnicode();

        std::wstring file = util::GetConfigFile();

        struct {
            bool HIDAPI     = true;    // HID
            bool HIDAPI_XBOX = false;  // let Xbox pads stay on XInput/WGI, otherwise HIDAPI enumerates them twice
            bool GAMEINPUT  = true;    // GameInput
            bool WGI        = true;    // Windows.Gaming.Input (WinRT)
            bool XINPUT     = true;    // Xinput 
            bool DINPUT8    = true;    // Dinput8
            bool RAWINPUT   = false;   // RAW (Xbox controllers) | Disabled for now cf: https://github.com/libsdl-org/SDL/issues/13047#issuecomment-2913284199
            // -1 = auto: claim the Sony pads only when no Windows-native
            // backend is enumerating them. See the resolution block below.
            int  HIDAPI_PS3 = -1;
            int  HIDAPI_PS4 = -1;
            int  HIDAPI_PS5 = -1;
            int  ENHANCED_REPORTS = 1;
            int  JOYSTICK_THREAD  = 1;
            std::wstring CONTROLLER_MAPPING = L"";
            std::wstring CONTROLLER_MAPPING_FILE = L"";
        } SDL_Hints;

        if (ini.LoadFile(file.c_str()) == SI_OK) {
            SDL_Hints.HIDAPI      = ini.GetBoolValue(L"SDL", L"HIDAPI", true);
            SDL_Hints.HIDAPI_XBOX = ini.GetBoolValue(L"SDL", L"HIDAPI_XBOX", false);
            SDL_Hints.GAMEINPUT   = ini.GetBoolValue(L"SDL", L"GAMEINPUT", true);
            SDL_Hints.WGI         = ini.GetBoolValue(L"SDL", L"WGI", true);
            SDL_Hints.XINPUT      = ini.GetBoolValue(L"SDL", L"XINPUT", true);
            SDL_Hints.DINPUT8     = ini.GetBoolValue(L"SDL", L"DINPUT8", true);
            SDL_Hints.RAWINPUT    = ini.GetBoolValue(L"SDL", L"RAWINPUT", false);
            // Tri-state: absent or "auto" => -1. Anything else parses as 0/1.
            {
                const std::wstring v3 = ini.GetValue(L"SDL", L"HIDAPI_PS3", L"");
                const std::wstring v4 = ini.GetValue(L"SDL", L"HIDAPI_PS4", L"");
                const std::wstring v5 = ini.GetValue(L"SDL", L"HIDAPI_PS5", L"");
                SDL_Hints.HIDAPI_PS3 = (v3.empty() || v3 == L"auto") ? -1 : (v3 == L"1" || v3 == L"true" ? 1 : 0);
                SDL_Hints.HIDAPI_PS4 = (v4.empty() || v4 == L"auto") ? -1 : (v4 == L"1" || v4 == L"true" ? 1 : 0);
                SDL_Hints.HIDAPI_PS5 = (v5.empty() || v5 == L"auto") ? -1 : (v5 == L"1" || v5 == L"true" ? 1 : 0);
            }
            SDL_Hints.ENHANCED_REPORTS = ini.GetBoolValue(L"SDL", L"ENHANCED_REPORTS", true) ? 1 : 0;
            SDL_Hints.JOYSTICK_THREAD  = ini.GetBoolValue(L"SDL", L"JOYSTICK_THREAD",  true) ? 1 : 0;
            SDL_Hints.CONTROLLER_MAPPING = ini.GetValue(L"SDL", L"CONTROLLER_MAPPING", L"");
            SDL_Hints.CONTROLLER_MAPPING_FILE = ini.GetValue(L"SDL", L"CONTROLLER_MAPPING_FILE", L"");

            SDL_Log("Parsed SDL Hints from [\"%s\"]", util::WStringToUtf8(file).c_str());
        }

        SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT, SDL_Hints.DINPUT8 ? "1" : "0");

        /* SDL's XInput backend is left on: it is the only backend that enumerates
           every Xbox pad (360 / One / Series, wired, Bluetooth or Wireless
           Adapter), and its internal polls are forwarded to the untouched system
           functions (see xinput.cpp). Turning it off used to hide the second
           Xbox pad from SDL entirely, which is why only player 1 ever answered.
           WGI stays off in that case: it would report the very same Xbox pads
           a second time, once as WGI and once as XInput. */
        SDL_SetHint(SDL_HINT_XINPUT_ENABLED, SDL_Hints.XINPUT ? "1" : "0");
        SDL_SetHint(SDL_HINT_JOYSTICK_WGI, (SDL_Hints.WGI && !SDL_Hints.XINPUT) ? "1" : "0");
        SDL_SetHint(SDL_HINT_JOYSTICK_GAMEINPUT, SDL_Hints.GAMEINPUT ? "1" : "0");
        /* One pad must be enumerated through exactly one backend.  Xbox already
           stays off HIDAPI (HIDAPI_XBOX), but the Sony families were hard-wired
           to "1" regardless of GAMEINPUT / WGI / RAWINPUT.  With two backends
           holding the same HID device, SDL's joystick thread and the native
           callback fight over the handle and the game deadlocks - that is the
           "HIDAPI = true kills Story of Seasons" case.
           HIDAPI_PSx = auto (default) keeps the old behaviour when nothing
           native is on, and yields to the native backend when something is. */
        {
            /* A backend only counts as native when it survives the hints set
               above.  Counting a configured-but-suppressed backend here left
               the Sony pad with no owner at all: GameInput is disabled inside
               SDL by our own detour, WGI is suppressed when the SDL XInput
               backend is on, and SDL's DirectInput is killed by the dinput8 /
               dinput detours.  The pad then yielded to nobody, SDL_Init never
               finished and XInputGetState waited forever, which is the black
               screen seen when no ini was present.  Only the Xbox side has
               changed since 14.4.0. */
            const bool gi_eff     = SDL_Hints.GAMEINPUT && !Flags().gameinput_detour;
            const bool wgi_eff    = SDL_Hints.WGI && !SDL_Hints.XINPUT;
            const bool raw_eff    = SDL_Hints.RAWINPUT && SDL_Hints.XINPUT;
            const bool dinput_eff = !(Flags().dinput8_detour || Flags().dinput_detour);
            const bool native_pad_api = gi_eff || wgi_eff || raw_eff;
            /* Last resort: when nothing else can claim the pad, keeping HIDAPI
               is always better than handing it to a backend that is not there. */
            const bool any_owner = native_pad_api || dinput_eff;
            /* A light bar mode or the gyro assist only exists on the HID path:
               SDL's WGI backend returns SDL_Unsupported() from SetLED, and the
               GameInput backend has no LED / sensor output at all. So when the
               ini actually asks for one of those features, "auto" must keep the
               Sony pad on HIDAPI instead of yielding to a native backend that
               cannot deliver it. */
            const bool needs_hid = Flags().led_mode > 0 || Flags().gyro_stick;
            auto resolve = [&](int v, const char* who) -> bool {
                if (v >= 0) return v != 0;
                if (!SDL_Hints.HIDAPI) return false;
                if (needs_hid) {
                    SDL_Log("HIDAPI: %s kept on HIDAPI (LED mode=%d gyro=%d)",
                            who, Flags().led_mode, (int) Flags().gyro_stick);
                    return true;
                }
                if (!any_owner) {
                    SDL_Log("HIDAPI: %s kept on HIDAPI (no native backend would claim it)", who);
                    return true;
                }
                if (native_pad_api) {
                    SDL_Log("HIDAPI: %s left to the native backend (GAMEINPUT=%d WGI=%d RAWINPUT=%d)",
                            who, (int) SDL_Hints.GAMEINPUT, (int) SDL_Hints.WGI, (int) SDL_Hints.RAWINPUT);
                    return false;
                }
                return true;
            };
            SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS3, resolve(SDL_Hints.HIDAPI_PS3, "PS3") ? "1" : "0");
            SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4, resolve(SDL_Hints.HIDAPI_PS4, "PS4") ? "1" : "0");
            SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5, resolve(SDL_Hints.HIDAPI_PS5, "PS5") ? "1" : "0");
        }
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, SDL_Hints.HIDAPI ? "1" : "0");
            SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_XBOX, SDL_Hints.HIDAPI_XBOX ? "1" : "0");
            SDL_SetHint(SDL_HINT_JOYSTICK_ENHANCED_REPORTS, SDL_Hints.ENHANCED_REPORTS ? "1" : "0");
        SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, SDL_Hints.RAWINPUT ? "1" : "0");
            SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT_CORRELATE_XINPUT, "1");  // Raw input pulls data from WGI/XInput providing better support for Xbox controllers                                                               
            SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, SDL_Hints.JOYSTICK_THREAD ? "1" : "0"); // Xbox controllers raw input (SDL is not running in the main thread)

        // https://github.com/libsdl-org/SDL/pull/14353
        // Should be merged in SDL3 3.6
        // SDL_SetHint(SDL_HINT_JOYSTICK_DSU, "1");                         // DualShock UDP (DS4Windows, BetterJoy, etc.)

        if (!SDL_Hints.CONTROLLER_MAPPING.empty()) {
            SDL_SetHint(SDL_HINT_GAMECONTROLLERCONFIG, util::WStringToUtf8(SDL_Hints.CONTROLLER_MAPPING).c_str());
        }
        if (!SDL_Hints.CONTROLLER_MAPPING_FILE.empty()) {
            SDL_SetHint(SDL_HINT_GAMECONTROLLERCONFIG_FILE, util::WStringToUtf8(SDL_Hints.CONTROLLER_MAPPING_FILE).c_str());
        }
    }

    bool InputFusion_SDL_Init() {
        SDL_Log("InputFusion version %s", VER_FILEVERSION_STR);

        #if defined(GAMEINPUT_EXPORTS)
            SDL_Log("InputFusion is running as GameInput dll");
            if (SDL_GetHintBoolean(SDL_HINT_JOYSTICK_GAMEINPUT, false) && SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_GAMEINPUT, "0", SDL_HINT_OVERRIDE)) {
                SDL_Log("-> Disabled GameInput within SDL to prevent conflict!");
            }
        #elif defined(XINPUT_EXPORTS)
            SDL_Log("InputFusion is running as XInput dll");
            /* Not switched off any more. SDL's XInput backend runs inside this
               module and its calls are forwarded to the real system functions,
               so keeping it on adds the Xbox pads SDL could never see before
               without feeding the game anything the detour does not control. */
            SDL_Log("-> SDL XInput backend %s", SDL_GetHintBoolean(SDL_HINT_XINPUT_ENABLED, false) ? "kept ON (internal calls forwarded)" : "off ([SDL] XINPUT = false)");
        #elif defined(DINPUT8_EXPORTS)
            SDL_Log("InputFusion is running as DInput8 dll");
            if (SDL_GetHintBoolean(SDL_HINT_JOYSTICK_DIRECTINPUT, false) && SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_DIRECTINPUT, "0", SDL_HINT_OVERRIDE)) {
                SDL_Log("-> Disabled DirectInput within SDL to prevent conflict!");
            }
        #elif defined(DINPUT_EXPORTS)
            SDL_Log("InputFusion is running as DInput dll");
        #elif defined(WINMM_EXPORTS)
            SDL_Log("InputFusion is running as WinMM dll");
        #endif

        SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING, VER_PRODUCTNAME_STR);
        SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_VERSION_STRING, VER_FILEVERSION_STR);
        SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_CREATOR_STRING, VER_COMPANYNAME_STR);
        SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_COPYRIGHT_STRING, VER_LEGALCOPYRIGHT_STR);
        SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_URL_STRING, VER_COMPANYDOMAIN_STR);
        SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_IDENTIFIER_STRING, "com.xan105.inputfusion");

        if (!SDL_Init(SDL_INIT_GAMEPAD)) {
            SDL_LogError(SDL_LOG_CATEGORY_INPUT, "SDL_INIT_GAMEPAD > ERROR: %s", SDL_GetError());
            if (InputFusion_SDL_Init_Wait) {
                SetEvent(InputFusion_SDL_Init_Wait);
            }
            return false;
        }
        SDL_Log("SDL_INIT_GAMEPAD");

        const int version = SDL_GetVersion();
        SDL_Log("SDL version %d.%d.%d",
            SDL_VERSIONNUM_MAJOR(version),
            SDL_VERSIONNUM_MINOR(version),
            SDL_VERSIONNUM_MICRO(version));

        SDL_Log("SDL controller handling:\n"
            "- DirectInput: %s\n"
            "- XInput: %s\n"
            "- WGI: %s\n"
            "- GameInput: %s\n"
            "- HID: %s\n"
            "- RAWINPUT: %s",
            //"- DSU: %s"
            SDL_GetHint(SDL_HINT_JOYSTICK_DIRECTINPUT),
            SDL_GetHint(SDL_HINT_XINPUT_ENABLED),
            SDL_GetHint(SDL_HINT_JOYSTICK_WGI),
            SDL_GetHint(SDL_HINT_JOYSTICK_GAMEINPUT),
            SDL_GetHint(SDL_HINT_JOYSTICK_HIDAPI),
            SDL_GetHint(SDL_HINT_JOYSTICK_RAWINPUT));
        //SDL_GetHint(SDL_HINT_JOYSTICK_DSU)

        if (InputFusion_SDL_Init_Wait) {
            SetEvent(InputFusion_SDL_Init_Wait);
        }
        return true;
    }

    void InputFusion_SDL_Quit() {
        SDL_Log("SDL_Quit");
        SDL_Quit();
        if (InputFusion_SDL_Quit_Wait) {
            SetEvent(InputFusion_SDL_Quit_Wait);
        }
        if (InputFusion_SDL_Init_Wait) {
            CloseHandle(InputFusion_SDL_Init_Wait);
            InputFusion_SDL_Init_Wait = nullptr;
        }
    }

    void InputFusion_SDL_CloseGamepads() {
        int count;

        SDL_JoystickID* gamepads = SDL_GetGamepads(&count);
        if (gamepads == nullptr) return;

        for (int i = 0; i < count; i++) {
            SDL_JoystickID id = gamepads[i];
            SDL_Gamepad* gamepad = SDL_GetGamepadFromID(id);
            if (gamepad == nullptr) continue;
            SDL_SetGamepadPlayerIndex(gamepad, -1); //turn off player light
            if (SDL_GetGamepadType(gamepad) == SDL_GAMEPAD_TYPE_PS4) {
                SDL_SetGamepadLED(gamepad, 10, 20, 20); //Not the exact default color (no player) but close enough
            }
            SDL_Log("Closing gamepad: %s", SDL_GetGamepadName(gamepad));
            SDL_CloseGamepad(gamepad);
        }
        SDL_free(gamepads);
        SDL_Log("Closed gamepads");
    }

    /* ---- light bar animation ------------------------------------------------
       Driven from the event loop but throttled to 20 Hz: fast enough for a
       breathing pulse, slow enough that the HID traffic stays negligible
       (a DualSense output report is ~48 bytes, so 20 Hz is under 1 KB/s).

       Only runs when the user picked a mode, so games that write the bar
       themselves keep full control by simply leaving MODE = off. */
    static void hsv_to_rgb(float h, float s, float v, Uint8 &r, Uint8 &g, Uint8 &b)
    {
        h = std::fmod(h, 360.0f);
        if (h < 0.0f) h += 360.0f;

        const float c = v * s;
        const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
        const float m = v - c;

        float rf = 0.0f, gf = 0.0f, bf = 0.0f;
        switch ((int) (h / 60.0f)) {
        case 0: rf = c; gf = x; break;
        case 1: rf = x; gf = c; break;
        case 2: gf = c; bf = x; break;
        case 3: gf = x; bf = c; break;
        case 4: rf = x; bf = c; break;
        default: rf = c; bf = x; break;
        }

        r = (Uint8) ((rf + m) * 255.0f);
        g = (Uint8) ((gf + m) * 255.0f);
        b = (Uint8) ((bf + m) * 255.0f);
    }

    void InputFusion_SDL_LightbarTick(Uint32 now_ms)
    {
        const int mode = Flags().led_mode;
        if (mode <= 0) return;

        static Uint32 last = 0;
        if (now_ms - last < 50) return;
        last = now_ms;

        int count = 0;
        SDL_JoystickID *pads = SDL_GetGamepads(&count);
        if (pads == nullptr) return;

        /* Two ticks worth of diagnostics, then silent: enough to tell "the pad
           never reached this code" apart from "the backend refused to write the
           LED" without spamming the log for the rest of the session. */
        static int diag_ticks = 2;
        const bool diag = diag_ticks > 0;

        float bright = (float) Flags().led_brightness / 100.0f;
        if (bright < 0.0f) bright = 0.0f;
        if (bright > 1.0f) bright = 1.0f;

        for (int i = 0; i < count; i++) {
            SDL_Gamepad *gamepad = SDL_GetGamepadFromID(pads[i]);
            if (gamepad == nullptr) continue;

            // only the Sony pads have a light bar worth driving
            const SDL_GamepadType type = SDL_GetGamepadType(gamepad);
            if (diag) {
                SDL_Log("LED: pad %d type=%d name=%s", i, (int) type, SDL_GetGamepadName(gamepad));
            }
            if (type != SDL_GAMEPAD_TYPE_PS4 && type != SDL_GAMEPAD_TYPE_PS5) {
                if (diag) SDL_Log("LED: pad %d is not PS4/PS5, skipped", i);
                continue;
            }

            Uint8 red = 0, green = 0, blue = 0;

            switch (mode) {
            case 1: // fixed
                red   = (Uint8) Flags().led_r;
                green = (Uint8) Flags().led_g;
                blue  = (Uint8) Flags().led_b;
                break;
            case 2: { // breathe
                const Uint32 period = (Uint32) Flags().led_period_ms;
                const float phase = (float) (now_ms % period) / (float) period;
                const float k = 0.5f - 0.5f * std::cos(6.28318530718f * phase);
                red   = (Uint8) (Flags().led_r * k);
                green = (Uint8) (Flags().led_g * k);
                blue  = (Uint8) (Flags().led_b * k);
                break; }
            case 3: { // rainbow
                const Uint32 period = (Uint32) Flags().led_period_ms;
                const float phase = (float) (now_ms % period) / (float) period;
                hsv_to_rgb(phase * 360.0f, 1.0f, 1.0f, red, green, blue);
                break; }
            case 4: { // player colour
                static const Uint8 palette[4][3] = {
                    { 0,   0, 255 }, // P1 blue
                    { 255, 0, 127 }, // P2 pink
                    { 0, 255,   0 }, // P3 green
                    { 255, 96,  0 }  // P4 orange
                };
                int idx = SDL_GetGamepadPlayerIndex(gamepad);
                if (idx < 0 || idx > 3) idx = 0;
                red   = palette[idx][0];
                green = palette[idx][1];
                blue  = palette[idx][2];
                break; }
            case 5: { // battery gauge
                int percent = -1;
                const SDL_PowerState state = SDL_GetGamepadPowerInfo(gamepad, &percent);
                if (state != SDL_POWERSTATE_ON_BATTERY || percent < 0) {
                    green = 255; // charging or unknown
                }
                else if (percent <= 25) { red = 255; }
                else if (percent <= 50) { red = 255; green = 165; }
                else if (percent <= 75) { red = 255; green = 255; }
                else                    { green = 255; }
                break; }
            case 6: { // random: a new colour every PERIOD_MS, cross-faded
                /* from_* is the colour the previous cycle ended on, to_* the
                   one this cycle is heading for, so the switch itself is
                   invisible; only the hue changes. */
                static Uint32 last_switch = 0;
                static Uint8  from_r = 0, from_g = 0, from_b = 0;
                static Uint8  to_r   = 0, to_g   = 0, to_b   = 0;
                static Uint32 rng    = 0x2545F491u;

                const Uint32 period = (Uint32) Flags().led_period_ms;

                if (last_switch == 0 || (Uint32) (now_ms - last_switch) >= period) {
                    from_r = to_r; from_g = to_g; from_b = to_b;

                    /* Draw until the candidate is bright enough to be seen and
                       far enough from the colour we are leaving, otherwise the
                       bar looks like it is stuck. Eight tries, then take it. */
                    for (int tries = 0; tries < 8; ++tries) {
                        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                        const Uint8 r = (Uint8) (rng & 0xFFu);
                        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                        const Uint8 g = (Uint8) (rng & 0xFFu);
                        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                        const Uint8 b = (Uint8) (rng & 0xFFu);

                        const int peak = (r > g) ? (r > b ? r : b) : (g > b ? g : b);
                        int dr = (int) r - (int) from_r; if (dr < 0) dr = -dr;
                        int dg = (int) g - (int) from_g; if (dg < 0) dg = -dg;
                        int db = (int) b - (int) from_b; if (db < 0) db = -db;
                        const int dist = dr + dg + db;

                        if (peak >= 96 && (tries == 7 || dist >= 160)) {
                            to_r = r; to_g = g; to_b = b;
                            break;
                        }
                    }
                    last_switch = now_ms;
                }

                const float k = (float) ((now_ms - last_switch) % period) / (float) period;
                red   = (Uint8) ((int) from_r + (int) ((int) to_r - (int) from_r) * k);
                green = (Uint8) ((int) from_g + (int) ((int) to_g - (int) from_g) * k);
                blue  = (Uint8) ((int) from_b + (int) ((int) to_b - (int) from_b) * k);
                break; }
            default:
                continue;
            }

            const bool led_ok = SDL_SetGamepadLED(gamepad,
                              (Uint8) (red   * bright),
                              (Uint8) (green * bright),
                              (Uint8) (blue  * bright));
            if (diag) {
                SDL_Log("LED: set %u,%u,%u -> %s",
                        (unsigned) (red * bright), (unsigned) (green * bright), (unsigned) (blue * bright),
                        led_ok ? "ok" : "FAILED (backend cannot drive this pad's LED)");
            }
        }

        if (diag) diag_ticks--;

        SDL_free(pads);
    }

    void InputFusion_SDL_EventLoop() {
        SDL_Event event;
        while (InputFusion_SDL_Event_Loop) {
            while (SDL_PollEvent(&event)) {
                switch (event.type) {
                case SDL_EVENT_GAMEPAD_ADDED: {
                    SDL_Log("SDL_EVENT_GAMEPAD_ADDED");
                    SDL_JoystickID id = event.gdevice.which;
                    SDL_Gamepad* gamepad = SDL_OpenGamepad(id);
                    if (gamepad != nullptr) {
                        std::string name = SDL_GetGamepadName(gamepad);
                        SDL_Log("Open gamepad: %s", name.c_str());

                        if (name.find("Xbox") != std::string::npos) { //https://github.com/libsdl-org/SDL/issues/12071#issuecomment-2682639565
                            SDL_GUID guid = SDL_GetGamepadGUIDForID(id);
                            char buffer[64];
                            SDL_GUIDToString(guid, buffer, sizeof(buffer));
                            std::string guidStr(buffer);
                            if (guidStr.size() >= 4) {
                                std::string suffix = guidStr.substr(guidStr.size() - 4);
                                if (suffix == "7200") {
                                    SDL_Log("%s is using RAW Input", name.c_str());
                                }
                                else if (suffix == "7701") {
                                    SDL_Log("%s is using WGI", name.c_str());
                                }
                                else if (suffix == "6700") {
                                    SDL_Log("%s is using GameInput", name.c_str());
                                }
                                else if (guidStr.find("xinput") != std::string::npos) {
                                    SDL_Log("%s is using XInput", name.c_str());
                                }
                            }

                        }

                        char* mapping = SDL_GetGamepadMapping(gamepad);
                        SDL_Log("Gamepad Mapping: \"%s\"", mapping);
                        SDL_free(mapping);

                        // Workaround for https://github.com/libsdl-org/SDL/issues/16261
                        SDL_GamepadType type = SDL_GetGamepadType(gamepad);
                        if (type == SDL_GAMEPAD_TYPE_PS4) {
                            int index = SDL_GetGamepadPlayerIndex(gamepad);
                            if (index == 0) {
                                SDL_SetGamepadLED(gamepad, 0, 0, 64); // Blue (First Player)
                            }
                        }
                    }
                    break;
                }
                case SDL_EVENT_GAMEPAD_REMOVED: {
                    SDL_Log("SDL_EVENT_GAMEPAD_REMOVED");
                    SDL_JoystickID id = event.gdevice.which;
                    SDL_Gamepad* gamepad = SDL_GetGamepadFromID(id);
                    if (gamepad != nullptr) {
                        SDL_Log("Closing gamepad: %s", SDL_GetGamepadName(gamepad));
                        SDL_CloseGamepad(gamepad);
                    }
                    break;
                }
                case SDL_EVENT_QUIT: {
                    SDL_Log("SDL_EVENT_QUIT");
                    InputFusion_SDL_Event_Loop = false;
                    break;
                }
                }
            }
            /* Feed the virtual Xbox pads once per frame, outside SDL's own
               update path so the joystick lock is never taken twice. */
            InputFusion_XboxBridge_Pump();

            InputFusion_SDL_LightbarTick(SDL_GetTicks());

            SDL_Delay(INPUTFUSION_SDL_EVENT_LOOP_DELAY); // Prevent this loop from consuming too much CPU
        }
    }

    void InputFusion_SDL_Logger(void* userdata, int category, SDL_LogPriority priority, const char* message) {
        constexpr const char* fmt = "%s\n";
        SDL_IOStream* io = (SDL_IOStream*)userdata;
        if (io) {
            SDL_IOprintf(io, fmt, message);
            SDL_FlushIO(io);
        }
        printf(fmt, message);
    }
}

// Log switch: OFF by default - no InputFusion.log, no console window.
// To debug, set env var INPUTFUSION_LOG=1 before launching the game.
// Written as true / false like every other ini boolean; 0 / off / no and the
// rest of the usual aliases are still understood.
static bool InputFusion_LogEnabled() {
    return util::EnvValueIsTrue(util::GetEnvVar(L"INPUTFUSION_LOG"), false);
}

DWORD WINAPI InputFusion_Main(LPVOID lpReserved) {
    // Master switch: [API] BUILTIN, default off, overridable by env var INPUTFUSION.
    // When off, return immediately: no SDL init, no Detours hooks installed.
    // Same effect as not loading the standalone DLL, but per-game via the ini.
    if (!Flags().builtin) {
        return 0;
    }

    SDL_IOStream* logFile = nullptr;
    if (InputFusion_LogEnabled()) {
        util::EnableConsole();
        std::wstring file = util::GetModuleDirectory() + L"InputFusion.log";
        logFile = SDL_IOFromFile(util::WStringToUtf8(file).c_str(), "w");
        SDL_SetLogOutputFunction(InputFusion_SDL_Logger, logFile);
        SDL_SetLogPriority(SDL_LOG_CATEGORY_INPUT, SDL_LOG_PRIORITY_DEBUG);
    } else {
        // No file, no console; error level only and no output target, i.e. silent.
        SDL_SetLogPriorities(SDL_LOG_PRIORITY_ERROR);
    }

    InputFusion_SDL_SetHints();
    InputFusion_Detours_SetHooks();

    if (InputFusion_SDL_Init()) {
        InputFusion_SDL_EventLoop();
        InputFusion_XboxBridge_Shutdown();
        InputFusion_SDL_CloseGamepads();
    }
    InputFusion_SDL_Quit();
    
    if (logFile) {
        SDL_CloseIO(logFile);
    }
    return 0;
}

// The steamclient regular build starts us during C++ static construction,
// earlier than some other static objects. Wait a bit before entering the main flow
// so we do not race the host's own static initializers.
static DWORD WINAPI InputFusion_ThreadProc(LPVOID lpParam) {
    const unsigned int delay_ms = (unsigned int)(uintptr_t)lpParam;
    if (delay_ms) Sleep(delay_ms);
    return InputFusion_Main(nullptr);
}

// Fused-mode entry point, called from the host DLL's (steamclient / steamclient64) DllMain.
// Only three things happen here: create two events, start our own thread.
// The real SDL init, hooking and event loop run inside InputFusion_Main
// (they must not run in DllMain, otherwise the loader lock deadlocks).
void InputFusion_Boot(unsigned int delay_ms) {
    static std::atomic<bool> booted{false};
    if (booted.exchange(true, std::memory_order_acq_rel)) return; // re-entry guard

    // The fused steam_api and the fused steamclient can live in the same process.
    // Both have InputFusion compiled in, so only the first one may really boot.
    // Otherwise there would be two Detours + two SDL instances -> mutual hooks / recursion.
    static HANDLE single_instance = nullptr;
    {
        wchar_t name[64];
        wsprintfW(name, L"Local\\InputFusion_Builtin_%u", (unsigned int)GetCurrentProcessId());
        single_instance = CreateMutexW(nullptr, TRUE, name);
        if (single_instance && GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(single_instance);
            single_instance = nullptr;
            return; // another module in this process is already running InputFusion
        }
    }

    InputFusion_SDL_Init_Wait = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    InputFusion_SDL_Quit_Wait = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    HANDLE hThread = CreateThread(nullptr, 0, InputFusion_ThreadProc, (LPVOID)(uintptr_t)delay_ms, 0, nullptr);
    if (hThread) {
        CloseHandle(hThread);
    }
}
