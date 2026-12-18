---
name: FireLink
description: Signal-first local monitoring for the FireLink team.
colors:
  primary: "#EEFF00"
  secondary: "#E05A25"
  neutral-bg: "#101010"
  neutral-surface: "#171717"
  neutral-raised: "#1D1D1B"
  neutral-text: "#F4F1E8"
  neutral-muted: "#B5B1A6"
  neutral-border: "#3A3832"
  neutral-divider: "#292824"
  status-warning: "#F4B942"
typography:
  display:
    fontFamily: "Barlow Condensed, system-ui, sans-serif"
    fontSize: "clamp(36px, 3.8vw, 50px)"
    fontWeight: 700
    lineHeight: 1.05
    letterSpacing: "-0.01em"
  body:
    fontFamily: "system-ui, -apple-system, BlinkMacSystemFont, Segoe UI, sans-serif"
    fontSize: "15px"
    fontWeight: 400
    lineHeight: 1.5
  label:
    fontFamily: "system-ui, -apple-system, BlinkMacSystemFont, Segoe UI, sans-serif"
    fontSize: "10px"
    fontWeight: 650
    letterSpacing: "0.12em"
rounded:
  tag: "4px"
  control: "6px"
  panel: "10px"
  pill: "999px"
spacing:
  sm: "8px"
  md: "16px"
  lg: "24px"
components:
  button-refresh:
    backgroundColor: "transparent"
    textColor: "{colors.primary}"
    rounded: "{rounded.control}"
    padding: "0 14px"
    height: "36px"
  signal-panel:
    backgroundColor: "{colors.neutral-surface}"
    textColor: "{colors.neutral-text}"
    rounded: "{rounded.panel}"
    padding: "22px 24px 0"
---

# Design System: FireLink

## Overview

**Creative North Star: “Sinyal Terbaca.”**

FireLink carries the dark, high-contrast identity of the user-provided Canva page into a practical monitoring system. The brand is present in the wordmark, electric-yellow accent, and ember punctuation; it never outranks the information people need to interpret a received signal. This visual identity is intended for all FireLink screens, while the local monitor remains an operational dashboard rather than a splash page.

The interface is designed for a project team checking ESP32 connectivity, GPS state, and received RF frames on a laptop or phone on the same Wi-Fi. It reports only what the receiver has actually observed. A decoded 433.92 MHz frame is not attributed to the Daytech alarm until its code is matched; it is never described as a fire merely because it was received.

**Key Characteristics:**
- A dark charcoal base with acid-yellow brand and active-state accents.
- Clear, scan-first hierarchy; device health and source confidence outrank decoration.
- A compact Barlow Condensed display voice paired with a readable system UI body face.
- One signal waveform animation; all other motion is functional and restrained.

## Colors

The palette adapts FireLink's black, bright-yellow, and ember identity to a status-first operating screen.

### Primary
- **Signal Lime:** brand wordmark, local marker, focus, and generic received-RF state.

### Secondary
- **Ember Orange:** restrained brand punctuation and non-critical brand expression; it does not assert that a received RF frame is a fire alarm.

### Neutral
- **Night Canvas:** page background.
- **Panel Charcoal:** primary panels.
- **Raised Charcoal:** subtle tonal separation and hover states.
- **Warm Signal Text:** primary readable text.
- **Quiet Ash:** secondary descriptions and metadata.
- **Structure Line:** major panel and section boundaries.
- **Soft Divider:** internal separators.

### Status
- **Caution Amber:** degraded or unavailable GPS state.

### Named Rules
**The Ember Is Not an Alarm Rule.** Generic RF frames use Signal Lime or neutral styling. Ember remains a non-status brand accent and never labels an RF frame's source.

## Typography

**Display Font:** Barlow Condensed (self-hosted; system sans-serif fallback)

**Body Font:** System UI (`system-ui`, `-apple-system`, `BlinkMacSystemFont`, `Segoe UI`, sans-serif)

**Character:** Condensed display typography carries the uppercase FIRELINK identity and page title. The body and data stay in a familiar system sans for quick scanning and small-screen clarity.

### Hierarchy
- **Display:** brand wordmark and primary page heading.
- **Headline:** latest-signal message.
- **Title:** panel and section headings.
- **Body:** descriptions and operating guidance.
- **Label:** timestamps, compact status labels, and table headings.

## Layout

The desktop canvas is capped at 1440px and uses a two-column monitor region: latest signal first, device status second. Recent signals form a full-width table below. At 900px the regions stack; at 620px the page uses 14px side gutters, stacks the latest-signal content, and allows the event table to scroll horizontally rather than compressing its columns. The initial viewport keeps the title and refresh action visible. There is no external or network-backed map; coordinates remain text.

## Elevation & Depth

The screen is flat by default. Separation comes from dark tonal surfaces and thin borders, not shadows or glass. The signal, device, and event regions use a single border treatment so the page reads as one working instrument rather than nested cards.

## Shapes

Panels use restrained corners, utility controls are tighter, compact state labels are sharper, and the local-network chip is pill-shaped. Tables and device rows use straight dividers rather than card-within-card containers.

## Components

### Buttons
- **Refresh:** uses the `button-refresh` token with a transparent surface and Signal Lime label/border. Hover strengthens its outline; keyboard focus gets a high-contrast outline.

### Chips
- **Local:** pill-shaped, outlined in a dark lime tone with a small lime status dot. It identifies the LAN-only scope; it does not imply that the ESP32 is connected.
- **Signal state:** compact label in Signal Lime for a received RF frame. It must not use critical color until the source is verified.

### Signal Panel
- Leads with the most recent frame, receive time, decoded code when present, and GPS coordinates only when a valid fix exists.
- A short waveform stroke animates once when a new event arrives. `prefers-reduced-motion` disables it.
- Empty state explains that the built-in alarm TEST button can be used; it never invents sample events.

### Device Rows
- ESP32 online/offline, GPS fix/no-fix, and last RF reception appear as three text-led rows with colored status dots. The words remain visible so color is never the only status cue.

### Event Table
- Newest event first; time, generic signal status, RF code, protocol, and coordinates. Unknown source remains explicit. On narrow screens, preserve columns with horizontal scrolling.

## Do's and Don'ts

### Do:
- **Do** keep the page useful without cloud services or map tiles.
- **Do** keep event source, GPS availability, and device heartbeat separate and explicit.
- **Do** use Signal Lime for brand and generic RF receipt; use amber for GPS/no-fix caution.
- **Do** keep the user's FIRELINK identity while the dashboard's operational information stays first.
- **Do** respect reduced-motion preferences and keyboard focus.

### Don't:
- **Don't** label an unmatched 433.92 MHz frame as a Daytech alarm or a fire.
- **Don't** use ember/coral alert styling to imply a confirmed emergency before the RF code is matched.
- **Don't** restore a splash screen or intro that delays status.
- **Don't** add cloud calls, external map tiles, or emergency notifications to the local prototype.
- **Don't** make color the only way to distinguish device states.
