"use client";

import { FlaskConicalIcon } from "lucide-react";
import { useCallback, useState } from "react";

import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import {
  Select,
  SelectContent,
  SelectGroup,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from "@/components/ui/select";
import { Separator } from "@/components/ui/separator";
import {
  Sheet,
  SheetContent,
  SheetDescription,
  SheetHeader,
  SheetTitle,
  SheetTrigger,
} from "@/components/ui/sheet";
import { Slider } from "@/components/ui/slider";
import { ApiError, describeFailure } from "@/lib/api";
import { titleCase } from "@/lib/format";
import type { SimulatorMachine } from "@/lib/schemas";

import { useDashboard } from "./dashboard-provider";

const DEFAULT_RAMP_SECONDS = 8;
const MAX_RAMP_SECONDS = 30;
/** Selected first: the fault whose effect (temperature over its limits) is the easiest to see. */
const FIRST_CHOICE = "overheating";

function MachineControls({
  machine,
  onChange,
}: {
  machine: SimulatorMachine;
  onChange: () => void;
}) {
  const { api } = useDashboard();
  const [fault, setFault] = useState<string>(
    machine.available_faults.includes(FIRST_CHOICE)
      ? FIRST_CHOICE
      : (machine.available_faults[0] ?? ""),
  );
  const [ramp, setRamp] = useState(DEFAULT_RAMP_SECONDS);
  const [busy, setBusy] = useState(false);
  const [message, setMessage] = useState<string | null>(null);
  const faulty = machine.mode !== "normal";

  const run = async (action: () => Promise<unknown>, done: string) => {
    setBusy(true);
    setMessage(null);
    try {
      await action();
      setMessage(done);
      onChange();
    } catch (failure) {
      setMessage(
        failure instanceof ApiError
          ? `${failure.message} (${failure.code})`
          : describeFailure(failure),
      );
    } finally {
      setBusy(false);
    }
  };

  return (
    <section
      className="flex flex-col gap-3"
      aria-labelledby={`fault-${machine.machine_id}`}
      data-sim-machine={machine.machine_id}
    >
      <div className="flex items-center justify-between gap-2">
        <h3 id={`fault-${machine.machine_id}`} className="flex flex-col text-base">
          {titleCase(machine.machine_id)}
          {machine.name ? (
            <span className="text-sm font-normal text-muted-foreground">{machine.name}</span>
          ) : null}
        </h3>
        <Badge variant={faulty ? "destructive" : "outline"}>
          {faulty ? machine.mode.replaceAll("_", " ") : "Normal"}
        </Badge>
      </div>
      <Select value={fault} onValueChange={setFault} disabled={busy}>
        <SelectTrigger aria-label={`Fault to inject into ${machine.machine_id}`} className="w-full">
          <SelectValue placeholder="Choose a fault" />
        </SelectTrigger>
        <SelectContent>
          <SelectGroup>
            {machine.available_faults.map((name) => (
              <SelectItem key={name} value={name}>
                {name.replaceAll("_", " ")}
              </SelectItem>
            ))}
          </SelectGroup>
        </SelectContent>
      </Select>
      <div className="flex flex-col gap-2">
        <div className="flex justify-between text-sm text-muted-foreground">
          <label htmlFor={`ramp-${machine.machine_id}`}>Ramp time</label>
          <span className="readout">{ramp} s</span>
        </div>
        <Slider
          id={`ramp-${machine.machine_id}`}
          min={0}
          max={MAX_RAMP_SECONDS}
          step={1}
          value={[ramp]}
          onValueChange={([value]) => {
            setRamp(value ?? DEFAULT_RAMP_SECONDS);
          }}
          disabled={busy}
        />
      </div>
      <div className="flex gap-2">
        <Button
          disabled={busy || fault === ""}
          onClick={() =>
            void run(
              () => api.injectFault(machine.machine_id, fault, ramp),
              "Fault injected. Close this panel and watch the gateway detect it.",
            )
          }
        >
          Inject fault
        </Button>
        <Button
          variant="outline"
          disabled={busy || !faulty}
          onClick={() => void run(() => api.clearFault(machine.machine_id), "Back to normal")}
        >
          Clear
        </Button>
      </div>
      <p className="min-h-5 text-sm text-muted-foreground" role="status" aria-live="polite">
        {message}
      </p>
    </section>
  );
}

/** Demo controls. They change the simulated machine only: the gateway never writes to a machine. */
export function FaultSheet() {
  const { api } = useDashboard();
  const [open, setOpen] = useState(false);
  const [machines, setMachines] = useState<readonly SimulatorMachine[] | null>(null);
  const [error, setError] = useState<unknown>(null);

  const load = useCallback(async () => {
    try {
      setMachines((await api.getSimulatorMachines()).items);
      setError(null);
    } catch (failure) {
      setError(failure);
    }
  }, [api]);

  const handleOpenChange = (next: boolean) => {
    setOpen(next);
    if (next) {
      void load(); // fresh modes every time the sheet opens
    }
  };

  return (
    <Sheet open={open} onOpenChange={handleOpenChange}>
      <SheetTrigger asChild>
        <Button variant="outline" size="sm">
          <FlaskConicalIcon data-icon="inline-start" />
          Simulate fault
        </Button>
      </SheetTrigger>
      <SheetContent className="w-full overflow-y-auto sm:max-w-md">
        <SheetHeader>
          <SheetTitle>Simulate a fault</SheetTitle>
          <SheetDescription>
            Changes the simulated machine only. The gateway never writes to a machine, it just
            notices the change.
          </SheetDescription>
        </SheetHeader>
        <div className="flex flex-col gap-5 px-4 pb-6">
          {error !== null ? (
            <p className="text-sm text-critical" role="alert">
              {describeFailure(error)} The simulator control interface may not be running.
            </p>
          ) : machines === null ? (
            <p className="text-sm text-muted-foreground">Loading machines…</p>
          ) : (
            machines.map((machine, index) => (
              <div key={machine.machine_id} className="flex flex-col gap-5">
                {index > 0 ? <Separator /> : null}
                <MachineControls machine={machine} onChange={() => void load()} />
              </div>
            ))
          )}
        </div>
      </SheetContent>
    </Sheet>
  );
}
