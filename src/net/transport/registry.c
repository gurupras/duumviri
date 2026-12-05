#include "net/link.h"

#include <string.h>

#ifdef NET_TRANSPORT_TCP
extern const net_transport net_transport_tcp;
#endif
#ifdef NET_TRANSPORT_ONLINE
extern const net_transport net_transport_online;
#endif
#ifdef NET_TRANSPORT_FAKE
extern const net_transport net_transport_fake;
#endif

// ends with 0, so that it is never empty
static const net_transport *const transports[] = {
#ifdef NET_TRANSPORT_TCP
    &net_transport_tcp,
#endif
#ifdef NET_TRANSPORT_ONLINE
    &net_transport_online,
#endif
#ifdef NET_TRANSPORT_FAKE
    &net_transport_fake,
#endif
    0
};

#define NUM_TRANSPORTS ((int) (sizeof(transports) / sizeof(transports[0])) - 1)

int net_num_transports(void)
{
    return NUM_TRANSPORTS;
}

const net_transport *net_transport_at(int index)
{
    return index >= 0 && index < NUM_TRANSPORTS ? transports[index] : 0;
}

const net_transport *net_transport_by_id(const char *id)
{
    for (int i = 0; i < NUM_TRANSPORTS; i++) {
        if (strcmp(transports[i]->id, id) == 0) {
            return transports[i];
        }
    }
    return 0;
}

void net_transports_poll(void)
{
    for (int i = 0; i < NUM_TRANSPORTS; i++) {
        if (transports[i]->poll) {
            transports[i]->poll();
        }
    }
}

void net_transports_shutdown(void)
{
    for (int i = 0; i < NUM_TRANSPORTS; i++) {
        if (transports[i]->shutdown) {
            transports[i]->shutdown();
        }
    }
}

int net_link_send(net_link *link, const void *data, size_t size)
{
    return link->transport->send(link, data, size);
}

int net_link_receive(net_link *link, void *data, size_t size)
{
    return link->transport->receive(link, data, size);
}

void net_link_get_status(net_link *link, net_link_status *status)
{
    link->transport->status(link, status);
}

void net_link_close(net_link *link)
{
    if (link) {
        link->transport->close(link);
    }
}

net_link *net_listener_accept(net_listener *listener)
{
    return listener->transport->accept(listener);
}

void net_listener_close(net_listener *listener)
{
    if (listener) {
        listener->transport->listener_close(listener);
    }
}
