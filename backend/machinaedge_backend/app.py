"""FastAPI application: REST history, live WebSocket feed, simulator fault proxy.

The backend never talks Modbus and never writes the gateway database (docs/architecture.md).
"""

import asyncio
import contextlib
import logging
import uuid
from collections.abc import AsyncIterator, Awaitable, Callable
from contextlib import asynccontextmanager
from dataclasses import dataclass
from datetime import UTC, datetime
from typing import Annotated

import httpx
from fastapi import Depends, FastAPI, Query, Request, Response, WebSocket
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import JSONResponse
from starlette.websockets import WebSocketDisconnect

from machinaedge_backend.config import Settings
from machinaedge_backend.cursor import Cursor, InvalidCursorError
from machinaedge_backend.database import (
    DatabaseUnavailableError,
    GatewayDatabase,
    MachineRow,
    Order,
)
from machinaedge_backend.errors import REQUEST_ID_HEADER, ApiError, install_error_handlers
from machinaedge_backend.explain import (
    MAX_CONTEXT_EVENTS,
    Explainer,
    Explanation,
    GeminiClient,
)
from machinaedge_backend.ingest import Ingestor
from machinaedge_backend.live import (
    GATEWAY_OFFLINE_AFTER_SECONDS,
    Broadcaster,
    LiveState,
    Subscription,
    snapshot_frames,
)
from machinaedge_backend.models import (
    IDENTIFIER_PATTERN,
    SCHEMA_VERSION,
    AnomaliesResponse,
    BackendMqttStatus,
    DatabaseStatus,
    ErrorDetail,
    ExplainRequest,
    FaultRequest,
    GatewayPresence,
    GatewayPresenceStatus,
    HealthResponse,
    KnownLinkState,
    LatestResponse,
    MachinesResponse,
    MachineSummary,
    Severity,
    SimulatorMachine,
    SimulatorMachinesResponse,
    StatusResponse,
    TelemetryHistory,
    TelemetryMessage,
    to_wire,
)
from machinaedge_backend.mqtt_subscriber import MqttSubscriber
from machinaedge_backend.rate_limit import SlidingWindowLimit
from machinaedge_backend.simulator_client import SimulatorClient
from machinaedge_backend.timeutil import InvalidTimestampError, format_utc, normalise, now_utc

LOGGER = logging.getLogger(__name__)

DEFAULT_PAGE_SIZE = 500
MAX_PAGE_SIZE = 1000
DEFAULT_ANOMALY_LIMIT = 200
MAX_ANOMALY_LIMIT = 1000
WS_POLL_SECONDS = 1.0
WS_CLOSE_TRY_AGAIN = 1013


@dataclass
class Runtime:
    """Everything the endpoints share. Created once per application."""

    settings: Settings
    database: GatewayDatabase
    live: LiveState
    broadcaster: Broadcaster
    ingestor: Ingestor
    subscriber: MqttSubscriber
    simulator: SimulatorClient
    fault_limit: SlidingWindowLimit
    explainer: Explainer


def get_runtime(request: Request) -> Runtime:
    runtime: Runtime = request.app.state.runtime
    return runtime


RuntimeDep = Annotated[Runtime, Depends(get_runtime)]
MachineIdParam = Annotated[str, Query(pattern=IDENTIFIER_PATTERN)]


def _seed_live_state(runtime: Runtime) -> None:
    """After a restart, start from what the database already holds."""
    try:
        for row in runtime.database.machines():
            sample = runtime.database.latest(row.machine_id)
            if sample is not None:
                runtime.live.telemetry_ids.add_if_new(sample.message_id)
                runtime.live.update_sample(sample)
    except DatabaseUnavailableError:
        LOGGER.info("gateway database not available yet; starting with an empty live state")


