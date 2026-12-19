import argparse
import json
import math
import mimetypes
import os
import sqlite3
from datetime import datetime, timedelta, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, unquote, urlsplit


BODY_LIMIT = 8 * 1024
DEFAULT_EVENT_LIMIT = 50
MAX_EVENT_LIMIT = 100
ONLINE_WINDOW_SECONDS = 30
INGEST_HOST = "ingest.firelink.sagansa.id"


def _utc_now():
    return datetime.now(timezone.utc)


def _timestamp(clock):
    value = clock()
    if not isinstance(value, datetime):
        raise TypeError("clock must return a datetime")
    if value.tzinfo is None:
        value = value.replace(tzinfo=timezone.utc)
    return value.astimezone(timezone.utc).isoformat(timespec="seconds").replace("+00:00", "Z")


def _as_utc(value):
    if value.tzinfo is None:
        value = value.replace(tzinfo=timezone.utc)
    return value.astimezone(timezone.utc)


def initialize_database(db_path):
    """Create the schema explicitly; importing this module never creates a database."""
    parent = os.path.dirname(os.path.abspath(os.fspath(db_path)))
    os.makedirs(parent, exist_ok=True)
    connection = sqlite3.connect(db_path)
    try:
        connection.executescript(
            """
            CREATE TABLE IF NOT EXISTS events (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                event_id TEXT NOT NULL UNIQUE,
                device_id TEXT NOT NULL,
                event_kind TEXT NOT NULL,
                rf_code TEXT,
                rf_protocol INTEGER,
                rf_bit_length INTEGER,
                latitude REAL,
                longitude REAL,
                gps_fix INTEGER NOT NULL,
                device_uptime_ms INTEGER,
                received_at TEXT NOT NULL
            );
            CREATE INDEX IF NOT EXISTS events_received_at_idx
                ON events(received_at DESC, id DESC);
            CREATE TABLE IF NOT EXISTS devices (
                device_id TEXT PRIMARY KEY,
                gps_fix INTEGER NOT NULL,
                latitude REAL,
                longitude REAL,
                device_uptime_ms INTEGER,
                last_seen TEXT NOT NULL
            );
            """
        )
        connection.commit()
    finally:
        connection.close()


def _error(message):
    raise ValueError(message)


def _required_string(data, name, max_length):
    value = data.get(name)
    if not isinstance(value, str) or not value.strip() or len(value) > max_length:
        _error("invalid " + name)
    return value


def _optional_string(data, name):
    value = data.get(name)
    if value is not None and not isinstance(value, str):
        _error("invalid " + name)
    return value


def _optional_integer(data, name, max_value):
    value = data.get(name)
    if value is None:
        return None
    if isinstance(value, bool) or not isinstance(value, int) or value < 0 or value > max_value:
        _error("invalid " + name)
    return value


def _uptime(data):
    return _optional_integer(data, "device_uptime_ms", 0xFFFFFFFF)


def _coordinate(data, name):
    value = data.get(name)
    if value is None:
        return None
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        _error("invalid " + name)
    try:
        numeric = float(value)
    except (OverflowError, ValueError):
        _error("invalid " + name)
    if not math.isfinite(numeric):
        _error("invalid " + name)
    lower, upper = (-90.0, 90.0) if name == "latitude" else (-180.0, 180.0)
    if numeric < lower or numeric > upper:
        _error("invalid " + name)
    return numeric


def _gps_fix(data):
    value = data.get("gps_fix")
    if not isinstance(value, bool):
        _error("invalid gps_fix")
    return value


def _validate_event(data):
    event_id = _required_string(data, "event_id", 100)
    device_id = _required_string(data, "device_id", 80)
    event_kind = data.get("event_kind")
    if event_kind not in ("signal_received", "unknown"):
        _error("invalid event_kind")
    rf_code = _optional_string(data, "rf_code")
    rf_protocol = _optional_integer(data, "rf_protocol", 255)
    rf_bit_length = _optional_integer(data, "rf_bit_length", 64)
    latitude = _coordinate(data, "latitude")
    longitude = _coordinate(data, "longitude")
    gps_fix = _gps_fix(data)
    device_uptime_ms = _uptime(data)
    return (
        event_id,
        device_id,
        event_kind,
        rf_code,
        rf_protocol,
        rf_bit_length,
        latitude,
        longitude,
        int(gps_fix),
        device_uptime_ms,
    )


