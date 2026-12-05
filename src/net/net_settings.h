#ifndef NET_SETTINGS_H
#define NET_SETTINGS_H

#include "net/link.h"

/**
 * @file
 * The settings of the transports, as their fields describe them. They are kept apart from the
 * game's configuration, in augustus-net.ini: some are longer or secret, and the configuration's
 * texts are written to the log.
 */

/**
 * @return The value of a setting: as given on the command line, else as saved, else the field's
 * initial one, else empty. Good until the setting changes
 */
const char *net_settings_get(const net_transport *transport, const char *key);

/**
 * Saves a setting
 * @return Whether it could be written
 */
int net_settings_set(const net_transport *transport, const char *key, const char *value);

/**
 * Gives a setting a value for this run only
 */
void net_settings_override(const char *transport_id, const char *key, const char *value);

/**
 * Applies what the command line says about play over the internet. Each argument may be 0
 * @param file Another settings file, see net_settings_use_file()
 * @param server The play server, "host" or "host:port"
 * @param password_file A file with the server's password on its first line
 * @param relay_only Whether to go through the server even where a direct way exists
 * @return 0 if the password file cannot be read
 */
int net_settings_apply_arguments(const char *file, const char *server, const char *password_file, int relay_only);

/**
 * Uses another file than the usual one. To be called before anything else
 */
void net_settings_use_file(const char *path);

#endif // NET_SETTINGS_H
