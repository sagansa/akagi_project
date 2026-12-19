import os
import tempfile
import threading
import unittest
from http.client import HTTPConnection

from server import create_server


class DashboardAssetTests(unittest.TestCase):
    def setUp(self):
        self.temp_dir = tempfile.TemporaryDirectory()
        static_dir = os.path.join(os.path.dirname(__file__), "..", "static")
        self.server = create_server(
            os.path.join(self.temp_dir.name, "events.sqlite3"),
            host="127.0.0.1",
            port=0,
            static_dir=static_dir,
        )
        self.thread = threading.Thread(target=self.server.serve_forever)
        self.thread.daemon = True
        self.thread.start()

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=2)
        self.temp_dir.cleanup()

    def get(self, path):
        connection = HTTPConnection("127.0.0.1", self.server.server_address[1], timeout=3)
        connection.request("GET", path)
        response = connection.getresponse()
        result = response.status, response.read()
        connection.close()
        return result

    def test_homepage_has_local_monitoring_shell_and_truthful_empty_state(self):
        status, body = self.get("/")

        self.assertEqual(status, 200)
        self.assertIn(b"FIRELINK", body)
        self.assertIn(b"Belum ada sinyal", body)
        self.assertIn(b"LOKAL", body)
        self.assertIn(b"GPS", body)
        self.assertIn(b"Pantau sinyal RF", body)
        self.assertNotIn(b"Pantau penerimaan alarm asap", body)
        self.assertLess(body.index(b'id="refresh-button"'), body.index(b'class="monitor-grid"'))

    def test_dashboard_script_polls_local_status_and_event_endpoints(self):
        status, body = self.get("/app.js")

        self.assertEqual(status, 200)
        self.assertIn(b"/api/status", body)
        self.assertIn(b"/api/events", body)
        self.assertNotIn(b"http://", body)
        # Local-only assets: the single permitted external reference is the
        # Google Maps hyperlink the location cells open on click.
        self.assertEqual(body.count(b"https://"), 1)
        self.assertIn(b"https://www.google.com/maps/search/?api=1&query=", body)

    def test_received_rf_copy_does_not_claim_alarm_source_before_matching(self):
        status, body = self.get("/app.js")

        self.assertEqual(status, 200)
        self.assertIn(b"Sinyal RF diterima", body)
        self.assertNotIn(b"Sinyal alarm diterima", body)

    def test_styles_are_self_hosted_without_remote_font_imports(self):
        status, body = self.get("/styles.css")

        self.assertEqual(status, 200)
        self.assertNotIn(b"@import", body)
        self.assertNotIn(b"https://", body)


if __name__ == "__main__":
    unittest.main()
