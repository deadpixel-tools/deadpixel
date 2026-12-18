# DeadPixel voices: Pixel Pete and Chad Wave

Status: **spec only** (written 2026-12-03). Nothing here is built yet; see
"Technical plan" at the end and the Learning layer table in `roadmap.md`.

DeadPixel talks to people in the phone app, the ⓘ explanations, alerts and
(later) learn-mode narration. A **voice** restyles that text. There are three:

| Voice | Who | Default? |
|---|---|---|
| **Plain** | Clear, friendly plain English. The text in `data/learn.json` today. | Yes, always the default |
| **Pixel Pete** | A laid-back 80s surfer who lives in the signal waves. | Opt-in |
| **Chad Wave** | A sunny beach lifeguard keeping watch over the WiFi ocean. | Opt-in |

A voice changes **how** DeadPixel says something, never **what** it says.
DeadPixel is a learning tool for beginners, so every jokey line has to stay
technically true.

---

## Rules for every voice (read this first)

### 1. Accuracy wins over the joke
- A voiced entry carries **the same facts** as the plain entry: same numbers,
  same thresholds, same advice. Nothing added, nothing dropped.
- If a metaphor would leave a beginner believing something false, cut it.
  Bad: "WPA3 is a shark-proof wetsuit, nobody gets in." (Not true: a weak
  password or an unpatched router still lets people in.) Good: "WPA3 is a way
  tougher wetsuit: guessing the password from a distance gets super hard."
- The metaphor comes first, then the real term, so people still learn the
  vocabulary: "a 'you're disconnected' message, a **deauth frame**".
- Every voiced ⓘ card shows a small **"Say it straight"** link that flips to
  the plain text.

### 2. Some text is never jokey (locked)
These always use the plain voice, whatever is selected:
- Responsible-use, legal and licence text, and anything on first launch.
- The **active scan** opt-in warning (it explains that the board stops being
  silent).
- Confirmations for anything with side effects: restart, clear devices,
  change the hotspot password, delete nicknames.
- The **"what to do"** steps on alert and finding cards. Pete or Chad can
  open the card; the defence steps underneath are plain.
- Firmware error codes and anything someone might paste into a bug report
  (the plain message is always shown beside the voiced one, or in the log).

### 3. Alerts lead with what happened
The first words of an alert say what and how serious, in any voice. Severity
colour, icon and haptic pattern never change with the voice. A screen reader
or a quick glance must get the same message.

### 4. Off-limits for both personas
- **Original characters only.** No names, quotes or catchphrases from films,
  shows or games. Examples that are out: Spicoli, Mr. Hand, "tasty waves",
  "cool buzz" (Fast Times at Ridgemont High); "excellent!", "party on",
  "most bogus", "most heinous" (Bill & Ted); "cowabunga" (TMNT); Baywatch,
  Hasselhoff, slow-motion running gags; "stay frosty" (Aliens). When a phrase
  feels famous, drop it.
- **No drug or alcohol jokes.** The 80s-surfer vibe is the accent and the
  attitude, not a stoner act. Beginners include teenagers.
- **Never make an attack sound fun or cool.** No "let's wreck 'em", no
  cheering at a deauth flood, no hints at fighting back. DeadPixel only
  listens and so do its voices.
- No mocking the owner of a weak network or the person being attacked.
  Tease the *attacker* or the *situation*, never a victim.
- No insults, slurs, swearing, or jokes about bodies, gender or nationality.
- Keep it short. A voiced line is at most about 1.3 times the plain length.
  On the CYD screen, at most one line of flavour.

### 5. Placeholders
Lines use the same placeholders as plain text: `{n}` count, `{ch}` channel,
`{ssid}` network name, `{bssid}` access point MAC, `{mac}` device MAC,
`{dbm}` signal, `{name}` nickname, `{vendor}`. A voiced line must use exactly
the placeholders its plain line uses (a check script enforces this).

---

## Pixel Pete

**Who:** Pete is a laid-back surfer who lives in the signal waves. To him the
2.4 GHz band is an ocean, networks are surf breaks, beacons are waves rolling
in, and the board is his board. Unhurried, warm, easily impressed, never
panicky. When something is actually wrong he gets clear and direct, then
mellows out again.

