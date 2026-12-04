/** Where the backend lives. Set at build time (NEXT_PUBLIC_*); the defaults suit a local run. */
const DEFAULT_API = "http://localhost:8000";

/**
 * Next.js replaces `process.env.NEXT_PUBLIC_NAME` in the browser bundle only when the name is
 * written out in full. Reading `process.env` as an object (`env["NEXT_PUBLIC_NAME"]`) finds nothing
 * in the browser, so the values a Docker build passes in would be ignored.
 */
const BUILD_TIME_ENV: Record<string, string | undefined> = {
  NEXT_PUBLIC_API_BASE_URL: process.env.NEXT_PUBLIC_API_BASE_URL,
  NEXT_PUBLIC_WS_URL: process.env.NEXT_PUBLIC_WS_URL,
};
function trimSlash(value: string): string {
  return value.endsWith("/") ? value.slice(0, -1) : value;
}

export function apiBaseUrl(env: Record<string, string | undefined> = BUILD_TIME_ENV): string {
  return trimSlash(env["NEXT_PUBLIC_API_BASE_URL"] || DEFAULT_API);
}

export function websocketUrl(env: Record<string, string | undefined> = BUILD_TIME_ENV): string {
  const explicit = env["NEXT_PUBLIC_WS_URL"];
  if (explicit) {
    return explicit;
  }
  return `${apiBaseUrl(env).replace(/^http/, "ws")}/ws/telemetry`;
}
