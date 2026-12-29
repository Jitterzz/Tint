# Tint

Change the light color of your PS5 controller. For jailbroken PS5s.

Load `tint.elf`, open the address it shows on your phone, and pick a color. It stays on the home screen and in your games.

![The Tint page on a TV or computer, with a color wheel and the effects](assets/screenshot.jpg)

## What it does

- **Any color**, from a wheel, 12 ready-made ones or a color code
- **Effects**: breathe, fade through up to 4 colors, rainbow, heartbeat and candle, each with its own speed
- **Every controller**: one light for all of them, or a different one for each player (up to 4)
- **Games**: keep your color in games, or let all games or just one use their own light
- **Remembers** your color. After a restart, load Tint again and it is back
- **Optional icon** on the PS5 home screen that opens the page on the TV

Nothing on the PS5 is patched. The page is built in and loads nothing from the internet.

## Install

1. Jailbreak your PS5 like you always do. If you use a HEN, load it **before** Tint (see [Good to know](#good-to-know)).
2. Load `tint.elf`, one of these ways:
   - **[Payload Manager](https://github.com/itsPLK/ps5-payload-manager)**: add this address as a source, then install and start Tint from there. You get updates the same way.
     ```
     https://github.com/Jitterzz/Tint/releases/latest/download/payload.json
     ```
     You can also download `tint.elf` from the [latest release](https://github.com/Jitterzz/Tint/releases/latest) and add it yourself: open Payload Manager's page on a computer or phone (`http://` + the address of your PS5 + `:8084`), go to **Get Payloads** and press the upload button at the top, the arrow pointing up. Then start Tint from the **Dashboard**.
     Add Tint to **Autoload** and your color is back after every jailbreak.
   - **[PS5Upload](https://github.com/phantomptr/ps5upload)**: download `tint.elf`, open **Payloads > Send payload**, choose the file and press **Send**. The note about a missing PS5Upload signature is normal. It shows for every payload that is not PS5Upload's own.
   - **Any ELF loader**: download `tint.elf` from the [latest release](https://github.com/Jitterzz/Tint/releases/latest) and send it to the PS5, port 9021.
     ```
     nc -N 192.168.1.24 9021 < tint.elf
     ```
     Use the address of your own PS5.
3. The TV shows a message with an address like `192.168.1.24:8855`. Open it on your phone or computer. Both have to be on the same network as the PS5.

Your phone is the best place to pick colors, because you see the controller change while you do it.

To update Tint, load the new file. It replaces the one that is running.

## Good to know

- **Load your HEN first.** Some HENs read the controller on the home screen for their own shortcuts. Only one program can open the controller there. If the HEN comes first, Tint shares its connection. If Tint comes first, the HEN's shortcuts may not work until you stop Tint.
- **Games start with their own light.** Tint joins a game about 12 seconds after it starts, so it does not get in the way while the game loads.
- **The light flickers in a game?** That game sets its own light all the time. Switch Tint off for it on the page. Tint remembers that.
- **The light is too dim?** On the PS5, go to Settings > Accessories > Controller (General) > Brightness of Controller Indicators.
- **There is no password.** Like other payload pages, anyone on your network can open it. All they can do there is change Tint's settings or stop it.
- **To remove it**, tap Remove next to the icon if you added one, then Stop. Its settings are in `/data/tint`.

## Which firmwares

Made for 14.42. It is built with a version of the PS5 Payload SDK that knows the firmwares from 1.00 to 14.42, so it should run on those too.

If you try it, please [tell us](https://github.com/Jitterzz/Tint/issues) your firmware and whether it worked. If it did not, open the page, tap **Show log**, and paste the log.

## How it works

A payload is not allowed to open the controller. The home screen and the games are. So Tint adds a small thread to the home screen, and to the game you open, and that thread sets the light with the PS5's own controller functions (`scePadSetLightBar`).

- It is added with the same method the ELF loader uses: stop the process for a few milliseconds, add two pages of memory, start the thread, let go.
- It does not patch or hook anything and does not touch the game's own data.
- In a game it only uses the controller the game has already opened.
- If Tint is closed, the thread gives the light back and ends. If Tint is killed, the thread notices within 20 seconds and does the same.

The code that runs inside the other processes is in [`worker/`](worker). The payload is in [`src/`](src) and the page is in [`web/index.html`](web/index.html).

## Build it yourself

You need Linux (or WSL) with `clang-18`, `lld-18`, `llvm-18` and `make`, and the [PS5 Payload SDK](https://github.com/ps5-payload-dev/sdk). The SDK has to know your firmware. The exact version used for the releases is in [`.github/workflows/build-elf.yml`](.github/workflows/build-elf.yml).

```
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
make
make send PS5_HOST=192.168.1.24
```

## Thanks

Tint is new code, but it stands on what these people worked out and shared:

- [John Törnblom](https://github.com/ps5-payload-dev) for the PS5 Payload SDK and the ELF loader, whose way of running code in another process Tint uses
- [AniketosHEN](https://github.com/xS3Cx/AniketosHEN), which showed that the home screen can set the light
- [PrefBar](https://github.com/X1NONs/PrefBar) by X1NONs and porhe911, which showed how to start a thread in the home screen on 14.xx
- [Ghostcontrol](https://github.com/StonedModder/Ghostcontrol-PS5-USB-Controller-Patcher), [PS5-Suite](https://github.com/manos555555/PS5-Suite) and [DualSense Turbo](https://github.com/X-F1REBALL-X/dualsense-turbo) for what they found out about the controller
- [Payload Manager](https://github.com/itsPLK/ps5-payload-manager) for the way to put an icon on the home screen
- The [Rubik](https://github.com/googlefonts/rubik) font

## License

[GPL-3.0-or-later](LICENSE). You can use it, change it and share it, as long as you share your source too. The Rubik font has its own license, the [SIL Open Font License](web/rubik.LICENSE.txt).

Use it at your own risk. Tint is not made by or connected to Sony. PlayStation, PS5 and DualSense are trademarks of Sony Interactive Entertainment.
