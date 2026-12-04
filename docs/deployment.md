# Public demo deployment

One small Linux VM, the same `compose.yaml` as on a laptop, plus Caddy in front for HTTPS. Caddy
serves the dashboard on `/` and forwards `/api/*` and `/ws/*` to the backend, so the browser sees one
origin and needs no CORS.

## What was verified, and what was not

- Verified on a Mac with Docker Desktop: the `public` profile starts, Caddy answers on
  `https://localhost:8443` with a local certificate, the dashboard talks to the API and the live
  WebSocket through it (`wss://`), the browser scenarios of `make e2e` pass through it, and the fault
  endpoints answer `429 rate_limited` after the limit.
- Verified on the live demo, **https://machinaedge.duckdns.org** (Oracle Cloud Always Free
  `VM.Standard.E2.1.Micro`, x86_64, 1 GB RAM plus 2 GB swap, Ubuntu 24.04, region ap-hyderabad-1):
  Let's Encrypt certificate obtained by Caddy; `tools/smoke_test.py` passed; the Playwright scenarios
  for normal operation, fault with diagnosis and replay passed (`E2E_BASE_URL` and `E2E_API_URL` set to
  the public URL); a broker outage by hand (`docker compose stop mosquitto`: 64 records queued, drained
  after the restart); "Explain this event" answered with Gemini; the stack came back by itself after a
  VM reboot; ports 1883, 3000, 5020, 5021 and 8000 are closed from outside. The whole stack used about
  400 MB of RAM there.
- Not verified: behaviour under many simultaneous visitors, or uptime over weeks.

## The live demo VM (1 GB): build elsewhere, run there

A 1 GB VM cannot compile the gateway and the dashboard. The images are built on another machine for
the VM's architecture and copied over; the VM only runs them.

```bash
# On the build machine. The public address is compiled into the dashboard bundle.
D=machinaedge.duckdns.org
DOCKER_DEFAULT_PLATFORM=linux/amd64 COMPOSE_PROJECT_NAME=machinaedge-amd64 \
  NEXT_PUBLIC_API_BASE_URL=https://$D NEXT_PUBLIC_WS_URL=wss://$D/ws/telemetry docker compose build
docker save machinaedge-amd64-gateway machinaedge-amd64-backend machinaedge-amd64-simulator \
  machinaedge-amd64-dashboard | gzip -1 > images.tar.gz
rsync --partial images.tar.gz ubuntu@<vm>:/tmp/   # resumable; a slow uplink may need it
# On the VM (repository cloned, .env written with COMPOSE_PROJECT_NAME=machinaedge-amd64 and the values below)
gunzip -c /tmp/images.tar.gz | docker load
docker compose --profile public up -d --no-build
```

VM preparation used there: 2 GB swap file, iptables rules for 80 and 443 (Oracle's Ubuntu image blocks
them by default, in addition to the VCN security list), `systemctl enable docker`, and Docker log
rotation in `/etc/docker/daemon.json` (`json-file`, `max-size` 10m, `max-file` 3). The database grew
about 250 MB a day with the two simulated machines, so check `df -h` monthly.

`MACHINAEDGE_DOMAIN` may list several names (`machinaedge.duckdns.org, 1-2-3-4.sslip.io`); add each to
`MACHINAEDGE_CORS_ORIGINS` because the dashboard calls the API at the address it was built with.

## Steps on the VM

Needs Docker with Compose, ports 80 and 443 open, and a DNS `A` record for the domain pointing at the VM.

```bash
git clone https://github.com/Subaskar-S/machinaedge.git && cd machinaedge
cat > .env <<'ENV'
MACHINAEDGE_DOMAIN=demo.example.com
# Compiled into the browser bundle: the public address of this deployment.
NEXT_PUBLIC_API_BASE_URL=https://demo.example.com
NEXT_PUBLIC_WS_URL=wss://demo.example.com/ws/telemetry
# Everyone together may change faults this often per minute.
MACHINAEDGE_FAULT_RATE_PER_MINUTE=20
# Optional: "Explain this event" with Gemini. Keep the rate at or below the key's quota.
# MACHINAEDGE_LLM_MODEL=...
# MACHINAEDGE_LLM_API_KEY=...
MACHINAEDGE_AI_RATE_PER_MINUTE=3
ENV
docker compose --profile public up -d --build
```

The first build compiles the C++ gateway (a few minutes). Caddy obtains the certificate on the first
request. Check with `curl https://demo.example.com/api/health`, then
`python tools/smoke_test.py --api https://demo.example.com --dashboard https://demo.example.com`.

To fill the replay with history before showing it: `python tools/demo.py --api https://demo.example.com
--dashboard https://demo.example.com` (about three minutes, real time).

Trying it on a laptop first: set `MACHINAEDGE_DOMAIN=localhost`, `MACHINAEDGE_PUBLIC_HTTPS_PORT=8443`,
`NEXT_PUBLIC_API_BASE_URL=https://localhost:8443` and `NEXT_PUBLIC_WS_URL=wss://localhost:8443/ws/telemetry`
(rebuild the dashboard after changing them), then open `https://localhost:8443` and accept the local certificate.

## What the public can and cannot do

- Everyone can watch and replay. Anyone can press **Simulate fault**. That only changes the
  **simulated** machines through the simulator's control port. The gateway never writes to a machine,
  and no real equipment is reachable from the demo.
- The fault endpoints are limited for all visitors together (`MACHINAEDGE_FAULT_RATE_PER_MINUTE`,
  default 30, `0` = off). Reading is never limited.
- Only Caddy publishes ports to the internet (80 and 443). The dashboard, API and broker listen on
  `127.0.0.1` of the VM. Modbus (5020) and the simulator control port (5021) exist only on the
  Compose network.
- The demo broker accepts anonymous clients. It is not reachable from outside the VM, which is the
  only reason that is acceptable. Do not publish port 1883.

## Updating and stopping

On a machine with enough memory, `git pull && docker compose --profile public up -d --build` keeps the
history (named volume `<project>_gateway-data`). On the 1 GB VM do not build there: build the images
elsewhere and copy them as described above, then run `docker compose --profile public up -d --no-build`
(add a service name, for example `dashboard`, to restart only that one). History is kept either way. `docker compose --profile public down` stops everything and keeps the
volume; add `-v` to delete the history.
