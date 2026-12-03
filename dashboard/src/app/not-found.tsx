import Link from "next/link";

export default function NotFound() {
  return (
    <div className="mx-auto flex max-w-xl flex-col gap-3 px-4 py-24 text-center">
      <h1 className="text-3xl">Page not found</h1>
      <p className="text-muted-foreground">There is nothing at this address.</p>
      <Link href="/" className="text-primary underline underline-offset-4">
        Back to the overview
      </Link>
    </div>
  );
}
