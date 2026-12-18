# DeadPixel — Brand & Logo Guide

Reference for keeping DeadPixel's branding consistent across the
firmware UI, the CYD screen, the website, the web flasher, and docs.

## Identity
- Name: **DeadPixel** (one word, camel-case D and P).
- Domain: https://deadpixelsc.tools/
- What it is: an open, phone-driven passive-recon tool for ESP32.
- Voice: synthwave / vaporwave — retro-CRT, neon, a little glitchy.

## Logo
- Concept: a grid of glowing neon pixels with a single black "dead"
  pixel in the dead-center.
- Construction: 5×5 rounded-square pixels on a dark rounded "badge."
  Every colored pixel has a **CRT chromatic split** — a magenta ghost
  offset up-left and a cyan ghost offset down-right. The center dead
  pixel carries the **same split** so it reads as part of the effect.
- Favicon / tiny sizes: use the simplified **3×3** version (no split) —
  the 5×5 gets muddy below ~32px.
- Clear space: keep at least one pixel-cell of empty space around the
  badge. Don't crowd it.
- Variants: dark badge (default) and transparent background.

## Color palette
| Role | Hex |
|------|-----|
| Background (deep) | #0d0221 |
| Background (raised) | #1a0b2e |
| Neon magenta (primary) | #ff2e97 |
| Neon cyan (primary) | #00f0ff |
| Purple | #b14aed |
| Pink | #ff6ac1 |
| Orange (sunset) | #ff8a3d |
| Blue | #4d79ff |

Magenta + cyan are the signature pair (they also drive the CRT split).
Use purple/pink/orange/blue to fill out the pixel grid and sunset
gradients. Badge border: #1f1040.

## Typography
- Headings & wordmark: **Orbitron** (weights 600 / 800).
- Body & live log: clean **monospace** (terminal feel). VT323 works for
  display/retro accents.
- **Self-host Orbitron** — no CDN / Google Fonts (the device has no
  internet on its SoftAP).
- Wordmark: "DEADPIXEL" in Orbitron 800, letter-spacing ~2, filled with
  a magenta→cyan left-to-right gradient. Give it a wide frame so the
  outer letters never clip.

## Motion (the signature)
- The **dead pixel is the activity indicator.** When a scan/recon task
  is running, show the animated loader; when idle, the static mark.
- Animated loader = **"signal tear + scanline"**:
  - Glitch loop ~**1.7s**: dead pixel flickers (opacity), its magenta/
    cyan slivers jump **vertically**, the CRT ghosts separate further at
    the peak, and the grid does a quick settle.
  - **Cyan scanline** sweeps top→bottom on a ~**2.7s** linear loop.
- All animation is **CSS keyframes embedded in the SVG — no JavaScript**,
  so it plays in any browser and in the firmware web UI.
- Tone: mostly-calm with sharp bursts. Don't make it seizure-fast.

## Asset kit (SVG)
| File | Use |
|------|-----|
| deadpixel-mark.svg | Primary mark, static glitch, dark badge |
| deadpixel-mark-transparent.svg | Primary mark, transparent |
| deadpixel-mark-clean.svg (+ -transparent) | Calm mark, no glitch |
| deadpixel-wordmark-stacked.svg | Mark + DEADPIXEL lockup — headers, docs |
| deadpixel-favicon.svg | 3×3 simplified tab icon |
| deadpixel-signaltear-animated.svg (+ -transparent) | Loading screen / animated icon |
| deadpixel-signaltear-static.svg | Frozen frame where animation won't play |

## Delivery rules
- Everything ships as **pure SVG** (plus embedded CSS for the animated
  ones). Tiny, scalable, no raster exports needed for the UI itself.
- **Favicon raster fallback:** rasterize `deadpixel-favicon.svg` to
  `.png` / `.ico` when a platform needs it (older browsers, app/OS
  icons, social / OG preview cards). The SVG stays the source of truth.
- **Self-host all assets** in firmware LittleFS and on the site — no CDN.
- Keep CSS inline; no heavy frameworks.

## Do / Don't
- DO keep the dead pixel dead-center and black.
- DO pair magenta + cyan as the lead colors.
- DO use the animated loader only for "work in progress," the static
  mark otherwise.
- DON'T recolor the dead pixel or remove the CRT split — they're the
  identity.
- DON'T stretch the mark (keep it square) or clip the wordmark.
- DON'T swap in a different font for the wordmark.

## UI kit
Colors, type, spacing, components, icons and social layouts for the phone UI,
website and posts live in `docs/ui-kit/` (start with its README, or open
`index.html` in a browser). Change colors there, in `tokens.json`.