def create_app(
    settings: Settings,
    simulator_transport: httpx.AsyncBaseTransport | None = None,
    llm_transport: httpx.AsyncBaseTransport | None = None,
) -> FastAPI:
    @asynccontextmanager
    async def lifespan(app: FastAPI) -> AsyncIterator[None]:
        live = LiveState()
        broadcaster = Broadcaster()
        ingestor = Ingestor(live, broadcaster)
        llm_limit = SlidingWindowLimit(settings.ai_rate_per_minute)
        llm = (
            GeminiClient(
                settings.llm_model or "",
                settings.llm_api_key or "",
                settings.llm_timeout_seconds,
                llm_transport,
            )
            if settings.llm_configured
            else None
        )
        runtime = Runtime(
            settings=settings,
            database=GatewayDatabase(settings.database_path),
            live=live,
            broadcaster=broadcaster,
            ingestor=ingestor,
            subscriber=MqttSubscriber(settings, ingestor),
            simulator=SimulatorClient(settings.simulator_url, simulator_transport),
            fault_limit=SlidingWindowLimit(settings.fault_rate_per_minute),
            explainer=Explainer(llm, llm_limit.try_acquire),
        )
        app.state.runtime = runtime
        await asyncio.to_thread(_seed_live_state, runtime)
        runtime.subscriber.start()
        try:
            yield
        finally:
            await runtime.subscriber.stop()
            await runtime.simulator.close()
            await runtime.explainer.close()

    app = FastAPI(
        title="MachinaEdge backend",
        version="1.0",
        description="History, live feed and demo controls for the MachinaEdge edge gateway.",
        lifespan=lifespan,
    )
    app.add_middleware(
        CORSMiddleware,
        allow_origins=list(settings.cors_origins),
        allow_methods=["GET", "POST", "DELETE"],
        allow_headers=["Content-Type", REQUEST_ID_HEADER],
        expose_headers=[REQUEST_ID_HEADER],
    )
    install_error_handlers(app)

    @app.middleware("http")
    async def add_request_id(
        request: Request, call_next: Callable[[Request], Awaitable[Response]]
    ) -> Response:
        supplied = request.headers.get(REQUEST_ID_HEADER, "")
        request_id = supplied if 0 < len(supplied) <= 64 and supplied.isprintable() else None
        request.state.request_id = request_id or uuid.uuid4().hex
        response = await call_next(request)
        response.headers[REQUEST_ID_HEADER] = request.state.request_id
        return response

    _add_read_routes(app)
    _add_simulator_routes(app)
    _add_ai_routes(app)
    _add_websocket(app)
    return app


# ------------------------------------------------------------------ helpers


def _time_param(name: str, text: str) -> str:
    try:
        return normalise(text)
    except InvalidTimestampError as error:
        raise ApiError(
            422,
            "invalid_timestamp",
            f"'{name}' is not a valid UTC timestamp",
            [ErrorDetail(field=f"query.{name}", issue=str(error))],
        ) from error


def _database_down(error: DatabaseUnavailableError) -> ApiError:
    LOGGER.warning("database unavailable: %s", error)
    return ApiError(503, "database_unavailable", "the gateway database is not available")


def _gateway_presence(runtime: Runtime) -> GatewayPresenceStatus:
    record = runtime.live.gateway
    if record is None:
        return GatewayPresenceStatus(state="unknown")
    age = max((datetime.now(UTC) - record.received_at).total_seconds(), 0.0)
    state: GatewayPresence = "online" if age <= GATEWAY_OFFLINE_AFTER_SECONDS else "offline"
    return GatewayPresenceStatus(state=state, age_seconds=round(age, 1), status=record.status)


def _link_states(runtime: Runtime) -> dict[str, KnownLinkState]:
    """Machine link states from the gateway's own status, only while that status is fresh."""
    record = runtime.live.gateway
    if record is None or _gateway_presence(runtime).state != "online":
        return {}
    return {link.machine_id: link.state for link in record.status.machine_links}


def _summaries(runtime: Runtime, rows: list[MachineRow]) -> list[MachineSummary]:
    links = _link_states(runtime)
    by_id: dict[str, MachineSummary] = {}
    for row in rows:
        by_id[row.machine_id] = MachineSummary(
            machine_id=row.machine_id,
            gateway_id=row.gateway_id,
            last_seen=row.last_seen,
            sample_count=row.sample_count,
            link_state=links.get(row.machine_id, "unknown"),
        )
    for sample in runtime.live.latest_all():
        if sample.machine_id not in by_id:
            by_id[sample.machine_id] = MachineSummary(
                machine_id=sample.machine_id,
                gateway_id=sample.gateway_id,
                last_seen=sample.timestamp,
                sample_count=0,
                link_state=links.get(sample.machine_id, "unknown"),
            )
    for machine_id, state in links.items():  # configured but never read successfully
        if machine_id not in by_id:
            by_id[machine_id] = MachineSummary(
                machine_id=machine_id,
                gateway_id=None,
                last_seen=None,
                sample_count=0,
                link_state=state,
            )
    return [by_id[key] for key in sorted(by_id)]


# ------------------------------------------------------------------ REST


