# Changelog

## 1.0.3

- Your color comes on in games much sooner. Tint used to wait a flat 30 seconds before stepping into a game; now it starts after about 10 and joins at the first safe moment, and it keeps looking for one instead of giving up when the game is busy. It still waits for a safe moment on purpose, because stepping into a game at a bad one can disturb it. Your color still cannot show until the game itself turns the controller on, which is a few seconds into any game

## 1.0.2

- Fixed: Tint did not start at all on some jailbreaks (it closed again right after it was launched, with no page and no light). It linked system libraries that some setups cannot load into a payload, and that stopped the whole payload from starting. Tint no longer links them; the signed-in user list comes from the home screen instead
- Fixed: the light could take up to about 20 seconds to change after you picked a color, and the color often dropped while you were in a game. Tint now reaches the thread it runs in the home screen and in games through the kernel, instead of a debug call that some jailbreaks block a moment after the thread starts. The color changes right away and stays on in games
- Removed the home-screen icon. The PS5's app installer is not reliable from a payload, so the icon could not be made to work on every setup. Open the page from your phone as before; add it to your phone's home screen for a one-tap shortcut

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
