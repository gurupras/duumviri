#include "arguments.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CURSOR_SCALE_ERROR_MESSAGE "Option --cursor-scale must be followed by a scale value of 1, 1.5 or 2"
#define DISPLAY_SCALE_ERROR_MESSAGE "Option --display-scale must be followed by a scale value between 0.5 and 5"
#define WINDOWED_AND_FULLSCREEN_ERROR_MESSAGE "Option --windowed and --fullscreen cannot both be specified"
#define DISPLAY_ID_ERROR_MESSAGE "Option --display must be followed by a number indicating the display, starting from 0"
#define UNKNOWN_OPTION_ERROR_MESSAGE "Option %s not recognized"

static void print_log(const char *message)
{
    printf("%s\n", message);
}

static void print_log_str(const char *format, const char *value)
{
    printf(format, value);
    printf("\n");
}

static int parse_decimal_as_percentage(const char *str)
{
    const char *start = str;
    char *end;
    long whole = strtol(start, &end, 10);
    int percentage = 100 * (int) whole;
    if (*end == ',' || *end == '.') {
        end++;
        start = end;
        long fraction = strtol(start, &end, 10);
        switch (end - start) {
            case 0:
                break;
            case 1:
                percentage += fraction * 10;
                break;
            case 2:
                percentage += fraction;
                break;
            default: {
                int fraction_digits = (int) (end - start);
                while (fraction_digits > 2) {
                    fraction = fraction / 10;
                    fraction_digits--;
                }
                percentage += fraction;
                break;
            }
        }
    }
    if (*end) {
        // still some characters left, print out warning
        print_log_str("Invalid decimal: %s", str);
        return -1;
    }
    return percentage;
}

