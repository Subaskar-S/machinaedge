import type { Metadata, Viewport } from "next";
import type { ReactNode } from "react";

import { DashboardProvider } from "@/components/dashboard-provider";
import { SiteHeader } from "@/components/site-header";
import { TooltipProvider } from "@/components/ui/tooltip";

import "./globals.css";

export const metadata: Metadata = {
  title: { default: "MachinaEdge", template: "%s · MachinaEdge" },
  description: "Live monitoring, edge anomaly detection and replay for legacy Modbus machines.",
};

export const viewport: Viewport = { themeColor: "#12171c", colorScheme: "dark" };

export default function RootLayout({ children }: { children: ReactNode }) {
  return (
    <html lang="en" className="dark">
      <body>
        <a
          href="#main"
          className="sr-only z-50 rounded-md bg-primary px-3 py-2 text-primary-foreground focus:not-sr-only focus:fixed focus:top-2 focus:left-2"
        >
          Skip to content
        </a>
        <DashboardProvider>
          <TooltipProvider>
            <SiteHeader />
            <main id="main">{children}</main>
          </TooltipProvider>
        </DashboardProvider>
      </body>
    </html>
  );
}
