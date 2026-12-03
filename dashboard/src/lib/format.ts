/** Times are shown in UTC everywhere: the same text on the server and in every browser. */
const CLOCK = new Intl.DateTimeFormat("en-GB", {
  hour: "2-digit",
  minute: "2-digit",
  second: "2-digit",
  hourCycle: "h23",
  timeZone: "UTC",
});

export function formatClock(iso: string | number | Date): string {
  return `${CLOCK.format(new Date(iso))} UTC`;
}

export function formatClockMs(iso: string | number | Date): string {
  const date = new Date(iso);
  return `${CLOCK.format(date)}.${String(date.getUTCMilliseconds()).padStart(3, "0")}`;
}

/** "4 s ago", "2 min ago". `now` is injected so the result is testable. */
export function formatAge(iso: string, now: number): string {
  const seconds = Math.max(0, Math.round((now - Date.parse(iso)) / 1000));
  if (seconds < 2) {
    return "just now";
  }
  if (seconds < 90) {
    return `${seconds} s ago`;
  }
  const minutes = Math.round(seconds / 60);
  if (minutes < 90) {
    return `${minutes} min ago`;
  }
  return `${Math.round(minutes / 60)} h ago`;
}

export function titleCase(id: string): string {
  return id
    .split(/[-_]/)
    .map((part) => (part.length > 0 ? `${part.slice(0, 1).toUpperCase()}${part.slice(1)}` : part))
    .join(" ");
}
