#ifndef NET_FAULT_H
#define NET_FAULT_H

/**
 * @file
 * Bad networks for testing co-op over the internet, in builds with NET_ONLINE_FAULTS: libjuice's
 * datagrams, which are all but those to the play server's own port, go through here.
 */

extern volatile int netfault_loss; // percent of datagrams lost, each way
extern volatile int netfault_cut_all; // nothing arrives
extern volatile int netfault_cut_direct; // only what goes through the server arrives
extern volatile int netfault_server_port;

#endif // NET_FAULT_H
