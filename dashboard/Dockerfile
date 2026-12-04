# Next.js dashboard. Build from the repository root:
#   docker build -f dashboard/Dockerfile -t machinaedge-dashboard \
#     --build-arg NEXT_PUBLIC_API_BASE_URL=http://localhost:8000 .
# The API address is compiled into the browser bundle, so it is a build argument.
FROM node:26-slim AS build
RUN corepack enable
WORKDIR /repo
COPY package.json pnpm-lock.yaml pnpm-workspace.yaml ./
COPY contracts/ts/package.json contracts/ts/
COPY dashboard/package.json dashboard/
RUN pnpm install --frozen-lockfile
COPY contracts/ts contracts/ts
COPY contracts/schemas contracts/schemas
COPY contracts/examples contracts/examples
COPY dashboard dashboard
ARG NEXT_PUBLIC_API_BASE_URL=http://localhost:8000
ARG NEXT_PUBLIC_WS_URL=
ENV NEXT_PUBLIC_API_BASE_URL=$NEXT_PUBLIC_API_BASE_URL NEXT_PUBLIC_WS_URL=$NEXT_PUBLIC_WS_URL \
    NEXT_TELEMETRY_DISABLED=1
RUN pnpm --filter @machinaedge/dashboard build

FROM node:26-slim AS runtime
ENV NODE_ENV=production NEXT_TELEMETRY_DISABLED=1 HOSTNAME=0.0.0.0 PORT=3000
WORKDIR /app
COPY --from=build --chown=node:node /repo/dashboard/.next/standalone ./
COPY --from=build --chown=node:node /repo/dashboard/.next/static ./dashboard/.next/static
USER node
EXPOSE 3000
HEALTHCHECK --interval=5s --timeout=3s --start-period=10s --retries=5 \
  CMD ["node", "-e", "fetch('http://127.0.0.1:3000/').then(r=>process.exit(r.ok?0:1)).catch(()=>process.exit(1))"]
CMD ["node", "dashboard/server.js"]
