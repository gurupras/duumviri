#ifndef PLATFORM_ARGUMENTS_H
#define PLATFORM_ARGUMENTS_H

typedef struct {
    const char *data_directory;
    int display_scale_percentage;
    int cursor_scale_percentage;
    int force_windowed;
    int launch_asset_previewer;
    int enable_joysticks;
    int use_software_cursor;
    int force_fullscreen;
    int display_id;
    const char *headless_save;
    int headless_ticks;
    int headless_hash_interval;
    int headless_clock_seed;
    int headless_game_seed;
    const char *headless_snapshot;
    int headless_snapshot_at;
    int headless_pieces;
    int headless_guest_view; // -1: the same as headless_view
    int headless_view; // -1: leave the saved view; else 0, 2, 4 or 6
    const char *headless_capture;
    int headless_capture_interval;
    int headless_commands;
    int headless_sweep;
    int headless_previews;
    const char *coop_host;
    const char *coop_join;
    const char *coop_transport;
    const char *coop_join_code;
    const char *coop_code_file;
    const char *coop_play_server;
    const char *coop_password_file;
    const char *coop_net_settings;
    int coop_relay_only;
    int coop_reconnect;
    int coop_desync_step;
    int coop_rejoin_step;
    int coop_new_city_step;
    int coop_builds;
    int coop_saves;
    int coop_tame;
    int coop_wait;
    const char *coop_record;
    const char *coop_replay;
    const char *coop_split;
    int coop_realistic;
    int coop_hurry;
    const char *coop_campaign;
    const char *coop_new_campaign;
    int coop_no_files;
    int headless_fixtures;
    int headless_fuzz_events;
    int headless_fuzz_seed;
    const char *headless_fuzz_window;
    int headless_fuzz_trace;
    const char *headless_round_trip;
} augustus_args;

int platform_parse_arguments(int argc, char **argv, augustus_args *output_args);

#endif // PLATFORM_ARGUMENTS_H