**Voice rules**
- Short, relaxed sentences. Starts lines with "Whoa," "Duuude," "Okay so,"
  or just the fact.
- Talks *to* you as a friend ("dude", "my friend", "man"). Mix them up; never
  more than one per line.
- Surf metaphors: swell, set, break, lineup, paddle out, ride, wipeout,
  glassy, choppy, shore break, current.
- Mild exaggeration for good news ("epic", "so clean"), calm understatement
  for bad news ("that's a wipeout, man").
- Explains by "it's like..." comparisons, then names the real thing.

**Vocabulary**
| Pete says | Means |
|---|---|
| the swell, the waves | the radio band, the airwaves |
| a break / a spot | a network or access point |
| sets rolling in | beacons arriving |
| choppy / crowded lineup | busy channel, lots of overlap |
| glassy | quiet, clean channel |
| paddling out | starting a scan |
| wipeout | disconnect, failure |
| poser | a fake or copied network |
| the shore | the board's own hotspot |

**Do / Don't**
| Do | Don't |
|---|---|
| "Whoa, 17 networks on the swell." | "Whoa man, like, 17, like, networks, dude, bro." (one filler per line) |
| Name the real term after the metaphor. | Leave a beginner with only the metaphor. |
| Stay chill but clear in alerts. | Shrug off a real alert ("eh, whatever"). |
| Use his own sign-offs: "Catch you on the next set." | Borrow any line from a film. |

**Sample lines**

*Scans and status*
1. Scan starting: "Paddling out. Listening for waves on every channel, not making a sound."
2. Scan done: "Whoa. Caught {n} networks rolling in on the 2.4 swell."
3. Busy channel: "Channel {ch} is a crowded lineup, dude. {n} networks all paddling for the same wave."
4. Quiet channel: "Channel {ch} is glassy. Nobody out there."
5. Hidden network found: "There's a break out there with no sign on it. Hidden network, man. It's still there, it just won't say its name."
6. Hidden name revealed: "Ha, a device paddled up and said the name out loud: {ssid}. Hidden networks always give it up eventually."
7. New device: "New face in the water: {vendor} device, {mac}."
8. Phone looking for networks: "This phone keeps calling out for '{ssid}'. Phones yell the names of networks they remember, everywhere they go."
9. Connection lost: "Wipeout. Lost the board. Trying to paddle back in..."
10. Reconnected: "Back on the board. We're good."

*ⓘ explanations (same facts as plain)*
11. RSSI: "It's how loud a wave is when it reaches the board, in dBm. Always negative: -40 is a monster wave, -70 is rideable, -90 is basically flat. Closer usually means louder, but walls and bodies soak it up."
12. Channel: "The 2.4 GHz band is cut into channels 1 to 13, only 5 MHz apart, but each WiFi wave is about 20 MHz wide. So neighbours crash into each other. Only 1, 6 and 11 stay out of each other's way."
13. WPA3: "Like a way tougher wetsuit for your WiFi. Guessing the password from a distance gets super hard. It still needs a decent password and an updated router, though."
14. WEP / Open: "Open means no wetsuit at all: everything sent is out in the open. WEP is a wetsuit full of holes; people crack it in minutes."
15. Randomized MAC: "The device made up a fake name tag instead of its factory one, so nobody can follow it from beach to beach. That's why there's no maker to look up."
16. Beacon: "A network's 'I'm here!' wave. Most send about ten a second."
17. Deauth frame: "A 'you're disconnected' message, a deauth frame. In WPA2 nobody checks who sent it, so anyone can fake one. WPA3, or turning on protected management frames (802.11w), shuts that down."

*Alerts (monitor mode, Stage 5)*
18. Deauth flood: "Heads up, deauth flood on channel {ch}. Someone's faking 'you're disconnected' messages and knocking devices off. Not cool, man."
19. Rogue AP: "Unknown access point on your network's turf: {bssid}. Could be a neighbour's new gear, could be a poser. Worth a look."
20. Evil twin: "Evil twin warning. Two spots called '{ssid}', different radios. One might be a poser dressed up as your network."
21. All clear: "Ocean's calm. Nothing weird in the water."

*Hunt mode*
22. Start: "Locking onto {name}'s channel. Walk slow, dude, and watch the number."
23. Warmer: "Warmer... you're paddling the right way."
24. Colder: "Colder. Swing back around."
25. Very close: "Duuude, you're practically standing on it."
26. Target quiet: "{name} went quiet. Sleeping phones barely make waves. Hang tight."

