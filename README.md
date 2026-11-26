# toy-vpn

A learning project in C: two small programs that build a tunnel between two
Linux "machines" living on one computer. A `ping` sent from one side is read
out of a virtual interface, wrapped in a UDP datagram, scrambled with a
repeating-key XOR, sent across a virtual cable, unscrambled, and written into
the second machine's virtual interface, where the kernel answers it.

It is a toy. XOR with a short key is **not** security (see
[Limitations](#limitations)). The point is to see, byte by byte, how a VPN is
built from TUN interfaces, UDP sockets and the kernel's routing table.

## The picture

```
        main namespace                                 namespace ns2
  ---------------------------                    ---------------------------
   ping 10.8.0.2                                    kernel answers 10.8.0.2
        |                                                    ^
        | route 10.8.0.0/24 dev tun0                         | write()
        v                                                    |
   tun0  10.8.0.1                                   tun1  10.8.0.2
        |  read()                                            ^
        v                                                    | write()
   socket (XOR)  --- sendto() --->                  socket (XOR)
        |                                                    ^
        | route 192.168.99.0/24 dev veth0                    | recvfrom()
        v                                                    |
   veth0  192.168.99.1  ===== virtual cable =====  veth1  192.168.99.2
                         UDP 5555, payload XORed
```

Two separate networks are involved, and keeping them apart is the key idea:

| Network | Interfaces | Addresses | Carries |
|---|---|---|---|
| Inner (tunneled) | `tun0`, `tun1` | `10.8.0.0/24` | The packets you actually want to protect (`ping`, `curl`, ...) |
| Outer (transport) | `veth0`, `veth1` | `192.168.99.0/24` | The UDP datagrams that carry the inner packets as payload |

Nothing in the kernel connects `tun0` to `veth0`. **Your `socket` program is
the link**: it copies bytes from a TUN file descriptor into a UDP socket and
back.

## Files

| File | What it does |
|---|---|
| `tun_interface.c` | Creates a TUN interface, gives it an IP and a `/24` mask, marks it persistent and exits. Usage: `./tun_interface <tun name> <ip>` |
| `socket.c` | Attaches to that TUN and relays: TUN to UDP (encrypt) and UDP to TUN (decrypt), using one `poll()` loop. Usage: `./socket <tun name> <local udp ip> <peer udp ip> [port]` |
| `setup.sh` | Builds both programs, creates the namespace, veth pair and TUNs, starts both tunnel ends and pings through the tunnel |
| `cleanup.sh` | Stops the tunnel ends and removes everything `setup.sh` created |
| `Makefile` | `make` builds both programs, `make clean` removes the binaries |

## Requirements

Linux, `gcc`, `make`, `iproute2` (the `ip` command), `ping`, and root (the
programs need `CAP_NET_ADMIN`, so use `sudo`). The kernel needs the `tun`
module (`/dev/net/tun` must exist; `sudo modprobe tun` otherwise).

## Quick start

```bash
sudo ./setup.sh        # build, create the network, start both ends, ping
```

A successful run ends with replies from `10.8.0.2` and `TUNNEL WORKS`.
`setup.sh` also sets the TUN MTU to 1400, which leaves room for the 28 bytes of
IP and UDP headers that wrap each inner packet, so a full-size packet does not
get fragmented on the veth. If a step fails it removes what it already created
(a failed tunnel ping is the exception: everything stays up so you can inspect
it). While it runs, in other terminals:

```bash
ping -c 3 10.8.0.2                                  # send traffic through the tunnel
sudo tcpdump -n -X -i veth0 udp port 5555           # outer packets: UDP, payload scrambled
sudo ip netns exec ns2 tcpdump -n -i tun1           # inner packets: readable ICMP
ip route get 10.8.0.2                               # kernel picks: dev tun0
```

Remove everything:

```bash
sudo ./cleanup.sh
```

`cleanup.sh` is safe to run at any time, also when nothing exists. It kills any
process named `socket`, so don't keep an unrelated program with that name
running. The tunnel ends' output is kept in `/run/toy-vpn/*.log` while they run.

## Running the steps by hand

`setup.sh` is just these commands in order. Run each tunnel end in its own
terminal to see its output.

```bash
# 1. a second "machine" and the cable to it
sudo ip netns add ns2
sudo ip link add veth0 type veth peer name veth1
sudo ip link set veth1 netns ns2
sudo ip addr add 192.168.99.1/24 dev veth0
sudo ip link set veth0 up
sudo ip netns exec ns2 ip addr add 192.168.99.2/24 dev veth1
sudo ip netns exec ns2 ip link set veth1 up
sudo ip netns exec ns2 ip link set lo up
ping -c 2 192.168.99.2                       # the cable must work before going on

# 2. the tunnel entrances (each command creates a persistent TUN and returns)
make
sudo ./tun_interface tun0 10.8.0.1
sudo ip link set tun0 up
sudo ip netns exec ns2 ./tun_interface tun1 10.8.0.2
sudo ip netns exec ns2 ip link set tun1 up

# 3. the two tunnel ends, one terminal each (they keep running)
sudo ./socket tun0 192.168.99.1 192.168.99.2
sudo ip netns exec ns2 ./socket tun1 192.168.99.2 192.168.99.1

# 4. test
ping -c 3 10.8.0.2
```

The `socket` arguments are the **outer** addresses: first this side's own veth
address, then the other side's veth address. The inner `10.8.0.x` addresses are
set earlier, by `tun_interface`.

## How it works

1. **`tun_interface` creates the entrance.** It opens `/dev/net/tun` and calls
   `ioctl(TUNSETIFF)` with `IFF_TUN | IFF_NO_PI`, which creates `tun0` and
   returns a file descriptor for it. It assigns the address with
   `SIOCSIFADDR`, then the mask with `SIOCSIFNETMASK` (the address ioctl alone
   guesses a classful `/8` for `10.x`). Finally `TUNSETPERSIST` keeps the
   interface alive after the program closes its descriptor, so a second
   program can attach to it. Without that, a TUN disappears with the process
   that created it, and a TUN with an open descriptor cannot be opened a second
   time (`EBUSY`).
2. **The kernel routes packets into it.** Setting `10.8.0.1/24` on `tun0` makes
   the kernel add the route `10.8.0.0/24 dev tun0`. A `ping 10.8.0.2` therefore
   ends up queued on `tun0`. Nothing is read from the Wi-Fi card.
3. **`socket` relays.** It attaches to the existing TUN (same `open` +
   `TUNSETIFF`) and loops on `poll()` over two descriptors:
   - TUN readable: `read()` one inner IP packet, XOR it, `sendto()` the peer's
     outer address.
   - UDP readable: `recvfrom()` a datagram, XOR it back, `write()` it into the
     TUN. The kernel treats it as a packet that just arrived on that interface.
   Each `read()`/`write()` on a TUN moves exactly one whole IP packet, so the
   bytes written must be a valid packet or the kernel drops them silently.
4. **The kernel answers.** In `ns2` the packet is addressed to `10.8.0.2`, an
   address that namespace owns, so it is delivered locally and the echo reply
   goes back through `tun1`, the same path in reverse.

Why `ns2` exists: an address is "local" per namespace. With both TUNs in one
namespace, `10.8.0.2` would be a local address and the ping would be delivered
over loopback without ever entering the tunnel. In a separate namespace it is
a remote address, so the routing table sends it into `tun0`.

## What a veth is, technically

**Definition.** A veth ("virtual Ethernet") is a pair of virtual Ethernet
interfaces, implemented in the kernel by `drivers/net/veth.c`. Each end is an
ordinary network device (a `struct net_device`, the same object a real NIC
driver registers), and the two are linked as peers. It is pure software: no
hardware, no bus, no radio, no DMA.

**Not a file descriptor.** A TUN device gives your program a file descriptor
(`/dev/net/tun`), and your code moves its packets with `read`/`write`. A veth
has no descriptor and no device node. Nothing in user space is attached to
either end: both ends are plain interfaces that the kernel's network stack
uses directly. That is why neither `tun_interface.c` nor `socket.c` contains
the word `veth`.

**Creation (what `ip link add veth0 type veth peer name veth1` does).** The
`ip` tool opens a netlink socket (`AF_NETLINK`, `NETLINK_ROUTE`) and sends one
`RTM_NEWLINK` message. It is nested like this:

```
RTM_NEWLINK
  IFLA_IFNAME      = "veth0"
  IFLA_LINKINFO
    IFLA_INFO_KIND = "veth"
    IFLA_INFO_DATA
      VETH_INFO_PEER
        (ifinfomsg)
        IFLA_IFNAME = "veth1"
```

The kernel finds the `veth` link type, and its `newlink` handler allocates and
registers both `net_device`s at once and points each at the other. You can
watch it: `sudo strace -e trace=sendto,sendmsg ip link add a type veth peer name b`.

**What each end has of its own.** A MAC address (random, different for each
end), an IP address if you assign one, an MTU, an up/down state and packet
counters (`ip -s link show veth0`). The carrier follows the peer: `veth0`
reports `NO-CARRIER` until `veth1` is also up. The two ends share nothing
else, which is why they need different addresses in the same subnet.

**Moving an end into a namespace.** `ip link set veth1 netns ns2` is another
`RTM_NEWLINK` with the attribute `IFLA_NET_NS_FD` (or `IFLA_NET_NS_PID`). The
kernel unregisters the device from one namespace and registers it in the
other. The move takes the interface down and drops its addresses, so you
configure it after moving it. That is the order `setup.sh` uses. The peer
keeps pointing at it across the namespace boundary, which is what the
`veth0@if5` notation in `ip a` shows (`5` is the peer's interface index).

**The data path (what happens at your `sendto()`).**

1. `sendto()` hands the payload to the UDP layer, which builds a UDP header,
   then IP builds an IP header with source `192.168.99.1`.
2. The routing table maps the destination `192.168.99.2` to the route
   `192.168.99.0/24 dev veth0`, so `veth0` is the output device. Your code
   never chose it: addresses and routes did.
3. ARP resolves `192.168.99.2` to `veth1`'s MAC (broadcast out `veth0`, and the
   kernel in `ns2` answers), and an Ethernet header is added.
4. The frame reaches `veth0`'s transmit function (`ndo_start_xmit`, which is
   `veth_xmit` in `veth.c`). On a real NIC this function would put the frame in
   a DMA ring and start the hardware. Here it simply hands the packet to the
   **peer's receive path** (`netif_rx` / NAPI), as if `veth1` had just received
   it from a wire.
5. In `ns2` the kernel runs the normal receive path on `veth1`: Ethernet, IP,
   UDP, and finally queues the payload on the socket bound to
   `192.168.99.2:5555`. `recvfrom()` in the second `socket` returns it.

**veth vs TUN vs a real NIC.**

| | `wlp0s20f3` (real NIC) | `veth0` | `tun0` |
|---|---|---|---|
| Kernel object | `net_device` | `net_device` | `net_device` |
| What is behind it | Wi-Fi chip, radio, the network | The peer `net_device` | Your process, through a file descriptor |
| Transmit function does | DMA to the card, radio | Calls the peer's receive path | Queues the packet for your `read()` |
| Frame format | Ethernet converted to 802.11 | Ethernet | Raw IP (no Ethernet header) |
| You hold a descriptor | No | No | Yes |
| Created by | Driver at boot | `ip link add ... type veth` | `/dev/net/tun` + `TUNSETIFF` |

**When a veth would appear in code.** If you built the outer packets yourself,
as in a raw-socket project, you would bind an `AF_PACKET` socket to the veth
(`sll_ifindex = if_nametoindex("veth0")`) and write the Ethernet, IP and UDP
headers by hand. This project uses an ordinary UDP socket instead, so the
kernel builds those headers and routing picks the veth.

**Inspecting it.**

```bash
ip -d link show veth0           # shows "veth" and link-netns ns2
ip -s link show veth0           # per-end packet counters
sudo ip netns exec ns2 ip a     # the other end lives here
ip route get 192.168.99.2       # "dev veth0": the link between your sendto() and the veth
ethtool -S veth0                # shows peer_ifindex (if ethtool is installed)
```

## Limitations

- **XOR is not encryption.** The key (`secret` in `socket.c`) repeats every five
  bytes, and every IP packet starts with predictable bytes (`45 00` for IPv4),
  so the key can be read from a capture: XOR any zero byte of the plaintext
  with the key and the key shows up unchanged in the ciphertext. Real VPNs use
  authenticated ciphers (for example ChaCha20-Poly1305) with a fresh nonce for
  every packet. There is also no authentication, so a forged datagram would be
  accepted as long as it decrypts to a valid packet.
- The key is compiled in and both ends must use the same one. If they differ,
  the kernel drops the garbage silently and the ping gets no replies.
- Only one peer, IPv4 outer addresses, no handshake, no keepalive.
- It is a test rig on one machine. A real deployment would put the two ends on
  separate computers and use real interface addresses instead of a veth.

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| `ioctl TUNSETIFF: Device or resource busy` | Another process still holds that TUN (an old `socket`, or a `tun_interface` that never exited). `sudo fuser -v /dev/net/tun` lists holders; run `sudo ./cleanup.sh` |
| `ip route get 10.8.0.2` says `local ... dev lo` | `10.8.0.2` exists in the main namespace, so a `tun_interface tun1 ...` was started without `ip netns exec ns2`. Run `sudo ./cleanup.sh` and start again |
| Ping gets no replies, no UDP on `veth0` | A tunnel end is not running or not attached: check `/run/toy-vpn/*.log`, and that `sudo fuser -v /dev/net/tun` lists two `socket` processes |
| UDP on `veth0` in one direction only | The other end is missing, has swapped addresses, or uses a different key |
| Old behaviour after editing the code | Stale binary: run `make clean && make` |
