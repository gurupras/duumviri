#include "coop_wire.h"

void coop_write_command(buffer *buf, const game_command *command)
{
    buffer_write_i32(buf, command->type);
    for (int i = 0; i < GAME_COMMAND_MAX_ARGS; i++) {
        buffer_write_i32(buf, command->args[i]);
    }
    buffer_write_i32(buf, command->from_guest);
}

void coop_read_command(buffer *buf, game_command *command)
{
    command->type = buffer_read_i32(buf);
    for (int i = 0; i < GAME_COMMAND_MAX_ARGS; i++) {
        command->args[i] = buffer_read_i32(buf);
    }
    command->from_guest = buffer_read_i32(buf);
}
