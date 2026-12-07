"""Reproduce two relay restart bugs using UDP clients on loopback."""

import argparse
import re
import select
import socket
import subprocess
import sys
import time


OPEN = 1
JOIN = 2
ACCEPT = 4
REJECT = 5
JOINED = 6
ROSTER = 7
RESTART = 12
WAIT = 3.0


def receive(sock, timeout=WAIT):
    deadline = time.monotonic() + timeout
    while (remaining := deadline - time.monotonic()) > 0:
        sock.settimeout(remaining)
        try:
            packet = sock.recv(4096)
        except socket.timeout:
            return None
        if packet and packet[0] != ROSTER:
            return packet
    return None


def require_packet(actual, expected, step):
    if actual != expected:
        raise RuntimeError(f"{step} returned {actual!r}, expected {expected!r}")


def reproduce(address):
    with (
        socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as host,
        socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as guest,
        socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as newcomer,
    ):
        for sock in (host, guest, newcomer):
            sock.connect(address)

        host.send(bytes([OPEN]))
        accepted = receive(host)
        if accepted is None or len(accepted) != 17 or accepted[0] != ACCEPT:
            raise RuntimeError(f"Open returned {accepted!r}")
        token = accepted[1:]
        join = bytes([JOIN]) + token
        guest.send(join)
        require_packet(receive(guest), bytes([JOINED, 2]), "Guest Join")

        restart_notice = bytes([RESTART])
        host.send(restart_notice + token)
        require_packet(receive(host), restart_notice, "Host Restart notice")
        # Consume the guest's first notice without acting on it to simulate loss.
        require_packet(receive(guest), restart_notice, "Guest Restart notice")
        retry = receive(guest)
        lost_notice = retry is None
        if lost_notice:
            print(f"REPRODUCED: No second Restart notice within {WAIT:g} seconds")
        else:
            require_packet(retry, restart_notice, "Retried guest Restart notice")
            print("PASS: Guest received a second Restart notice")

        # Neither original seat has rejoined. Send an ordinary Join with no seat byte.
        newcomer.send(join)
        response = receive(newcomer)
        admitted = response is not None and len(response) == 2 and response[0] == JOINED
        if admitted:
            print(f"REPRODUCED: Ordinary Join took seat {response[1]} during restart")
        else:
            require_packet(response, bytes([REJECT]), "Ordinary Join during restart")
            print("PASS: Ordinary Join rejected during restart")

        return int(lost_notice or admitted)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("relay_server", help="path to the built relay_server executable")
    args = parser.parse_args()
    try:
        with subprocess.Popen([args.relay_server, "0"], stdout=subprocess.PIPE) as relay:
            try:
                ready, _, _ = select.select([relay.stdout], [], [], WAIT)
                line = relay.stdout.readline() if ready else b""
                port = re.match(rb"Relay listening on port (\d+) ", line)
                if not port:
                    raise RuntimeError(f"Relay startup returned {line!r}")
                return reproduce(("127.0.0.1", int(port[1])))
            finally:
                if relay.poll() is None:
                    relay.terminate()
                    try:
                        relay.wait(timeout=WAIT)
                    except subprocess.TimeoutExpired:
                        relay.kill()
    except (OSError, RuntimeError) as exc:
        print(f"INCONCLUSIVE: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
