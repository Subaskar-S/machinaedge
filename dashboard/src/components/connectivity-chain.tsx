import {
  CableIcon,
  ChevronRightIcon,
  CpuIcon,
  DatabaseZapIcon,
  RadioTowerIcon,
  ServerIcon,
} from "lucide-react";
import type { ComponentType } from "react";

import type { ChainNode, NodeTone } from "@/lib/connectivity";
import { cn } from "@/lib/utils";

const ICON: Record<ChainNode["id"], ComponentType<{ className?: string }>> = {
  machines: CpuIcon,
  gateway: RadioTowerIcon,
  broker: CableIcon,
  backend: ServerIcon,
};

const TONE_TEXT: Record<NodeTone, string> = {
  ok: "text-foreground",
  unknown: "text-muted-foreground",
  warn: "text-warning",
  bad: "text-critical",
};

const TONE_DOT: Record<NodeTone, string> = {
  ok: "bg-ok",
  unknown: "bg-muted-foreground/50",
  warn: "bg-warning",
  bad: "bg-critical",
};

const TONE_WORD: Record<NodeTone, string> = {
  ok: "OK",
  unknown: "Unknown",
  warn: "Attention",
  bad: "Fault",
};

/** machines -> gateway -> broker -> backend, in the order data travels. */
export function ConnectivityChain({
  nodes,
  backlog,
}: {
  nodes: readonly ChainNode[];
  backlog: number;
}) {
  return (
    <ol
      className="flex flex-wrap items-center gap-x-1 gap-y-2"
      aria-label="Data path from the machines to the dashboard"
    >
      {nodes.map((node, index) => {
        const Icon = ICON[node.id];
        return (
          <li
            key={node.id}
            className="flex items-center gap-1"
            data-node={node.id}
            data-tone={node.tone}
          >
            {index > 0 ? (
              <ChevronRightIcon className="size-4 text-border" aria-hidden="true" />
            ) : null}
            <div className="flex items-center gap-2 rounded-md px-2 py-1">
              <span className="relative">
                <Icon className={cn("size-4", TONE_TEXT[node.tone])} aria-hidden="true" />
                <span
                  className={cn(
                    "absolute -right-1 -bottom-1 size-1.5 rounded-full",
                    TONE_DOT[node.tone],
                    node.tone === "ok" && "live-dot",
                  )}
                />
              </span>
              <span className="flex flex-col leading-tight">
                <span className="text-xs text-muted-foreground">{node.label}</span>
                <span className={cn("text-sm font-medium", TONE_TEXT[node.tone])}>
                  <span className="sr-only">{TONE_WORD[node.tone]}: </span>
                  {node.detail}
                </span>
              </span>
            </div>
          </li>
        );
      })}
      {backlog > 0 ? (
        <li
          className="ml-2 flex items-center gap-1.5 rounded-md border border-warning/50 bg-warning/10 px-2 py-1 text-sm text-warning"
          data-backlog={backlog}
        >
          <DatabaseZapIcon className="size-4" aria-hidden="true" />
          <span className="readout">{backlog}</span> stored locally
        </li>
      ) : null}
    </ol>
  );
}