int platform_parse_arguments(int argc, char **argv, augustus_args *output_args)
{
    int ok = 1;
    int add_blank_line = 1;

    // Set sensible defaults
    output_args->data_directory = 0;
    output_args->display_scale_percentage = 0;
    output_args->cursor_scale_percentage = 0;
    output_args->force_windowed = 0;
    output_args->launch_asset_previewer = 0;
    output_args->enable_joysticks = 0;
    output_args->use_software_cursor = 0;
    output_args->force_fullscreen = 0;
    output_args->display_id = 0;
    output_args->headless_save = 0;
    output_args->headless_ticks = 1000;
    output_args->headless_hash_interval = 50;
    output_args->headless_clock_seed = 1;
    output_args->headless_game_seed = 1;
    output_args->headless_snapshot = 0;
    output_args->headless_snapshot_at = 0;
    output_args->headless_pieces = 0;
    output_args->headless_view = -1;
    output_args->headless_guest_view = -1;
    output_args->headless_capture = 0;
    output_args->headless_capture_interval = 0;
    output_args->headless_commands = 0;
    output_args->headless_sweep = 0;
    output_args->headless_previews = 0;
    output_args->headless_round_trip = 0;
    output_args->coop_host = 0;
    output_args->coop_join = 0;
    output_args->coop_transport = 0;
    output_args->coop_join_code = 0;
    output_args->coop_code_file = 0;
    output_args->coop_play_server = 0;
    output_args->coop_password_file = 0;
    output_args->coop_net_settings = 0;
    output_args->coop_relay_only = 0;
    output_args->coop_reconnect = 0;
    output_args->coop_desync_step = 0;
    output_args->coop_rejoin_step = 0;
    output_args->coop_new_city_step = 0;
    output_args->coop_builds = 0;
    output_args->coop_saves = 0;
    output_args->coop_tame = 0;
    output_args->coop_wait = 0;
    output_args->coop_record = 0;
    output_args->coop_replay = 0;
    output_args->coop_split = 0;
    output_args->coop_realistic = 0;
    output_args->coop_hurry = 1;
    output_args->coop_campaign = 0;
    output_args->coop_new_campaign = 0;
    output_args->coop_no_files = 0;
    output_args->headless_fixtures = 0;
    output_args->headless_fuzz_events = 0;
    output_args->headless_fuzz_seed = 1;
    output_args->headless_fuzz_window = 0;
    output_args->headless_fuzz_trace = 0;

    for (int i = 1; i < argc; i++) {
        // we ignore "-psn" arguments, this is needed to launch the app
        // from the Finder on macOS.
        // https://hg.libsdl.org/SDL/file/c005c49beaa9/test/testdropfile.c#l47
        if (strncmp(argv[i], "-psn", 4) == 0) {
            continue;
        }
        if (strcmp(argv[i], "--display-scale") == 0) {
            if (i + 1 < argc) {
                int percentage = parse_decimal_as_percentage(argv[i + 1]);
                i++;
                if (percentage < 50 || percentage > 500) {
                    print_log(DISPLAY_SCALE_ERROR_MESSAGE);
                    ok = 0;
                } else {
                    output_args->display_scale_percentage = percentage;
                }
            } else {
                print_log(DISPLAY_SCALE_ERROR_MESSAGE);
                ok = 0;
            }
        } else if (strcmp(argv[i], "--cursor-scale") == 0) {
            if (i + 1 < argc) {
                int percentage = parse_decimal_as_percentage(argv[i + 1]);
                i++;
                if (percentage == 100 || percentage == 150 || percentage == 200) {
                    output_args->cursor_scale_percentage = percentage;
                } else {
                    print_log(CURSOR_SCALE_ERROR_MESSAGE);
                    ok = 0;
                }
            } else {
                print_log(CURSOR_SCALE_ERROR_MESSAGE);
                ok = 0;
            }
        } else if (strcmp(argv[i], "--display") == 0) {
            if (i + 1 < argc) {
                output_args->display_id = strtol(argv[i + 1], 0, 10);
                i++;
            } else {
                print_log(DISPLAY_ID_ERROR_MESSAGE);
                ok = 0;
            }
        } else if (strcmp(argv[i], "--headless") == 0 && i + 1 < argc) {
            output_args->headless_save = argv[++i];
        } else if (strcmp(argv[i], "--ticks") == 0 && i + 1 < argc) {
            output_args->headless_ticks = strtol(argv[++i], 0, 10);
        } else if (strcmp(argv[i], "--hash-interval") == 0 && i + 1 < argc) {
            output_args->headless_hash_interval = strtol(argv[++i], 0, 10);
        } else if (strcmp(argv[i], "--clock-seed") == 0 && i + 1 < argc) {
            output_args->headless_clock_seed = strtol(argv[++i], 0, 10);
        } else if (strcmp(argv[i], "--game-seed") == 0 && i + 1 < argc) {
            output_args->headless_game_seed = strtol(argv[++i], 0, 10);
        } else if (strcmp(argv[i], "--snapshot") == 0 && i + 2 < argc) {
            output_args->headless_snapshot_at = strtol(argv[++i], 0, 10);
            output_args->headless_snapshot = argv[++i];
        } else if (strcmp(argv[i], "--pieces") == 0) {
            output_args->headless_pieces = 1;
        } else if (strcmp(argv[i], "--view") == 0 && i + 1 < argc) {
            output_args->headless_view = strtol(argv[++i], 0, 10);
        } else if (strcmp(argv[i], "--guest-view") == 0 && i + 1 < argc) {
            output_args->headless_guest_view = strtol(argv[++i], 0, 10);
        } else if (strcmp(argv[i], "--commands") == 0) {
            output_args->headless_commands = 1;
        } else if (strcmp(argv[i], "--round-trip") == 0 && i + 1 < argc) {
            output_args->headless_round_trip = argv[++i];
        } else if (strcmp(argv[i], "--previews") == 0) {
            output_args->headless_previews = 1;
        } else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            output_args->coop_host = argv[++i];
        } else if (strcmp(argv[i], "--join") == 0 && i + 1 < argc) {
            output_args->coop_join = argv[++i];
        } else if (strcmp(argv[i], "--join-code") == 0 && i + 1 < argc) {
            output_args->coop_join_code = argv[++i];
        } else if (strcmp(argv[i], "--code-out") == 0 && i + 1 < argc) {
            output_args->coop_code_file = argv[++i];
        } else if (strcmp(argv[i], "--play-server") == 0 && i + 1 < argc) {
            output_args->coop_play_server = argv[++i];
        } else if (strcmp(argv[i], "--server-password-file") == 0 && i + 1 < argc) {
            output_args->coop_password_file = argv[++i];
        } else if (strcmp(argv[i], "--net-settings") == 0 && i + 1 < argc) {
            output_args->coop_net_settings = argv[++i];
        } else if (strcmp(argv[i], "--relay-only") == 0) {
            output_args->coop_relay_only = 1;
        } else if (strcmp(argv[i], "--transport") == 0 && i + 1 < argc) {
            output_args->coop_transport = argv[++i];
        } else if (strcmp(argv[i], "--reconnect") == 0) {
            output_args->coop_reconnect = 1;
        } else if (strcmp(argv[i], "--desync") == 0 && i + 1 < argc) {
            output_args->coop_desync_step = strtol(argv[++i], 0, 10);
        } else if (strcmp(argv[i], "--rejoin") == 0 && i + 1 < argc) {
            output_args->coop_rejoin_step = strtol(argv[++i], 0, 10);
        } else if (strcmp(argv[i], "--builds") == 0) {
            output_args->coop_builds = 1;
        } else if (strcmp(argv[i], "--saves") == 0) {
            output_args->coop_saves = 1;
        } else if (strcmp(argv[i], "--tame") == 0) {
            output_args->coop_tame = 1;
        } else if (strcmp(argv[i], "--wait") == 0) {
            output_args->coop_wait = 1;
        } else if (strcmp(argv[i], "--record") == 0 && i + 1 < argc) {
            output_args->coop_record = argv[++i];
        } else if (strcmp(argv[i], "--replay") == 0 && i + 1 < argc) {
            output_args->coop_replay = argv[++i];
        } else if (strcmp(argv[i], "--split-replay") == 0 && i + 1 < argc) {
            output_args->coop_split = argv[++i];
        } else if (strcmp(argv[i], "--realistic") == 0) {
            output_args->coop_realistic = 1;
        } else if (strcmp(argv[i], "--hurry") == 0 && i + 1 < argc) {
            output_args->coop_hurry = strtol(argv[++i], 0, 10);
        } else if (strcmp(argv[i], "--campaign") == 0 && i + 1 < argc) {
            output_args->coop_campaign = argv[++i];
        } else if (strcmp(argv[i], "--new-campaign") == 0 && i + 1 < argc) {
            output_args->coop_new_campaign = argv[++i];
        } else if (strcmp(argv[i], "--no-files") == 0) {
            output_args->coop_no_files = 1;
        } else if (strcmp(argv[i], "--new-city") == 0 && i + 1 < argc) {
            output_args->coop_new_city_step = strtol(argv[++i], 0, 10);
        } else if (strcmp(argv[i], "--sweep") == 0) {
            output_args->headless_sweep = 1;
        } else if (strcmp(argv[i], "--scenario") == 0) {
            output_args->headless_fixtures = 2;
        } else if (strcmp(argv[i], "--fixtures") == 0) {
            output_args->headless_fixtures = 1;
        } else if (strcmp(argv[i], "--fuzz") == 0 && i + 1 < argc) {
            output_args->headless_fuzz_events = strtol(argv[++i], 0, 10);
        } else if (strcmp(argv[i], "--fuzz-seed") == 0 && i + 1 < argc) {
            output_args->headless_fuzz_seed = strtol(argv[++i], 0, 10);
        } else if (strcmp(argv[i], "--fuzz-window") == 0 && i + 1 < argc) {
            output_args->headless_fuzz_window = argv[++i];
        } else if (strcmp(argv[i], "--fuzz-trace") == 0) {
            output_args->headless_fuzz_trace = 1;
        } else if (strcmp(argv[i], "--capture") == 0 && i + 2 < argc) {
            output_args->headless_capture_interval = strtol(argv[++i], 0, 10);
            output_args->headless_capture = argv[++i];
        } else if (strcmp(argv[i], "--windowed") == 0) {
            output_args->force_windowed = 1;
        } else if (strcmp(argv[i], "--asset-previewer") == 0) {
            output_args->launch_asset_previewer = 1;
        } else if (strcmp(argv[i], "--enable-joysticks") == 0) {
            output_args->enable_joysticks = 1;
        } else if (strcmp(argv[i], "--software-cursor") == 0) {
            output_args->use_software_cursor = 1;
        } else if (strcmp(argv[i], "--fullscreen") == 0) {
            output_args->force_fullscreen = 1;
        } else if (strcmp(argv[i], "--help") == 0) {
            add_blank_line = 0;
            ok = 0;
        } else if (strncmp(argv[i], "--", 2) == 0) {
            print_log_str(UNKNOWN_OPTION_ERROR_MESSAGE, argv[i]);
            ok = 0;
        } else {
            output_args->data_directory = argv[i];
        }
    }
    if (output_args->force_fullscreen && output_args->force_windowed) {
        print_log(WINDOWED_AND_FULLSCREEN_ERROR_MESSAGE);
        ok = 0;
    }

    if (!ok) {
        if (add_blank_line) {
            print_log("");
        }
        print_log("Usage: julius [ARGS] [DATA_DIR]");
        print_log("ARGS may be:");
        print_log("--display-scale NUMBER");
        print_log("          Scales the display by a factor of NUMBER. Number can be between 0.5 and 5");
        print_log("--cursor-scale NUMBER");
        print_log("          Scales the mouse cursor by a factor of NUMBER. Number can be 1, 1.5 or 2");
        print_log("--windowed");
        print_log("          Forces the game to start in windowed mode");
        print_log("--fullscreen");
        print_log("          Forces the game to start fullscreen");
        print_log("--display ID");
        print_log("          Forces the game to start on the specified display, numbered from 0");
        print_log("--asset-previewer");
        print_log("          Runs the extra asset previewer instead of the game");
        print_log("--enable-joysticks");
        print_log("          Enables joystick support");
        print_log("--software-cursor");
        print_log("          Uses a software cursor instead of the default hardware cursor");
        print_log("--headless SAVE [--ticks N] [--hash-interval N] [--clock-seed N] [--game-seed N]");
        print_log("          [--snapshot TICK FILE] [--pieces] [--view 0|2|4|6 [--guest-view 0|2|4|6]]\n          [--commands] [--fixtures|--scenario] [--sweep] [--previews]\n          [--round-trip FILE] [--capture INTERVAL FILE]\n          [--fuzz EVENTS [--fuzz-seed N] [--fuzz-window NAME] [--fuzz-trace]]");
        print_log("          Runs a saved game (absolute path) twice without a window and compares the results,\n          or with --capture draws it into FILE. Requires DATA_DIR");
        print_log("--host [ADDRESS:]PORT");
        print_log("          Waits for a second player to join the city you are playing. Use only on a trusted network");
        print_log("--join HOST:PORT");
        print_log("          Joins a co-op game. With --headless, either one plays a test game without a window");
        print_log("          [--desync STEP] on both makes the guest drift apart once; [--rejoin STEP] on both leaves and joins again");
        print_log("          [--new-city STEP] on the host loads SAVE again, which the guest must follow");
        print_log("          [--builds] on both has the guest place and demolish everything the build menu offers");
        print_log("          [--tame] on both keeps the random input mild, so that the city stays alive");
        print_log("          [--wait] on the host checks that time can wait for the guest");
        print_log("          [--campaign NAME] on the host puts the city in this campaign, [--new-campaign NAME]");
        print_log("          the replaced one in another; [--no-files] on the guest takes no files from the host");
        print_log("--join-code CODE");
        print_log("          Like --join, over the internet with the code the host got");
        print_log("--play-server HOST[:PORT] [--server-password-file FILE] [--code-out FILE]");
        print_log("          The server for play with a code, instead of the saved one. With --host, also waits\n          for a guest with a code, which --code-out writes to a file");
        print_log("--relay-only, --net-settings FILE");
        print_log("          Goes through the play server even where a direct way exists; keeps the network\n          settings in another file");
        print_log("--record FILE, --replay FILE");
        print_log("          With --headless, records a test game played alone, or replays a recording and");
        print_log("          compares the cities. --desync STEP and --new-city STEP work with --record too");
        print_log("--split-replay FILE [--realistic] [--hurry N]");
        print_log("          With --host or --join on both players, who play a recording again between them.");
        print_log("          The host's --realistic lets commands take effect when they arrive rather than in");
        print_log("          the recorded step; --hurry shortens the recorded waits N times");
        print_log("The last argument, if present, is interpreted as data directory for the Caesar 3 installation");
    }
    return ok;
}
