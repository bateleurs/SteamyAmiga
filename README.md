# SteamyAmiga

Steam friends and chat on an Amiga 1200: sign in with a QR code (scan it with the Steam app on your phone), see
your friends with their profile pictures, who is online and what they are playing, and chat one to one. Look
at a friend's profile and their games, or your own. Browse the Steam store (just looking: nothing can be bought from the Amiga). No downloads, no running games. There is no password sign-in: your password never touches the Amiga.

It talks to Steam's servers directly (Steam's own protobuf messages over a secure WebSocket), the way third-party
clients built on SteamKit do. It is not Valve's client and is not made or supported by Valve.

## Needs

- AmigaOS 3.0 or newer (3.1 tested first), a 68020 or better
- A TCP/IP stack with `bsdsocket.library` (Roadshow, AmiTCP, Miami) and a way onto the network: a PCMCIA card, or a serial cable to a PC (PPP/SLIP)
- AmiSSL 5 or newer (from Aminet), for the encrypted connections. It also needs Workbench's
  `mathieeedoubbas.library` and `mathieeedoubtrans.library` in LIBS: (a normal Workbench install has them)
- Fast RAM: written for 2 MB Chip + 8 MB Fast. On a 14 MHz 68020 each encrypted connection takes some seconds
  to open: one to Steam when you start, one for profile pictures (kept open while they load)
- On a 68EC020, 8 MB of Fast RAM covers the PCMCIA slot's addresses, so a PCMCIA network card can't be used with
  it: connect over serial (PPP/SLIP to a PC) instead, or set the accelerator to 4 MB

Profile pictures are dithered to the Workbench screen's colours (it asks for a few extra pens and shares existing
ones when none are free), and kept in `PROGDIR:Cache/` so they load from disk next time.

## Running it

Version 0.1 is an early release. On an emulated A1200 (Kickstart 3.1, 68EC020, 2 MB Chip + 8 MB Fast) it
connects to Steam and shows the sign-in QR code, browses the real Steam store, and the profile and games
windows work with test data. Signing in, the friends list, chat, profiles and game lists have not yet been
tried with a real account.

1. Install [AmiSSL](https://github.com/jens-maus/amissl/releases) (the `OS3` archive) with its installer, and
   reboot so its `AmiSSL:` assign is there.
2. Start your TCP/IP stack and go online.
3. Check the Amiga's clock. Certificates have dates: with the clock at 1978 (a flat clock battery), every
   secure connection is refused.
4. Download `SteamyAmiga` from the [releases page](https://github.com/bateleurs/SteamyAmiga/releases) and
   copy it to the Amiga, into a drawer of its own (it keeps pictures in a `Cache` drawer next to itself).
5. A file that came through a PC has lost its "executable" flag. In a Shell, in that drawer:

   ```
   Protect SteamyAmiga +e
   SteamyAmiga
   ```

6. A window with a QR code opens (the first connection takes some seconds on a 14 MHz 68020). In the Steam
   app on your phone, open Steam Guard, choose to scan a QR code, scan it and approve the sign-in.
7. Your friends appear on the left. Click one, type in the line under the chat, press Return.
8. *Profile* and *Games*, at the top right, open that friend's profile and their games. The *Profiles*
   menu has yours too. The games list sorts by time played, name or when last played; type in *Find* and
   press Return to search it; click a game for its store page. Steam only shows what each person has made
   public.
9. *Store > Browse the store* (works before signing in too) shows the store's specials, top sellers, new
   releases and coming soon, or search results from *Find*. Click a game for its page: picture, price,
   release date, developer, genres, platforms, Metacritic score and description. Prices are in the currency
   the store picks for your connection. There is no way to buy from the Amiga.

The *Status* menu sets Online, Away, Busy or Invisible. Next time it signs in by itself; *Sign in with QR
code* in the Project menu asks for a new code.

The sign-in is saved in `ENVARC:SteamyAmiga/login` (Steam's sign-in token, not your password). AmigaOS has no
users, so anyone at the machine can read it. *Sign out and forget* in the Project menu removes it from the
Amiga, but the token stays valid at Steam until it expires: to end it there, use the Steam app's Steam Guard
settings (remove the "Amiga 1200 (SteamyAmiga)" device, or sign out everywhere).

## Security

Every connection is TLS with the certificate and host name checked (through AmiSSL), version 1.2 or newer.
AmigaOS has no memory protection, so a reply the program mishandles could take the whole machine down:
everything a server sends has a size limit, and `make test` plays hostile servers against the real code
(impossible lengths, messages nested thousands deep, a 64 MB gzip bomb) under the address sanitizer.
Text from other people is shown with control characters removed. The JPEG decoder (`stb_image`) only sees
files up to 256 KB and 512 pixels a side. The store's JSON is read where it lies, with no recursion and no
allocation, and store pictures are only fetched from Steam's own picture servers.

## Layout

| | |
|---|---|
| `src/` | Portable C: protobuf (`pb.c`), WebSocket and HTTPS (`net.c`), Steam session (`steam.c`), profile pictures (`avatar.c`), the store (`store.c`, `json.c`), inflate and text conversion (`util.c`) |
| `amiga/` | AmigaOS: `bsdsocket.library` + AmiSSL (`plat_amiga.c`), the GadTools window (`gui.c`), the profile and games windows (`views.c`), the store windows (`store_ui.c`), dithering pictures to the screen's pens (`pics.c`) |
| `host/` | A PC test program on the same core (POSIX sockets + OpenSSL) |
| `tests/` | Core unit tests, checked against Python |
| `third_party/qrcodegen` | Nayuki's QR code generator (MIT) |
| `third_party/stb` | `stb_image.h`, JPEG decoding (public domain / MIT) |

## Building

```
make test     # unit tests, and hostile-server tests, on the PC
make host     # build/steamyamiga-cli: sign in and chat in a terminal (needs OpenSSL)
make nettest  # downloads and decodes Steam's default profile picture
make amiga    # build/SteamyAmiga (needs bebbo's m68k-amigaos-gcc and the AmiSSL SDK)
```

`make emu` runs it on an emulated A1200 in FS-UAE (Kickstart 3.1, 68EC020, 2 MB Chip, 8 MB Fast, the
emulator's own bsdsocket.library). Set `KICKSTART` to the ROM, `WORK` to a folder for the emulated disk,
`AMISSL_OS3` to the unpacked AmiSSL OS3 archive, and `WORKBENCH` to the files of the Workbench 3.1
disk (for the two maths libraries). `CPU=68020 FPU=68881` adds a maths coprocessor.

`make amiga VIEWS_DEMO=1` builds a test version that opens the profile and games windows with made-up
data, to see them without signing in (`VIEWS_DEMO=2` also sorts by name and searches; `VIEWS_DEMO=3`
opens the real store and a game's page instead). In the PC test program, `/profile` and `/games` take `me`
or a friend's number from `/list`; `steamyamiga-cli store` browses the store without signing in
(`/store`, `/find NAME`, `/app N`).
