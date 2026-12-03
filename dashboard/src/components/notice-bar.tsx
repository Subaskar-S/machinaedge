import { Alert, AlertDescription, AlertTitle } from "@/components/ui/alert";
import type { Notice } from "@/lib/connectivity";
import { cn } from "@/lib/utils";

import { SeverityMark } from "./severity-mark";

/** What the user must know before trusting the numbers below. Empty when everything is well. */
export function NoticeBar({ notices }: { notices: readonly Notice[] }) {
  if (notices.length === 0) {
    return null;
  }
  return (
    <div className="flex flex-col gap-2" role="status" aria-live="polite">
      {notices.map((notice) => (
        <Alert
          key={notice.id}
          data-notice={notice.id}
          className={cn(
            notice.tone === "bad"
              ? "border-critical/50 bg-critical/10"
              : "border-warning/50 bg-warning/10",
          )}
        >
          <SeverityMark severity={notice.tone === "bad" ? "critical" : "warning"} decorative />
          <AlertTitle>{notice.title}</AlertTitle>
          <AlertDescription>{notice.text}</AlertDescription>
        </Alert>
      ))}
    </div>
  );
}