def _validate_heartbeat(data):
    device_id = _required_string(data, "device_id", 80)
    if "gps_fix" not in data:
        _error("invalid gps_fix")
    if "latitude" not in data:
        _error("invalid latitude")
    if "longitude" not in data:
        _error("invalid longitude")
    if "device_uptime_ms" not in data:
        _error("invalid device_uptime_ms")
    gps_fix = _gps_fix(data)
    latitude = _coordinate(data, "latitude")
    longitude = _coordinate(data, "longitude")
    device_uptime_ms = _uptime(data)
    return device_id, int(gps_fix), latitude, longitude, device_uptime_ms


def _decode_json_object(body):
    try:
        value = json.loads(body.decode("utf-8"))
    except (UnicodeDecodeError, ValueError):
        _error("invalid JSON")
    if not isinstance(value, dict):
        _error("JSON body must be an object")
    return value


def create_server(db_path, host="127.0.0.1", port=0, static_dir=None, clock=None):
    """Build a server and initialize the caller-specified database."""
    initialize_database(db_path)
    clock = clock or _utc_now
    if static_dir is None:
        static_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "static")
    static_root = os.path.realpath(os.fspath(static_dir))
    database_path = os.fspath(db_path)

    class Handler(BaseHTTPRequestHandler):
        server_version = "FireLinkLocal/1.0"

        def log_message(self, format_string, *args):
            return

        def _send_json(self, status, value):
            body = json.dumps(value, separators=(",", ":"), allow_nan=False).encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def _read_json(self):
            raw_length = self.headers.get("Content-Length")
            if raw_length is None:
                _error("missing Content-Length")
            try:
                length = int(raw_length)
            except (TypeError, ValueError):
                _error("invalid Content-Length")
            if length < 0:
                _error("invalid Content-Length")
            if length > BODY_LIMIT:
                self.close_connection = True
                self._send_json(413, {"error": "request body too large"})
                return None
            body = self.rfile.read(length)
            return _decode_json_object(body)

        def _connection(self):
            connection = sqlite3.connect(database_path, timeout=5)
            connection.row_factory = sqlite3.Row
            return connection

        def _is_ingest_host(self):
            authority = "//" + self.headers.get("Host", "")
            host = urlsplit(authority).hostname
            return host is not None and host.lower().rstrip(".") == INGEST_HOST

        def do_POST(self):
            route = urlsplit(self.path).path
            if route not in ("/api/events", "/api/heartbeat"):
                self._send_json(404, {"error": "not found"})
                return
            try:
                data = self._read_json()
                if data is None:
                    return
                if route == "/api/events":
                    values = _validate_event(data)
                    received_at = _timestamp(clock)
                    connection = self._connection()
                    try:
                        cursor = connection.execute(
                            """INSERT OR IGNORE INTO events
                               (event_id, device_id, event_kind, rf_code, rf_protocol,
                                rf_bit_length, latitude, longitude, gps_fix,
                                device_uptime_ms, received_at)
                               VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)""",
                            values + (received_at,),
                        )
                        connection.commit()
                        duplicate = cursor.rowcount == 0
                    finally:
                        connection.close()
                    self._send_json(200 if duplicate else 201,
                                    {"ok": True, "duplicate": duplicate})
                    return

                device_id, gps_fix, latitude, longitude, uptime = _validate_heartbeat(data)
                last_seen = _timestamp(clock)
                connection = self._connection()
                try:
                    connection.execute(
                        """INSERT INTO devices
                           (device_id, gps_fix, latitude, longitude, device_uptime_ms, last_seen)
                           VALUES (?, ?, ?, ?, ?, ?)
                           ON CONFLICT(device_id) DO UPDATE SET
                             gps_fix=excluded.gps_fix,
                             latitude=excluded.latitude,
                             longitude=excluded.longitude,
                             device_uptime_ms=excluded.device_uptime_ms,
                             last_seen=excluded.last_seen""",
                        (device_id, gps_fix, latitude, longitude, uptime, last_seen),
                    )
                    connection.commit()
                finally:
                    connection.close()
                self._send_json(200, {"ok": True})
            except ValueError as exc:
                self._send_json(400, {"error": str(exc)})
            except (sqlite3.Error, OSError):
                self._send_json(500, {"error": "server error"})

        def do_GET(self):
            if self._is_ingest_host():
                self._not_found()
                return
            parsed = urlsplit(self.path)
            if parsed.path == "/api/events":
                self._get_events(parsed.query)
            elif parsed.path == "/api/status":
                self._get_status()
            elif parsed.path.startswith("/api/"):
                self._send_json(404, {"error": "not found"})
            else:
                self._serve_static(parsed.path)

        def _get_events(self, query):
            params = parse_qs(query, keep_blank_values=True)
            limit_values = params.get("limit", [str(DEFAULT_EVENT_LIMIT)])
            page_values = params.get("page", ["1"])
            if len(limit_values) != 1 or len(page_values) != 1:
                self._send_json(400, {"error": "invalid limit"})
                return
            try:
                limit = int(limit_values[0])
            except (TypeError, ValueError):
                self._send_json(400, {"error": "invalid limit"})
                return
            try:
                page = int(page_values[0])
            except (TypeError, ValueError):
                self._send_json(400, {"error": "invalid page"})
                return
            if limit < 1 or limit > MAX_EVENT_LIMIT:
                self._send_json(400, {"error": "invalid limit"})
                return
            if page < 1:
                self._send_json(400, {"error": "invalid page"})
                return
            offset = (page - 1) * limit
            connection = self._connection()
            try:
                rows = connection.execute(
                    """SELECT event_id, device_id, event_kind, rf_code, rf_protocol,
                              rf_bit_length, latitude, longitude, gps_fix,
                              device_uptime_ms, received_at
                       FROM events ORDER BY id DESC LIMIT ? OFFSET ?""",
                    (limit, offset),
                ).fetchall()
                total = connection.execute("SELECT COUNT(*) FROM events").fetchone()[0]
            except sqlite3.Error:
                self._send_json(500, {"error": "server error"})
                return
            finally:
                connection.close()
            events = []
            for row in rows:
                event = dict(row)
                event["gps_fix"] = bool(event["gps_fix"])
                events.append(event)
            self._send_json(200, {
                "events": events,
                "total": total,
                "page": page,
                "pages": max(1, (total + limit - 1) // limit),
                "limit": limit,
            })

        def _get_status(self):
            connection = self._connection()
            try:
                rows = connection.execute(
                    """SELECT device_id, gps_fix, latitude, longitude,
                              device_uptime_ms, last_seen
                       FROM devices ORDER BY device_id"""
                ).fetchall()
            except sqlite3.Error:
                self._send_json(500, {"error": "server error"})
                return
            finally:
                connection.close()
            now = _as_utc(clock())
            devices = []
            for row in rows:
                device = dict(row)
                device["gps_fix"] = bool(device["gps_fix"])
                seen = datetime.fromisoformat(device["last_seen"].replace("Z", "+00:00"))
                age = now - _as_utc(seen)
                device["online"] = age >= timedelta(0) and age <= timedelta(
                    seconds=ONLINE_WINDOW_SECONDS
                )
                devices.append(device)
            self._send_json(200, {"devices": devices})

        def _serve_static(self, request_path):
            try:
                decoded = unquote(request_path, errors="strict")
            except UnicodeDecodeError:
                self._not_found()
                return
            if "\\" in decoded or "\x00" in decoded:
                self._not_found()
                return
            if decoded == "/":
                relative_parts = ["index.html"]
            else:
                relative_path = decoded.lstrip("/")
                if relative_path.startswith("static/"):
                    relative_path = relative_path[len("static/"):]
                relative_parts = relative_path.split("/")
            if any(part in ("", ".", "..") for part in relative_parts):
                self._not_found()
                return
            candidate = os.path.realpath(os.path.join(static_root, *relative_parts))
            try:
                if os.path.commonpath((static_root, candidate)) != static_root:
                    self._not_found()
                    return
            except ValueError:
                self._not_found()
                return
            if not os.path.isfile(candidate):
                self._not_found()
                return
            try:
                with open(candidate, "rb") as asset:
                    body = asset.read()
            except OSError:
                self._not_found()
                return
            content_type, _ = mimetypes.guess_type(candidate)
            self.send_response(200)
            self.send_header("Content-Type", content_type or "application/octet-stream")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def _not_found(self):
            body = b"Not Found"
            self.send_response(404)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    return ThreadingHTTPServer((host, port), Handler)


def main(argv=None):
    parser = argparse.ArgumentParser(description="Run the local FireLink dashboard backend")
    parser.add_argument("--host", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8000)
    default_db = os.path.join(os.path.dirname(os.path.abspath(__file__)), "events.sqlite3")
    parser.add_argument("--db", default=default_db)
    args = parser.parse_args(argv)
    server = create_server(args.db, host=args.host, port=args.port)
    try:
        print("Serving on http://{0}:{1}".format(args.host, args.port))
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
