# Xtrim mobile

This Flutter project serves both iOS and Android. Develop mobile changes
for both platforms together, even though the directory is named `ios`.

- Keep the dashboard, behavior, channel contract, version and pinned AXIS
  revision shared. Keep OS-specific VPN integration in each native host.
- For a new native capability, check both hosts. Show controls only where
  the underlying behavior is implemented. Document any remaining difference.
- Run the shared tests and check both release builds. For connection changes,
  verify traffic on each affected platform and report device coverage separately.

See the [iPhone](README.md) and [Android](android/README.md) build and test notes.
