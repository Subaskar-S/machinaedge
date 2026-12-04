# Public demo deployment

One small Linux VM, the same `compose.yaml` as on a laptop, plus Caddy in front for HTTPS. Caddy
serves the dashboard on `/` and forwards `/api/*` and `/ws/*` to the backend, so the browser sees one
origin and needs no CORS.

## What was verified, and what was not

- Verified on a Mac with Docker Desktop: the `public` profile starts, Caddy answers on
  `https://localhost:8443` with a local certificate, the dashboard talks to the API and the live
  WebSocket through it (`wss://`), the browser scenarios of `make e2e` pass through it, and the fault
  endpoints answer `429 rate_limited` after the limit.
- Not verified: a real domain, a Let's Encrypt certificate, or a cloud VM. Those steps need a machine
  and a DNS name that only the owner has.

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

`git pull && docker compose --profile public up -d --build` keeps the history (named volume
`machinaedge_gateway-data`). `docker compose --profile public down` stops everything and keeps the
volume; add `-v` to delete the history.
