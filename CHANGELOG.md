# Changelog

## 1.0.1

Please use this version instead of 1.0.0, above all on firmware 14.00 and newer.

- Fixed: on 14.00 and newer, opening a PS5 game could crash the whole console. To find a good moment to join, Tint looked at the code the game was running, and the PS5 does not allow that there. Now it never looks at a game's code, on any firmware
- Tint waits 30 seconds after a game starts and then joins it once. Before, it could stop the game for a moment up to 80 times
- If a game closes or the PS5 crashes right after Tint joined, Tint stays out of that game from then on. You can switch it back on, on the page
- Tint also starts on firmwares that do not have every function it can use. Only the home screen icon may be missing there
- Better install steps, with Payload Manager, a USB drive and PS5Upload

## 1.0.0

The first version.

- Pick any color for the controller light from your phone, computer or TV
- Breathe, fade, rainbow, heartbeat and candle effects, with brightness and speed
- One light for all controllers, or a different one for each player
- Your color stays on in games, with a switch for all games and one for each game
- Optional icon on the PS5 home screen
