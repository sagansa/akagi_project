---
version: 1
slug: "local-web-static-index-html"
primary_target: "local-web/static/index.html"
related_targets: []
---

Scope: New local FireLink monitoring dashboard; Operate mode. Primary audience is the project team verifying an alarm test and device/location status.

Audience/task: On a laptop or phone on the same Wi-Fi, the team checks ESP32 health, GPS fix, the latest 433.92 MHz signal, its timestamp, coordinates when available, and recent signals. The main action is interpreting a received event accurately.

Proof/content: Real signal state, receiver code/protocol when decoded, server receive time, ESP32 heartbeat, GPS coordinates/fix. Empty, offline, and no-GPS states are real states; no invented alarm data or emergency-dispatch claims.

Constraints: Python standard-library server and SQLite; static HTML/CSS/JS; local network only; no external maps/cloud; preserve the existing sketch and the Daytech alarm; show “Sinyal RF diterima” until a received code is matched to the alarm.

## Direction contract

THESIS: Turn FireLink's dark, high-contrast splash identity into a calm, immediately legible local operations screen; status must outrank atmosphere.

OWN-WORLD: The user-pinned Canva FireLink reference lends its charcoal-black field, acid-yellow brand accent, ember orange/red, and uppercase FIRELINK identity. Keep the flame/radio cues restrained and functional; do not retain a splash-page layout or delay status behind an intro.

STORY: The project team sees whether the ESP32 is online, whether GPS has a fix, whether an RF signal arrived, and the latest time/location. Unknown signal meaning stays visibly unknown.

FIRST VIEWPORT: Standard dashboard shell: compact FIRELINK/local-only header; a prominent latest-signal region with honest empty state; adjacent ESP32, RF, and GPS status; recent-event table beneath. Coordinates are text, not a network map. Mobile stacks these regions without hiding the latest signal.

FORM: seed: none (pinned). The user directed: “gunakan ini cuman tampilannya diperbaiki dan disesuaikan dengan kebutuhan”, referring to https://kangaroo-t8x1j5.my.canva.site/; the previously approved dashboard scope supplies its operational first surface.

FINISH: unreviewed and undocumented is unfinished; this build ends with the finish review, the verdict, DESIGN.md, and every shipping raster carrying its provenance
