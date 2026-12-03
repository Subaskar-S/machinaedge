import type { TelemetryMessage, MachineSummary, StatusResponse, LinkState } from "./schemas";

/** Every machine the dashboard has heard of, from any source, in a stable order. */
export function knownMachineIds(
  latest: Readonly<Record<string, TelemetryMessage>>,
  machines: readonly MachineSummary[],
  status: StatusResponse | null,
): string[] {
  const ids = new Set<string>(Object.keys(latest));
  for (const machine of machines) ids.add(machine.machine_id);
  for (const link of status?.gateway.status?.machine_links ?? []) ids.add(link.machine_id);
  return [...ids].sort();
}

export function linkStateOf(machineId: string, machines: readonly MachineSummary[]): LinkState {
  return machines.find((machine) => machine.machine_id === machineId)?.link_state ?? "unknown";
}
