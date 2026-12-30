# Tint

Change the light color of your PS5 controller. For jailbroken PS5s, firmware 1.00 to 14.42.

Load `tint.elf`, open the address it shows on your phone, and pick a color. It stays on the home screen and in your games.

![The Tint page on a TV or computer, with a color wheel and the effects](assets/screenshot.jpg)

## What it does

- **Any color**, from a wheel, 12 ready-made ones or a color code
- **Effects**: breathe, fade through up to 4 colors, rainbow, heartbeat and candle, each with its own speed
- **Every controller**: one light for all of them, or a different one for each player (up to 4)
- **Games**: keep your color in games, or let all games or just one use their own light
- **Remembers** your color. After a restart, load Tint again and it is back

Nothing on the PS5 is patched. The page is built in and loads nothing from the internet.

## Install

Download `tint.elf` from the [latest release](https://github.com/Jitterzz/Tint/releases/latest).

1. Jailbreak your PS5 like you always do. If you use a HEN (nexHEN, etaHEN, AniketosHEN and so on), load it first and give it about 15 seconds.
2. Load `tint.elf`, in one of the ways below.
3. The TV shows a message with an address like `192.168.1.24:8855`. Open it on your phone or computer, on the same network as the PS5. No message? The address is always your PS5's own, with `:8855` behind it.

Your phone is the best place to pick colors, because you see the controller change while you do it. For a one-tap shortcut next time, open the page once and use your browser's **Add to Home Screen**. Turn on **Autoload** in Payload Manager (below) so Tint is always running, and the shortcut just works.

### With Payload Manager

[Payload Manager](https://github.com/itsPLK/ps5-payload-manager) keeps Tint on the PS5 and can start it after every jailbreak.

1. On the PS5, open Payload Manager and go to **Get Payloads**. At the bottom is a QR code. Scan it with your phone, or open the address below it on your computer. It ends in `:8084`.
2. On that page go to **Get Payloads** too, press the upload button at the top (the arrow pointing up) and choose `tint.elf`.
3. Start Tint from the **Dashboard**. Add it to **Autoload** and your color is back after every jailbreak.

No phone or computer at hand? Put `tint.elf` on a USB drive, in a folder named `pldmgr`, and plug it into the PS5. It shows up under **Get Payloads > USB Storage**. Press **Move to Internal**.

To get updates in there as well, turn on **Settings > Multiple Payload Sources**, open **Manage Sources**, press **Add Source** and paste this address:

```
https://github.com/Jitterzz/Tint/releases/latest/download/payload.json
```

### With PS5Upload

In [PS5Upload](https://github.com/phantomptr/ps5upload) go to **Payloads > Send payload**, choose `tint.elf` and press **Send**. The note about a missing PS5Upload signature is normal. It shows for every payload that is not PS5Upload's own.

If you use Payload Manager, **Payloads > On the PS5 > Add a file…** puts Tint in there from your computer.

### With any other ELF loader

Send the file to the PS5, port 9021. Use the address of your own PS5.

```
nc -N 192.168.1.24 9021 < tint.elf
```

To update Tint, load the new file. It replaces the one that is running.

## Good to know

- **Load your HEN first.** Some HENs read the controller on the home screen for their own shortcuts. Only one program can open the controller there. If the HEN comes first, Tint shares its connection. If Tint comes first, the HEN's shortcuts may not work until you stop Tint.
- **In games, your color comes on a few seconds after the game starts** — once the game turns the controller on and Tint finds a safe moment to step in, usually within the first 10–20 seconds. Tint keeps looking for a safe moment instead of forcing one, so a busy game can take a little longer. It may stop the game for a split second when it steps in.
- **If a game does not like it, Tint stays out.** When a game closes or the PS5 crashes right after Tint joined it, that game is left alone from then on. You can switch it back on, on the page, while the game is open.
- **The light flickers in a game?** That game sets its own light all the time. Switch Tint off for it on the page. Tint remembers that.
- **The light is too dim?** On the PS5, go to Settings > Accessories > Controller (General) > Brightness of Controller Indicators.
- **There is no password.** Like other payload pages, anyone on your network can open it. All they can do there is change Tint's settings or stop it.
- **To remove it**, open the page and press **Stop**. Its settings are in `/data/tint`.

## Which firmwares

There is one file for all of them, from 1.00 to 14.42. Tint asks your PS5 for everything it needs, so there is nothing to choose.

Those are the firmwares the PS5 Payload SDK knows. On a newer one Tint does not start until it is built with a newer SDK.

Nobody can try them all, so please [tell us](https://github.com/Jitterzz/Tint/issues) your firmware and whether it worked. If it did not, open the page, tap **Show log**, and paste the log.

## How it works

A payload is not allowed to open the controller. The home screen and the games are. So Tint adds a small thread to the home screen, and to the game you open, and that thread sets the light with the PS5's own controller functions (`scePadSetLightBar`).

- It is added with the same method the ELF loader uses: stop the process for a few milliseconds, add two pages of memory, start the thread, let go.
- It does not patch or hook anything, and it never reads or changes a game's own code or data. From firmware 14.00 on, the PS5 guards the code of PS5 games and crashes when a payload reaches into it.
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
- The [Rubik](https://github.com/googlefonts/rubik) font

## License

[GPL-3.0-or-later](LICENSE). You can use it, change it and share it, as long as you share your source too. The Rubik font has its own license, the [SIL Open Font License](web/rubik.LICENSE.txt).

Use it at your own risk. Tint is not made by or connected to Sony. PlayStation, PS5 and DualSense are trademarks of Sony Interactive Entertainment.
