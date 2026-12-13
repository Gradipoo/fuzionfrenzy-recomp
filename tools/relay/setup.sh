#!/bin/sh
# Installs relay_server on a public Debian or Ubuntu server as a service.
# Run as root:  curl -fsSL https://raw.githubusercontent.com/Gradipoo/fuzionfrenzy-recomp/main/tools/relay/setup.sh | sh
# PORT and GAMES may be set first. The defaults are UDP 9999 and 64 games at once.
set -eu
PORT="${PORT:-9999}"
GAMES="${GAMES:-64}"
SRC="https://raw.githubusercontent.com/Gradipoo/fuzionfrenzy-recomp/main/tools/relay_server.cpp"

apt-get update -q
apt-get install -y -q g++ curl
tmp=$(mktemp -d)
curl -fsSL "$SRC" -o "$tmp/relay_server.cpp"
g++ -std=c++20 -O2 "$tmp/relay_server.cpp" -o /usr/local/bin/relay_server
rm -rf "$tmp"

id fuzion-relay >/dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin fuzion-relay
cat > /etc/systemd/system/fuzion-relay.service <<UNIT
[Unit]
Description=Fuzion Frenzy internet relay
After=network-online.target

[Service]
User=fuzion-relay
ExecStart=/usr/local/bin/relay_server $PORT $GAMES
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
UNIT
systemctl daemon-reload
systemctl enable --now fuzion-relay
systemctl restart fuzion-relay

if command -v ufw >/dev/null 2>&1 && ufw status | grep -q "Status: active"; then
    ufw allow "$PORT/udp"
fi

ip=$(curl -fsS https://api.ipify.org || echo "<this server's IP>")
echo "Relay running on UDP $PORT. Set FUZION_RELAY=$ip:$PORT, or put it in kDefaultRelay."
echo "If the provider has its own firewall, allow UDP $PORT there too."
