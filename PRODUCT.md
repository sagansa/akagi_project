# Product

<!-- impeccable:product-schema 1 -->

## Platform

web

## Stack

User-selected recommendation: Python standard-library local server with SQLite, plus static HTML/CSS/JavaScript. The ESP32 firmware remains a separate Arduino sketch.

## Users

Primary users are members of the Fire Link project team. They use the local dashboard to check whether the smoke alarm's wireless test signal reaches the ESP32 and to inspect the device/GPS status.

## Product Purpose

Fire Link's local prototype is intended to monitor a Daytech smoke alarm's 433.92 MHz transmission through an ESP32 and show it on a laptop dashboard when protocol compatibility is verified. Until then, the receiver can report only generic decoded RF frames. Success means the team can see a received frame, its time, device connectivity, and available coordinates on the same local network.

## Positioning

A local-only monitoring bridge for a compatible wireless smoke alarm. It supplements the alarm; it is not an emergency dispatch service or a replacement for the alarm's certified audible warning.

## Operating Context

The prototype uses an ESP32, a NEO-6M GPS module, an MX-RM-5V RF receiver, and a Daytech smoke alarm labeled 433.92 MHz. The laptop and ESP32 communicate over the same local Wi-Fi network. The team tests reception with the alarm's built-in TEST button. GPS reception may be unavailable indoors.

## Capabilities and Constraints

- The old Arduino sketch must remain untouched; new firmware lives in a separate sketch.
- The existing alarm host/receiver is not available. Compatibility between the MX-RM-5V and the alarm's signal encoding must be tested; carrier-frequency match alone does not prove decoding compatibility.
- Until a received code is matched to the Daytech alarm, the dashboard labels it “Sinyal RF diterima”; it must not imply that a frame came from the alarm or indicates a fire.
- A missing GPS fix must not prevent recording a received signal; location is shown as unavailable.
- The first version stays on the local network and does not use cloud services, internet map tiles, or emergency notifications.
- Keep the Daytech alarm intact and operational as the primary safety device.
- Back up the existing ESP32 flash before any upload. Do not upload firmware without explicit user approval after the backup is checked.

## Brand Commitments

The project name is Fire Link, displayed as FIRELINK on the user-provided Canva page. The user confirmed its dark base with bright-yellow and ember accents as the visual identity for all FireLink screens, with signal/status readability taking priority over brand prominence.

## Evidence on Hand

The user supplied a Fire Link concept poster, a Daytech D-R smoke alarm manual, and photos of the ESP32, GPS, alarm label, and MX-RM-5V receiver. No existing Fire Link source sketch or compatible separate alarm host was found.

## Product Principles

1. Keep the certified smoke alarm independent from the prototype dashboard.
2. Report only what the RF signal has actually proven; never infer a fire from an undecoded code.
3. Keep event monitoring local and functional without cloud services.
4. Preserve the existing sketch and require a checked flash backup before firmware replacement.
5. Record alarm signals even when GPS is unavailable, while making the missing location explicit.
6. Carry the FireLink dark/yellow/ember identity across screens while keeping signal and status readability first.
