# Network transports for co-op

Co-op (`src/net/coop.*`) needs one thing of the network: a stream of bytes to the other game. A
transport provides it. The interface is `src/net/link.h`; transports live in `src/net/transport/`
and are built into the game. There is no loading of libraries at run time, since both players need
the same build anyway.

| Transport | File | Joins by | Checks the other player |
|---|---|---|---|
| `tcp` | `transport/tcp.c`, over `platform/net.c` | `host:port` | no |
| `online` | `transport/online/`, over ICE (`ext/libjuice`) and KCP (`ext/kcp`) | a 7-character code | yes |
| `fake`, for tests | `transport/fake.c`, over `tcp` | `host:port` | no |

`fake` is only built with `-DTRANSPORT_FAKE=ON`. It puts delays, small uneven pieces, stalls, slow
connecting and sudden loss on top of `tcp`, as its `faults` setting says (see the file).

## Objects

- A **listener** is the host waiting. It says whether it is ready and lists the **ways** in
  (addresses or a code) that a guest can use. `accept` hands out a link for each guest.
- A **link** is one connection to the other game.
- A transport keeps whatever it needs behind them: `net_link` or `net_listener` is the first member
  of its own struct. Callers use the `net_link_*` and `net_listener_*` functions.
- **Options** are how a transport reads its settings: each has a `net_field` describing it, and
  `net_options.get` returns its value, never 0.

## The contract

1. **Threads.** Every function is called from the game thread only. A transport may run threads,
   but hides them behind its own locked, bounded buffers; nothing calls into the game.
2. **Never block.** All functions return at once. The one exception allowed is resolving a host
   name.
3. **Stream.** Bytes arrive once, in order, or the link closes. There are no message boundaries.
4. **Send** returns how many bytes were taken, 0 if none can be now, or -1 if the link has ended.
   The transport keeps a bounded buffer (about 256 KB), so 0 is its backpressure. Taken is not
   delivered.
5. **Receive** returns bytes read, 0 if there are none now, or -1 once the link has ended and
   everything that arrived has been read. -1 then stays.
6. **State** only moves forward: connecting, open, closed. `send` and `receive` return 0 while
   connecting.
7. **Connecting ends.** The transport fails an attempt itself, with a reason (`net_end`).
8. **Keep-alive** of the path is the transport's job. The game sends a ping when quiet for 1 s and
   gives up after 30 s of silence; a transport must not give up an open link sooner than that.
9. **Close** invalidates the handle at once. Bytes already taken are still sent for up to 5 s (a
   host's refusal must arrive), which `poll` carries out. Closing 0 is allowed through
   `net_link_close` and `net_listener_close`.
10. **Secrets.** Codes, passwords and keys are never logged, nor put into `detail`.

`poll` is called once a frame whether or not a link is open, and `shutdown` once before the game
exits. Either may be 0.

### Where `tcp` falls short of this for now

- Looking up a host name waits, as the contract allows for now. An attempt to connect is given up
  after 10 s.
- Sending after `close` is left to the operating system, which may drop it if input was left
  unread.

## Play with a code (`online`)

The host and the guest each talk to a play server, `duumviri-server`, which anyone can run. It
pairs them by the first three characters of the code, passes sealed messages
between them while they look for a way to each other, and relays their packets if there is none.
Hosting needs the server's password; joining does not.

The other four characters are a secret the server never learns: both ends run CPace over it, and
everything after that is encrypted. A guest gets one try at the code each time it enters the room.
After a wrong one the host looks at no other for 5 s, and five wrong tries use a code up. A guest
who loses the connection joins again with a token kept in memory, without typing the code. The
server limits what one address can do too, such as how often it may enter a room without being let
in: see its README.

With "Always relay" the game sends only to relays of the play server, whatever the other side says
a relay is, so its own address does not reach the other player.

The built-in server name is the CMake option `COOP_PLAY_SERVER`, empty unless a build sets it.
Players can change it in the game.

## Settings

Transport settings the player has changed are kept in `augustus-net.ini` in the configuration
folder, readable by its owner only where the system allows. The server password is stored there
unencrypted. On the command line: `--play-server HOST[:PORT]`, `--server-password-file FILE`,
`--relay-only`, `--net-settings FILE`; `--host` with `--play-server` also hosts by code,
`--code-out FILE` writes the code there, and `--join-code CODE` joins with one.

## Adding a transport

1. Copy `src/net/transport/tcp.c` and fill in a `net_transport`, with `api_version` set to
   `NET_TRANSPORT_API` and an `id` of its own.
2. Declare its settings in `fields`, and add translation keys for its name and theirs.
3. Set its capabilities. `NET_CAP_AUTHENTICATES` says that the link proves the other player knows a
   shared secret and that it is encrypted.
4. Add it to `src/net/transport/registry.c`, and to `CMakeLists.txt` behind a `TRANSPORT_<NAME>`
   option that is off on platforms it cannot be built for. Dependencies go in `ext/`, with their
   licence and upstream version.
5. Run the conformance test, then play a test game between two processes over it.

## Tests

- `-DNET_CONFORMANCE_TEST=ON` also builds `net_conformance` from `tests/net/conformance.c`. It
  checks every built-in transport that joins by address against the contract, over the loopback
  interface: `net_conformance [PORT [FAULTS]]`.
- A build with `fake` plays a headless game over it with `--transport fake:FAULTS` on both sides.
  With `--reconnect` on both too, a guest whose link is cut joins again, for example
  `--transport fake:seed=5,delay=20,chunk=3000,cut=120000,cuts=2 --reconnect`.