def _add_read_routes(app: FastAPI) -> None:
    @app.get("/api/health", response_model=HealthResponse, tags=["system"])
    def health() -> JSONResponse:
        """Liveness only: answers even when the database or the broker is down."""
        return JSONResponse(to_wire(HealthResponse(time=now_utc())))

    @app.get("/api/status", response_model=StatusResponse, tags=["system"])
    def status(runtime: RuntimeDep) -> JSONResponse:
        """Connectivity as the backend sees it: database, broker and the gateway's own report."""
        try:
            database = DatabaseStatus(
                state="ok",
                telemetry_rows=runtime.database.telemetry_rows(),
                outbox_pending=runtime.database.outbox_pending(),
                last_telemetry_at=runtime.database.last_telemetry_at(),
            )
        except DatabaseUnavailableError:
            database = DatabaseStatus(state="unavailable")
        report = StatusResponse(
            timestamp=now_utc(),
            database=database,
            mqtt=BackendMqttStatus(
                state=runtime.subscriber.state, last_message_at=runtime.subscriber.last_message_at
            ),
            gateway=_gateway_presence(runtime),
        )
        return JSONResponse(to_wire(report))

    @app.get("/api/machines", response_model=MachinesResponse, tags=["telemetry"])
    def machines(runtime: RuntimeDep) -> JSONResponse:
        try:
            rows = runtime.database.machines()
        except DatabaseUnavailableError:
            rows = []  # the live state may still know machines
        return JSONResponse(to_wire(MachinesResponse(items=_summaries(runtime, rows))))

    @app.get("/api/telemetry/latest", response_model=LatestResponse, tags=["telemetry"])
    def latest(runtime: RuntimeDep, machine_id: MachineIdParam | None = None) -> JSONResponse:
        """The newest sample of one machine, or of every machine."""
        samples: dict[str, TelemetryMessage] = {s.machine_id: s for s in runtime.live.latest_all()}
        try:
            for row in runtime.database.machines():
                if row.machine_id not in samples:
                    stored = runtime.database.latest(row.machine_id)
                    if stored is not None:
                        samples[row.machine_id] = stored
        except DatabaseUnavailableError:
            LOGGER.info("latest: database unavailable, answering from the live state only")
        if machine_id is not None:
            if machine_id not in samples:
                raise ApiError(404, "unknown_machine", f"no samples for machine '{machine_id}'")
            return JSONResponse(to_wire(LatestResponse(items=[samples[machine_id]])))
        return JSONResponse(
            to_wire(LatestResponse(items=[samples[key] for key in sorted(samples)]))
        )

    @app.get("/api/telemetry/history", response_model=TelemetryHistory, tags=["telemetry"])
    def history(
        runtime: RuntimeDep,
        machine_id: MachineIdParam,
        start: Annotated[str, Query(alias="from", description="UTC, ends in Z")],
        end: Annotated[str, Query(alias="to", description="UTC, ends in Z, inclusive")],
        cursor: str | None = None,
        limit: Annotated[int, Query(ge=1, le=MAX_PAGE_SIZE)] = DEFAULT_PAGE_SIZE,
    ) -> JSONResponse:
        """Samples between `from` and `to`, oldest first, paged by an opaque cursor."""
        start_text = _time_param("from", start)
        end_text = _time_param("to", end)
        if start_text > end_text:
            raise ApiError(
                422,
                "invalid_time_range",
                "'from' must not be later than 'to'",
                [ErrorDetail(field="query.from", issue="later than 'to'")],
            )
        after: Cursor | None = None
        if cursor is not None:
            try:
                after = Cursor.decode(cursor)
            except InvalidCursorError as error:
                raise ApiError(
                    422,
                    "invalid_cursor",
                    "the cursor is not valid",
                    [ErrorDetail(field="query.cursor", issue=str(error))],
                ) from error
        try:
            page = runtime.database.history(machine_id, start_text, end_text, limit, after)
        except DatabaseUnavailableError as error:
            raise _database_down(error) from error
        result = TelemetryHistory(
            schema_version=SCHEMA_VERSION,
            machine_id=machine_id,
            from_=start_text,
            to=end_text,
            count=len(page.items),
            items=page.items,
            next_cursor=page.next_cursor.encode() if page.next_cursor else None,
        )
        return JSONResponse(to_wire(result, keep_null=("next_cursor",)))

    @app.get("/api/anomalies", response_model=AnomaliesResponse, tags=["telemetry"])
    def anomalies(
        runtime: RuntimeDep,
        machine_id: MachineIdParam | None = None,
        severity: Severity | None = None,
        start: Annotated[str | None, Query(alias="from")] = None,
        end: Annotated[str | None, Query(alias="to")] = None,
        limit: Annotated[int, Query(ge=1, le=MAX_ANOMALY_LIMIT)] = DEFAULT_ANOMALY_LIMIT,
        order: Order = "desc",
    ) -> JSONResponse:
        """Anomaly events, newest first by default (use order=asc for replay markers)."""
        start_text = None if start is None else _time_param("from", start)
        end_text = None if end is None else _time_param("to", end)
        if start_text is not None and end_text is not None and start_text > end_text:
            raise ApiError(422, "invalid_time_range", "'from' must not be later than 'to'")
        try:
            items = runtime.database.anomalies(
                machine_id, severity, start_text, end_text, limit, order
            )
        except DatabaseUnavailableError as error:
            raise _database_down(error) from error
        return JSONResponse(to_wire(AnomaliesResponse(count=len(items), items=items)))


