"""Errors become ``error-response.v1`` bodies with a stable code and a request id."""

from dataclasses import dataclass, field
from typing import Any

from fastapi import FastAPI, Request
from fastapi.exceptions import RequestValidationError
from fastapi.responses import JSONResponse
from starlette.exceptions import HTTPException as StarletteHTTPException

from machinaedge_backend.models import SCHEMA_VERSION, ErrorBody, ErrorDetail, ErrorResponse

REQUEST_ID_HEADER = "X-Request-ID"
_STATUS_CODES = {
    400: "bad_request",
    404: "not_found",
    405: "method_not_allowed",
    422: "invalid_request",
    500: "internal_error",
}


@dataclass
class ApiError(Exception):
    """Raised by endpoints; rendered as an error-response with the given HTTP status."""

    status: int
    code: str
    message: str
    details: list[ErrorDetail] = field(default_factory=list)


def _request_id(request: Request) -> str | None:
    value = getattr(request.state, "request_id", None)
    return value if isinstance(value, str) else None


def error_response(
    status: int,
    code: str,
    message: str,
    request: Request,
    details: list[ErrorDetail] | None = None,
) -> JSONResponse:
    fields: dict[str, Any] = {"code": code, "message": message}
    if (request_id := _request_id(request)) is not None:
        fields["request_id"] = request_id
    if details:
        fields["details"] = details
    body = ErrorResponse(schema_version=SCHEMA_VERSION, error=ErrorBody(**fields))
    return JSONResponse(status_code=status, content=body.model_dump(mode="json", exclude_none=True))


def _field_name(location: tuple[int | str, ...]) -> str:
    return ".".join(str(part) for part in location)


def install_error_handlers(app: FastAPI) -> None:
    @app.exception_handler(ApiError)
    async def handle_api_error(request: Request, error: ApiError) -> JSONResponse:
        return error_response(error.status, error.code, error.message, request, error.details)

    @app.exception_handler(RequestValidationError)
    async def handle_validation(request: Request, error: RequestValidationError) -> JSONResponse:
        details = [
            ErrorDetail(field=_field_name(item["loc"]), issue=str(item["msg"]))
            for item in error.errors()
        ]
        return error_response(422, "invalid_request", "the request is not valid", request, details)

    @app.exception_handler(StarletteHTTPException)
    async def handle_http(request: Request, error: StarletteHTTPException) -> JSONResponse:
        code = _STATUS_CODES.get(error.status_code, "http_error")
        return error_response(error.status_code, code, str(error.detail) or code, request)

    @app.exception_handler(Exception)
    async def handle_unexpected(request: Request, _error: Exception) -> JSONResponse:
        # The cause is logged by the server; the client never sees internals.
        return error_response(500, "internal_error", "unexpected server error", request)
