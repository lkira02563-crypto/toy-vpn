#!/bin/bash
# cleanup.sh - stops both tunnel ends and removes everything setup.sh created.
# Safe to run at any time, also when nothing exists.
#
# usage: sudo ./cleanup.sh [-q]        (-q: no output)

QUIET=0
[ "$1" = "-q" ] && QUIET=1
say() { [ "$QUIET" -eq 1 ] || echo "$@"; }

if [ "$(id -u)" -ne 0 ]; then
  echo "run with sudo: sudo $0" >&2
  exit 1
fi

RUN=/run/toy-vpn

say "== stopping the tunnel ends =="
for f in "$RUN/main.pid" "$RUN/ns2.pid"; do
  [ -f "$f" ] && kill "$(cat "$f")" 2>/dev/null
done
pkill -x socket 2>/dev/null     # fallback: any leftover process named socket
sleep 0.5

say "== removing interfaces =="
ip tuntap del dev tun0 mode tun 2>/dev/null    # persistent, outlives its programs
ip tuntap del dev tun1 mode tun 2>/dev/null    # only a stray copy in the main namespace
ip netns del ns2 2>/dev/null                   # also removes tun1 and veth1 inside it
ip link del veth0 2>/dev/null                  # usually gone with veth1 already
rm -rf "$RUN"

say "clean"
exit 0
