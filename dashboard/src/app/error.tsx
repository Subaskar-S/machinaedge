"use client";

import { Button } from "@/components/ui/button";

/** Last line of defence: an unexpected rendering failure shows this instead of a blank page. */
export default function ErrorPage({ reset }: { error: Error; reset: () => void }) {
  return (
    <div
      className="mx-auto flex max-w-xl flex-col items-center gap-3 px-4 py-24 text-center"
      role="alert"
    >
      <h1 className="text-3xl">This view failed to render</h1>
      <p className="text-muted-foreground">
        The data connection is unaffected. Try again, or reload the page.
      </p>
      <Button onClick={reset}>Try again</Button>
    </div>
  );
}
