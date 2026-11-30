#ifndef NET_COOP_WIRE_H
#define NET_COOP_WIRE_H

#include "core/buffer.h"
#include "game/command.h"

/**
 * @file
 * How a command is laid out between the two players and in a recording.
 */

// type, arguments, who gave it
#define COOP_COMMAND_SIZE (4 * (2 + GAME_COMMAND_MAX_ARGS))

void coop_write_command(buffer *buf, const game_command *command);

void coop_read_command(buffer *buf, game_command *command);

#endif // NET_COOP_WIRE_H
