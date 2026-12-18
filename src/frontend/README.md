# frontend/

Views on the command/event bus. They show state and send commands, and contain no core logic.

- Phone web UI (synthwave PWA): lives in the repo's top-level `data/` folder and ships in LittleFS. It uses the same JSON protocol as every other client.
- `screen/`: the CYD touchscreen UI (Stage 9, TFT_eSPI + XPT2046). It is compiled only in the `cyd28` environment (see `build_src_filter` in `platformio.ini`).
- `oled/`: the 0.96" I2C OLED status glance for the DevKit (U8g2, three pages, BOOT short press flips them). It is compiled only in the `devkit-oled` environment.
