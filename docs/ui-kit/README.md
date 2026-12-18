DeadPixel looks like a 1980s synthwave screen: neon magenta and cyan on deep purple-black, faint CRT scanlines, a sunset over a grid. Underneath it is a calm, plain-spoken teacher. These rules keep the phone UI, the website and the social posts looking like one thing.

## Content fundamentals

- **Passive and teaching, always paired.** "DeadPixel only listens" sits next to "and tells you what it hears." Never one without the other.
- **Say "firmware" or "tool"** for DeadPixel itself ("DeadPixel is free firmware for an inexpensive ESP32 board"). "Device" is for phones, trackers and gear nearby.
- **Plain words, second person, short sentences.** "Your phone is calling out the names of networks it remembers." Explain a term the first time ("probe request: your phone asking 'is Example_Home here?'").
- **Sentence case in markup; caps come from CSS.** Buttons, pills, labels and section titles are set UPPERCASE by their class. Write "Start scan", not "START SCAN".
- **Honest status.** Shipped, in progress and planned are labeled as such (`soon` tag). Say "inexpensive", never a price.
- **Made-up names only** in examples, screenshots and posts: Example_Cafe, Example_Home, Example_Office. Real scans can locate a home.
- **No emoji** in the UI. The ⓘ is a styled button, not an emoji. Arrows (→) are fine in social footers.
- **Voices** (Plain default, Pixel Pete, Chad Wave) change flavor text only. Safety and legal text and every "What to do" step stay Plain.

## Visual foundations

**Color.** Two lead colors: `magenta` (main accent, brand) and `cyan` (second accent, "live" and "look closer"). `purple`, `pink`, `orange` and `blue` fill out the sunset. Backgrounds go from `bg-term` (darkest, logs) to `bg-deep` (page) to `bg-raised` (cards, sheets). Text is `text` for content and `text-dim` for labels; `text-faint` is decoration only (it fails contrast on purpose). Glows are colored light (`glow-magenta`, `glow-cyan`, `glow-alert`), never grey shadows.

**Meaning, not decoration.** `orange` always means "pay attention" (weak security, DEMO, ACTIVE, high severity). `cyan` means live or good. Severity uses `sev-high` / `sev-warn` / `sev-info`, and the word is always printed too.

**Themes.** Every color is a token, so a theme is one attribute on `<html>`: `data-theme="terminal"` etc. The roles keep their names in every theme ("magenta" is green in Terminal, orange in Outrun), so components never change.

| Theme | id | Status | Feel |
|---|---|---|---|
| Synthwave | `synthwave` | shipped, default | magenta + cyan on deep purple |
| Terminal green | `terminal` | shipped | green phosphor on black, amber warnings |
| Outrun Sunset | `outrun` | shipped | orange + gold on purple, hot-red warnings |
| Daylight | `daylight` | draft | light page for sunlight and printing |
| Low-light red | `lowlight` | draft | red on black, keeps night vision |

**Type.** Two families only. `--font-display` is Orbitron (600 and 800, self-hosted woff2) for the wordmark, headings, numbers, buttons and pills. `--font-mono` is the system monospace for everything people read: body, labels, logs. Sizes come from the type styles (`t-hero` 52px down to `t-micro` 10px); nothing smaller than 10px. Terminal swaps the display face for mono.

**Spacing and shape.** Spacing steps are the ones the UI already uses: `space-4` to `space-22`. Cards pad 12px x 14px and sit 10px apart; sections sit 22px apart. Corners: `radius-tag` 4px (badges), `radius-control` 10px (buttons, inputs), `radius-card` 12px, `radius-sheet` 16px, `radius-pill` for pills. Borders are 1px `line`.

**Layout.** Phone first. The app column and its sheets max out at `app-max` (760px); the website at `site-max` (1080px) with a 16px gutter. Sheets rise from the bottom; the tab bar is fixed at the bottom; the header is sticky at the top.

