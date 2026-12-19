import json
import os
import tempfile
import threading
import unittest
from datetime import datetime, timedelta, timezone
from http.client import HTTPConnection

from server import create_server


class MutableClock(object):
    def __init__(self, value):
        self.value = value

    def __call__(self):
        return self.value


class LocalServerTests(unittest.TestCase):
    def setUp(self):
        self.temp_dir = tempfile.TemporaryDirectory()
        self.static_dir = os.path.join(self.temp_dir.name, "static")
        os.mkdir(self.static_dir)
        with open(os.path.join(self.static_dir, "index.html"), "w") as asset:
            asset.write("<h1>dashboard</h1>")
        with open(os.path.join(self.static_dir, "app.js"), "w") as asset:
            asset.write("window.dashboard = true;")
        self.outside_file = os.path.join(self.temp_dir.name, "secret.txt")
        with open(self.outside_file, "w") as secret:
            secret.write("not public")
        self.clock = MutableClock(datetime(2026, 12, 17, 12, 0, 0, tzinfo=timezone.utc))
        self.server = create_server(
            os.path.join(self.temp_dir.name, "events.sqlite3"),
            static_dir=self.static_dir,
            clock=self.clock,
        )
        self.thread = threading.Thread(target=self.server.serve_forever)
        self.thread.daemon = True
        self.thread.start()

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=2)
        self.temp_dir.cleanup()

    def request(self, method, path, body=None, headers=None):
        connection = HTTPConnection("127.0.0.1", self.server.server_address[1], timeout=3)
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode("utf-8")
            headers = dict(headers or {})
            headers.setdefault("Content-Type", "application/json")
        connection.request(method, path, body=body, headers=headers or {})
        response = connection.getresponse()
        payload = response.read()
        result = response.status, dict(response.getheaders()), payload
        connection.close()
        return result

    def post_json(self, path, value):
        return self.request("POST", path, value)

    def decode_json(self, payload):
        return json.loads(payload.decode("utf-8"))

    def valid_event(self, **overrides):
        event = {
            "event_id": "event-1",
            "device_id": "device-1",
            "event_kind": "signal_received",
            "rf_code": "A1B2",
            "rf_protocol": 1,
            "rf_bit_length": 24,
            "latitude": 37.5,
            "longitude": -122.25,
            "gps_fix": True,
            "device_uptime_ms": 1234,
        }
        event.update(overrides)
        return event

    def test_valid_event_is_inserted_and_duplicate_is_idempotent(self):
        first_status, first_headers, first_payload = self.post_json(
            "/api/events", self.valid_event()
        )
        duplicate_status, _, duplicate_payload = self.post_json(
            "/api/events", self.valid_event()
        )

        self.assertEqual(first_status, 201)
        self.assertEqual(first_headers.get("Content-Type"), "application/json; charset=utf-8")
        self.assertEqual(first_headers.get("Cache-Control"), "no-store")
        self.assertEqual(self.decode_json(first_payload), {"ok": True, "duplicate": False})
        self.assertEqual(duplicate_status, 200)
        self.assertEqual(self.decode_json(duplicate_payload), {"ok": True, "duplicate": True})

        list_status, _, list_payload = self.request("GET", "/api/events")
        listing = self.decode_json(list_payload)
        self.assertEqual(list_status, 200)
        self.assertEqual(len(listing["events"]), 1)
        self.assertEqual(listing["events"][0]["event_id"], "event-1")
        self.assertEqual(listing["events"][0]["received_at"], "2026-12-17T12:00:00Z")

    def test_invalid_coordinates_and_json_are_rejected(self):
        status, _, payload = self.post_json(
            "/api/events", self.valid_event(latitude=91)
        )
        self.assertEqual(status, 400)
        self.assertEqual(self.decode_json(payload), {"error": "invalid latitude"})

        status, _, payload = self.post_json(
            "/api/events", self.valid_event(longitude=float("nan"))
        )
        self.assertEqual(status, 400)
        self.assertEqual(self.decode_json(payload), {"error": "invalid longitude"})

        status, _, payload = self.request(
            "POST", "/api/events", b"{not-json", {"Content-Type": "application/json"}
        )
        self.assertEqual(status, 400)
        self.assertEqual(self.decode_json(payload), {"error": "invalid JSON"})

    def test_oversized_body_is_rejected(self):
        status, _, payload = self.request(
            "POST",
            "/api/events",
            b"x" * (8 * 1024 + 1),
            {"Content-Type": "application/json"},
        )
        self.assertEqual(status, 413)
        self.assertEqual(self.decode_json(payload), {"error": "request body too large"})

    def test_heartbeat_online_offline_uses_injected_clock(self):
        heartbeat = {
            "device_id": "device-1",
            "gps_fix": True,
            "latitude": 35.0,
            "longitude": 139.0,
            "device_uptime_ms": 5000,
        }
        status, _, payload = self.post_json("/api/heartbeat", heartbeat)
        self.assertEqual(status, 200)
        self.assertEqual(self.decode_json(payload), {"ok": True})

        status, _, payload = self.request("GET", "/api/status")
        result = self.decode_json(payload)
        self.assertEqual(status, 200)
        self.assertEqual(len(result["devices"]), 1)
        device = result["devices"][0]
        self.assertTrue(device["online"])
        self.assertTrue(device["gps_fix"])
        self.assertEqual(device["latitude"], 35.0)
        self.assertEqual(device["last_seen"], "2026-12-17T12:00:00Z")

        self.clock.value += timedelta(seconds=1)
        heartbeat["latitude"] = 36.0
        status, _, payload = self.post_json("/api/heartbeat", heartbeat)
        self.assertEqual(status, 200)
        self.assertEqual(self.decode_json(payload), {"ok": True})
        status, _, payload = self.request("GET", "/api/status")
        device = self.decode_json(payload)["devices"][0]
        self.assertEqual(status, 200)
        self.assertEqual(device["latitude"], 36.0)
        self.assertEqual(device["last_seen"], "2026-12-17T12:00:01Z")

        self.clock.value += timedelta(seconds=31)
        status, _, payload = self.request("GET", "/api/status")
        result = self.decode_json(payload)
        self.assertEqual(status, 200)
        self.assertFalse(result["devices"][0]["online"])

    def test_event_listing_is_newest_first_and_limit_is_validated(self):
        self.post_json("/api/events", self.valid_event(event_id="old"))
        self.clock.value += timedelta(seconds=1)
        self.post_json("/api/events", self.valid_event(event_id="new"))

        status, _, payload = self.request("GET", "/api/events?limit=1")
        result = self.decode_json(payload)
        self.assertEqual(status, 200)
        self.assertEqual([event["event_id"] for event in result["events"]], ["new"])

        for invalid_limit in ("0", "101", "abc"):
            status, _, payload = self.request("GET", "/api/events?limit=" + invalid_limit)
            self.assertEqual(status, 400)
            self.assertEqual(self.decode_json(payload), {"error": "invalid limit"})

    def test_event_listing_supports_pagination(self):
        for index in range(3):
            self.clock.value += timedelta(seconds=1)
            self.post_json("/api/events", self.valid_event(event_id="event-" + str(index)))

        status, _, payload = self.request("GET", "/api/events?limit=2&page=1")
        result = self.decode_json(payload)
        self.assertEqual(status, 200)
        self.assertEqual([event["event_id"] for event in result["events"]],
                         ["event-2", "event-1"])
        self.assertEqual(result["total"], 3)
        self.assertEqual(result["pages"], 2)
        self.assertEqual(result["page"], 1)

        status, _, payload = self.request("GET", "/api/events?limit=2&page=2")
        result = self.decode_json(payload)
        self.assertEqual(status, 200)
        self.assertEqual([event["event_id"] for event in result["events"]], ["event-0"])
        self.assertEqual(result["pages"], 2)

        for invalid_page in ("0", "-1", "abc"):
            status, _, payload = self.request("GET", "/api/events?limit=2&page=" + invalid_page)
            self.assertEqual(status, 400)
            self.assertEqual(self.decode_json(payload), {"error": "invalid page"})

    def test_static_assets_are_served_and_traversal_is_not(self):
        status, headers, payload = self.request("GET", "/")
        self.assertEqual(status, 200)
        self.assertIn("text/html", headers.get("Content-Type", ""))
        self.assertEqual(payload, b"<h1>dashboard</h1>")

        status, _, payload = self.request("GET", "/app.js")
        self.assertEqual(status, 200)
        self.assertEqual(payload, b"window.dashboard = true;")
        status, _, payload = self.request("GET", "/static/app.js")
        self.assertEqual(status, 200)
        self.assertEqual(payload, b"window.dashboard = true;")

        for path in ("/missing.css", "/%2e%2e/secret.txt", "/static/%2e%2e/secret.txt"):
            status, _, payload = self.request("GET", path)
            self.assertEqual(status, 404, path)
            self.assertEqual(payload, b"Not Found")

    def test_out_of_range_radio_and_uptime_integers_are_rejected(self):
        invalid_events = (
            ("rf_protocol", -1),
            ("rf_protocol", 256),
            ("rf_bit_length", 65),
            ("device_uptime_ms", 2 ** 32),
        )
        for field, value in invalid_events:
            status, _, payload = self.post_json(
                "/api/events", self.valid_event(**{field: value})
            )
            self.assertEqual(status, 400)
            self.assertEqual(self.decode_json(payload), {"error": "invalid " + field})

        heartbeat = {
            "device_id": "device-1",
            "gps_fix": False,
            "latitude": None,
            "longitude": None,
            "device_uptime_ms": 2 ** 32,
        }
        status, _, payload = self.post_json("/api/heartbeat", heartbeat)
        self.assertEqual(status, 400)
        self.assertEqual(self.decode_json(payload), {"error": "invalid device_uptime_ms"})

    def test_empty_status_has_no_devices(self):
        status, _, payload = self.request("GET", "/api/status")
        self.assertEqual(status, 200)
        self.assertEqual(self.decode_json(payload), {"devices": []})

    def test_ingest_host_accepts_event_and_heartbeat_posts(self):
        headers = {"Host": "ingest.firelink.sagansa.id"}
        status, _, payload = self.request("POST", "/api/events", self.valid_event(), headers)
        self.assertEqual(status, 201)
        self.assertEqual(self.decode_json(payload), {"ok": True, "duplicate": False})

        heartbeat = {
            "device_id": "device-1",
            "gps_fix": False,
            "latitude": None,
            "longitude": None,
            "device_uptime_ms": 1234,
        }
        status, _, payload = self.request("POST", "/api/heartbeat", heartbeat, headers)
        self.assertEqual(status, 200)
        self.assertEqual(self.decode_json(payload), {"ok": True})

    def test_ingest_host_rejects_get_and_static_routes(self):
        headers = {"Host": "ingest.firelink.sagansa.id:8000"}
        for path in ("/", "/api/events", "/api/status", "/app.js"):
            status, _, payload = self.request("GET", path, headers=headers)
            self.assertEqual(status, 404, path)
            self.assertEqual(payload, b"Not Found", path)

    def test_ingest_host_rejects_non_ingest_posts(self):
        headers = {"Host": "ingest.firelink.sagansa.id"}
        status, _, payload = self.request("POST", "/api/admin", {}, headers)
        self.assertEqual(status, 404)
        self.assertEqual(self.decode_json(payload), {"error": "not found"})


if __name__ == "__main__":
    unittest.main()
