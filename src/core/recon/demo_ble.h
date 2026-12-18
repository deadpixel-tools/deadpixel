// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// demo_ble.h: the Bluetooth half of demo mode's synthetic radio.
//
// While demo mode is on, the Bluetooth radio is never started. When you
// press Start on the Bluetooth tab, this builds advertisements in RAM for a
// small made-up crowd (a fitness band, earbuds, a phone, a laptop, beacons
// and a few trackers) and hands them to the scanner with ble::inject(), so
// the real parser, list and tracker check run on fake input.
//
// Every address is random and drawn fresh each time demo mode starts; the
// names are invented. The device formats are real public formats (that's
// what the classifier recognises), but no real device is copied.
//
// Scene: about 20 s in, a "separated" Find My tracker turns up and stays.
// After 2 minutes (10 in real use) the tracker alert fires. The phone's
// private address changes every 90 s, like a real phone's does every ~15 min.

#pragma once

namespace demo_ble {

void reset();  // forget the made-up crowd (demo mode switched)
void tick();   // called by the BLE scanner every 200 ms while it "listens"

}  // namespace demo_ble