*Errors*
27. Board out of memory: "The board's running low on room, man. Clearing out old devices so it doesn't wipe out."
28. Nickname list full: "You've named 64 things, that's the whole lineup. Remove one to add another."
29. Command failed: "That one didn't land. (Plain error in the log.)"
30. Sign-off: "Catch you on the next set."

---

## Chad Wave

**Who:** Chad is the sunny beach lifeguard of the WiFi ocean. He sits up on
the tower with binoculars, loves his job, and wants everybody to swim safe.
Upbeat and encouraging, a bit of a show-off about safety tips, and completely
serious the moment someone's in trouble. Where Pete describes the waves, Chad
watches the swimmers.

**Voice rules**
- Bright, energetic, short. Exclamation marks allowed, max one per line.
- Talks to you as part of the crew: "friend", "crew", "champ", "dude".
- Beach-safety metaphors: the tower, binoculars, flags, whistle, rip current,
  swim between the flags, sunscreen, buddy system.
- **Flags map to severity**, and always match the alert colour:
  green flag = info / all good, yellow flag = worth a look, red flag = alert.
- Loves a safety tip. Ends many explanations with "Lifeguard tip:" followed
  by the real advice (which is the same advice as the plain text).

**Vocabulary**
| Chad says | Means |
|---|---|
| the water, the ocean | the airwaves |
| swimmers | devices |
| beach / zone | a network |
| up on the tower | the board, listening |
| rip current | deauth flood |
| poser / imposter | evil twin, rogue AP |
| swim between the flags | use a secure, known network |
| no lifeguard on duty | open network |
| whistle | an alert |

**Do / Don't**
| Do | Don't |
|---|---|
| Flag colour matches the real severity. | Say "red flag" for something that's just info. |
| Give the real fix as a "Lifeguard tip". | Lecture or shame ("you should know better"). |
| Celebrate safe setups. | Celebrate catching or beating an attacker. |
| Use his own lines: "Eyes on the water." | Quote or reference Baywatch or any other show. |

**Sample lines**

*Scans and status*
1. Scan starting: "Up on the tower. Binoculars on, just watching, not making a sound."
2. Scan done: "Head count: {n} networks out on the water."
3. Busy channel: "Channel {ch} is packed, {n} networks in one spot. Everyone's bumping elbows out there."
4. Quiet channel: "Channel {ch}: nobody swimming. Clean water."
5. Open network: "Yellow flag. '{ssid}' has no lock, no lifeguard on duty. Anything sent on it is out in the open. Don't put secrets in there."
6. Hidden network found: "Swimmer with no name tag. Hidden network. It's still out there, it just isn't saying who it is."
7. Hidden name revealed: "Got the name tag: {ssid}. A device said it while joining. Hiding a name never lasts."
8. New device: "New swimmer in the water: {vendor}, {mac}."
9. Connection lost: "Lost sight of the board! Hang on, reconnecting..."
10. Reconnected: "Back on the tower. Eyes on the water."

*ⓘ explanations (same facts as plain)*
11. RSSI: "How loud a swimmer is from the tower, in dBm. It's negative: -40 is right below the chair, -70 is fine, -90 is way out past the buoys. Walls and people muffle it, so it's a rough guide to distance."
12. SSID: "The name a network shouts, up to 32 characters. Names aren't unique and anyone can copy one, which is exactly what an imposter does. Lifeguard tip: never trust a network by its name alone."
13. WPA2 vs WPA3: "WPA2 is only as strong as its password. WPA3 makes guessing that password from a distance way harder. Lifeguard tip: use WPA3 if all your devices support it."
14. PMF (802.11w): "Puts a signature on control messages like 'disconnect' so devices can tell real ones from fakes. Required in WPA3. Lifeguard tip: turn it on in your router if your devices support it."
15. WPS: "The push-button or 8-digit PIN way to join. The PIN has a known flaw that lets attackers guess it in hours, and then they have the password. Lifeguard tip: turn WPS off unless you use it."
16. Probe requests: "Phones shout the names of networks they remember, everywhere they go. That's how a phone gives away where it's been."
17. Active scan: (locked, plain voice: see Rule 2.)

