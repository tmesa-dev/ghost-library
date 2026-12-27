# Cloud server (about 15 minutes)
1. **Rent a small Linux server (VPS)**: 1 vCPU / 1 GB RAM is enough (Hetzner, DigitalOcean, Contabo...). Choose Ubuntu 24.04. Note its public IP.
2. **Get a domain name.** Free option: duckdns.org (make e.g. `ghostlib.duckdns.org` and point it at the IP). A domain gives you HTTPS; without it logins travel in clear text.
3. On the server: `curl -fsSL https://get.docker.com | sh`, then `git clone https://github.com/tmesa-dev/ghost-library && cd ghost-library`.
4. `cp deploy/.env.example deploy/.env`, edit it, then `docker compose -f deploy/docker-compose.yml --env-file deploy/.env up -d --build`.
5. Check `https://YOUR-DOMAIN/health` answers `{"status":"ok"}`.
6. Register the owner account (same email as ADMIN_EMAIL): `POST https://YOUR-DOMAIN/auth/register` (see the README), then log in with Ghost Owner.
7. Give me the address and I build the PS4 package and the Manager with it baked in (`build-pkg.sh https://YOUR-DOMAIN`, `-p:GhostServer=https://YOUR-DOMAIN`).
Back up the `ghostdata` volume: it holds the database, the uploaded mods and the signing secret for logins.
Not tested on a real cloud machine.

## Alternative: an old PC at home (no rent, no domain)
Install Ubuntu Server on the PC, then run `bash deploy/home-server.sh` (it installs Docker, starts the server, and publishes it with Tailscale Funnel which gives a free HTTPS address). The PC must stay on and online. Not tested on a real machine.
