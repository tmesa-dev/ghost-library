#!/usr/bin/env bash
# Turn an old PC running Ubuntu Server into the Ghost server. Run as a normal user with sudo:   bash home-server.sh
# Public HTTPS address comes from Tailscale Funnel (free): no domain, no router settings, works behind CGNAT.
set -euo pipefail
DIR="$HOME/ghost-library"
read -rp "Owner e-mail (the first account with this e-mail becomes the owner): " ADMIN_EMAIL
read -rsp "Access password for publishers (min 10 chars): " ACCESS_PASSWORD; echo
[ "${#ACCESS_PASSWORD}" -ge 10 ] || { echo "Password too short."; exit 1; }
read -rp "Gemini API key for AI YoungBoy (optional, Enter to skip): " GEMINI_KEY

command -v docker >/dev/null || curl -fsSL https://get.docker.com | sudo sh
command -v git >/dev/null || sudo apt-get install -y git
[ -d "$DIR/.git" ] && git -C "$DIR" pull -q || git clone -q https://github.com/tmesa-dev/ghost-library "$DIR"

# secrets stay on this machine only (file readable by you alone)
umask 077
cat > "$DIR/deploy/.env.home" <<ENV
ADMIN_EMAIL=$ADMIN_EMAIL
ACCESS_PASSWORD=$ACCESS_PASSWORD
GEMINI_KEY=$GEMINI_KEY
ENV
cat > "$DIR/deploy/docker-compose.home.yml" <<'YML'
services:
  ghost:
    build: { context: .., dockerfile: deploy/Dockerfile }
    restart: unless-stopped
    environment:
      Ghost__AdminEmail: ${ADMIN_EMAIL}
      Ghost__AccessPassword: ${ACCESS_PASSWORD}
      Ghost__GeminiKey: ${GEMINI_KEY:-}
    volumes: [ "ghostdata:/data" ]
    ports: [ "127.0.0.1:5080:5080" ]      # only this machine; Tailscale Funnel publishes it over HTTPS
volumes: { ghostdata: {} }
YML
sudo docker compose -f "$DIR/deploy/docker-compose.home.yml" --env-file "$DIR/deploy/.env.home" up -d --build

command -v tailscale >/dev/null || curl -fsSL https://tailscale.com/install.sh | sh
echo; echo ">>> Tailscale will print a login link. Open it on any device and sign in (free account)."
sudo tailscale up
echo; echo ">>> If the next command asks you to enable HTTPS / Funnel, open the link it prints, press the button, then run this script again."
sudo tailscale funnel --bg 5080
sleep 3
URL="https://$(tailscale status --json | python3 -c 'import json,sys; print(json.load(sys.stdin)["Self"]["DNSName"].rstrip("."))')"
echo; echo "Server address: $URL"; curl -fsS "$URL/health" && echo " <- reachable from the internet" || echo "Not reachable yet: check Funnel is enabled in the Tailscale admin page."
echo "Send me this address and I will build the PS4 app and Manager with it."