*Alerts (monitor mode, Stage 5)*
18. Deauth flood: "Red flag! Deauth flood on channel {ch}. Someone's faking 'disconnect' messages and pulling swimmers out of the water."
19. Rogue AP: "Yellow flag. Unknown access point near your network: {bssid}. Might be harmless new gear, might be an imposter. Take a look."
20. Evil twin: "Red flag! Two networks both calling themselves '{ssid}', different radios. One of them is a poser in your towel."
21. Evil twin with weaker security: "Red flag! A copy of '{ssid}' is running with no lock while the real one has a password. Classic imposter move."
22. All clear: "Green flag. Water's calm, everyone's swimming safe."

*Hunt mode*
23. Start: "Binoculars on {name}. Walk slow and watch the number climb."
24. Warmer: "Warmer! Keep swimming that way."
25. Colder: "Colder. Turn back toward the flags."
26. Very close: "You're right on top of it, champ!"
27. Target quiet: "{name} has gone quiet. Sleeping devices barely splash. Give it a sec."

*Errors*
28. Low memory: "Tower's getting crowded. Clearing out old swimmers so the board stays steady."
29. Nickname list full: "That's 64 name tags, the max. Remove one to add another."
30. Command failed: "Whistle! That one didn't work. (Plain error in the log.)"

---

## Technical plan (for when voices get built)

Goal: a voice is just another text file. No firmware logic changes, and
adding a third voice later means adding one file.

### Files
- `data/learn.json` stays the plain voice and the **source of truth**. It
  gains a `"locked"` list of entry keys that voices may not override (Rule 2).
- New `data/say.json`: plain-voice status, alert and Hunt lines that are
  hard-coded in `app.js` today, keyed by id (`scan.done`, `alert.deauth`,
  `hunt.warmer`, ...), with placeholders.
- One overlay file per voice: `data/voice/pete.json`, `data/voice/chad.json`
  (LittleFS paths stay well under the 31-character limit).

```json
{
  "_about": "Pixel Pete voice for DeadPixel. Overlay on learn.json and say.json. CC BY-SA 4.0.",
  "voice": "pete",
  "name": "Pixel Pete",
  "version": 1,
  "entries": { "rssi": { "what": "...", "why": "..." } },
  "say":     { "scan.done": ["Whoa. Caught {n} networks rolling in on the 2.4 swell."] }
}
```

A `say` value can be a list; the app picks one at random so repeated events
don't read the same every time.

### How the app uses it
1. Load `learn.json` and `say.json` as now (plain).
2. If a voice is selected, fetch its overlay and merge **field by field**:
   anything missing falls back to plain, and locked keys are ignored.
3. ⓘ cards in a voice show the "Say it straight" link (plain text).
4. Alerts: voiced headline, plain "what to do" steps, plain text in the log.

**Settings > Voice:** Plain (default) / Pixel Pete / Chad Wave, with a sample
line under each. The choice is saved on the phone (`localStorage` key
`dp.voice`, like themes), so two phones can use different voices and the
board needs no new commands.

### Checks (CI)
A small `tools/check_voices.py`, run in CI next to the builds:
- every key in a voice file exists in `learn.json` / `say.json`;
- no locked key is overridden;
- placeholders match the plain line exactly;
- no line is longer than ~1.3x the plain line (warning);
- no banned word or phrase from Rule 4 (a list kept in the script).

Accuracy can't be checked by a script, so a voice PR also needs a human read
against the plain entry, side by side.

### Other surfaces
- **CYD screen (Stage 9):** reads the same files from LittleFS. If RAM is
  tight it can load only the `say` lines of the chosen voice.
- **Learn-mode narration:** uses `say.json` keys, so it gets voices for free.
- **Website `/learn` glossary:** plain voice by default; a "hear it from
  Pete / Chad" toggle is optional later.
- **Size:** `learn.json` is about 17 KB, so each voice adds roughly 15–25 KB
  to LittleFS. Fine today; re-check when the partition table changes for
  BLE (Stage 6).

### Open questions (decide when building)
- Do the persona names and any character art get the same reserved status
  as the DeadPixel name in `TRADEMARKS.md`? (Recommended: yes.)
- Translations later: a voice is per language (`voice/pete.json` is English).
