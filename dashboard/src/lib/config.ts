/** Where the backend lives. Set at build time (NEXT_PUBLIC_*); the defaults suit a local run. */
const DEFAULT_API = "http://localhost:8000";

function trimSlash(value: string): string {
  return value.endsWith("/") ? value.slice(0, -1) : value;
}

export function apiBaseUrl(env: Record<string, string | undefined> = process.env): string {
  return trimSlash(env["NEXT_PUBLIC_API_BASE_URL"] || DEFAULT_API);
}

export function websocketUrl(env: Record<string, string | undefined> = process.env): string {
  const explicit = env["NEXT_PUBLIC_WS_URL"];
  if (explicit) {
    return explicit;
  }
  return `${apiBaseUrl(env).replace(/^http/, "ws")}/ws/telemetry`;
}
