# transport/

How commands reach the firmware and how events leave it.

- `wifi_ap`: the board's own hotspot (SoftAP). STA mode (joining an existing network) is added alongside it in Stage 7.
- `web_server`: async HTTP server for the phone UI (from LittleFS) and the `/ws` WebSocket that carries the JSON protocol described in `core/bus.h`.
- BLE GATT may come later as a second transport.

Transports only move messages. They contain no recon logic: they hand commands to the bus in `core/` and forward its responses and events.