**Focus and states.** Focus is a solid `focus` (cyan) outline. Hover and focus add a glow. Pressed toggles tint cyan. Disabled is 40% opacity.

**Accessibility notes.** Text pairs reach 4.5:1 in every theme, with two known gaps kept as shipped: white on Synthwave `magenta` (primary button, 3.4:1) and `text-faint` (decorative). Run `python tools/gen_ui_tokens.py --check` after any color change.

## Motion

- **The dead pixel is the activity light.** The animated "signal tear" logo shows only while work runs (connecting, scanning); idle shows the static mark. Glitch loop 1.7s, cyan scanline 2.7s.
- Small motion only: glows fade in 0.2s, sheets slide up in 0.25s, the toast drops 20px in 0.25s, the horizon grid scrolls on a 3s loop.
- Mostly calm with sharp bursts. Nothing flashes more than 3 times a second.
- **Reduce motion.** Everything stops when the phone asks for reduced motion (`prefers-reduced-motion`) **or** when the in-app switch sets `data-motion="reduce"` on `<html>`. The static mark replaces the animated one.

## Iconography

One line-icon set in `icons.svg`: 24px grid, 2px round stroke, no fill, `currentColor`. The six tab icons are the shipped ones; the rest (alert, shield, target, lock, unlock, listen, broadcast, tracker, close, learn) are drawn to match. Paste the sprite inline and use `<svg class="ico"><use href="#i-scan"/></svg>`. Icons always come with a word or an `aria-label`. No icon fonts, no emoji.

The logo files (`docs/brand/`) follow `docs/branding.md`: the dead pixel stays black and dead-center, never recolored or stretched. The 3x3 favicon is for 32px and below. The name and logo are reserved (`TRADEMARKS.md`).

## Social

Same tokens, bigger canvas (`social.css`): Instagram 1080x1350 (4:5, preferred) and 1080x1080, vertical video 1080x1920 for TikTok, Reels and Shorts. Text stays inside `.safe`. Hook slides use the sunset and grid; body slides a quiet grid floor. Video moves from frame 0.

## Using it in each place

- **Phone UI (firmware).** The token and class names are the ones `data/index.html` already uses, so adopting the kit is a copy, not a rewrite. Fonts at `/fonts/`. Budget: tokens.css is about 1.6 KB and components.css about 3.8 KB gzipped; keep it that small (RAM and LittleFS are tight).
- **Website.** Link `tokens.css` and `components.css` before `site.css`; the website's own variables already match (`--bg-deep`, `--magenta`...). Fonts at `../fonts/`.
- **Social templates.** Link `tokens.css` + `social.css`; replace the short names in `social/templates/base.css` (`--mag`, `--org`) with the token names.

Fonts are declared by each page because the folder differs:

```css
@font-face { font-family: "Orbitron"; src: url("/fonts/orbitron-600.woff2") format("woff2"); font-weight: 600; font-display: swap; }
@font-face { font-family: "Orbitron"; src: url("/fonts/orbitron-800.woff2") format("woff2"); font-weight: 800; font-display: swap; }
```

Add `class="dp crt"` to `<body>` for the background, text color and scanlines.

## Files

| File | What |
|---|---|
| `tokens.json` | The one source: colors per theme, type, spacing, radius, glows. Edit this. |
| `tokens.css` | Generated from tokens.json by `tools/gen_ui_tokens.py`. Never edit by hand. |
| `components.css` | Buttons, cards, pills, tags, severity, toast, ⓘ and sheets, sections, tab bar, signal bars, inputs, log, horizon, reduce motion. |
| `social.css` | Instagram and vertical-video canvases. |
| `icons.svg` | The icon sprite. |
| `index.html` | The visual reference: open it in a browser (works offline). |

The kit is documentation-licensed (CC BY-SA 4.0, like the rest of `docs/`), which can be used in the GPL-3.0 firmware and the CC BY-SA website. The DeadPixel name and logo stay reserved.