# ------------------------------------------------------------------ simulator proxy


def _enforce_fault_limit(runtime: Runtime) -> None:
    if not runtime.fault_limit.try_acquire():
        raise ApiError(
            429,
            "rate_limited",
            f"too many fault changes; try again in {runtime.fault_limit.retry_after()} s",
        )


def _add_simulator_routes(app: FastAPI) -> None:
    @app.get("/api/simulator/machines", response_model=SimulatorMachinesResponse, tags=["demo"])
    async def simulator_machines(runtime: RuntimeDep) -> JSONResponse:
        """Simulated machines with their current mode and the faults they support."""
        items = await runtime.simulator.machines()
        return JSONResponse(to_wire(SimulatorMachinesResponse(items=items)))

    @app.post("/api/simulator/fault", response_model=SimulatorMachine, tags=["demo"])
    async def inject_fault(runtime: RuntimeDep, request: FaultRequest) -> JSONResponse:
        """Inject a fault into a simulated machine (demo only, rate limited)."""
        _enforce_fault_limit(runtime)
        return JSONResponse(to_wire(await runtime.simulator.inject(request)))

    @app.delete("/api/simulator/fault", response_model=SimulatorMachine, tags=["demo"])
    async def clear_fault(runtime: RuntimeDep, machine_id: MachineIdParam) -> JSONResponse:
        """Return a simulated machine to normal (demo only, rate limited)."""
        _enforce_fault_limit(runtime)
        return JSONResponse(to_wire(await runtime.simulator.clear(machine_id)))


# ------------------------------------------------------------------ AI explanation
def _add_ai_routes(app: FastAPI) -> None:
    @app.post("/api/ai/explain", response_model=Explanation, tags=["ai"])
    async def explain(runtime: RuntimeDep, request: ExplainRequest) -> JSONResponse:
        """Plain-language explanation of one stored anomaly. Advisory only, never an action.

        Answers with a model-written text labelled `ai`, or with a `rule_based` text and the
        reason the model was not used. Monitoring never depends on this endpoint.
        """
        try:
            event = await asyncio.to_thread(runtime.database.anomaly_by_id, request.event_id)
            if event is None:
                raise ApiError(404, "unknown_event", f"no anomaly with id '{request.event_id}'")
            recent = await asyncio.to_thread(
                runtime.database.anomalies,
                event.machine_id,
                None,
                None,
                event.timestamp,
                MAX_CONTEXT_EVENTS + 1,
                "desc",
            )
        except DatabaseUnavailableError as error:
            raise _database_down(error) from error
        earlier = [item for item in recent if item.event_id != event.event_id]
        return JSONResponse(to_wire(await runtime.explainer.explain(event, earlier)))


# ------------------------------------------------------------------ WebSocket


async def _send_frames(websocket: WebSocket, runtime: Runtime, subscription: Subscription) -> None:
    for frame in snapshot_frames(runtime.live):  # the latest state first (requirement 8.3)
        await websocket.send_json(frame)
    while True:
        try:
            frame = await asyncio.wait_for(subscription.queue.get(), WS_POLL_SECONDS)
        except TimeoutError:
            if subscription.overflowed:
                await websocket.close(code=WS_CLOSE_TRY_AGAIN)
                return
            continue
        await websocket.send_json(frame)


async def _discard_incoming(websocket: WebSocket) -> None:
    """The feed is one way. Reading is how a disconnect is noticed while the feed is quiet."""
    while True:
        await websocket.receive_text()


def _add_websocket(app: FastAPI) -> None:
    @app.websocket("/ws/telemetry")
    async def telemetry_socket(websocket: WebSocket) -> None:
        runtime: Runtime = websocket.app.state.runtime
        await websocket.accept()
        # Subscribe before the snapshot so no message falls between the two. A message may arrive
        # twice; clients de-duplicate on message_id / event_id.
        subscription = runtime.broadcaster.subscribe()
        sender = asyncio.create_task(_send_frames(websocket, runtime, subscription))
        receiver = asyncio.create_task(_discard_incoming(websocket))
        try:
            await asyncio.wait({sender, receiver}, return_when=asyncio.FIRST_COMPLETED)
        finally:
            runtime.broadcaster.unsubscribe(subscription)  # requirement 8.2
            for task in (sender, receiver):
                task.cancel()
                with contextlib.suppress(asyncio.CancelledError, WebSocketDisconnect, RuntimeError):
                    await task
            with contextlib.suppress(RuntimeError):
                await websocket.close()


__all__ = ["Runtime", "create_app", "format_utc"]
