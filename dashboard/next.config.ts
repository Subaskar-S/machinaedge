import type { NextConfig } from "next";

const config: NextConfig = {
  // A self-contained server bundle keeps the Docker image small (see dashboard/Dockerfile).
  output: "standalone",
  reactStrictMode: true,
  poweredByHeader: false,
  // The shared contracts package ships TypeScript source.
  transpilePackages: ["@machinaedge/contracts"],
};

export default config;
