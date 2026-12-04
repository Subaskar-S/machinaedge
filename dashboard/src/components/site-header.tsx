"use client";

import Link from "next/link";
import { usePathname } from "next/navigation";

import { Badge } from "@/components/ui/badge";
import { deriveChain, outboxBacklog } from "@/lib/connectivity";
import { cn } from "@/lib/utils";

import { BrandMark } from "./brand-mark";
import { ConnectivityChain } from "./connectivity-chain";
import { useDashboard } from "./dashboard-provider";
import { FaultSheet } from "./fault-sheet";

const NAV = [
  { href: "/", label: "Overview" },
  { href: "/replay", label: "Replay" },
] as const;

export function SiteHeader() {
  const pathname = usePathname();
  const { status, statusError, connection, live } = useDashboard();
  const nodes = deriveChain({ status, statusError, connection, invalidFrames: live.invalidFrames });
  return (
    <header className="sticky top-0 z-30 border-b border-border bg-rail/95 backdrop-blur">
      <div className="mx-auto flex max-w-[1500px] flex-wrap items-center gap-x-6 gap-y-3 px-4 py-3 lg:px-6">
        <Link
          href="/"
          className="flex items-center gap-2.5 text-foreground no-underline pointer-coarse:min-h-11"
        >
          <BrandMark className="size-7 text-primary" />
          <span className="flex flex-col leading-none">
            <span className="text-lg font-bold tracking-tight">MachinaEdge</span>
            <span className="hidden text-xs text-muted-foreground sm:inline">
              Legacy machines, live
            </span>
          </span>
        </Link>
        <nav aria-label="Main" className="flex gap-1">
          {NAV.map((item) => {
            const active = item.href === "/" ? pathname === "/" : pathname.startsWith(item.href);
            return (
              <Link
                key={item.href}
                href={item.href}
                aria-current={active ? "page" : undefined}
                className={cn(
                  "flex items-center rounded-md px-3 py-1.5 text-sm font-medium transition-colors pointer-coarse:min-h-11",
                  active
                    ? "bg-accent text-accent-foreground"
                    : "text-muted-foreground hover:text-foreground",
                )}
              >
                {item.label}
              </Link>
            );
          })}
        </nav>
        <div className="order-last w-full lg:order-none lg:ml-auto lg:w-auto">
          <ConnectivityChain nodes={nodes} backlog={outboxBacklog(status)} />
        </div>
        <div className="ml-auto flex items-center gap-3 lg:ml-0">
          <Badge
            variant="outline"
            className={cn(connection !== "live" && "border-warning/60 text-warning")}
          >
            {connection === "live"
              ? "Live"
              : connection === "connecting"
                ? "Connecting"
                : "Reconnecting"}
          </Badge>
          <FaultSheet />
        </div>
      </div>
    </header>
  );
}
