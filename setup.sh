#!/bin/bash
# setup.sh - builds both programs, creates the whole test network and starts
# both tunnel ends. Undo everything with: sudo ./cleanup.sh
#
#   main namespace:  tun0 10.8.0.1/24   veth0 192.168.99.1/24
#   namespace ns2:   tun1 10.8.0.2/24   veth1 192.168.99.2/24

NS=ns2
VETH0=veth0
VETH1=veth1
VIP0=192.168.99.1     # outer addresses: the veth cable, carry the UDP packets
VIP1=192.168.99.2
TUN0=tun0
TUN1=tun1
TIP0=10.8.0.1         # inner addresses: the TUN interfaces, the tunneled traffic
TIP1=10.8.0.2
MTU=1400              # leaves room for the 28 byte IP+UDP header on the veth
DIR="$(cd "$(dirname "$0")" && pwd)"
RUN=/run/toy-vpn

if [ "$(id -u)" -ne 0 ]; then
  echo "run with sudo: sudo $0" >&2
  exit 1
fi
for tool in ip gcc ping; do
  if ! command -v "$tool" >/dev/null; then
    echo "missing tool: $tool" >&2
    exit 1
  fi
done

# if anything fails below, remove what was already created
OK=0
trap 'if [ "$OK" -ne 1 ]; then echo; echo "setup failed, removing what was created"; "$DIR/cleanup.sh" -q; fi' EXIT
set -e

echo "== removing leftovers from earlier runs =="
"$DIR/cleanup.sh" -q

echo "== building =="
gcc -Wall -Wextra -O2 -o "$DIR/tun_interface" "$DIR/tun_interface.c"
gcc -Wall -Wextra -O2 -o "$DIR/socket" "$DIR/socket.c"

echo "== network namespace and veth pair =="
ip netns add "$NS"                              # a second, isolated network stack
ip link add "$VETH0" type veth peer name "$VETH1"   # the cable: two linked ends
ip link set "$VETH1" netns "$NS"                # move one end into the namespace
ip addr add "$VIP0/24" dev "$VETH0"
ip link set "$VETH0" up
ip netns exec "$NS" ip addr add "$VIP1/24" dev "$VETH1"
ip netns exec "$NS" ip link set "$VETH1" up
ip netns exec "$NS" ip link set lo up

echo "== checking the veth cable =="
if ! ping -c 2 -W 2 "$VIP1" >/dev/null; then
  echo "cannot reach $VIP1 over the veth cable" >&2
  exit 1
fi
echo "veth cable works"

echo "== creating the tun interfaces =="
"$DIR/tun_interface" "$TUN0" "$TIP0"
ip link set "$TUN0" mtu "$MTU" up
ip netns exec "$NS" "$DIR/tun_interface" "$TUN1" "$TIP1"
ip netns exec "$NS" ip link set "$TUN1" mtu "$MTU" up

echo "== starting both tunnel ends =="
mkdir -p "$RUN"
"$DIR/socket" "$TUN0" "$VIP0" "$VIP1" >"$RUN/main.log" 2>&1 &
echo $! >"$RUN/main.pid"
ip netns exec "$NS" "$DIR/socket" "$TUN1" "$VIP1" "$VIP0" >"$RUN/ns2.log" 2>&1 &
echo $! >"$RUN/ns2.pid"
sleep 1
for side in main ns2; do
  if ! kill -0 "$(cat "$RUN/$side.pid")" 2>/dev/null; then
    echo "the $side tunnel end exited, its output:" >&2
    cat "$RUN/$side.log" >&2
    exit 1
  fi
done

# from here on a failure leaves everything up so it can be inspected
OK=1
echo "== testing the tunnel: ping $TIP1 =="
if ping -c 3 -W 2 "$TIP1"; then
  echo
  echo "TUNNEL WORKS"
else
  echo >&2
  echo "ping through the tunnel failed. everything is left running to inspect:" >&2
  echo "  logs: $RUN/main.log  $RUN/ns2.log" >&2
  echo "  undo: sudo $DIR/cleanup.sh" >&2
  exit 1
fi

echo
echo "watch the packets (run the ping again in another terminal):"
echo "  sudo tcpdump -n -X -i $VETH0 udp port 5555        # outer UDP, XOR scrambled"
echo "  sudo ip netns exec $NS tcpdump -n -i $TUN1        # inner packets, readable"
echo "undo everything with: sudo $DIR/cleanup.sh"
