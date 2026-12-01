# Changelog

## v1.1.0 (2026-12-01)

The version that runs on the 16-node UPC testbed.

### Changed

- The TDMA-based LoRaMesher environments (`-v2`) now build against LoRaMesher 2.0.0, pinned at tag `v2.0.0-rc1` (commit `41f9b68`), with RadioLib 7.7.1. LoRaMesher 2.0.0 is not compatible on the air with the commit pinned by v1.0.x (`134ae25`), so all nodes of a network must be updated together.

### Added

- Chat application over the Bluetooth serial console (`CHAT_ENABLED`): `/nodes`, `/msg`, `/chat`, `/name`.
- Environment `ttgo-t-beam-v2-sleep`: light and deep sleep of member nodes between their TDMA slots.
- Environment `ttgo-t-beam-v2-old`: the LoRaMesher commit pinned by v1.0.x, to reproduce earlier experiments.
- Testbed tooling in `scripts/testbed`: experiment batches, long-run (soak) deployment with log rotation, and analysis scripts for delivery, latency, energy and network formation.
- README section on the monitor reports published over MQTT.
- GitHub Actions workflow that builds every PlatformIO environment.
- `scripts/pio.sh`, which keeps the PlatformIO workspace on the Linux filesystem when the project is on a Windows drive under WSL.

### Fixed

- `MAKERFABS_SENSELORA_MOISTURE-v2` did not build from a clean checkout, because its `sdkconfig` file was missing from the repository.
- The MQTT client now uses `MQTT_USERNAME` and `MQTT_PASSWORD`. They were defined in `src/config.h` but never applied. Leave `MQTT_USERNAME` empty to connect without credentials.
- A message for an application port with no registered application is now reported with a warning instead of being dropped silently.
- With LoRaMesher 0.0.11, a failed memory allocation while sending or receiving a message now drops the message instead of dereferencing a null pointer.
- Monitor application: a memory leak of one message per reporting cycle, and a leak of stale routes, which exhausted the heap after 200 to 250 hours.

## v1.0.1 (2026-10-04)

- Pinned the TDMA-based LoRaMesher to commit `134ae25` for reproducible builds.
- Rewrote the README. Renamed the license file to `LICENSE.txt`.

## v1.0.0 (2026-09-24)

- First tagged release: support for LoRaMesher 0.0.11 and for the TDMA-based LoRaMesher, selected by the PlatformIO environment.
