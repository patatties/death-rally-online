"""party-tunnel.py <host port> <first port> <joiners>: what a party of TwoFly does between two PCs, on this PC only.
Joiner n sends to 127.0.0.1:<first port + n>; the host sees him as 127.77.0.<n + 1> with a port of his own, and can only answer him there."""
import select, socket, sys

host, first, count = int(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
pairs, game = {}, {}
for n in range(1, count + 1):
    a = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); a.bind(("127.0.0.1", first + n))
    b = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); b.bind(("127.77.0.%d" % (n + 1), 0))
    pairs[a] = (b, True); pairs[b] = (a, False)
while True:
    for s in select.select(list(pairs), [], [])[0]:
        try: data, sender = s.recvfrom(4096)
        except ConnectionResetError: continue  # nobody on that port (yet)
        other, from_joiner = pairs[s]
        if from_joiner:
            game[s] = sender
            other.sendto(data, ("127.0.0.1", host))
        elif sender == ("127.0.0.1", host) and other in game: other.sendto(data, game[other])
