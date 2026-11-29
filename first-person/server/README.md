# Online relay server (optional)

You don't need this to play online: by default **Play: Online** goes through
free public servers (see `native/broker.h`). Run this relay only if you'd
rather not depend on those.

Lets phones on different networks play together (mobile data, different Wi-Fi,
different cities). The host's phone and every player's phone talk to this small
program, which passes the game's packets between them. It stores nothing, logs
no packet contents, and uses about 15 MB of memory.

You need one always-on machine with a public IP address and **UDP port 47016**
open. Any small Linux VPS works. Free options:

- **Oracle Cloud Always Free** (recommended): an Ampere or AMD "Always Free" VM
  costs nothing. Sign-up asks for a card to verify identity; Always Free
  resources are not charged.
- **Google Cloud free tier**: one `e2-micro` VM in `us-west1`, `us-central1` or
  `us-east1` is free each month (also asks for a card). Far from Asia, so higher
  ping there.
- **A home PC**: works while it is on; forward UDP 47016 on the router to it and
  use the router's public IP (changes unless you use a dynamic-DNS name).

GitHub Pages and similar static hosting can't run it: they only serve files.

## Install (Ubuntu/Debian VM)

```sh
sudo apt-get update && sudo apt-get install -y python3 curl
sudo mkdir -p /opt/breakdown-relay
sudo curl -fsSL -o /opt/breakdown-relay/relay.py \
  https://raw.githubusercontent.com/vrtxqz-pixel/Teardown-Mobile-Port-by-zylxee/hoplite/fp-3d-weapons/first-person/server/relay.py
sudo curl -fsSL -o /etc/systemd/system/breakdown-relay.service \
  https://raw.githubusercontent.com/vrtxqz-pixel/Teardown-Mobile-Port-by-zylxee/hoplite/fp-3d-weapons/first-person/server/breakdown-relay.service
sudo systemctl daemon-reload && sudo systemctl enable --now breakdown-relay
systemctl status breakdown-relay --no-pager      # "relay listening on UDP 0.0.0.0:47016"
```

(Or copy `relay.py` and `breakdown-relay.service` there by hand.)

Then open UDP 47016 in **both** firewalls:

- The cloud's network rules. Oracle: *Networking > Virtual cloud networks >
  your VCN > Security lists > Add ingress rule*, source `0.0.0.0/0`, protocol
  UDP, destination port 47016. Google Cloud: *VPC network > Firewall > Create
  rule*, ingress, `0.0.0.0/0`, UDP 47016.
- The VM's own firewall. Oracle's Ubuntu images block it by default:
  `sudo iptables -I INPUT -p udp --dport 47016 -j ACCEPT && sudo netfilter-persistent save`
  (`sudo ufw allow 47016/udp` where ufw is used).

## In the game

Play > Multiplayer, tap **Online server** and type the VM's public IP (or a
domain name pointing at it; add `:port` if you changed the port). The address
is saved. Every phone needs the same address.

- Host: Host a game > **Play: Online** > Start server. The room code (6
  characters, like `K7Q2M9`) is in the pause menu, with Copy.
- Players: Join a game, type or paste the room code, Join.

If it fails, the message under the Join button says why: no answer from the
server (address, firewall, or the relay isn't running), no game with that code,
or the game is full.

## Limits

8 phones per room (as in the game), 2000 rooms, 200 packets/s per phone,
30 create/join attempts per minute per IP address. A phone silent for 90 s
(`--idle`) is dropped; when the host leaves, the room closes. Room codes are
random, not secret: anyone with the code and the server address can join, and
the host can kick or ban from the pause menu.

Check it from any computer: `python3 relay_check.py <address>` creates a room,
joins it and passes a packet through, printing the round-trip time.
