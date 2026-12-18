# VPN wheel regression on macOS

Use the VPN page inside its normal native scroll container. Keep the window
short enough to scroll above and below the peer panel. Do not switch exits.

1. With two devices and a single path, make sure both rows and all details
   fit. Scroll up and down over the stage, the rows and the details. Repeat
   slowly and in rapid bursts. The page should move in all three locations.
2. Start above the peer panel. Keep the pointer still while scrolling down
   rapidly. The page must keep moving as the short list passes under it.
3. With 100 devices, scroll inside the long list and inspect a later device.
   The outer page should stay put while the list moves. Verify right-click,
   selection and pinning. Scroll over the short details to move the page.
4. Filter down to two matches. Scrolling over either column should move
   the page again. Clear the search and check that the long list scrolls.
5. Use enough paths to overflow the details. The last path must be reachable.
   Select a device with one path and check that the page scrolls there again.

Repeat with a line wheel and a smooth pixel wheel. A static screenshot cannot
detect an inner scroll view silently consuming events. Check actual displacement.
