#ifndef NET_LINK_H
#define NET_LINK_H

#include <stddef.h>
#include <stdint.h>

/**
 * @file
 * What co-op needs of the network: a stream of bytes to the other game, however it gets there.
 *
 * Each way of getting there is a transport, built into the game and listed in a registry. The rules
 * every transport follows are in doc/network-transports.md. In short: everything here is called
 * from the game thread only, nothing waits, and the bytes arrive in order or the link ends.
 */

#define NET_TRANSPORT_API 1
#define NET_TARGET_MAX 256 // an address or a code, with the terminating 0
#define NET_DETAIL_MAX 160

typedef struct net_transport net_transport;

// A transport puts these first in whatever it keeps for a link or a listener
typedef struct {
    const net_transport *transport;
} net_link;

typedef struct {
    const net_transport *transport;
} net_listener;

typedef enum {
    NET_CONNECTING,
    NET_OPEN,
    NET_CLOSED
} net_state;

// how far connecting has got
typedef enum {
    NET_STAGE_STARTING,
    NET_STAGE_SERVER, // reaching the play server
    NET_STAGE_HOST, // looking for the host
    NET_STAGE_CODE, // checking the code
    NET_STAGE_PATH, // opening a way to the other game
    NET_STAGE_DONE
} net_stage;

typedef enum {
    NET_ROUTE_UNKNOWN,
    NET_ROUTE_LOCAL,
    NET_ROUTE_DIRECT,
    NET_ROUTE_RELAYED
} net_route;

// why a link ended, or could not be made
typedef enum {
    NET_END_NONE,
    NET_END_HERE, // closed by this side
    NET_END_PEER, // closed by the other side
    NET_END_SILENT, // path lost, no answer
    NET_END_BAD_INPUT, // not an address or code
    NET_END_NOT_FOUND, // host name unknown
    NET_END_REFUSED, // reached the machine, nothing listening
    NET_END_UNREACHABLE, // no answer
    NET_END_SERVER_UNSET, // no play server known
    NET_END_SERVER_SILENT, // the play server does not answer
    NET_END_SERVER_REFUSED, // wrong password, full, or too many tries
    NET_END_NO_HOST, // nobody is hosting under this code
    NET_END_WRONG_CODE,
    NET_END_CODE_USED_UP, // too many wrong tries; the host has a new one
    NET_END_BLOCKED, // the server lets this address into the room no more
    NET_END_VERSION, // the other game or the server speaks another version
    NET_END_LOCAL // out of memory, socket error, port in use
} net_end;

typedef struct {
    net_state state;
    net_stage stage;
    net_route route; // may change while open
    net_end end;
    uint32_t stage_millis; // time spent in this stage
    int round_trip_millis; // -1 if unknown
    char detail[NET_DETAIL_MAX]; // English, for the log; never a secret
} net_link_status;

typedef enum {
    NET_WAY_ADDRESS,
    NET_WAY_CODE
} net_way_kind;

typedef struct {
    net_way_kind kind;
    char text[NET_TARGET_MAX]; // a target a guest can connect to
} net_way;

typedef struct {
    net_state state; // connecting while preparing, open while ready for a guest
    net_end end;
    int num_ways; // how a guest can get in: addresses, or one code
    int ways_changed; // goes up when they do
    char detail[NET_DETAIL_MAX];
} net_listener_status;

typedef enum {
    NET_FIELD_TEXT,
    NET_FIELD_SECRET,
    NET_FIELD_NUMBER,
    NET_FIELD_BOOL
} net_field_type;

#define NET_FIELD_ADVANCED 1
#define NET_FIELD_HOSTING 2 // only matters to the host
#define NET_FIELD_JOINING 4 // the guest needs it too; asked on the join path if empty

// a setting of a transport
typedef struct {
    const char *key; // stored as "<transport id>.<key>"
    int label; // translation key
    int help; // translation key, or 0
    net_field_type type;
    const char *initial;
    int max_length;
    unsigned int flags;
} net_field;

typedef struct {
    const char *(*get)(void *context, const char *key); // the value of a field, never 0
    void *context;
} net_options;

#define NET_CAP_ADDRESS 1 // joins by "host:port"
#define NET_CAP_CODE 2 // joins by a short code
#define NET_CAP_AUTHENTICATES 4 // proves the peer knows the secret, and encrypts

struct net_transport {
    int api_version; // NET_TRANSPORT_API
    const char *id; // names it in settings and on the command line
    int name; // translation key
    unsigned int capabilities;
    const net_field *fields;
    int num_fields;

    // host
    net_listener *(*listen)(const net_options *options, net_end *error);
    void (*listener_status)(net_listener *listener, net_listener_status *status);
    int (*listener_way)(net_listener *listener, int index, net_way *way);
    net_link *(*accept)(net_listener *listener); // 0 if none
    void (*listener_close)(net_listener *listener);

    // guest
    net_link *(*connect)(const char *target, const net_options *options, net_end *error);
    // connects again after a loss, from a link that was open and is then closed by the caller;
    // 0 if only connect can
    net_link *(*reconnect)(net_link *lost, const net_options *options, net_end *error);

    // either
    void (*status)(net_link *link, net_link_status *status);
    int (*send)(net_link *link, const void *data, size_t size);
    int (*receive)(net_link *link, void *data, size_t size);
    void (*close)(net_link *link);

    void (*poll)(void); // once a frame, also with no links open; may be 0
    void (*shutdown)(void); // before the game exits; may be 0
};

/**
 * @return How many transports are built in
 */
int net_num_transports(void);

/**
 * @return The transport at that place in the registry, or 0
 */
const net_transport *net_transport_at(int index);

/**
 * @return The transport of that name, or 0 if it is not built in
 */
const net_transport *net_transport_by_id(const char *id);

/**
 * Gives every transport its turn, once a frame
 */
void net_transports_poll(void);

/**
 * Lets every transport finish up before the game exits
 */
void net_transports_shutdown(void);

/**
 * @return The number of bytes taken, 0 if none can be taken now, or -1 if the link has ended
 */
int net_link_send(net_link *link, const void *data, size_t size);

/**
 * @return The number of bytes received, 0 if there are none now, or -1 if the link has ended and
 * everything that arrived has been received
 */
int net_link_receive(net_link *link, void *data, size_t size);

void net_link_get_status(net_link *link, net_link_status *status);

/**
 * Ends a link, which must not be used again. 0 is allowed.
 */
void net_link_close(net_link *link);

/**
 * @return A guest's link, or 0 if none is waiting
 */
net_link *net_listener_accept(net_listener *listener);

/**
 * Stops listening. 0 is allowed.
 */
void net_listener_close(net_listener *listener);

#endif // NET_LINK_H
